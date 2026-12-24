// cache_refresh.cpp: LauncherActivity.java's refreshCaches (upstream/main :2406-2448), clearModCacheAfterGame (:2457) and the
// mod cache page's size and clear (:2340-2360), for the NX app's root (M4b-R21, M4b-R22).
#include "cache_refresh.hpp"

#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <map>
#include <thread>

#include "cancel.hpp"
#include "fs_priority.hpp"
#include "fsutil.hpp"
#include "log.hpp"
#include "mod_downloader.hpp"
#include "mods.h"          // FF7_MODS_CACHE_ASIDE
#include "pace_gate.hpp"
#include "uninstall.hpp"   // cache_name

namespace ff7l {
namespace CacheRefresh {

namespace {
std::atomic<unsigned> g_changes{0};   // changes()

// Every delete of this file (S1c Task 15). Q-S1c-8 boot 1: the kit update's clear of modcache/ (22.4 GB, about 42,000
// files) ran on the pool, yet the launcher's clock stopped, the dialog stood still and the console's network services
// (sys-ftpd, another process) did not answer until it ended. The UI thread waits on no lock the pool holds (the refresh
// takes none; the log's lock is held only while a line is written), so what stalled was shared by every process: the
// console's file system service, given one request after another with no gap (remove_tree's stat, unlink and a stat
// again per file; on FAT the last one, for a name just deleted, reads the whole folder). So here: one stat and one unlink
// per file (no stat after), and a pause of kDeletePauseMs after each kDeleteBurstMs of deleting. lstat-based: a link is
// unlinked, its target left alone. Logged with the steady clock ("at <ms>"), so a stall can be measured from nx.log: the
// start, every kDeleteLogEvery entries, and the end with the totals and the slowest single entry (src/mods' paced
// removal logs the same way to launcher.log). Its stops (cache_refresh.hpp): asked before each entry; none is removed after.
struct Pacer {
    using clock = std::chrono::steady_clock;
    std::string what;
    const Stop &stop;
    bool stopped = false;
    unsigned long long bytes = 0;   // of the files removed
    clock::time_point start = clock::now(), burst = start, last = start;
    unsigned long long entries = 0;
    long long slowest_ns = 0, paused_ns = 0;
    static long long ms(clock::duration d) { return (long long)std::chrono::duration_cast<std::chrono::milliseconds>(d).count(); }
    static long long at() { return ms(clock::now().time_since_epoch()); }
    Pacer(std::string w, const Stop &s) : what(std::move(w)), stop(s) {
        log("launcher: removing %s: paced (%d ms on, %d ms off); at %lld ms", what.c_str(), kDeleteBurstMs, kDeletePauseMs, at());
    }
    bool over() { return stopped = stopped || shutdown_requested() || (stop && stop()); }
    void step() {
        const clock::time_point now = clock::now();
        slowest_ns = std::max<long long>(slowest_ns, (long long)std::chrono::duration_cast<std::chrono::nanoseconds>(now - last).count());
        last = now;
        if (++entries % kDeleteLogEvery == 0)
            log("launcher: removing %s: %llu entries, %lld ms, slowest entry %lld ms; at %lld ms", what.c_str(), entries,
                ms(now - start), slowest_ns / 1000000, at());
        if (now - burst < std::chrono::milliseconds(kDeleteBurstMs)) return;
        std::this_thread::sleep_for(std::chrono::milliseconds(kDeletePauseMs));
        last = burst = clock::now();
        paused_ns += (long long)std::chrono::duration_cast<std::chrono::nanoseconds>(burst - now).count();
    }
    ~Pacer() {
        log("launcher: %s %s: %llu entries in %lld ms (%lld ms of it paused), slowest entry %lld ms; at %lld ms",
            stopped ? "stopped removing" : "removed", what.c_str(), entries, ms(clock::now() - start), paused_ns / 1000000, slowest_ns / 1000000, at());
    }
};
void remove_paced(const std::string &path, Pacer &pace) {
    if (pace.over()) return;
    struct stat st;
    if (::lstat(path.c_str(), &st) != 0) return;
    if (S_ISDIR(st.st_mode)) {
        std::vector<std::string> names = list_dir(path);
        // Of a cache folder's own files .ff7r-prepared goes first and .ff7r-stamp last (as src/mods does): one left half
        // emptied is not taken for a whole one, and still says which copy of the archive its files are from
        auto rank = [](const std::string &n) { return n == ".ff7r-prepared" ? 0 : n == ".ff7r-stamp" ? 2 : 1; };
        std::stable_sort(names.begin(), names.end(), [&](const std::string &a, const std::string &b) { return rank(a) < rank(b); });
        for (const std::string &n : names) remove_paced(path + "/" + n, pace);
        if (pace.stopped) return;
        ::rmdir(path.c_str());
    } else {
        if (::unlink(path.c_str()) == 0 && S_ISREG(st.st_mode)) pace.bytes += (unsigned long long)st.st_size;
    }
    pace.step();
}
bool there(const std::string &path) {
    struct stat st;
    return ::lstat(path.c_str(), &st) == 0;
}
// false: stopped. what: its name in the log lines ("": path). *bytes (may be null) grows by what the files held.
bool remove_tree_paced(const std::string &path, const Stop &stop, unsigned long long *bytes = nullptr, const std::string &what = "") {
    if (!there(path)) return true;   // nothing there: no lines
    note_change();
    Pacer pace(what.empty() ? path : what, stop);
    remove_paced(path, pace);
    note_change();
    if (bytes) *bytes += pace.bytes;
    return !pace.stopped;
}

bool is_aside(const std::string &name) { return name.rfind(FF7_MODS_CACHE_ASIDE, 0) == 0; }

// path renamed to modcache/.ff7r-removed-<n>: that path, or "" when it could not be (logged)
std::string move_aside(const Paths &p, const std::string &path) {
    if (!make_dirs(p.modcache())) return "";
    for (int n = 1;; n++) {
        const std::string to = p.modcache() + "/" FF7_MODS_CACHE_ASIDE + std::to_string(n);
        if (there(to)) continue;
        if (::rename(path.c_str(), to.c_str()) == 0) {
            note_change();
            return to;
        }
        const int err = errno;
        if (there(to)) continue;   // another thread has taken this number meanwhile (a trim's delete beside a remove)
        log("launcher: cannot move %s aside (%s)", path.c_str(), std::strerror(err));
        return "";
    }
}

// The only folders this file deletes in: modcache/, cache/modfiles/ and cache/sfx/ of Paths' root (a mod itself only once
// set_aside has moved it into modcache/). A key is a cache_name, so it is one path component ('/' and ':' are '_'; "." and
// ".." are "_").
enum class Gone { Yes, Later, Half };   // Later: stopped, the rest set aside; Half: the exit came, the rest still in its place
Gone delete_dir(const Paths &p, const std::string &path, const Stop &stop) {
    if (!there(path)) return Gone::Yes;
    const std::string aside = move_aside(p, path);
    if (!aside.empty()) return remove_tree_paced(aside, stop, nullptr, path) ? Gone::Yes : Gone::Later;
    // Emptied in its place: the player does not stop that (the game would run with the old copy's files), only the exit
    // does. The stamp is nobody's from here on and goes last, so the mods' load never serves what an exit leaves.
    if (path.rfind(p.modcache() + "/", 0) == 0) write_atomic(path + "/.ff7r-stamp", FF7_MODS_STALE_STAMP, nullptr);
    return remove_tree_paced(path, nullptr, nullptr, path) ? Gone::Yes : Gone::Half;
}
Gone delete_key(const Paths &p, const std::string &key, const Stop &stop) {
    const Gone a = delete_dir(p, p.modcache() + "/" + key, stop), b = delete_dir(p, p.cache("modfiles") + "/" + key, stop);
    return std::max(a, b);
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
             const std::function<void(const std::string &)> &status, const Stop &stop) {
    if (has_set_aside(p)) {   // what an earlier stop left
        say(status, "Removing old files\xE2\x80\xA6");
        remove_set_aside(p, stop);
    }
    // S1c Task 15: the mod cache's format, whatever "cache_refresh" says (a cache in another format is wrong)
    if (!s.has("modcache_format")) {   // an install from before it: its cache is this format's (kept), and stored
        s.set_int("modcache_format", kModCacheFormat);
        save_or_log(s, "modcache_format");
    } else if (const int was = s.get_int("modcache_format"); was != kModCacheFormat) {
        say(status, "Clearing the mod cache\xE2\x80\xA6");
        // Out of the way in one go, so a stop leaves nothing of the old format where it could be used. What cannot be moved is
        // deleted in its place, and only the exit stops that: the format is then not stored, and the next Play starts over.
        bool out = true;
        unsigned long long n = 0;
        std::vector<std::string> old = {p.cache("modfiles")};
        struct stat st;
        if (::lstat(p.modcache().c_str(), &st) == 0 && !S_ISDIR(st.st_mode)) old.push_back(p.modcache());   // a link: only it goes
        else for (const std::string &m : list_dir(p.modcache())) if (!is_aside(m)) old.push_back(p.modcache() + "/" + m);
        for (const std::string &d : old)
            if (there(d) && (d == p.modcache() || move_aside(p, d).empty())) out = remove_tree_paced(d, nullptr, &n) && out;
        bool whole = out;
        for (const std::string &m : list_dir(p.modcache()))
            if (is_aside(m)) whole = remove_tree_paced(p.modcache() + "/" + m, stop, &n) && whole;
        if (out) {
            s.set_int("modcache_format", kModCacheFormat);
            save_or_log(s, "modcache_format");
        }
        log("launcher: mod cache format %d, this build's is %d: the mod cache cleared (%s%s)", was, kModCacheFormat,
            ModDownloader::human((long long)n).c_str(), whole ? "" : " so far: stopped, the next Play goes on");
    }
    if (!s.get_bool("cache_refresh")) return;   // (Android also returns while the game runs: the NX launcher is not running then)
    const std::string stamps_file = p.at("modcache.stamps");
    if (s.get_string("cache_app_version") != kit_version) {   // the kit was updated: the menu caches only (S1c Task 15)
        unsigned long long n = 0;
        const bool a = remove_tree_paced(p.cache("modfiles"), stop, &n), b = remove_tree_paced(p.cache("sfx"), stop, &n);
        if (a && b) {   // stopped: the version is not stored, so the next Play clears them
            s.set_string("cache_app_version", kit_version);
            save_or_log(s, "cache_app_version");
            log("launcher: kit updated: menu caches cleared (%s); the mod cache is kept (each mod's folder is stamped)",
                ModDownloader::human((long long)n).c_str());
        }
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
        Gone gone = Gone::Yes;
        if (was != old.end() && was->second != st) {
            say(status, "Removing old files of " + m.title() + "\xE2\x80\xA6");
            gone = delete_key(p, key, stop);
            log("launcher: mod changed: %s, its cached files cleared%s", m.file.c_str(),
                gone == Gone::Yes ? "" : " in part: stopped, the next Play goes on");
        } else if (was == old.end() && had_stamps) {
            if (is_dir(p.modcache() + "/" + key) || is_dir(p.cache("modfiles") + "/" + key))
                say(status, "Removing old files of " + m.title() + "\xE2\x80\xA6");
            gone = delete_key(p, key, stop);   // new here: nothing older under its name
        }
        // Half: files of the old copy are still in its place, so its line stays as it was and the next refresh goes on
        if (gone != Gone::Half) now += key + "\t" + st + "\n";
        else if (was != old.end()) now += key + "\t" + was->second + "\n";
    }
    std::string e;
    if (!write_atomic(stamps_file, now, &e)) log("launcher: modcache.stamps: %s", e.c_str());
}

unsigned changes() { return g_changes.load(); }
void note_change() { g_changes++; }

// Opening Settings froze a Switch 1 with 43,000 unpacked files for 10+ seconds, HOME too (fix E): this was one lstat per file
// with no gap, at the normal priority, and a second and a third of it beside the first when the page was opened again.
long long cache_bytes(const Paths &p, const Stop &stop) {
    using clock = std::chrono::steady_clock;
    const clock::time_point start = clock::now();
    ff7mods::PaceGate gate(true);
    unsigned long long bytes = 0, files = 0, folders = 0, unread = 0;
    bool stopped = false;
    {
        const ff7mods::BackgroundFsPriority priority(true);
        std::vector<std::string> todo;   // folders still to list
        for (const std::string &root : {p.modcache(), p.cache("modfiles")}) {
            struct stat st;
            ff7mods::PaceGate::Op op(&gate);
            if (::lstat(root.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) todo.push_back(root);   // a link: not followed
        }
        while (!todo.empty() && !stopped) {
            const std::string dir = std::move(todo.back());
            todo.pop_back();
            folders++;
            const Listed r = list_entries_quiet(dir, &gate, [&](const DirEntry &e) {
                if (shutdown_requested() || (stop && stop())) return false;
                if (e.type == 'd') todo.push_back(dir + "/" + e.name);
                else if (e.type == 'f') { files++; bytes += e.size; }
                return true;
            });
            stopped = r == Listed::Stopped;
            unread += r == Listed::Failed;
        }
    }
    const std::string bad = unread ? ", " + std::to_string(unread) + " folder(s) could not be read" : "";
    log("launcher: mod cache counted%s: %llu files, %llu folders, %llu bytes in %lld ms (%lld ms of it paused)%s",
        stopped ? " in part, stopped" : "", files, folders, bytes,
        (long long)std::chrono::duration_cast<std::chrono::milliseconds>(clock::now() - start).count(), gate.paused_ms(), bad.c_str());
    if (unread) note_change();   // too small a total: shown, but the next visit counts again
    return stopped ? -1 : (long long)bytes;
}

// Departure from the Java (which deletes the mod cache folder only): cache/modfiles/ holds the unpacked files of the same mods
// (cache_bytes counts both), and a "cleared" cache that kept half of them would not free the space shown.
bool clear(const Paths &p, const Stop &stop) {
    const bool a = remove_tree_paced(p.modcache(), stop), b = remove_tree_paced(p.cache("modfiles"), stop);
    return a && b;
}

bool clear_on_start_wanted(const Paths &p, const LauncherSettings &s) {
    return s.get_bool("modcache_clear_on_close") && !list_dir(p.modcache()).empty();
}

void clear_on_start_if_set(const Paths &p, const LauncherSettings &s, const Stop &stop) {   // M4b-R21
    if (!s.get_bool("modcache_clear_on_close")) return;
    unsigned long long n = 0;
    const bool whole = remove_tree_paced(p.modcache(), stop, &n);   // lstat-based: a symlinked modcache is unlinked, its target left alone
    make_dirs(p.modcache());
    log("launcher: mod cache cleared at start (%s%s)", ModDownloader::human((long long)n).c_str(),
        whole ? "" : " so far: stopped, the next start goes on");
}

bool set_aside(const Paths &p, const std::string &path) { return !there(path) || !move_aside(p, path).empty(); }

bool has_set_aside(const Paths &p) {
    for (const std::string &n : list_dir(p.modcache())) if (is_aside(n)) return true;
    return false;
}

bool remove_set_aside(const Paths &p, const Stop &stop) {
    for (const std::string &n : list_dir(p.modcache()))
        if (is_aside(n) && !remove_tree_paced(p.modcache() + "/" + n, stop)) return false;
    return true;
}

bool remove_mod_cache(const Paths &p, const std::string &key, const Stop &stop) {
    return delete_key(p, key, stop) == Gone::Yes;
}

}  // namespace CacheRefresh
}  // namespace ff7l
