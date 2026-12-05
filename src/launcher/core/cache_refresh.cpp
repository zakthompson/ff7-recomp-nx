// cache_refresh.cpp: LauncherActivity.java's refreshCaches (upstream/main :2406-2448), clearModCacheAfterGame (:2457) and the
// mod cache page's size and clear (:2340-2360), for the NX app's root (M4b-R21, M4b-R22).
#include "cache_refresh.hpp"

#include <map>

#include "fsutil.hpp"
#include "log.hpp"
#include "mod_downloader.hpp"
#include "uninstall.hpp"   // cache_name

namespace ff7l {
namespace CacheRefresh {

namespace {
// The only folders this file deletes in: modcache/, cache/modfiles/ and cache/sfx/ of Paths' root. A key is a cache_name, so it
// is one path component ('/' and ':' are '_'; "." and ".." are "_").
void delete_key(const Paths &p, const std::string &key) {
    remove_tree(p.modcache() + "/" + key);
    remove_tree(p.cache("modfiles") + "/" + key);
}
}  // namespace

void refresh(const Paths &p, LauncherSettings &s, const ModLibrary &lib, const std::string &kit_version) {   // :2406-2448
    if (!s.get_bool("cache_refresh")) return;   // (Android also returns while the game runs: the NX launcher is not running then)
    const std::string stamps_file = p.at("modcache.stamps");
    if (s.get_string("cache_app_version") != kit_version) {   // the kit was updated
        long long n = (long long)(tree_bytes(p.modcache()) + tree_bytes(p.cache("modfiles")) + tree_bytes(p.cache("sfx")));
        remove_tree(p.modcache());
        remove_tree(p.cache("modfiles"));
        remove_tree(p.cache("sfx"));
        s.set_string("cache_app_version", kit_version);
        std::string e;
        if (!s.save(&e)) log("launcher: cache_app_version not saved: %s", e.c_str());
        log("launcher: kit updated: caches cleared (%s)", ModDownloader::human(n).c_str());
    }
    std::map<std::string, std::string> old;
    const bool had_stamps = is_file(stamps_file);
    if (had_stamps) {
        bool ok = false;
        const std::string text = read_file(stamps_file, &ok);
        for (size_t pos = 0; ok && pos <= text.size();) {   // split("\n")
            size_t nl = text.find('\n', pos);
            if (nl == std::string::npos) nl = text.size();
            const std::string line = text.substr(pos, nl - pos);
            const size_t t = line.find('\t');
            if (t != std::string::npos && t > 0) old[line.substr(0, t)] = line.substr(t + 1);
            pos = nl + 1;
        }
    }
    std::string now;
    for (const Mod &m : lib.mods) {
        const std::string path = lib.mods_dir() + "/" + m.file;
        if (!is_file(path) && !is_dir(path)) continue;   // !f.exists()
        const std::string key = cache_name(m.file), st = ModLibrary::stamp(path);
        auto was = old.find(key);
        now += key + "\t" + st + "\n";
        if (was != old.end() && was->second != st) {
            delete_key(p, key);
            log("launcher: mod changed: %s, its cached files cleared", m.file.c_str());
        } else if (was == old.end() && had_stamps) {
            delete_key(p, key);   // new here: nothing older under its name
        }
    }
    std::string e;
    if (!write_atomic(stamps_file, now, &e)) log("launcher: modcache.stamps: %s", e.c_str());
}

long long cache_bytes(const Paths &p) { return (long long)(tree_bytes(p.modcache()) + tree_bytes(p.cache("modfiles"))); }

// Departure from the Java (which deletes the mod cache folder only): cache/modfiles/ holds the unpacked files of the same mods
// (cache_bytes counts both), and a "cleared" cache that kept half of them would not free the space shown.
void clear(const Paths &p) {
    remove_tree(p.modcache());
    remove_tree(p.cache("modfiles"));
}

void clear_on_start_if_set(const Paths &p, const LauncherSettings &s) {   // M4b-R21
    if (!s.get_bool("modcache_clear_on_close")) return;
    const long long n = (long long)tree_bytes(p.modcache());
    remove_tree(p.modcache());   // lstat-based: a symlinked modcache is unlinked, its target left alone
    make_dirs(p.modcache());
    log("launcher: mod cache cleared at start (%s)", ModDownloader::human(n).c_str());
}

}  // namespace CacheRefresh
}  // namespace ff7l
