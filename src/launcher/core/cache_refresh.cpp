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
#include <optional>
#include <set>
#include <thread>
#include <utility>
#include <vector>

#include "cancel.hpp"
#include "fs_priority.hpp"
#include "fsutil.hpp"
#include "log.hpp"
#include "mod_downloader.hpp"
#include "mods.h"          // FF7_MODS_CACHE_ASIDE, ff7_mods_rescue_save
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
// A saveNN.ff7 with progress comes back to the player (mods.h ff7_mods_rescue_save), or stays, and so do the folders it is in.
struct Pacer {
    using clock = std::chrono::steady_clock;
    std::string what, files;
    const Stop &stop;
    bool stopped = false;
    unsigned long long bytes = 0;   // of the files removed
    clock::time_point start = clock::now(), burst = start, last = start;
    unsigned long long entries = 0;
    long long slowest_ns = 0, paused_ns = 0;
    static long long ms(clock::duration d) { return (long long)std::chrono::duration_cast<std::chrono::milliseconds>(d).count(); }
    static long long at() { return ms(clock::now().time_since_epoch()); }
    Pacer(std::string w, std::string f, const Stop &s) : what(std::move(w)), files(std::move(f)), stop(s) {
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
    } else if (S_ISREG(st.st_mode) && ff7_mods_save_number(path.c_str()) >= 0) {
        ff7_mods_rescue_save(path.c_str(), pace.files.c_str());
    } else {
        if (::unlink(path.c_str()) == 0 && S_ISREG(st.st_mode)) pace.bytes += (unsigned long long)st.st_size;
    }
    pace.step();
}
bool there(const std::string &path) {
    struct stat st;
    return ::lstat(path.c_str(), &st) == 0;
}
bool real_dir(const std::string &path) {   // a link: no
    struct stat st;
    return ::lstat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}
// false: stopped. what: its name in the log lines ("": path). *bytes (may be null) grows by what the files held.
bool remove_tree_paced(const Paths &p, const std::string &path, const Stop &stop, unsigned long long *bytes = nullptr, const std::string &what = "") {
    if (!there(path)) return true;   // nothing there: no lines
    note_change();
    Pacer pace(what.empty() ? path : what, p.root, stop);
    remove_paced(path, pace);
    note_change();
    if (bytes) *bytes += pace.bytes;
    return !pace.stopped;
}

bool is_aside(const std::string &name) { return name.rfind(FF7_MODS_CACHE_ASIDE, 0) == 0; }

