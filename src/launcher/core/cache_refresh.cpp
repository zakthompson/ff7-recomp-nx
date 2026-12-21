// cache_refresh.cpp: LauncherActivity.java's refreshCaches (upstream/main :2406-2448), clearModCacheAfterGame (:2457) and the
// mod cache page's size and clear (:2340-2360), for the NX app's root (M4b-R21, M4b-R22).
#include "cache_refresh.hpp"

#include <sys/stat.h>
#include <unistd.h>

#include <chrono>
#include <map>
#include <thread>

#include "fsutil.hpp"
#include "log.hpp"
#include "mod_downloader.hpp"
#include "uninstall.hpp"   // cache_name

namespace ff7l {
namespace CacheRefresh {

namespace {
// Every delete of this file (S1c Task 15). Q-S1c-8 boot 1: the kit update's clear of modcache/ (22.4 GB, about 42,000
// files) ran on the pool, yet the launcher's clock stopped, the dialog stood still and the console's network services
// (sys-ftpd, another process) did not answer until it ended. The UI thread waits on no lock the pool holds (the refresh
// takes none; the log's lock is held only while a line is written), so what stalled was shared by every process: the
// console's file system service, given one request after another with no gap (remove_tree's stat, unlink and a stat
// again per file; on FAT the last one, for a name just deleted, reads the whole folder). So here: one stat and one unlink
// per file (no stat after), and a pause of kDeletePauseMs after each kDeleteBurstMs of deleting. lstat-based: a link is
// unlinked, its target left alone.
struct Pacer {
    std::chrono::steady_clock::time_point since = std::chrono::steady_clock::now();
    void step() {
        if (std::chrono::steady_clock::now() - since < std::chrono::milliseconds(kDeleteBurstMs)) return;
        std::this_thread::sleep_for(std::chrono::milliseconds(kDeletePauseMs));
        since = std::chrono::steady_clock::now();
    }
};
void remove_paced(const std::string &path, Pacer &pace) {
    struct stat st;
    if (::lstat(path.c_str(), &st) != 0) return;
    if (S_ISDIR(st.st_mode)) {
        for (const std::string &n : list_dir(path)) remove_paced(path + "/" + n, pace);
        ::rmdir(path.c_str());
    } else {
        ::unlink(path.c_str());
    }
    pace.step();
}
void remove_tree_paced(const std::string &path) {
    Pacer pace;
    remove_paced(path, pace);
}

// The only folders this file deletes in: modcache/, cache/modfiles/ and cache/sfx/ of Paths' root. A key is a cache_name, so it
// is one path component ('/' and ':' are '_'; "." and ".." are "_").
void delete_key(const Paths &p, const std::string &key) {
    remove_tree_paced(p.modcache() + "/" + key);
    remove_tree_paced(p.cache("modfiles") + "/" + key);
}

void say(const std::function<void(const std::string &)> &status, const std::string &line) {
    if (status) status(line);
}

void save_or_log(LauncherSettings &s, const char *key) {
    std::string e;
    if (!s.save(&e)) log("launcher: %s not saved: %s", key, e.c_str());
}
}  // namespace

void refresh(const Paths &p, LauncherSettings &s, const ModLibrary &lib, const std::string &kit_version,   // :2406-2448
             const std::function<void(const std::string &)> &status) {
    // S1c Task 15: the mod cache's format, whatever "cache_refresh" says (a cache in another format is wrong)
    if (!s.has("modcache_format")) {   // an install from before it: its cache is this format's (kept), and stored
        s.set_int("modcache_format", kModCacheFormat);
        save_or_log(s, "modcache_format");
    } else if (const int was = s.get_int("modcache_format"); was != kModCacheFormat) {
        say(status, "Clearing the mod cache\xE2\x80\xA6");
        const long long n = cache_bytes(p);
        clear(p);
        s.set_int("modcache_format", kModCacheFormat);
        save_or_log(s, "modcache_format");
        log("launcher: mod cache format %d, this build's is %d: the mod cache cleared (%s)", was, kModCacheFormat,
            ModDownloader::human(n).c_str());
    }
    if (!s.get_bool("cache_refresh")) return;   // (Android also returns while the game runs: the NX launcher is not running then)
    const std::string stamps_file = p.at("modcache.stamps");
    if (s.get_string("cache_app_version") != kit_version) {   // the kit was updated: the menu caches only (S1c Task 15)
        const long long n = (long long)(tree_bytes(p.cache("modfiles")) + tree_bytes(p.cache("sfx")));
        remove_tree_paced(p.cache("modfiles"));
        remove_tree_paced(p.cache("sfx"));
        s.set_string("cache_app_version", kit_version);
        save_or_log(s, "cache_app_version");
        log("launcher: kit updated: menu caches cleared (%s); the mod cache is kept (each mod's folder is stamped)",
            ModDownloader::human(n).c_str());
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
            say(status, "Removing old files of " + m.title() + "\xE2\x80\xA6");
            delete_key(p, key);
            log("launcher: mod changed: %s, its cached files cleared", m.file.c_str());
        } else if (was == old.end() && had_stamps) {
            if (is_dir(p.modcache() + "/" + key) || is_dir(p.cache("modfiles") + "/" + key))
                say(status, "Removing old files of " + m.title() + "\xE2\x80\xA6");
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
    remove_tree_paced(p.modcache());
    remove_tree_paced(p.cache("modfiles"));
}

void clear_on_start_if_set(const Paths &p, const LauncherSettings &s) {   // M4b-R21
    if (!s.get_bool("modcache_clear_on_close")) return;
    const long long n = (long long)tree_bytes(p.modcache());
    remove_tree_paced(p.modcache());   // lstat-based: a symlinked modcache is unlinked, its target left alone
    make_dirs(p.modcache());
    log("launcher: mod cache cleared at start (%s)", ModDownloader::human(n).c_str());
}

}  // namespace CacheRefresh
}  // namespace ff7l
