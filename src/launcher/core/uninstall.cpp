// uninstall.cpp: LauncherActivity.java's removeMod (:824-840) and uninstall (:1539-1555), which do the same deletes:
// the mod, its caches, the catalog's record of it, then library.load and saveProfile.
#include "uninstall.hpp"

#include <cstdio>

#include "cache_refresh.hpp"
#include "fsutil.hpp"
#include "log.hpp"
#include "mod_catalog.hpp"
#include "mod_library.hpp"
#include "mod_trimmer.hpp"
#include "mods.h"   // ff7_mods_rescue_archive

namespace ff7l {

std::string cache_name(const std::string &file) {   // LauncherActivity.java:2150-2158
    std::string n;
    n.reserve(file.size());
    for (char c : file) {
        if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
        else if (c == '/' || c == '\\' || c == ':') c = '_';
        n += c;
    }
    return n.empty() || n == "." || n == ".." ? "_" : n;
}

bool uninstall(const Paths &p, ModLibrary &lib, ModCatalog &cat, const std::string &file, std::string *err) {
    auto fail = [&](const std::string &why) {
        log("launcher: uninstall %s: %s", file.c_str(), why.c_str());
        if (err) *err = why;
        return false;
    };
    if (file.empty() || file.find('/') != std::string::npos || file == "." || file == "..")   // :825
        return fail("not a mod in the mod folder");
    const std::string key = cache_name(file);
    if (lower_ascii(file).size() > 4 && lower_ascii(file).compare(lower_ascii(file).size() - 4, 4, ".iro") == 0) {
        remove_tree(lib.mods_dir() + "/" + file + ".bak");        // a trim's leftovers (mod_trim.hpp recover_trim) must not
        remove_tree(lib.mods_dir() + "/" + file + ".trimming");   // bring the mod back (first: a load between the two deletes would restore a .bak)
    }
    // Moved aside, not deleted here: a folder mod, and an archive's folder in the mod cache, can be tens of thousands of
    // files (minutes on an SD card), and this runs on the UI thread. A mod that cannot be moved is deleted here, as before.
    const std::string mod = lib.mods_dir() + "/" + file;
    if (is_file(mod)) ff7_mods_rescue_archive(mod.c_str(), p.root.c_str());   // while its own saves can still be told from progress
    if (!CacheRefresh::set_aside(p, mod) && !CacheRefresh::remove_in_place(p, mod)) return fail("cannot delete " + file);
    // L2 fix round 1: a placement's leftovers must not bring the mod back either: <file>.old (a delete that failed) and
    // its journal. A .old that still cannot be deleted keeps a journal marked "in", so recover_old deletes it later and
    // never puts it back. Only with a journal: a "<file>.old" without one is a mod of the player's (recover_old's rule).
    const std::string old = lib.mods_dir() + "/" + file + ".old", journal = p.downloads() + "/" + file + ".placing";
    if (is_file(journal)) {
        if (CacheRefresh::set_aside(p, old) || CacheRefresh::remove_in_place(p, old)) {
            std::remove(journal.c_str());
            log("launcher: uninstall %s: its placement's .old and journal gone", file.c_str());
        } else {
            write_atomic(journal, "in", nullptr);
            log("launcher: uninstall %s: cannot delete %s.old yet: the next start deletes it", file.c_str(), file.c_str());
        }
    }
    ModTrimmer::forget(lib.mods_dir(), file);   // only now that the mod is gone: a failed delete keeps its lock
    for (const std::string &dir : {p.modcache() + "/" + key, p.cache("modfiles") + "/" + key})
        CacheRefresh::set_aside(p, dir);   // one that cannot be moved stays (logged): the mods' next load prunes it, no mod's any more
    cat.forget(file);
    lib.load();
    std::string e;
    if (!lib.save(&e)) return fail("Could not save the mod list: " + e);   // saveProfile (:3609-3611)
    log("launcher: uninstalled %s", file.c_str());
    return true;
}

}  // namespace ff7l