// path renamed to modcache/.ff7r-removed-<n>@<whose> (ff7_mods_aside_of): that path, or "" when it could not be (logged)
std::string move_aside(const Paths &p, const std::string &path) {
    if (!make_dirs(p.modcache())) return "";
    char of[256];
    ff7_mods_aside_of(path.c_str(), p.modcache().c_str(), of, sizeof of);
    for (int n = 1;; n++) {
        const std::string to = p.modcache() + "/" FF7_MODS_CACHE_ASIDE + std::to_string(n) + of;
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
    if (!aside.empty()) return remove_tree_paced(p, aside, stop, nullptr, path) ? Gone::Yes : Gone::Later;
    // Emptied in its place: the player does not stop that (the game would run with the old copy's files), only the exit
    // does. The stamp is nobody's from here on and goes last, so the mods' load never serves what an exit leaves.
    if (path.rfind(p.modcache() + "/", 0) == 0) write_atomic(path + "/.ff7r-stamp", FF7_MODS_STALE_STAMP, nullptr);
    return remove_tree_paced(p, path, nullptr, nullptr, path) ? Gone::Yes : Gone::Half;
}
Gone delete_key(const Paths &p, const std::string &key, const Stop &stop) {
    const Gone a = delete_dir(p, p.modcache() + "/" + key, stop), b = delete_dir(p, p.cache("modfiles") + "/" + key, stop);
    return std::max(a, b);
}

void say(const std::function<void(const std::string &)> &status, const std::string &line) {
    if (status) status(line);
}

// The folder of a mod that is gone, emptied by the prune beside the running game but for a save, which that one never moves
// (mods.cpp prune_cache). The launcher's Play only loads the mods, and prunes too, when a mod is on; so it is finished here.
// Such a folder has no stamp: the prune deletes that last. One with a stamp is still full, and the prune's work.
void remove_pruned(const Paths &p, const ModLibrary &lib, const std::function<void(const std::string &)> &status, const Stop &stop) {
    if (!real_dir(p.modcache())) return;
    std::set<std::string> keep;
    for (const Mod &m : lib.mods) keep.insert(cache_name(m.file));
    std::vector<std::string> gone;
    for (const std::string &n : list_dir(p.modcache())) {
        if (is_aside(n) || keep.count(lower_ascii(n)) || !real_dir(p.modcache() + "/" + n)) continue;
        struct stat st;   // no stamp, and the card says so
        if (::lstat((p.modcache() + "/" + n + "/.ff7r-stamp").c_str(), &st) != 0 && errno == ENOENT) gone.push_back(n);
    }
    if (gone.empty()) return;
    // The library has too few mods after a card error: mods/ itself says which are there, and only when read to its end
    const Listed all = list_entries(p.mods(), nullptr, [&](const DirEntry &e) {
        keep.insert(cache_name(e.name));
        const size_t n = e.name.size();   // set aside by a trim or a placement that was cut
        if (n > 4 && (e.name.compare(n - 4, 4, ".bak") == 0 || e.name.compare(n - 4, 4, ".old") == 0))
            keep.insert(cache_name(e.name.substr(0, n - 4)));
        return true;
    });
    if (all != Listed::Whole) return;
    for (const std::string &n : gone) {
        if (keep.count(lower_ascii(n))) continue;
        say(status, "Removing old files\xE2\x80\xA6");
        if (!remove_tree_paced(p, p.modcache() + "/" + n, stop)) return;
    }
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
            if (there(d) && (d == p.modcache() || move_aside(p, d).empty())) out = remove_tree_paced(p, d, nullptr, &n) && out;
        bool whole = out;
        for (const std::string &m : list_dir(p.modcache()))
            if (is_aside(m)) whole = remove_tree_paced(p, p.modcache() + "/" + m, stop, &n) && whole;
        if (out) {
            s.set_int("modcache_format", kModCacheFormat);
            save_or_log(s, "modcache_format");
        }
        log("launcher: mod cache format %d, this build's is %d: the mod cache cleared (%s%s)", was, kModCacheFormat,
            ModDownloader::human((long long)n).c_str(), whole ? "" : " so far: stopped, the next Play goes on");
    }
    remove_pruned(p, lib, status, stop);
    if (!s.get_bool("cache_refresh")) return;   // (Android also returns while the game runs: the NX launcher is not running then)
    const std::string stamps_file = p.at("modcache.stamps");
    if (s.get_string("cache_app_version") != kit_version) {   // the kit was updated: the menu caches only (S1c Task 15)
        unsigned long long n = 0;
        const bool a = remove_tree_paced(p, p.cache("modfiles"), stop, &n), b = remove_tree_paced(p, p.cache("sfx"), stop, &n);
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
    const bool a = remove_tree_paced(p, p.modcache(), stop), b = remove_tree_paced(p, p.cache("modfiles"), stop);
    return a && b;
}

bool clear_on_start_wanted(const Paths &p, const LauncherSettings &s) {
    return s.get_bool("modcache_clear_on_close") && !list_dir(p.modcache()).empty();
}

void clear_on_start_if_set(const Paths &p, const LauncherSettings &s, const Stop &stop) {   // M4b-R21
    if (!s.get_bool("modcache_clear_on_close")) return;
    unsigned long long n = 0;
    const bool whole = remove_tree_paced(p, p.modcache(), stop, &n);   // lstat-based: a symlinked modcache is unlinked, its target left alone
    make_dirs(p.modcache());
    log("launcher: mod cache cleared at start (%s%s)", ModDownloader::human((long long)n).c_str(),
        whole ? "" : " so far: stopped, the next start goes on");
}

bool set_aside(const Paths &p, const std::string &path) { return !there(path) || !move_aside(p, path).empty(); }

namespace {
bool keep_saves(const Paths &p, const std::string &dir, ff7mods::PaceGate *gate) {   // false: one stays, or a folder cannot be read
    std::vector<std::string> subs, saves;
    bool all = list_entries(dir, gate, [&](const DirEntry &e) {
        if (e.type == 'd') subs.push_back(dir + "/" + e.name);
        else if (e.type == 'f' && ff7_mods_save_number(e.name.c_str()) >= 0) saves.push_back(dir + "/" + e.name);
        return true;
    }) == Listed::Whole;
    for (const std::string &s : saves) all = ff7_mods_keep_save(s.c_str(), p.trash().c_str()) && all;
    for (const std::string &s : subs) all = keep_saves(p, s, gate) && all;
    return all;
}
}  // namespace
bool remove_in_place(const Paths &p, const std::string &path) {
    struct stat st;
    ff7mods::PaceGate gate(true);
    if (::lstat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode) && !keep_saves(p, path, &gate)) return false;
    return remove_tree(path);
}

bool has_set_aside(const Paths &p) {
    for (const std::string &n : list_dir(p.modcache())) if (is_aside(n)) return true;
    return false;
}

bool remove_set_aside(const Paths &p, const Stop &stop) {
    for (const std::string &n : list_dir(p.modcache()))
        if (is_aside(n) && !remove_tree_paced(p, p.modcache() + "/" + n, stop)) return false;
    return true;
}

bool remove_mod_cache(const Paths &p, const std::string &key, const Stop &stop) {
    return delete_key(p, key, stop) == Gone::Yes;
}

// ---- The copies of files now read from their archives in place (0.2.2) ----
namespace {
// .ff7r-cleared: this line, then "<the archive's stamp>\t<its cache folder>" per folder. The number: which copies are unused
// (ff7_mods_copy_unused's rule); a build that makes more of them unused raises it, and every folder is looked at again.
const char kClearedHead[] = "ff7r-cleared 1\n";

std::string cleared_file(const Paths &p) { return p.modcache() + "/" FF7_MODS_CACHE_CLEARED; }

std::map<std::string, std::string> read_cleared(const Paths &p) {   // cache folder -> its archive's stamp
    std::map<std::string, std::string> out;
    const std::string text = read_file(cleared_file(p));
    const size_t head = sizeof kClearedHead - 1;
    if (text.compare(0, head, kClearedHead) != 0) return out;
    for (size_t pos = head, nl; (nl = text.find('\n', pos)) != std::string::npos; pos = nl + 1) {
        const size_t t = text.find('\t', pos);
        if (t < nl) out[text.substr(t + 1, nl - t - 1)] = text.substr(pos, t - pos);
    }
    return out;
}
std::map<std::string, std::string> archive_stamps(const ModLibrary &lib) {   // of the mods on: cache folder -> stamp
    std::map<std::string, std::string> out;
    for (const Mod &m : lib.mods)
        if (const std::string path = lib.mods_dir() + "/" + m.file; m.enabled && is_file(path)) out[cache_name(m.file)] = ModLibrary::stamp(path);
    return out;
}

// A folder below a mod's cache folder (the first: that one), as listed: a folder comes after the one it is in
struct CopyDir {
    std::string path;
    size_t up = 0;                                               // the folder it is in
    std::vector<std::pair<std::string, unsigned long long>> go;  // its unused copies: name, bytes
    size_t left = 0;                                             // everything else in it (subfolders too, until they are deleted)
};
struct CopyFolder {
    std::string name;
    bool trusted = false, whole = true;   // whole: read to its end, and nothing in it failed to go
    unsigned files = 0;                   // the archive's files read in place
    std::vector<CopyDir> dirs;
    std::vector<std::string> marks;       // its own .ff7r-* files
};
bool is_mark(const std::string &n) { return n == ".ff7r-stamp" || n == ".ff7r-prepared" || n == ".ff7r-sizes" || n == ".ff7r-sizes.part"; }
bool gone(const std::string &file) { return ::unlink(file.c_str()) == 0 || errno == ENOENT; }
}  // namespace

bool may_have_unused_copies(const Paths &p, const ModLibrary &lib) {
    if (!real_dir(p.modcache())) return false;
    const std::map<std::string, std::string> cleared = read_cleared(p);
    for (const auto &a : archive_stamps(lib)) {
        const auto it = cleared.find(a.first);
        if ((it == cleared.end() || it->second != a.second) && real_dir(p.modcache() + "/" + a.first)) return true;
    }
    return false;
}

bool remove_unused_copies(const Paths &p, const ModLibrary &lib, const std::function<void(unsigned long long, unsigned long long)> &progress,
                          const Stop &stop) {
    using clock = std::chrono::steady_clock;
    const clock::time_point start = clock::now();
    const ff7mods::BackgroundFsPriority priority(true);
    if (!real_dir(p.modcache())) return true;
    std::map<std::string, std::string> cleared = read_cleared(p);
    const std::map<std::string, std::string> stamps = archive_stamps(lib);
    auto stamp_of = [&](const std::string &name) { const auto it = stamps.find(name); return it == stamps.end() ? std::string() : it->second; };
    std::vector<CopyFolder> look;
    ff7_mods_in_place_folders([](const char *folder, int trusted, unsigned files, void *c) {
        static_cast<std::vector<CopyFolder> *>(c)->push_back({folder, trusted != 0, true, files, {}, {}});
    }, &look);
    std::erase_if(look, [&](const CopyFolder &f) { const auto it = cleared.find(f.name); return it != cleared.end() && it->second == stamp_of(f.name); });
    if (look.empty()) return true;

    // 1. The folders' listings: what goes
    unsigned long long total = 0, removed = 0, bytes = 0, done = 0;
    size_t listed = 0;
    bool stopped = false;
    {
        ff7mods::PaceGate gate(true);
        for (CopyFolder &f : look) {
            const std::string root = p.modcache() + "/" + f.name;
            if (stopped || !f.files) continue;   // (0: no copy of it is ever unused)
            struct stat st;
            if (::lstat(root.c_str(), &st) != 0) { f.whole = errno == ENOENT; continue; }   // not there: it has none. Else not known
            if (!S_ISDIR(st.st_mode)) { f.whole = false; continue; }
            listed++;
            f.dirs.push_back({root});
            for (size_t i = 0; i < f.dirs.size() && !stopped; i++) {
                std::vector<std::string> subs;
                CopyDir &d = f.dirs[i];
                const Listed r = list_entries_quiet(d.path, &gate, [&](const DirEntry &e) {
                    if (shutdown_requested() || (stop && stop())) return false;
                    if (e.type == 'd') subs.push_back(e.name);
                    if (e.type == 'f' && i == 0 && is_mark(e.name)) f.marks.push_back(e.name);
                    else if (e.type == 'f' && ff7_mods_copy_unused((d.path + "/" + e.name).c_str())) {
                        if (total++ == 0 && progress) progress(0, 0);
                        d.go.push_back({e.name, e.size});
                    } else d.left++;
                    return true;
                });
                stopped = r == Listed::Stopped;
                if (r == Listed::Failed) { f.whole = false; d.left++; }
                const std::string path = d.path;
                for (const std::string &n : subs) f.dirs.push_back({path + "/" + n, i});   // (d is not valid after this)
            }
        }
    }

    // 2. The deletes: a folder's subfolders before the folder they are in
    if (!stopped) {
        if (total) note_change();
        if (total && progress) progress(0, total);
        std::optional<Pacer> pace;   // (it logs its start and its end)
        if (total) pace.emplace("old copies of mod files in " + p.modcache(), p.root, stop);
        auto over = [&] { return stopped = stopped || (pace ? pace->over() : shutdown_requested() || (stop && stop())); };
        for (CopyFolder &f : look) {
            if (over()) break;
            const std::string root = p.modcache() + "/" + f.name;
            const bool any = std::any_of(f.dirs.begin(), f.dirs.end(), [](const CopyDir &d) { return !d.go.empty(); });
            if (any && !gone(root + "/.ff7r-prepared")) { f.whole = false; continue; }   // 0.2.1 would take the folder for whole
            for (size_t i = f.dirs.size(); i-- > 0;) {
                CopyDir &d = f.dirs[i];
                for (const auto &c : d.go) {
                    if (over()) break;
                    if (gone(d.path + "/" + c.first)) { removed++; bytes += c.second; }
                    else { f.whole = false; d.left++; }
                    pace->step();
                    if (progress) progress(++done, total);
                }
                if (over()) break;
                if (!i || d.left) continue;
                if (::rmdir(d.path.c_str()) == 0) f.dirs[d.up].left--;
                else f.whole = false;
            }
            if (stopped) break;
            // Not trusted, and nothing in it but its own files: deleted, so the next load makes and stamps it. One with a file
            // left stays as it is: whose copy that is, nobody knows.
            if (!f.trusted && f.whole && !f.dirs.empty() && !f.dirs[0].left) {
                for (const std::string &n : f.marks) if (n != ".ff7r-stamp") f.whole = gone(root + "/" + n) && f.whole;
                f.whole = f.whole && gone(root + "/.ff7r-stamp") && ::rmdir(root.c_str()) == 0;
            }
            if (const std::string st = stamp_of(f.name); f.whole && !st.empty()) cleared[f.name] = st;
        }
        if (total) note_change();
        std::string text = kClearedHead, e;
        for (const auto &c : cleared) text += c.second + "\t" + c.first + "\n";
        if (!write_atomic(cleared_file(p), text, &e)) log("launcher: %s", e.c_str());
    }
    log("launcher: old mod files: %zu folder(s) looked at, %llu of %llu file(s) removed (%llu bytes) in %lld ms%s", listed, removed, total,
        bytes, Pacer::ms(clock::now() - start), stopped ? ", stopped: the next Play goes on" : "");
    return !stopped;
}

}  // namespace CacheRefresh
}  // namespace ff7l
