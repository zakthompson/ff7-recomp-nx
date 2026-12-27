// mods.cpp - the mod overlay: see mods.h. Mirrors 7th Heaven's AppWrapper (Wrap.cs
// AddIROFilesToMappedFiles / AddFolderFilesToMappedFiles, VFile.cs MapFile) and AppCore's
// Profile.GetRuntime, MS-PL.
#include "mods.h"
#include "../hle/ff7_paths.h"
#include "../hle/ff7_path_index.h"   // the cache's writes notify it (once the cache is one of its roots)
#include "../host/ff7_trail.h"
#include <sys/stat.h>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <ctime>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <new>
#include <set>
#include <thread>
#include <string>
#include <unordered_map>
#include <vector>
#include "iro.hpp"
#include "iro_device.hpp"
#include "pace_gate.hpp"
#include "fs_priority.hpp"
#include "modinfo.hpp"
#include "runtimevar.hpp"
#include "pugixml.hpp"
#include "../host/ff7_fclose.h"
#include "../host/ff7_perf.h"   // FF7_PERF probes in materialize(): every platform (empty without FF7_PERF_PROBES)
#if defined(_WIN32)
#include <direct.h>
#include <filesystem>   // std::filesystem::space: the free space ff7_mods_prepare keeps
#include <io.h>
#else
#include <dirent.h>
#include <sys/statvfs.h>
#include <unistd.h>
#include "../host/ff7_rename.h"
#endif
#if defined(__SWITCH__)
#include <switch.h>     // the SD card's free space when statvfs cannot tell (as the launcher's ff7l::free_space)
#endif

namespace ff7mods {
namespace {

std::string lower(std::string s) {
    for (char &c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}
// Override keys: lower case, '/' separators, no leading slash.
std::string norm_key(std::string s) {
    for (char &c : s) c = c == '\\' ? '/' : (char)std::tolower((unsigned char)c);
    while (!s.empty() && s[0] == '/') s.erase(0, 1);
    return s;
}
// An archive entry's (or a mod.xml folder's) name as a path below its folder: '/' separators, no empty and no "." parts,
// so a leading slash counts for nothing (as in norm_key). Its case is kept.
std::string clean_rel(const std::string &name) {
    std::string out;
    for (size_t i = 0; i <= name.size();) {
        const size_t j = std::min(name.find_first_of("/\\", i), name.size());
        if (j > i && !(j == i + 1 && name[i] == '.')) {
            if (!out.empty()) out += '/';
            out.append(name, i, j - i);
        }
        i = j + 1;
    }
    return out;
}
// An archive entry's name that is no file inside the mod's own folder: a ".." part (either slash; so is any part of only
// dots and spaces but ".": a card's driver may drop those at a name's end, and ".. " be ".."), a ':' (a drive, a device:
// "sdmc:"), a NUL (the C path would end there), nothing left once cleaned, or a folder's (a slash or "." at the end).
// Prepare writes every entry it plans below modcache/<mod>/, so such a name could be another file of the card: the
// player's saves. The launcher's .zip and .7z unpacking refuses the same. Everything else is let through: spaces, any
// script, dots inside a part ("v1..2").
bool leaves_folder(const std::string &name) {
    if (name.find(':') != std::string::npos || name.find('\0') != std::string::npos) return true;
    size_t last = 0;
    for (size_t i = 0; i <= name.size();) {
        const size_t j = std::min(name.find_first_of("/\\", i), name.size());
        const size_t solid = name.find_first_not_of(". ", i);
        if (j > i && (solid == std::string::npos || solid >= j) && !(j == i + 1 && name[i] == '.')) return true;
        last = i;
        i = j + 1;
    }
    return last == name.size() || name.compare(last, std::string::npos, ".") == 0;
}
// A mod.xml folder that climbs out of the mod ("..\\x", "a\\..\\..\\x"); one that comes back inside is the mod's own
bool climbs_out(const std::string &folder) {
    int depth = 0;
    const std::string rel = clean_rel(folder);
    for (size_t i = 0; i < rel.size();) {
        const size_t j = std::min(rel.find('/', i), rel.size());
        depth += rel.compare(i, j - i, "..") == 0 ? -1 : 1;
        if (depth < 0) return true;
        i = j + 1;
    }
    return false;
}
bool is_dir(const std::string &p) { struct stat st; return stat(p.c_str(), &st) == 0 && (st.st_mode & S_IFDIR); }
bool is_file(const std::string &p) { struct stat st; return stat(p.c_str(), &st) == 0 && (st.st_mode & S_IFREG); }
std::string join(const std::string &a, const std::string &b) {
    if (a.empty()) return b;
    if (b.empty()) return a;
    return a.back() == '/' ? a + b : a + "/" + b;
}
// <parent of dir>/<name>, by removing dir's last component, not by appending "..": a path with ".."
// has not been checked on Horizon's sdmc. Shares ff7_paths_parent_from with the engine. A profile dir
// with no '/' has no parent we can name: logged, and "" (the callers skip what needs it).
std::string sibling(const std::string &dir, const std::string &name) {
    char buf[1100];
    if (ff7_paths_parent_from(dir.c_str(), buf, sizeof buf, name.c_str()) == 0) return buf;
    std::fprintf(stderr, "[mods] cannot place \"%s\" beside the mods folder \"%s\": use a profile path with a folder\n", name.c_str(), dir.c_str());
    return std::string();
}
// true when path itself was made by this call (not there before): trust_cache_folder stamps only a folder it made
bool mkdirs(const std::string &path) {
    bool made = false;
    for (size_t i = 1; i <= path.size(); i++) {
        if (i == path.size() || path[i] == '/') {
            std::string d = path.substr(0, i);
#if defined(_WIN32)
            const int r = _mkdir(d.c_str());
#else
            const int r = mkdir(d.c_str(), 0775);
#endif
            if (r == 0) ff7_pathindex_note(d.c_str(), FF7PI_CREATED_DIR);   // made: the path index is told
            if (i == path.size()) made = r == 0;
        }
    }
    return made;
}
// The folders of unpacked mods as listed on disk, each read once while the mods load and their
// hext files are applied (under g.lock; dropped after). On an SD card every stat or opendir is a
// round trip of several ms: looking for each hext file name in each of a mod's folders on disk
// was thousands of them, 48 s of a start with Enhanced Stock UI and Finishing Touch (issue #76).
struct DirEnt { std::string name; bool dir; };
std::unordered_map<std::string, std::vector<DirEnt>> g_dirs;
// gate (may be null): each step of the listing (the open, each entry read, the close) one paced file operation
// (Prepare's plan, S1c Task 16: a cache folder can hold thousands of entries)
std::vector<DirEnt> read_dir(const std::string &dir, PaceGate *gate) {
    std::vector<DirEnt> out;
#if defined(_WIN32)
    (void)gate;
    _finddata_t fd;
    intptr_t h = _findfirst((dir + "/*").c_str(), &fd);
    if (h != -1) {
        do {
            if (!std::strcmp(fd.name, ".") || !std::strcmp(fd.name, "..")) continue;
            out.push_back({ fd.name, (fd.attrib & _A_SUBDIR) != 0 });
        } while (_findnext(h, &fd) == 0);
        _findclose(h);
    }
#else
    DIR *d;
    {
        PaceGate::Op op(gate);
        d = opendir(dir.c_str());
    }
    if (d) {
        for (;;) {
            PaceGate::Op op(gate);
            dirent *e = readdir(d);
            if (!e) break;
            if (!std::strcmp(e->d_name, ".") || !std::strcmp(e->d_name, "..")) continue;
            // the directory says which names are folders: no stat per file (slow on an SD card)
            const bool sub = e->d_type == DT_DIR || (e->d_type != DT_REG && is_dir(dir + "/" + e->d_name));
            out.push_back({ e->d_name, sub });
        }
        PaceGate::Op op(gate);
        closedir(d);
    }
#endif
    return out;
}
std::vector<DirEnt> read_dir(const std::string &dir) { return read_dir(dir, nullptr); }
const std::vector<DirEnt> &dir_entries(const std::string &dir) {
    auto it = g_dirs.find(dir);
    if (it != g_dirs.end()) return it->second;
    return g_dirs.emplace(dir, read_dir(dir)).first->second;
}
// Puts the listings of these folders and all below them into g_dirs, several folders at a time:
// one after the other they were 8.4 of the 11 s before the first frame with Enhanced Stock UI and
// Idle Animations unpacked on an SD card (issue #76). Only reads ahead; what is found and its
// order are as without it.
void read_dirs_ahead(std::vector<std::string> queue) {
    std::mutex m;
    std::condition_variable cv;
    std::set<std::string> seen(queue.begin(), queue.end());
    queue.assign(seen.begin(), seen.end());
    size_t busy = 0;
    auto work = [&] {
        std::unique_lock<std::mutex> lk(m);
        for (;;) {
            cv.wait(lk, [&] { return !queue.empty() || busy == 0; });
            if (queue.empty()) return;                   // and nobody is listing: done
            const std::string dir = std::move(queue.back());
            queue.pop_back();
            auto known = g_dirs.find(dir);
            const bool have = known != g_dirs.end();
            std::vector<DirEnt> out;
            if (have) out = known->second;
            else {
                busy++;
                lk.unlock();
                out = read_dir(dir);
                lk.lock();
                busy--;
            }
            for (const DirEnt &e : out) {
                std::string sub = e.dir ? dir + "/" + e.name : std::string();
                if (e.dir && seen.insert(sub).second) queue.push_back(std::move(sub));
            }
            if (!have) g_dirs.emplace(dir, std::move(out));
            cv.notify_all();
        }
    };
    if (queue.empty()) return;
    std::vector<std::thread> pool;
    for (int i = 0; i < 7; i++) pool.emplace_back(work);
    work();
    for (std::thread &t : pool) t.join();
}
// Every file under dir (recursive), relative, '/' separators, real case.
void list_files(const std::string &dir, const std::string &rel, std::vector<std::string> &out) {
    for (const DirEnt &e : dir_entries(dir)) {       // a reference into an unordered_map stays valid as it grows
        std::string r = rel.empty() ? e.name : rel + "/" + e.name;
        if (e.dir) list_files(dir + "/" + e.name, r, out); else out.push_back(r);
    }
}
// The names in a folder (not recursive), as on disk. false: it cannot be opened, though it may be there. (Not asked: an
// error in the middle. libnx's readdir sets errno at a folder's end too.)
bool list_names(const std::string &dir, std::vector<std::string> &out) {
#if defined(_WIN32)
    _finddata_t fd;
    intptr_t h = _findfirst((dir + "/*").c_str(), &fd);
    if (h == -1) return errno == ENOENT;
    do if (std::strcmp(fd.name, ".") && std::strcmp(fd.name, "..")) out.push_back(fd.name);
    while (_findnext(h, &fd) == 0);
    _findclose(h);
    return true;
#else
    DIR *d = opendir(dir.c_str());
    if (!d) return errno == ENOENT;
    while (dirent *e = readdir(d))
        if (std::strcmp(e->d_name, ".") && std::strcmp(e->d_name, "..")) out.push_back(e->d_name);
    closedir(d);
    return true;
#endif
}

// ---- The player's saves (mods.h) ----
int save_number(const std::string &path) {
    const size_t at = path.find_last_of("/\\") + 1;   // (none: npos + 1 is 0)
    if (path.size() - at != 10 || !std::isdigit((unsigned char)path[at + 4]) || !std::isdigit((unsigned char)path[at + 5])) return -1;
    const std::string n = lower(path.substr(at));
    return n.compare(0, 4, "save") == 0 && n.compare(6, 4, ".ff7") == 0 ? (n[4] - '0') * 10 + n[5] - '0' : -1;
}
std::atomic<int (*)(const char *, const char *)> g_save_fault{nullptr};   // ff7_mods_test_save_fault
bool save_fault(const char *step, const std::string &path) {
    int (*const f)(const char *, const char *) = g_save_fault.load();
    return f && f(step, path.c_str()) != 0;
}
// Something is at p, or the card cannot say that nothing is
bool card_has(const std::string &p) {
    struct stat st;
    return save_fault("look", p) || stat(p.c_str(), &st) == 0 || (errno != ENOENT && errno != ENOTDIR);
}
// card_has, in any letter case of the file's name
bool save_there(const std::string &p) {
    if (card_has(p)) return true;
    const size_t slash = p.rfind('/');
    const std::string name = lower(p.substr(slash + 1));
    std::vector<std::string> names;
    return !list_names(slash == std::string::npos ? "." : p.substr(0, slash), names) ||
           std::any_of(names.begin(), names.end(), [&](const std::string &n) { return lower(n) == name; });
}
// A save file's bytes (65,109 for the game's own). false: it cannot be read whole, or is no save by its size
bool read_save(const std::string &path, std::string &out) {
    out.clear();
    std::FILE *f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    char b[8192];
    size_t n;
    while (out.size() < (16u << 20) && (n = std::fread(b, 1, sizeof b, f)) > 0) out.append(b, n);
    const bool whole = std::feof(f) && !std::ferror(f);
    std::fclose(f);
    return whole;
}
bool same_save(const std::string &a, const std::string &b) {
    std::string x, y;
    return read_save(a, x) && read_save(b, y) && x == y;
}
// from copied to `to`, where nothing is: written as .part, closed, read back, then renamed. false: nothing is at `to`
bool copy_save(const std::string &from, const std::string &to) {
    const std::string part = to + ".part";
    std::string data, back;
    if (!read_save(from, data)) return false;
    std::FILE *f = std::fopen(part.c_str(), "wb");
    if (!f) return false;
    bool ok = std::fwrite(data.data(), 1, data.size(), f) == data.size() && std::fflush(f) == 0 && !save_fault("write", part);
#if !defined(_WIN32)
    ok = ok && fsync(fileno(f)) == 0;
#endif
    ok = ff7_fclose_written(f) == 0 && ok;
    ok = ok && read_save(part, back) && back == data && !save_fault("place", to) && std::rename(part.c_str(), to.c_str()) == 0;
    if (ok) ff7_pathindex_note(to.c_str(), FF7PI_CREATED_FILE);
    else std::remove(part.c_str());
    return ok;
}
// from moved to `to`, where nothing is. false: from is as it was. (A whole copy whose source cannot be deleted: both are there.)
bool move_save(const std::string &from, const std::string &to) {
    if (!save_fault("rename", to) && std::rename(from.c_str(), to.c_str()) == 0) {
        ff7_pathindex_note_moved(from.c_str(), to.c_str(), FF7PI_FILE);
        return true;
    }
    if (!copy_save(from, to)) return false;
    if (!save_fault("delete", from) && std::remove(from.c_str()) == 0) ff7_pathindex_note(from.c_str(), FF7PI_REMOVED);
    return true;
}
std::mutex g_keep_lock;   // two deletes at once (the launcher's) do not take one name, in the save folder or save-trash
// See mods.h ff7_mods_keep_save. Under g_keep_lock.
bool keep_save(const std::string &file, const std::string &trash) {
    if (!trash.empty()) mkdirs(trash);
    char stem[24];
    std::snprintf(stem, sizeof stem, "/mod-save%02d", save_number(file));
    for (int i = 1; i < 1000 && !trash.empty(); i++) {
        const std::string to = trash + stem + (i > 1 ? "-" + std::to_string(i) : "") + ".ff7";
        if (card_has(to)) {
            if (!same_save(file, to)) continue;
            if (save_fault("delete", file) || std::remove(file.c_str()) != 0) break;
            ff7_pathindex_note(file.c_str(), FF7PI_REMOVED);
            std::fprintf(stderr, "[mods] %s: a save file, in %s already: deleted\n", file.c_str(), to.c_str());
            return true;
        }
        if (!move_save(file, to)) break;
        std::fprintf(stderr, "[mods] %s: a save file, not deleted: moved to %s\n", file.c_str(), to.c_str());
        return true;
    }
    std::fprintf(stderr, "[mods] %s: a save file, and it cannot be moved to save-trash: it stays\n", file.c_str());
    return false;
}
std::string save_slot(const std::string &save_dir, int n) { return join(save_dir, "save0" + std::to_string(n) + ".ff7"); }
// The number a save gets that comes to the player: own if it is free, else the lowest free one of 00 to 09 (the game has no
// more). -1: none is free; -2: the card cannot say. A swap.tmp there is one of the ten, left by a swap in the Saves tab that
// was cut, and does not say which: one number stays free for it.
int free_slot(const std::string &save_dir, int own) {
    std::vector<std::string> names;
    if (!list_names(save_dir, names)) return -2;
    bool taken[10] = {}, swap = false;
    for (const std::string &n : names) {
        if (const int k = save_number(n); k >= 0 && k < 10) taken[k] = true;
        swap = swap || lower(n) == "swap.tmp";
    }
    int n = -1, open = 0;
    for (int k = 9; k >= 0; k--)
        if (!taken[k]) { n = k; open++; }
    if (open <= (swap ? 1 : 0)) return -1;
    if (own < 10 && !taken[own]) n = own;
    return card_has(save_slot(save_dir, n)) ? -2 : n;   // (asked again: a listing that broke off has less than is there)
}
// The one rule for a save file in an archive mod's cache folder (mods.h, The player's saves), under <files>. theirs: the bytes
// of the archive's entry, null: they cannot be had. going: file is about to be deleted. true: nothing of the player's is in
// file any more, and when it is going, neither is file. One line for each that is more than the mod's own.
bool rescue_save(const std::string &file, const std::string &files, const std::vector<uint8_t> *theirs, bool going) {
    std::lock_guard<std::mutex> lk(g_keep_lock);
    const std::string save_dir = join(files, "game/save");
    std::string had;
    const bool read = read_save(file, had);
    if (!read && !going) {
        std::fprintf(stderr, "[mods] %s: a save file that cannot be read: it stays in the mod cache\n", file.c_str());
        return false;
    }
    auto drop = [&](const std::string &why) {
        const bool gone = !save_fault("delete", file) && std::remove(file.c_str()) == 0;
        if (gone) ff7_pathindex_note(file.c_str(), FF7PI_REMOVED);
        std::fprintf(stderr, "[mods] %s: %s: %s\n", file.c_str(), why.c_str(), gone ? "deleted" : "it cannot be deleted");
        return gone;
    };
    if (read && theirs && had.size() == theirs->size() && (had.empty() || std::memcmp(had.data(), theirs->data(), had.size()) == 0))
        return !going || drop("the mod's own save file, as the archive has it");
    for (int n = 0; read && n < 10; n++)   // (also a move that was cut before its end)
        if (std::string own; read_save(save_slot(save_dir, n), own) && own == had)
            return drop("a save file, in " + save_slot(save_dir, n) + " already");
    mkdirs(save_dir);
    const int n = free_slot(save_dir, save_number(file));
    if (n == -1) return keep_save(file, join(files, "save-trash"));
    const char *why = "the save folder cannot be read";
    if (n >= 0) {
        if (move_save(file, save_slot(save_dir, n))) {
            std::fprintf(stderr, "[mods] %s: progress in a mod's save file: moved to %s\n", file.c_str(), save_slot(save_dir, n).c_str());
            return true;
        }
        why = "it cannot be moved to the save folder";
    }
    std::fprintf(stderr, "[mods] %s: progress in a mod's save file, and %s: it stays in the mod cache\n", file.c_str(), why);
    return false;
}

// Case-insensitive directory lookup for folder mods (Android filesystems are case-sensitive,
// mod.xml folder names are not).
// A ".." goes back one folder of rel; "" when that would leave base (climbs_out).
std::string resolve_ci(const std::string &base, const std::string &rel) {
    std::string cur = base;
    std::vector<size_t> up;                  // cur's length before each folder of rel entered
    size_t i = 0;
    std::string r = rel;
    for (char &c : r) if (c == '\\') c = '/';
    while (i < r.size()) {
        size_t j = r.find('/', i);
        std::string part = r.substr(i, j == std::string::npos ? std::string::npos : j - i);
        i = j == std::string::npos ? r.size() : j + 1;
        if (part.empty() || part == ".") continue;
        if (part == "..") {
            if (up.empty()) return std::string();
            cur.resize(up.back());
            up.pop_back();
            continue;
        }
        const DirEnt *hit = nullptr;
        const std::string lp = lower(part);
        for (const DirEnt &e : dir_entries(cur)) {
            if (e.name == part) { hit = &e; break; }
            if (!hit && lower(e.name) == lp) hit = &e;
        }
        if (!hit) return std::string();
        up.push_back(cur.size());
        cur = join(cur, hit->name);
    }
    return cur;
}

// A cache folder's own files (mods.h): its stamp, the launcher's Prepare marker and Prepare's remembered unpacked sizes
// (S1c Task 17; and that file's .part while it is written), beside the extracted entries. Never an archive entry's
// (add_folder), never counted or deleted by the size limit as one (scan_cache_tree).
const char kStampName[] = ".ff7r-stamp", kPreparedName[] = ".ff7r-prepared", kSizesName[] = ".ff7r-sizes",
           kSizesPartName[] = ".ff7r-sizes.part";
bool is_cache_marker(const std::string &key) {
    return key == kStampName || key == kPreparedName || key == kSizesName || key == kSizesPartName;
}

struct Mod {
    std::string path, name;                 // .iro file or folder
    std::unique_ptr<IroArchive> iro;
    int64_t mtime = 0, size = -1;           // the file's stat at load (-1: none)
    std::string cache_dir;                  // its folder in the cache: lower-case file name
    // its cache folder's stamp matches the archive (trust_cache_folder): its files are found in the path index without
    // a stat. Else each file is checked on the card as before.
    bool cache_trusted = false;
    bool other_copy = false;                // its cache folder had another copy's stamp at this load
    std::string aside;                      // where this load or Prepare moved that folder ("": not moved, or deleted since)
    // its cache folder holds another copy's files and cannot be moved (renew_folder): only what this run has unpacked is
    // served from it (fresh: those files' paths; under g.lock, as materialize)
    bool cache_stale = false;
    mutable std::set<std::string> fresh;
    ModInfo info;
    // Where its hext/ files are looked for, in 7th Heaven's order (RuntimeMod.GetOverrides):
    // active Conditionals, active ModFolders, then the mod root (always, unlike files).
    std::vector<std::string> hext_folders;
    std::set<std::string> left_out;         // an archive's entry names that are no file inside its folder (leave_out)
    // By entry (its place in iro->entries()): 1, its file is read from the archive (iro_device.hpp), not from a copy in the
    // cache. 0 once a copy was made for an open for writing: it then holds what the game wrote. Empty: no entry is. Under g.lock.
    std::vector<char> in_place;
    char &in_place_of(const IroArchive::Entry &e) { return in_place[(size_t)(&e - iro->entries().data())]; }
    bool reads_in_place(const IroArchive::Entry &e) const { return !in_place.empty() && in_place[(size_t)(&e - iro->entries().data())]; }
};

struct Override {
    int mod;                                // index in g.mods
    std::string file;                       // archive entry name, or host path for folder mods
    const ConditionalFolder *cond;          // its Conditional folder (run-time conditions), or null
    bool host = false;                      // file is a host path even for an archive mod (a patched copy)
};

struct State {
    std::mutex lock;
    std::vector<std::unique_ptr<Mod>> mods;
    std::unordered_map<std::string, std::vector<Override>> map;   // key -> overrides, priority order
    std::string cache, language = "en";
    std::string files;                      // <files>, the mods folder's parent ("": cannot be named)
    RuntimeVars vars;                       // 7thHeaven.var + the mods' <Variable> aliases
    // mods the profile listed against their <OrderConstraints>: `who` was moved below / above `other`
    struct OrderMove { const Mod *who, *other; bool below; };
    std::vector<OrderMove> order_moves;
    // options set by other mods' <Compatibility><Setting>s: mod, option name, the value's name
    struct SettingChange { const Mod *mod; std::string option, value; };
    std::vector<SettingChange> setting_changes;
    std::set<std::string> said_writes;      // the files say_write has named since the load
} g;

void add_override(const std::string &key, int mod, const std::string &file, const ConditionalFolder *cond) {
    g.map[norm_key(key)].push_back({ mod, file, cond });
}

// ConditionalFolder.IsActive(path): the condition for this file, else the folder-wide one
// (ApplyTo=""), else none (active).
bool cond_active(const ConditionalFolder *cf, const std::string &key) {
    if (!cf || cf->conditions.empty()) return true;
    auto it = cf->conditions.find(key);
    if (it == cf->conditions.end()) it = cf->conditions.find("");
    return it == cf->conditions.end() || g.vars.eval(it->second.get());
}

// An archive's entries whose name leaves the mod's folder or cannot be a file's: kept out of the map (add_folder), so
// they are never served, planned by Prepare or extracted. One line per archive.
void leave_out(Mod &m) {
    unsigned n = 0;
    std::string first;
    for (const IroArchive::Entry &e : m.iro->entries())
        if (leaves_folder(e.name)) {
            if (n++ == 0) first = e.name;
            m.left_out.insert(e.name);
        }
    if (n)
        std::fprintf(stderr, "[mods] %s: %u archive file(s) left out: a name that leaves the mod's folder or cannot be a file's "
                             "(the first: %s)\n", m.name.c_str(), n, first.empty() ? "an empty name" : first.c_str());
}

// Files of one folder of a mod ("" = the mod root) into the map, keyed relative to it.
void add_folder(int mi, const std::string &folder, const ConditionalFolder *cond = nullptr) {
    Mod &m = *g.mods[mi];
    std::string fkey = norm_key(folder);
    if (m.iro) {
        for (const IroArchive::Entry &e : m.iro->entries()) {
            std::string k = norm_key(e.name);
            if (!fkey.empty()) {
                if (k.size() <= fkey.size() || k.compare(0, fkey.size(), fkey) != 0 || k[fkey.size()] != '/') continue;
                k.erase(0, fkey.size() + 1);
            }
            if (!m.left_out.empty() && m.left_out.count(e.name)) continue;
            if (is_cache_marker(lower(clean_rel(e.name)))) {   // it would land on the cache folder's own marker
                std::fprintf(stderr, "[mods] %s: archive entry %s skipped (a name the mod cache keeps for itself)\n",
                             m.name.c_str(), e.name.c_str());
                continue;
            }
            add_override(k, mi, e.name, cond);
        }
    } else {
        std::string dir = fkey.empty() ? m.path : resolve_ci(m.path, folder);
        if (dir.empty()) return;
        std::vector<std::string> files;
        list_files(dir, "", files);
        for (const std::string &f : files) add_override(f, mi, join(dir, f), cond);
    }
}

bool load_modinfo(Mod &m, std::string &err) {
    std::string xml;
    if (m.iro) {
        std::vector<uint8_t> data;
        if (!m.iro->read("mod.xml", data)) return true;        // no mod.xml: whole archive applies
        xml.assign(data.begin(), data.end());
    } else {
        std::string p = resolve_ci(m.path, "mod.xml");
        if (p.empty()) return true;
        std::FILE *f = std::fopen(p.c_str(), "rb");
        if (!f) return true;
        char buf[65536];
        size_t r;
        while ((r = std::fread(buf, 1, sizeof buf, f)) > 0) xml.append(buf, r);
        std::fclose(f);
    }
    if (xml.size() >= 3 && (uint8_t)xml[0] == 0xEF && (uint8_t)xml[1] == 0xBB && (uint8_t)xml[2] == 0xBF) xml.erase(0, 3);
    return parse_mod_xml(xml, m.info, err);
}

// A mod's cache folder: its lower-case file name, so it stays the same whatever the mod's place
// in the profile. It used to start with that place ("3_name"), and every mod switched on, off or
// moved above a mod gave it a new folder, its files extracted again (issue #51).
std::string cache_name(const std::string &file) {
    std::string n = lower(file);
    for (char &c : n) if (c == '/' || c == '\\' || c == ':') c = '_';
    return n.empty() || n == "." || n == ".." ? std::string("_") : n;
}

// See mods.h ff7_mods_rescue_save. The folder of <files>/modcache/ the file is in says whose it is: a mod's own folder, or one
// set aside (FF7_MODS_CACHE_ASIDE). That archive is only opened here, so only for a save that a delete has met.
bool rescue_deleted(const std::string &file, const std::string &files) {
    const std::string pre = join(files, "modcache/");
    const size_t end = files.empty() || file.compare(0, pre.size(), pre) != 0 ? std::string::npos : file.find('/', pre.size());
    std::string key = end == std::string::npos ? std::string() : lower(file.substr(pre.size(), end - pre.size()));
    if (key.compare(0, sizeof FF7_MODS_CACHE_ASIDE - 1, FF7_MODS_CACHE_ASIDE) == 0) {
        const size_t of = key.find('@');   // (none: set aside by 0.2.1, or its name was too long: some mod's, not known which)
        key = of == std::string::npos ? "?" : key.substr(of + 1);
    }
    if (key.empty()) {   // a folder mod's, or in no mod's cache folder: never written by the game as an archive's copy
        std::lock_guard<std::mutex> lk(g_keep_lock);
        return keep_save(file, files.empty() ? files : join(files, "save-trash"));
    }
    std::vector<std::string> mods;
    std::vector<uint8_t> theirs;
    bool have = false;
    const std::string mods_dir = join(files, "mods");
    if (key != "?") list_names(mods_dir, mods);
    for (const std::string &m : mods) {
        IroArchive a;
        if (cache_name(m) != key || !is_file(join(mods_dir, m)) || !a.open(join(mods_dir, m))) continue;
        have = a.read(file.substr(end + 1), theirs);
        break;
    }
    return rescue_save(file, files, have ? &theirs : nullptr, true);
}

// rescue_save for each saveNN.ff7 entry of an archive that has a copy in its cache folder: a look on the card per such entry
void rescue_entries(const IroArchive &a, const std::set<std::string> *left_out, const std::string &folder, const std::string &files, bool going) {
    for (const IroArchive::Entry &e : a.entries()) {
        if (save_number(e.name) < 0 || (left_out && left_out->count(e.name)) || a.find(e.name) != &e) continue;
        const std::string rel = clean_rel(e.name), copy = join(folder, rel);
        std::vector<uint8_t> theirs;
        if (rel.empty() || !is_file(copy)) continue;
        const bool have = a.read(e.name, theirs);
        rescue_save(copy, files, have ? &theirs : nullptr, going);
    }
}

// A big removal's pace (S1c Task 15): kPaceBurstMs of removing, then kPacePauseMs of none (pace_gate.hpp: the one
// definition, Prepare's extraction has the same duty cycle), so the console's file system service (shared by every
// process: the launcher's screen and the network stood still for the length of a 22 GB delete with no gap) gets a break.
// The same rule as the launcher's cache_refresh.cpp. Lines on stderr, each with the steady clock ("at <ms>"), so a stall
// can be measured from the log: the start, every kRemoveLogEvery entries, and the end with the totals and the slowest
// single entry. stop (may be empty) is asked before each entry: once it says so, nothing more is removed.
constexpr unsigned long long kRemoveLogEvery = 5000;
struct RemovePace {
    using clock = std::chrono::steady_clock;
    std::string what;
    clock::time_point start = clock::now(), burst = start, last = start;
    unsigned long long entries = 0;
    long long slowest_ns = 0, paused_ns = 0;
    std::function<bool()> stop;
    std::string files;   // <files>, for a saveNN.ff7 that it meets (rescue_deleted); "": that stays
    bool stopped = false;
    static long long ms(clock::duration d) { return (long long)std::chrono::duration_cast<std::chrono::milliseconds>(d).count(); }
    static long long at() { return ms(clock::now().time_since_epoch()); }
    RemovePace(std::string w, std::string f, std::function<bool()> s) : what(std::move(w)), stop(std::move(s)), files(std::move(f)) {
        std::fprintf(stderr, "[mods] removing %s: paced (%d ms on, %d ms off); at %lld ms\n", what.c_str(), kPaceBurstMs,
                     kPacePauseMs, at());
    }
    bool over() { return stopped = stopped || (stop && stop()); }
    void step() {   // after each entry removed (or not)
        const clock::time_point now = clock::now();
        slowest_ns = std::max<long long>(slowest_ns, (long long)std::chrono::duration_cast<std::chrono::nanoseconds>(now - last).count());
        last = now;
        if (++entries % kRemoveLogEvery == 0)
            std::fprintf(stderr, "[mods] removing %s: %llu entries, %lld ms, slowest entry %lld ms; at %lld ms\n", what.c_str(),
                         entries, ms(now - start), slowest_ns / 1000000, at());
        if (now - burst < std::chrono::milliseconds(kPaceBurstMs)) return;
        std::this_thread::sleep_for(std::chrono::milliseconds(kPacePauseMs));
        last = burst = clock::now();
        paused_ns += (long long)std::chrono::duration_cast<std::chrono::nanoseconds>(burst - now).count();
    }
    ~RemovePace() {
        std::fprintf(stderr, "[mods] %s %s: %llu entries in %lld ms (%lld ms of it paused), slowest entry %lld ms; at "
                             "%lld ms\n", stopped ? "stopped removing" : "removed", what.c_str(), entries, ms(clock::now() - start), paused_ns / 1000000,
                     slowest_ns / 1000000, at());
    }
};

// Each file and folder removed is noted REMOVED to the path index (the mod cache is one of its roots): a wiped folder's
// old files are never answered as there. What could not be removed is left as the index knew it. pace (may be null):
// paced and logged (RemovePace), for the removals that can be gigabytes. Of a cache folder's own files .ff7r-prepared goes
// first and .ff7r-stamp last: one left half removed is never taken for a whole one, and still says whose copy it is. A
// saveNN.ff7 with progress is never deleted: it comes back to the player (rescue_deleted), or stays, and so do the folders it
// is in.
void remove_save(const std::string &p, RemovePace *pace) {
    if (pace && !pace->files.empty()) rescue_deleted(p, pace->files);
    else std::fprintf(stderr, "[mods] %s: a save file: it stays until the launcher deletes it\n", p.c_str());
}
void marks_in_order(std::vector<std::string> &kids) {
    auto rank = [](const std::string &k) { const std::string l = lower(k); return l == kPreparedName ? 0 : l == kStampName ? 2 : 1; };
    std::stable_sort(kids.begin(), kids.end(), [&](const std::string &a, const std::string &b) { return rank(a) < rank(b); });
}
#if defined(_WIN32)
void remove_tree(const std::string &p, RemovePace *pace) {
    if (pace && pace->over()) return;
    struct stat st;
    if (stat(p.c_str(), &st) != 0) return;
    if (st.st_mode & S_IFDIR) {
        std::vector<std::string> kids;
        _finddata_t fd;
        intptr_t h = _findfirst((p + "/*").c_str(), &fd);
        if (h != -1) {
            do if (std::strcmp(fd.name, ".") && std::strcmp(fd.name, "..")) kids.push_back(fd.name);
            while (_findnext(h, &fd) == 0);
            _findclose(h);
        }
        marks_in_order(kids);
        for (const std::string &k : kids) remove_tree(p + "/" + k, pace);
        if (pace && pace->stopped) return;
        if (_rmdir(p.c_str()) == 0) ff7_pathindex_note(p.c_str(), FF7PI_REMOVED);
    } else if (save_number(p) >= 0) {
        remove_save(p, pace);
    } else if (std::remove(p.c_str()) == 0) {
        ff7_pathindex_note(p.c_str(), FF7PI_REMOVED);
    }
    if (pace) pace->step();
}
#else
void remove_tree(const std::string &p, RemovePace *pace) {
    if (pace && pace->over()) return;
    struct stat st;
    if (lstat(p.c_str(), &st) != 0) return;
    if (S_ISDIR(st.st_mode)) {
        if (DIR *d = opendir(p.c_str())) {
            std::vector<std::string> kids;
            while (dirent *e = readdir(d))
                if (std::strcmp(e->d_name, ".") && std::strcmp(e->d_name, "..")) kids.push_back(e->d_name);
            closedir(d);
            marks_in_order(kids);
            for (const std::string &k : kids) remove_tree(p + "/" + k, pace);
            if (pace && pace->stopped) return;
        }
        if (rmdir(p.c_str()) == 0) ff7_pathindex_note(p.c_str(), FF7PI_REMOVED);
    } else if (save_number(p) >= 0) {
        remove_save(p, pace);
    } else if (unlink(p.c_str()) == 0) {
        ff7_pathindex_note(p.c_str(), FF7PI_REMOVED);
    }
    if (pace) pace->step();
}
#endif

// Unpaced (a file, a small folder). No default argument above: tests/nx/test_path_index_writers.py reads a header with
// '=' in it as no function.
void remove_tree(const std::string &p) { remove_tree(p, nullptr); }

// A folder that can be gigabytes (a stale cache folder, an unused one): paced, with its lines (what: its name there).
// false: stopped
bool remove_tree_paced(const std::string &p, const std::string &what, const std::string &files, const std::function<bool()> &stop) {
    RemovePace pace(what, files, stop);
    remove_tree(p, &pace);
    return !pace.stopped;
}

// A cache folder out of the way in one rename, to <cache>/.ff7r-removed-<n>@<its name> (mods.h FF7_MODS_CACHE_ASIDE), the path index
// told: that path, or "" when it could not be moved (one line). Deletes nothing.
std::string move_aside(const std::string &folder) {
    char of[256];
    ff7_mods_aside_of(folder.c_str(), g.cache.c_str(), of, sizeof of);
    for (int n = 1;; n++) {
        const std::string to = join(g.cache, FF7_MODS_CACHE_ASIDE + std::to_string(n) + of);
        struct stat st;
        if (stat(to.c_str(), &st) == 0) continue;
        if (std::rename(folder.c_str(), to.c_str()) == 0) {
            ff7_pathindex_note(folder.c_str(), FF7PI_REMOVED);
            ff7_pathindex_note(to.c_str(), FF7PI_CREATED_DIR);
            return to;
        }
        const int err = errno;
        if (stat(to.c_str(), &st) == 0) continue;   // taken meanwhile
        std::fprintf(stderr, "[mods] cannot move %s aside: %s\n", folder.c_str(), std::strerror(err));
        return std::string();
    }
}

// The cache's background work (the prune below, the size limit's scan and eviction) on the caller's thread (1) or on
// detached threads (0); -1: FF7_MODS_PRUNE_SYNC=1 decides (ff7_mods_cache_sync). A knob: constant-initialised, no
// destructor.
std::atomic<int> g_cache_sync{-1};
bool cache_sync() {
    const int k = g_cache_sync.load();
    if (k >= 0) return k != 0;
    const char *e = std::getenv("FF7_MODS_PRUNE_SYNC");
    return e && *e == '1';
}

// ff7_mods_cache_stop: whether that work must stop now. Constant-initialised, no destructor.
std::atomic<int (*)(void *)> g_cache_stop{nullptr};
std::atomic<void *> g_cache_stop_ctx{nullptr};
bool cache_stop_asked() {
    int (*const stop)(void *) = g_cache_stop.load();
    return stop && stop(g_cache_stop_ctx.load());
}

// Removes the cache folders no mod in the profile (switched on or off) uses: mods deleted from
// the device, and the old "<place>_<name>" folders. On a background thread: they can be
// gigabytes, and no mod of this run reads them.
// FF7_MODS_PRUNE_SYNC=1 (the PC tests) or ff7_mods_cache_sync(1) (the launcher's Play) removes them before returning.
// Only then a save in them comes back to the player. Beside the running game it stays, for the next Play: the game may have
// shown that number as empty already, and a save there would write over it.
void prune_cache(const std::string &cache, const std::set<std::string> &keep, const std::string &files) {
    if (cache.empty() || !is_dir(cache)) return;
    std::vector<std::string> names, gone;
    list_names(cache, names);
    for (const std::string &n : names)
        if (!keep.count(lower(n)) && n != FF7_MODS_CACHE_CLEARED && n.compare(0, sizeof FF7_MODS_CACHE_ASIDE - 1, FF7_MODS_CACHE_ASIDE) != 0)
            gone.push_back(join(cache, n));
    if (gone.empty()) return;
    std::fprintf(stderr, "[mods] removing %zu unused cache folder(s) from %s\n", gone.size(), cache.c_str());
    // each folder, once removed (all of it or part: the path index lists the cache and the folder again)
    auto remove_one = [files = cache_sync() ? files : std::string()](const std::string &p) {
        const bool whole = remove_tree_paced(p, p, files, cache_stop_asked);
        ff7_pathindex_note(p.c_str(), FF7PI_CHANGED);
        return whole;
    };
    if (cache_sync()) {
        for (const std::string &p : gone) if (!remove_one(p)) break;
        return;
    }
    std::fprintf(stderr, "[mods] cache prune thread started (detached)\n");
    std::thread([gone, remove_one] { for (const std::string &p : gone) if (!remove_one(p)) break; }).detach();
}

// The mod cache's size limit (issue #75): <files>/modcache.txt "limit_mb=N", written by the
// launcher (Settings > Mod cache > Size limit; 0 or no file = no limit). Over the limit, the
// files used longest ago are deleted until it is 90% full; a saveNN.ff7 is never deleted, nor a
// file used in the last minute, nor the one used last (the game may be about to open it; a file it has open
// stays readable anyway).
// Files used this run count from that use, the others from when they were unpacked.
struct CacheEntry { uint64_t size; int64_t use_s; uint64_t seq; };
struct CacheLimit {
    std::mutex lock;                        // taken inside g.lock (materialize), never the other way
    uint64_t limit = 0, total = 0, seq = 0;
    unsigned gen = 0;
    bool evicting = false;
    std::string cache;                      // the cache folder (each mod's folder is a name in it)
    std::unordered_map<std::string, CacheEntry> files;
} cl;

// The game's <files>/modcache, not the launcher's own small cache (cache/modfiles) or a tool's
bool is_game_cache(const std::string &cache) {
    return cache.size() >= 9 && cache.compare(cache.size() - 9, 9, "/modcache") == 0;
}

int64_t cache_guard_s() { const char *e = std::getenv("FF7_MODCACHE_GUARD_S"); return e && *e ? std::atoll(e) : 60; }

// top: dir is a mod's cache folder, whose stamp and Prepare marker are not cached files (never deleted for the limit)
// A lookup per file, for its time (a listing has none on the console): paced (gate). False: stopped (cache_stop_asked).
bool scan_cache_tree(const std::string &dir, std::vector<std::pair<std::string, CacheEntry>> &out, PaceGate &gate, bool top = true) {
    for (const DirEnt &e : read_dir(dir, &gate)) {
        if (cache_stop_asked()) return false;
        const std::string &n = e.name;
        if (top && is_cache_marker(lower(n))) continue;
        std::string p = join(dir, n);
        if (e.dir) {
            if (!scan_cache_tree(p, out, gate, false)) return false;
            continue;
        }
        struct stat st;
        {
            PaceGate::Op op(&gate);
            if (stat(p.c_str(), &st) != 0) continue;
        }
        if ((st.st_mode & S_IFREG) && !(n.size() > 5 && n.compare(n.size() - 5, 5, ".part") == 0))
            out.push_back({ p, { (uint64_t)st.st_size, (int64_t)st.st_mtime, 0 } });
    }
    return true;
}

// Deletes the files used longest ago until the cache is 90% of its limit. cl.evicting is set.
void evict_cache() {
    std::vector<std::pair<std::string, CacheEntry>> v;
    int64_t guard = (int64_t)std::time(nullptr) - cache_guard_s();
    {
        std::lock_guard<std::mutex> lk(cl.lock);
        for (const auto &f : cl.files) if (f.second.use_s <= guard && save_number(f.first) < 0) v.push_back(f);
    }
    std::sort(v.begin(), v.end(), [](const auto &a, const auto &b) {
        return a.second.use_s != b.second.use_s ? a.second.use_s < b.second.use_s : a.second.seq < b.second.seq;
    });
    size_t removed = 0;
    uint64_t freed = 0;
    std::set<std::string> unprepared;   // mod folders whose Prepare marker this pass removed (said once each)
    for (const auto &c : v) {
        if (cache_stop_asked()) {
            std::fprintf(stderr, "[mods] mod cache over its limit: stopped deleting: the next load goes on\n");
            break;
        }
        // one file at a time under the lock: materialize checks a file and records its use under
        // it too, so a file it has just handed out is never deleted under it
        std::lock_guard<std::mutex> lk(cl.lock);
        if (cl.limit == 0 || cl.total <= cl.limit / 10 * 9) break;
        auto it = cl.files.find(c.first);
        if (it == cl.files.end() || it->second.use_s > guard || it->second.seq == cl.seq) continue;   // never the newest
        errno = 0;
        if (std::remove(c.first.c_str()) != 0) {
            // Not there: an entry counted after its file went (the cache scan, on its own thread, can merge after
            // Prepare emptied a folder): dropped from the count; nothing freed, no folder's marker touched. There but
            // not deletable: left as counted.
            if (errno == ENOENT) {
                cl.total -= std::min(cl.total, it->second.size);
                cl.files.erase(it);
            }
            continue;
        }
        ff7_pathindex_note(c.first.c_str(), FF7PI_REMOVED);
        // its mod folder is no longer fully extracted: the launcher's Prepare fills it again at the next Play. Tried for
        // every file deleted (not once per folder): a marker written since an earlier deletion of this pass goes too.
        if (!cl.cache.empty() && c.first.size() > cl.cache.size() + 1 && c.first.compare(0, cl.cache.size(), cl.cache) == 0 &&
            c.first[cl.cache.size()] == '/') {
            const size_t end = c.first.find('/', cl.cache.size() + 1);
            const std::string folder = end == std::string::npos ? std::string() : c.first.substr(0, end);
            const std::string marker = folder.empty() ? std::string() : join(folder, kPreparedName);
            if (!folder.empty() && std::remove(marker.c_str()) == 0) {
                ff7_pathindex_note(marker.c_str(), FF7PI_REMOVED);
                if (unprepared.insert(folder).second)
                    std::fprintf(stderr, "[mods] mod cache: %s is no longer fully prepared (a file of it deleted for the size "
                                         "limit): the next Play prepares it again\n", folder.c_str());
            }
        }
        cl.total -= std::min(cl.total, it->second.size);
        freed += it->second.size;
        cl.files.erase(it);
        removed++;
    }
    std::lock_guard<std::mutex> lk(cl.lock);
    if (removed)
        std::fprintf(stderr, "[mods] mod cache over its %llu MB limit: %zu file(s) used longest ago deleted (%llu KB), %llu MB left\n",
                     (unsigned long long)(cl.limit >> 20), removed, (unsigned long long)(freed >> 10),
                     (unsigned long long)(cl.total >> 20));
    cl.evicting = false;
}

// With cl.lock held: starts an eviction if the cache is over its limit and none is running.
void check_cache_limit_locked(std::unique_lock<std::mutex> &lk) {
    if (!cl.limit || cl.total <= cl.limit || cl.evicting) return;
    cl.evicting = true;
    if (cache_sync()) { lk.unlock(); evict_cache(); lk.lock(); return; }
    std::fprintf(stderr, "[mods] cache evict thread started (detached)\n");
    std::thread(evict_cache).detach();
}

// With cl.lock held: records a use of a cache file, counting it if it is new to the index.
void note_cache_use_locked(const std::string &path, uint64_t size) {
    auto it = cl.files.find(path);
    if (it != cl.files.end()) cl.total -= std::min(cl.total, it->second.size);
    cl.files[path] = { size, (int64_t)std::time(nullptr), ++cl.seq };
    cl.total += size;
}

// With cl.lock held: a use of a cache file now, so the size limit deletes files used longer ago first. One counted
// already keeps its size; one not counted is counted at `size` when `add` (else left: the cache scan counts it).
void touch_cache_use_locked(const std::string &path, uint64_t size, bool add) {
    auto it = cl.files.find(path);
    if (it != cl.files.end()) { it->second.use_s = (int64_t)std::time(nullptr); it->second.seq = ++cl.seq; }
    else if (add) note_cache_use_locked(path, size);
}

// At ff7_mods_load: reads the limit and counts the cache folders of the profile's mods.
void start_cache_limit(const std::string &files_dir, const std::string &cache, const std::set<std::string> &keep) {
    uint64_t limit = 0;
    // the game's <files>/modcache only: not the launcher's own small cache (Sfx.java's modfiles)
    bool game_cache = is_game_cache(cache);
    if (std::FILE *f = game_cache ? std::fopen(join(files_dir, "modcache.txt").c_str(), "rb") : nullptr) {
        char line[128];
        while (std::fgets(line, sizeof line, f))
            if (!std::strncmp(line, "limit_mb=", 9)) limit = (uint64_t)std::strtoull(line + 9, nullptr, 10) << 20;
        std::fclose(f);
    }
    if (const char *e = std::getenv("FF7_MODCACHE_LIMIT_BYTES"); e && *e) limit = std::strtoull(e, nullptr, 10);   // tests
    unsigned gen;
    {
        std::lock_guard<std::mutex> lk(cl.lock);
        cl.files.clear();
        cl.total = 0;
        cl.limit = limit;
        cl.cache = cache;
        gen = ++cl.gen;
    }
    if (!limit || cache.empty()) return;
    std::fprintf(stderr, "[mods] mod cache limit %llu MB\n", (unsigned long long)(limit >> 20));
    auto scan = [gen, cache, keep] {
        std::vector<std::pair<std::string, CacheEntry>> found;
        {
            PaceGate gate(true);   // tens of thousands of files: as Prepare's file work
            BackgroundFsPriority priority(true);
            for (const std::string &k : keep)
                if (!scan_cache_tree(join(cache, k), found, gate)) {   // a part of the cache: no total, nothing deleted by it
                    std::fprintf(stderr, "[mods] mod cache: the count for its size limit stopped: nothing deleted; the next load "
                                         "counts again\n");
                    return;
                }
        }
        std::unique_lock<std::mutex> lk(cl.lock);
        if (gen != cl.gen) return;
        for (auto &f : found)
            if (cl.files.emplace(f.first, f.second).second) cl.total += f.second.size;
        std::fprintf(stderr, "[mods] mod cache: %zu file(s), %llu MB\n", cl.files.size(), (unsigned long long)(cl.total >> 20));
        check_cache_limit_locked(lk);
    };
    if (cache_sync()) scan();
    else {
        std::fprintf(stderr, "[mods] cache scan thread started (detached)\n");
        std::thread(scan).detach();
    }
}

// The mod cache's lookups since the load (ff7_mods_cache_lookups), under g.lock (materialize runs under it).
uint64_t g_cache_stats, g_cache_indexed;

// Where an archive entry's copy goes in the cache: <cache>/<the mod's folder>/<the entry, '/' separators>.
std::string cache_path(const Mod &m, const std::string &entry) {
    return join(join(g.cache, m.cache_dir), clean_rel(entry));
}

// Steady-clock nanoseconds: Prepare's timers
uint64_t steady_ns() {
    return (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
// Where an extraction's time went (ff7_mods_prepare's timers): the archive's reads, the unpacking (LZS, LZMA), the
// copy's writes, and its file operations, each on its own (S1c Task 15): the copy's create (fopen) and close (fclose, and
// a removal after a failure), the .part's rename (and the removals when it fails), and the folders made (Prepare's).
struct ExtractTimes { uint64_t read_ns = 0, unpack_ns = 0, write_ns = 0, create_ns = 0, close_ns = 0, rename_ns = 0, mkdir_ns = 0; };

// Entry e of m's archive written to out, whose folder is there: as out.part, then renamed (a file there is always a
// whole extraction), and noted to the path index before it returns (a redirect hands the path out next). A stored entry
// is copied in 1 MB pieces, `cancel` (may be empty) asked before each; a compressed one is unpacked whole
// (IroArchive::read). *bytes: the bytes written. A failure logs one line; a cancelled one leaves no .part. Shared by
// materialize (first use: rd, t and gate null, the archive's own reads) and ff7_mods_prepare (rd: the worker's own handle
// on the archive; t: its timers, a clock read per step of the entry, and per 1 MB piece of a stored copy; gate: the
// workers' pace, S1c Task 16: each file operation (the read, the create, each write, the flush and close, the removals,
// the rename) waits its turn, the unpacking does not; the time held back is in none of t's timers). direct (Prepare's
// FF7_PREPARE_RENAME=0, a measurement knob): written straight to out, no .part and no rename; a failure or a cancel
// removes out (a power loss mid-write leaves it truncated: never the default).
enum class Extracted { ok, cannot_read, cannot_write, cancelled };
Extracted extract_entry(const Mod &m, const IroArchive::Entry &e, const std::string &out, const std::function<bool()> &cancel,
                        uint64_t *bytes, const IroReader *rd, ExtractTimes *t, bool direct, PaceGate *gate) {
    *bytes = 0;
    // A save's copy that is there is never written over, however old: the load has moved the progress out of the copies
    // (bring_saves_back), so this is the archive's file, or progress that could not be moved.
    // One that is not there is never written direct: half a file would look like progress to the next load.
    if (save_number(out) >= 0) {
        if (card_has(out)) {
            ff7_pathindex_note(out.c_str(), FF7PI_CREATED_FILE);
            return Extracted::ok;
        }
        direct = false;
    }
    const bool stored = (e.flags & 0xFu) == 0;
    std::vector<uint8_t> data;
    uint64_t t0 = t ? steady_ns() : 0;
    auto lap = [&](uint64_t ExtractTimes::*into) { if (t) { const uint64_t now = steady_ns(); t->*into += now - t0; t0 = now; } };
    // a file operation's turn (gate): the time it was held back is kept out of the lap it is in
    auto held = [&](const PaceGate::Op &op) { if (t) t0 += (uint64_t)op.waited; };
    if (!stored) {
        bool got;
        if (rd) {
            std::vector<uint8_t> raw;
            {
                PaceGate::Op op(gate);
                held(op);
                got = rd->read_stored_bytes(e, raw);
            }
            lap(&ExtractTimes::read_ns);
            got = got && IroArchive::unpack(e, raw, data);
            lap(&ExtractTimes::unpack_ns);
        } else {
            got = m.iro->read(e.name, data);
        }
        if (!got) {
            std::fprintf(stderr, "[mods] %s: cannot read %s\n", m.name.c_str(), e.name.c_str());
            return Extracted::cannot_read;
        }
    }
    const std::string tmp = direct ? out : out + ".part";
    std::FILE *f;
    {
        PaceGate::Op op(gate);
        held(op);
        f = std::fopen(tmp.c_str(), "wb");
    }
    lap(&ExtractTimes::create_ns);
    if (!f) { std::fprintf(stderr, "[mods] cannot write %s\n", tmp.c_str()); return Extracted::cannot_write; }
    bool said_stop = false;
    bool ok;
    if (stored) {
        const std::function<bool()> asked = [&] { return said_stop = cancel && cancel(); };
        if (rd) {
            IroCopyTimes ct;
            ok = rd->copy_stored(e, f, asked, t ? &ct : nullptr, gate);
            if (t) { t->read_ns += ct.read_ns; t->write_ns += ct.write_ns; t0 = steady_ns(); }
        } else {
            ok = m.iro->copy_stored(e, f, asked);
        }
    } else {
        PaceGate::Op op(gate);
        held(op);
        ok = data.empty() || std::fwrite(data.data(), 1, data.size(), f) == data.size();
    }
    // timed: what stdio still holds is written now, so the write's time is the writes' and the close's only the close's
    if (t) {
        {
            PaceGate::Op op(gate);
            held(op);
            if (ok && std::fflush(f) != 0) ok = false;
        }
        lap(&ExtractTimes::write_ns);
    }
    const bool write_error = std::ferror(f) != 0;
    bool closed;
    {
        PaceGate::Op op(gate);
        held(op);
        closed = ff7_fclose_written(f) == 0;
    }
    lap(&ExtractTimes::close_ns);
    if (!ok || !closed) {
        {
            PaceGate::Op op(gate);
            held(op);
            std::remove(tmp.c_str());
        }
        if (direct) ff7_pathindex_note(out.c_str(), FF7PI_REMOVED);   // made by the fopen above, gone again
        lap(&ExtractTimes::close_ns);
        if (said_stop) return Extracted::cancelled;
        if (ok || write_error) { std::fprintf(stderr, "[mods] cannot write %s\n", tmp.c_str()); return Extracted::cannot_write; }
        std::fprintf(stderr, "[mods] %s: cannot read %s\n", m.name.c_str(), e.name.c_str());
        return Extracted::cannot_read;
    }
    if (direct) {
        ff7_pathindex_note(out.c_str(), FF7PI_CREATED_FILE);   // written and closed: noted after the write (D2)
        *bytes = stored ? e.length : data.size();
        return Extracted::ok;
    }
    bool renamed = false;
    {
        PaceGate::Op op(gate);
        held(op);
        if (std::rename(tmp.c_str(), out.c_str()) == 0) {
            renamed = true;
        } else {                                           // Windows will not rename over a file
            std::remove(out.c_str());
            renamed = std::rename(tmp.c_str(), out.c_str()) == 0;
            if (!renamed) std::remove(tmp.c_str());
        }
    }
    lap(&ExtractTimes::rename_ns);
    if (!renamed) {
        ff7_pathindex_note(out.c_str(), FF7PI_CHANGED);   // out may be gone now
        std::fprintf(stderr, "[mods] cannot write %s (the rename from .part failed)\n", out.c_str());
        return Extracted::cannot_write;
    }
    // there now, before the redirect hands the path out: the path index (FFNx's fopen asks it after the mapping) must
    // not answer "missing" for a file this first use has just extracted into a folder it listed without it
    ff7_pathindex_note_moved(tmp.c_str(), out.c_str(), FF7PI_FILE);
    *bytes = stored ? e.length : data.size();
    return Extracted::ok;
}

// The cached host copy of an archive entry (extracted if missing or older than the archive).
std::string materialize(const Mod &m, int mi, const std::string &entry) {
    Ff7TrailScope trail("mods:materialize");   // FF7_TRAIL: an entry's cached copy, checked or extracted
    (void)mi;
    const std::string out = cache_path(m, entry);
    struct stat st;
    {
        // under cl.lock, so the size limit's eviction cannot delete it between this check and its use (it removes a
        // file and notes it to the path index under cl.lock too)
        std::unique_lock<std::mutex> lk(cl.lock);
        // A trusted folder (its stamp matches the archive): every file in it was extracted from this archive, so the
        // path index's answer is enough. There: used as is, no stat. Not there: extracted, no stat. Anything else
        // (off, over its cap, a folder of that name): the card, as for any folder.
        const int known = m.cache_trusted ? ff7_pathindex_lookup(out.c_str()) : FF7PI_UNKNOWN;
        const bool old_file = m.cache_stale && !m.fresh.count(out);   // another copy's, or not there: extracted over it
        // With a size limit, its use is recorded with its size as counted (the cache scan's or this run's); one not
        // counted yet (the scan still running) takes the stat below, which gives its size.
        auto counted = known == FF7PI_FILE && cl.limit ? cl.files.find(out) : cl.files.end();
        if (known == FF7PI_FILE && (!cl.limit || counted != cl.files.end())) {
            g_cache_indexed++;
            if (cl.limit) { const uint64_t size = counted->second.size; note_cache_use_locked(out, size); }
            return out;
        }
        if (known == FF7PI_ABSENT) g_cache_indexed++;   // not there: extracted below, no stat
        else if (!old_file) {
            g_cache_stats++;
            FF7R_PERF_T0(stat_t0);   // FF7_PERF: the stat on the SD card every redirected open pays
            const bool cached = stat(out.c_str(), &st) == 0 && (int64_t)st.st_mtime >= m.mtime;
            FF7R_PERF(ff7r_perf_stat(stat_t0, out.c_str()));
            if (cached) {
                if (cl.limit) note_cache_use_locked(out, (uint64_t)st.st_size);
                return out;
            }
        }
    }
    FF7R_PERF_T0(extract_t0);   // FF7_PERF: the first use's extraction: the .iro read, the .part write and the rename
    const IroArchive::Entry *e = m.iro->find(entry);
    if (!e) {
        std::fprintf(stderr, "[mods] %s: cannot read %s\n", m.name.c_str(), entry.c_str());
        return std::string();
    }
    size_t slash = out.rfind('/');
    if (slash != std::string::npos) mkdirs(out.substr(0, slash));
    uint64_t bytes = 0;
    if (extract_entry(m, *e, out, nullptr, &bytes, nullptr, nullptr, false, nullptr) != Extracted::ok) return std::string();
    if (m.cache_stale) m.fresh.insert(out);
    FF7R_PERF(ff7r_perf_extract(extract_t0, bytes, out.c_str()));
    {
        std::unique_lock<std::mutex> lk(cl.lock);
        if (cl.limit) { note_cache_use_locked(out, bytes); check_cache_limit_locked(lk); }
    }
    return out;
}

// ---- Stored entries read from their archives in place (mods.h FF7_MODS_DIRECT) ----
// A file the game writes itself, by its name: a save, or its settings (ff7input.cfg, ff7sound.cfg). A mod may bring its
// own: the game then writes into the copy in the cache, in every run, so such an entry is always a copy. (Below a folder
// "save" the device refuses every name.)
bool game_writes(const std::string &entry) {
    const std::string n = lower(entry.size() > 4 ? entry.substr(entry.size() - 4) : entry);
    return n == ".ff7" || n == ".cfg";
}
// A game path below a folder "save": any mod file may be asked for there (watched_prefixes: a mod's x is also save/x)
bool below_save(const std::string &rel) { return rel.compare(0, 5, "save/") == 0 || rel.find("/save/") != std::string::npos; }

// Why a load made now reads no stored entry in place; null: it does.
const char *direct_off() {
    const char *v = std::getenv("FF7_MODS_DIRECT");
    return v && !std::strcmp(v, "0") ? "FF7_MODS_DIRECT=0" : !iro_device_ready() ? "there is no iro: device here" : nullptr;
}

// A copy that a later run may not use can be made from now on: the launcher looks at the cache folders again (mods.h
// FF7_MODS_CACHE_CLEARED). Before the first such copy, so that no power cut leaves one the list does not know of.
void forget_cleared() {
    const std::string list = join(g.cache, FF7_MODS_CACHE_CLEARED);
    if (std::remove(list.c_str()) == 0) ff7_pathindex_note(list.c_str(), FF7PI_REMOVED);
}

// Gives the loaded archives to the device and marks the entries it serves. One line with the counts, one per archive that
// is not served, saying why, or that has stored entries the device refuses. Under g.lock, before the game's threads start.
void start_in_place() {
    const auto t0 = std::chrono::steady_clock::now();
    unsigned archives = 0, served = 0;
    size_t files = 0;
    for (const auto &mp : g.mods) archives += mp->iro != nullptr;
    if (!archives) return;
    const char *env = std::getenv("FF7_MODS_DIRECT");
    const std::string v = env ? env : "";
    if (!v.empty() && v != "0" && v != "1") std::fprintf(stderr, "[mods] FF7_MODS_DIRECT=%s is not 0 or 1: 1, the default\n", v.c_str());
    if (const char *off = direct_off()) {
        forget_cleared();
        std::fprintf(stderr, "[mods] read in place: 0 of %u archive(s) (%s): their files are unpacked into the mod cache\n", archives, off);
        return;
    }
    for (const auto &mp : g.mods) {
        Mod &m = *mp;
        if (!m.iro) continue;
        const std::vector<IroArchive::Entry> &es = m.iro->entries();
        const char *why = nullptr;
        bool copies = false;   // the device could have served it, but not in this run
        size_t n = 0, refused = 0;
        std::string first;
        if (std::none_of(es.begin(), es.end(), [](const IroArchive::Entry &e) { return (e.flags & 0xFu) == 0; }))
            why = "all its files are compressed";
        else if (m.mtime < 0) { why = "its time cannot be read"; copies = true; }
        else if (!iro_device_add(m.cache_dir, *m.iro, m.mtime)) {   // (false for a second archive of one folder too: never the first's files)
            why = "it cannot be opened a second time, or its folder's name is taken";
            copies = true;
        } else {
            m.in_place.assign(es.size(), 0);
            for (size_t i = 0; i < es.size(); i++) {
                const IroArchive::Entry &e = es[i];
                if ((e.flags & 0xFu) != 0 || game_writes(e.name) || is_cache_marker(lower(clean_rel(e.name)))) continue;
                if (!iro_device_path(m.cache_dir, e.name).empty()) {
                    m.in_place[i] = 1;
                    n++;
                } else if (!below_save(norm_key(e.name)) && !m.left_out.count(e.name) && m.iro->find(e.name) == &e) {
                    if (refused++ == 0) first = e.name;   // (not one left out of the mod, nor one a later entry of its name hides)
                }
            }
            if (refused)
                std::fprintf(stderr, "[mods] %s: %zu stored file(s) not read in place (a name the device does not take, or past the "
                                     "archive's end; the first: %s): unpacked into the mod cache\n", m.name.c_str(), refused, first.c_str());
            else if (!n) why = "its stored files are only ones the game writes";
        }
        if (copies) forget_cleared();
        if (why) {
            std::fprintf(stderr, "[mods] %s: not read in place (%s): its files are unpacked into the mod cache\n", m.name.c_str(), why);
            continue;
        }
        served += n != 0;
        files += n;
    }
    std::fprintf(stderr, "[mods] read in place: %u of %u archive(s), %zu file(s) in them (FF7_MODS_DIRECT=1%s), %lld ms\n", served,
                 archives, files, v == "1" ? "" : ", the default",
                 (long long)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count());
}

// m's entry, read in place until now, is wanted as a file that may be written: said once per file and load, as it is why the next
// Play looks through the cache folders again. The first 20 files, then one line that there are more. Under g.lock.
void say_write(const Mod &m, const std::string &entry) {
    constexpr size_t kNamed = 20;
    if (g.said_writes.size() > kNamed || !g.said_writes.insert(m.cache_dir + "/" + entry).second) return;
    if (g.said_writes.size() > kNamed) std::fprintf(stderr, "[mods] more files read in place may be written by the game: not named\n");
    else std::fprintf(stderr, "[mods] %s: %s may be written by the game (opened for writing, or below save/): a copy is unpacked, and the "
                              "next Play looks through the mod cache's folders again\n", m.name.c_str(), entry.c_str());
}

// The path that opens m's entry now: the device's, or its copy's in the cache (made if it is not there; "" when it cannot
// be). copy: it may be written, so it is the copy, and once that is there, from now on for every open. Under g.lock.
std::string entry_path(Mod &m, int mi, const std::string &entry, bool copy) {
    const IroArchive::Entry *e = m.in_place.empty() ? nullptr : m.iro->find(entry);
    const bool in_place = e && m.reads_in_place(*e);
    if (in_place && !copy)
        if (std::string p = iro_device_path(m.cache_dir, e->name); !p.empty()) return p;   // the archive's spelling: one name per file
    if (in_place) {
        forget_cleared();   // the next run reads the archive's again, whatever the game writes into this one
        say_write(m, e->name);
    }
    std::string p = materialize(m, mi, entry);
    if (in_place && copy && !p.empty()) m.in_place_of(*e) = 0;   // (no copy, a full card: reads go on from the archive)
    return p;
}

// The entry whose copy path is (<cache>/<folder>/<entry>) or which the device names so (iro:/<folder>/<entry>), of an
// archive loaded now, and its mod's index; null: none. Under g.lock.
const IroArchive::Entry *entry_at(const std::string &path, int *mi) {
    const std::string pre = g.cache + "/", dev = kIroPrefix;
    size_t at;
    if (!g.cache.empty() && path.compare(0, pre.size(), pre) == 0) at = pre.size();
    else if (path.compare(0, dev.size(), dev) == 0) at = dev.size();
    else return nullptr;
    const size_t slash = path.find('/', at);
    if (slash == std::string::npos) return nullptr;
    const std::string folder = lower(path.substr(at, slash - at)), name = path.substr(slash + 1);
    if (is_cache_marker(lower(name))) return nullptr;   // the folder's own, whatever the archive holds
    for (size_t i = 0; i < g.mods.size(); i++) {
        const Mod &m = *g.mods[i];
        if (!m.iro || m.cache_dir != folder) continue;
        const IroArchive::Entry *e = m.iro->find(name);
        *mi = (int)i;
        return e && !m.left_out.count(e->name) ? e : nullptr;
    }
    return nullptr;
}

// ---- The cache folders' stamps, and the trusted ones in the path index (S1c) ----
// The stamp's line for this archive (mods.h): its size and mtime as stat'ed at load.
std::string stamp_line(const Mod &m) {
    char b[96];
    std::snprintf(b, sizeof b, "ff7r-modcache 1 %lld %lld\n", (long long)m.size, (long long)m.mtime);
    return b;
}

// Written whole or not at all (a cut-off one never matches, and is removed); noted to the path index once there.
bool write_stamp(const std::string &path, const std::string &line) {
    std::FILE *f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    bool ok = std::fwrite(line.data(), 1, line.size(), f) == line.size();
    ok = ff7_fclose_written(f) == 0 && ok;
    if (!ok) {
        std::remove(path.c_str());
        ff7_pathindex_note(path.c_str(), FF7PI_CHANGED);   // gone, or not: its folder is listed again
        return false;
    }
    ff7_pathindex_note(path.c_str(), FF7PI_CREATED_FILE);
    return true;
}

// The mod's files out of the cache limit's count (its folder emptied or moved), under cl.lock
void forget_cache_folder(const std::string &folder) {
    std::lock_guard<std::mutex> lk(cl.lock);
    const std::string pre = folder + "/";
    for (auto it = cl.files.begin(); it != cl.files.end();) {
        if (it->first.compare(0, pre.size(), pre) == 0) {
            cl.total -= std::min(cl.total, it->second.size);
            it = cl.files.erase(it);
        } else {
            ++it;
        }
    }
}

// m's cache folder, with files of another copy of the archive (or of nobody knows which), given over to this copy: moved
// aside (m.aside), and made anew with this copy's stamp, so nothing old can be served from it, whatever becomes of the
// deleting. false: it could not be moved, and is as it was.
bool renew_folder(Mod &m) {
    const std::string folder = join(g.cache, m.cache_dir);
    const std::string aside = move_aside(folder);
    if (aside.empty()) return false;
    m.aside = aside;
    m.cache_stale = false;
    m.fresh.clear();
    forget_cache_folder(folder);
    m.cache_trusted = mkdirs(folder) && write_stamp(join(folder, kStampName), stamp_line(m));
    return true;
}
// The folder could not be moved: marked as nobody's, so no later load trusts it either, whichever copy is there then
void mark_stale(Mod &m) {
    m.cache_stale = true;
    write_stamp(join(join(g.cache, m.cache_dir), kStampName), FF7_MODS_STALE_STAMP);
}

// Tests (ff7_mods_test_folder_probe): the folder probe trust_cache_folder makes; null = stat
int (*g_folder_probe)(const char *) = nullptr;

// Whether m's cache folder can be trusted: 2 made now (with its stamp), 1 its stamp matches the archive, 0 not (one
// line naming the mod: each file of it is checked on the card, as before stamps).
int trust_cache_folder(Mod &m) {
    m.cache_trusted = m.other_copy = m.cache_stale = false;
    const std::string folder = join(g.cache, m.cache_dir), stamp = join(folder, kStampName), want = stamp_line(m);
    const char *why;
    std::FILE *f = m.size >= 0 && m.mtime >= 0 ? std::fopen(stamp.c_str(), "rb") : nullptr;
    if (m.size < 0 || m.mtime < 0) why = "the archive's size and time cannot be read";
    else if (f) {
        char b[128];
        const size_t n = std::fread(b, 1, sizeof b, f);
        const bool read_error = std::ferror(f) != 0;
        std::fclose(f);
        if (std::string(b, n) == want) { m.cache_trusted = true; return 1; }
        m.other_copy = !read_error;
        // What the stamp compares: the archive's size and its date. The same size with another date can be the same copy (a
        // card's files copied to another card): kept, each file checked by its date. The stamp goes: files of this copy
        // join the folder's from here on, and that copy put back with its old date must not trust them all.
        long long size = -1, date = -1;
        const bool same_size = std::sscanf(std::string(b, n).c_str(), "ff7r-modcache 1 %lld %lld", &size, &date) == 2 && size == m.size;
        if (read_error) {
            why = "its stamp cannot be read";
        } else if (same_size) {
            why = "its stamp is another copy of the archive's";
            remove_tree(stamp);
        } else if (renew_folder(m)) {   // another size (or no stamp of ours): another copy, whatever its files' dates say
            std::fprintf(stderr, "[mods] %s: mod cache folder %s held files of another copy of the archive: moved aside to %s "
                                 "(deleted at the next Play), made anew\n", m.name.c_str(), folder.c_str(), m.aside.c_str());
            if (m.cache_trusted) return 2;
            why = "its stamp cannot be written";
        } else {
            mark_stale(m);
            why = "it holds another copy's files and cannot be moved: they are unpacked again as they are used";
        }
    } else if (g_folder_probe ? g_folder_probe(folder.c_str()) == 1 : is_dir(folder)) why = "it has no stamp: made before stamps";
    // stamped only when this load made the folder: one the probe missed (a read error) may hold files of any archive
    else if (!mkdirs(folder)) why = "its stamp cannot be read and the folder was not made now (it may be there already)";
    else if (write_stamp(stamp, want)) { m.cache_trusted = true; return 2; }
    else why = "its stamp cannot be written";
    std::fprintf(stderr, "[mods] %s: mod cache folder %s not trusted (%s): each of its files is checked on the card\n",
                 m.name.c_str(), folder.c_str(), why);
    return 0;
}

// The progress that up to 0.2.1 went into the copies of the archives' saveNN.ff7 back to the player (mods.h, The player's
// saves): every such entry, also one of an option that is off now. A save whose entry the archive has no more is not looked
// for (that would be a listing of every folder): its folder is another copy's, so it is deleted, here or in the launcher, and
// the delete brings it back (rescue_deleted). (.ff7r-prepared stays: the first read unpacks the one small file again.)
// Then the folder mods: such a file stays as it is, and is named when the player's own hides it. Under g.lock.
void bring_saves_back() {
    if (g.files.empty()) return;
    for (const auto &mp : g.mods)
        if (mp->iro) rescue_entries(*mp->iro, &mp->left_out, join(g.cache, mp->cache_dir), g.files, false);
    for (int n = 0; n < 100; n++) {
        char rel[24];
        std::snprintf(rel, sizeof rel, "save/save%02d.ff7", n);
        const std::string own = join(g.files, std::string("game/") + rel);
        std::set<std::string> said;
        for (const std::string &key : { std::string(rel + 5), std::string(rel) }) {   // (watched_prefixes: "save/" and the game folder)
            const auto it = g.map.find(key);
            if (it == g.map.end()) continue;
            for (const Override &o : it->second)
                if (!g.mods[o.mod]->iro && said.insert(o.file).second && save_there(own) && !same_save(o.file, own))
                    std::fprintf(stderr, "[mods] %s: a mod's save file, not the same as the player's own %s, which the game uses: it "
                                         "stays in the mod's folder\n", o.file.c_str(), own.c_str());
        }
    }
}

// The trusted folders' listings into the path index before the game's first open, several folders at a time (as
// read_dirs_ahead, at most 8 at once). Only the folders an active override's entry is in, each listed after its parent
// has been (so none is listed twice), and none below a folder not there. An entry read in place needs no copy, so no
// listing. All joined before it returns: a redirect finds them listed. Under g.lock.
void prelist_cache() {
    const auto t0 = std::chrono::steady_clock::now();
    std::unordered_map<std::string, std::vector<std::string>> kids;   // folder -> its subfolders to list
    std::vector<std::string> queue;                                   // the trusted mods' folders first
    std::set<std::string> seen;
    std::set<int> copies;                                             // the mods with a file that is a copy in the cache
    std::set<std::pair<int, std::string>> dirs;                       // (mod, an entry's folder in the archive)
    for (const auto &kv : g.map)
        for (const Override &o : kv.second) {
            const Mod &m = *g.mods[o.mod];
            if (!m.cache_trusted || !m.iro || o.host) continue;
            if (!m.in_place.empty())
                if (const IroArchive::Entry *e = m.iro->find(o.file); e && m.reads_in_place(*e)) continue;
            copies.insert(o.mod);
            const std::string rel = clean_rel(o.file);
            const size_t slash = rel.rfind('/');
            if (slash != std::string::npos) dirs.insert({ o.mod, rel.substr(0, slash) });
        }
    for (size_t i = 0; i < g.mods.size(); i++) {
        const Mod &m = *g.mods[i];
        if (m.cache_trusted && (m.in_place.empty() || copies.count((int)i)) && seen.insert(join(g.cache, m.cache_dir)).second)
            queue.push_back(join(g.cache, m.cache_dir));
    }
    if (queue.empty()) return;                                        // every file is read in place
    for (const auto &d : dirs) {
        std::string parent = join(g.cache, g.mods[d.first]->cache_dir), rel = d.second;
        for (size_t i = 0; i < rel.size();) {
            size_t j = rel.find('/', i);
            if (j == std::string::npos) j = rel.size();
            std::string child = parent + "/" + rel.substr(i, j - i);
            if (seen.insert(child).second) kids[parent].push_back(child);
            parent = std::move(child);
            i = j + 1;
        }
    }
    ff7_pathindex_list(g.cache.c_str());   // the cache itself first, once: every folder's walk starts there
    std::mutex mu;
    std::condition_variable cv;
    size_t busy = 0;
    unsigned folders = 0;
    unsigned long long files = 0;
    auto work = [&] {
        std::unique_lock<std::mutex> lk(mu);
        for (;;) {
            cv.wait(lk, [&] { return !queue.empty() || busy == 0; });
            if (queue.empty()) return;                     // and nobody is listing: done
            const std::string dir = std::move(queue.back());
            queue.pop_back();
            busy++;
            lk.unlock();
            unsigned n = 0;
            const int listed = ff7_pathindex_list_n(dir.c_str(), &n);   // a folder not there: answered from its parent's
            lk.lock();
            busy--;
            if (listed) {
                folders++;
                files += n;
                auto it = kids.find(dir);
                if (it != kids.end()) for (const std::string &k : it->second) queue.push_back(k);
            }
            cv.notify_all();
        }
    };
    std::vector<std::thread> pool;
    const size_t want = std::min<size_t>(7, seen.size() - 1);
    for (size_t i = 0; i < want; i++) {
        try {
            pool.emplace_back(work);
        } catch (const std::exception &e) {   // no thread: the ones made (and this one) list the rest
            std::fprintf(stderr, "[mods] cache index: %zu of %zu pre-list threads made (%s): the others list the rest\n",
                         pool.size(), want, e.what());
            break;
        }
    }
    work();
    for (std::thread &t : pool) t.join();
    std::fprintf(stderr, "[mods] cache index: %u folders, %llu files listed in %lld ms\n", folders, files,
                 (long long)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count());
}

// A mod's hext files, found once: where each is, and its key (lower case, '/' separators).
struct HextFile { std::string key, path; };

std::vector<HextFile> hext_all(const Mod &m) {           // an archive's: the entries in any hext folder
    std::vector<HextFile> out;
    if (!m.iro) return out;
    for (const IroArchive::Entry &e : m.iro->entries()) {
        std::string k = norm_key(e.name);
        if (k.find("hext/") != std::string::npos) out.push_back({ k, e.name });
    }
    return out;
}

// Those of one folder of the mod: key relative to <folder>/hext, path the archive entry or host path.
std::vector<HextFile> hext_files(const Mod &m, const std::string &folder, const std::vector<HextFile> &all) {
    std::vector<HextFile> out;
    const std::string rel = folder.empty() ? std::string("hext") : folder + "/hext";
    if (m.iro) {
        const std::string prefix = norm_key(rel) + "/";
        for (const HextFile &f : all)
            if (f.key.size() > prefix.size() && f.key.compare(0, prefix.size(), prefix) == 0)
                out.push_back({ f.key.substr(prefix.size()), f.path });
    } else {
        const std::string dir = resolve_ci(m.path, rel);
        std::vector<std::string> names;
        if (!dir.empty()) list_files(dir, "", names);
        for (const std::string &n : names) out.push_back({ norm_key(n), join(dir, n) });
    }
    return out;
}

bool read_hext(const Mod &m, const HextFile &h, std::string &text) {
    if (m.iro) {
        std::vector<uint8_t> data;
        if (!m.iro->read(h.path, data)) return false;
        text.assign(data.begin(), data.end());
        return true;
    }
    std::FILE *f = std::fopen(h.path.c_str(), "rb");
    if (!f) return false;
    char buf[65536];
    size_t r;
    text.clear();
    while ((r = std::fread(buf, 1, sizeof buf, f)) > 0) text.append(buf, r);
    std::fclose(f);
    return true;
}


bool g_keep_post_shaders = false;            // GitHub #132 (ff7_mods_keep_post_shaders), under g.lock

// The game paths (normalised) ff7_mods_redirect never serves from a mod: the game's own file is opened. One predicate
// for pick_locked and Prepare's planner, so what is prepared never drifts from what is served. Under g.lock.
bool refused_locked(const std::string &rel) {
    // GitHub #96: FFNx's field shadow shaders stay ours. Mods ship them built from FFNx for PC,
    // where the fade that keeps a model's shadow off the floors below it (stacked fields such as
    // Fort Condor's shop) exists only for Direct3D 11: their Vulkan copy has none.
    if (rel.compare(0, 8, "shaders/") == 0 && rel.find("ffnx.field.shadow.") != std::string::npos) return true;
    // GitHub #132: a shader mod (PSX Battle Shadows) ships all of FFNx's shaders, the post ones
    // too, without our Sharpen and CRT filter: both did nothing with it.
    return g_keep_post_shaders && rel.compare(0, 18, "shaders/ffnx.post.") == 0;
}

// ---- Prepare (S1c Task 6): what first use would extract, extracted before the game runs (mods.h ff7_mods_prepare) ----
constexpr uint64_t kTooBig = 64ull << 20;   // a compressed entry is unpacked whole in memory: bigger ones left to first use
// LZS (lzs.c, Okumura LZSS, F = 18): a 2-byte reference unpacks to 18 bytes at most, 8 of them to a flag byte, so 17
// stored bytes unpack to 144 at most. An LZS entry of up to this many stored bytes unpacks to 64 MB at most (its
// unpacked size is known only by unpacking it).
constexpr uint64_t kLzsTooBig = (kTooBig / 144 - 1) * 17;
// in each plan's hash and marker: a change of what is planned, or how, bumps it. 2 (Task 12): the budget shared along the
// merged queue, the hash over the mod's own picks.
constexpr int kPrepareVersion = 2;
uint64_t g_prepare_listings;                // folders Prepare has listed (ff7_mods_test_prepare_listings), under g.lock
uint64_t g_prepare_heads;                   // LZMA heads Prepare has read (ff7_mods_test_prepare_heads), under g.lock
uint64_t g_prepare_plan_paced;              // the last run's file operations through its gate before the extraction
                                            // (the fast path's, the plan's: ff7_mods_test_prepare_plan_paced), under g.lock
constexpr uint64_t kInflightCap = 192ull << 20;   // unpacked bytes the workers hold in memory at once (Task 12)
constexpr size_t kReadersPerWorker = 8;     // archives a worker keeps open (IroReader), the one used longest ago closed first
// One thread on every console (S1c Task 16). Q-S1c-8 boot 0, the first run of 3 threads on a console (Switch 1): the
// launcher's clock, HOME, ping and FTP stopped as the unpacking began and never came back in 15 minutes, while the card's
// file times show the workers kept writing all along (Echo-S's battle voices, then its movies): three streams of file
// requests with no gap starved the whole console's file system service. One thread's extraction is 84% file work and
// 16% unpacking (Q-S1c-8 boot 1: read 7%, write 45%, file operations 31%, unpack 16% of 3468 s), so more threads can
// save at most the 16% when the card does one request at a time. FF7_PREPARE_THREADS (1..4) stays, for the console's A/B
// with the file priority and the pace (NX_NOTES).
constexpr int kPrepareThreadsDefault = 1;

// FF7_PREPARE_THREADS: Prepare's worker threads, the caller's included (1: one entry at a time, on the caller's thread;
// the default). Read at each run; set, it is one line; not a number in 1..4, the default, one line.
int prepare_threads() {
    const char *e = std::getenv("FF7_PREPARE_THREADS");
    if (!e || !*e) return kPrepareThreadsDefault;
    char *end = nullptr;
    errno = 0;
    const long n = std::strtol(e, &end, 10);
    if (end == e || *end || errno != 0 || n < 1 || n > 4) {
        std::fprintf(stderr, "[mods] prepare: FF7_PREPARE_THREADS=%s is not 1..4: %d thread(s), the default\n", e,
                     kPrepareThreadsDefault);
        return kPrepareThreadsDefault;
    }
    std::fprintf(stderr, "[mods] prepare: FF7_PREPARE_THREADS=%ld: %ld thread(s)\n", n, n);
    return (int)n;
}

// FF7_PREPARE_RENAME (S1c Task 15, a measurement knob, mods.h): 1 (the default) each copy as .part, then renamed; 0
// straight to its final name. Read at each run; set, it is one line; not 0 or 1, the default, one line.
bool prepare_rename() {
    const char *e = std::getenv("FF7_PREPARE_RENAME");
    if (!e || !*e) return true;
    if (!std::strcmp(e, "1")) {
        std::fprintf(stderr, "[mods] prepare: FF7_PREPARE_RENAME=1: each file written as .part, then renamed (the default)\n");
        return true;
    }
    if (!std::strcmp(e, "0")) {
        std::fprintf(stderr, "[mods] prepare: FF7_PREPARE_RENAME=0: each file written straight to its name, no rename (a "
                             "measurement: a power loss mid-write can leave a truncated file)\n");
        return false;
    }
    std::fprintf(stderr, "[mods] prepare: FF7_PREPARE_RENAME=%s is not 0 or 1: .part, then renamed, the default\n", e);
    return true;
}

// FF7_PREPARE_PACE (S1c Task 16, a measurement knob, mods.h): 1 (the default) Prepare's file work paced (PaceGate:
// kPaceBurstMs on, kPacePauseMs off; the plan's and the workers' together); 0 not paced. Read at each run with a budget;
// said (one line either way) when the run is not the fast path.
bool prepare_pace(bool say) {
    const char *e = std::getenv("FF7_PREPARE_PACE");
    if (!e || !*e || !std::strcmp(e, "1")) {
        if (say)
            std::fprintf(stderr, "[mods] prepare: FF7_PREPARE_PACE=%s: file work paced, %d ms on, %d ms off, all threads "
                                 "together%s\n", e && *e ? e : "1", kPaceBurstMs, kPacePauseMs, e && *e ? "" : " (the default)");
        return true;
    }
    if (!std::strcmp(e, "0")) {
        if (say)
            std::fprintf(stderr, "[mods] prepare: FF7_PREPARE_PACE=0: file work not paced (a measurement: the console's "
                                 "other file users can stall)\n");
        return false;
    }
    if (say)
        std::fprintf(stderr, "[mods] prepare: FF7_PREPARE_PACE=%s is not 0 or 1: file work paced, %d ms on, %d ms off, the "
                             "default\n", e, kPaceBurstMs, kPacePauseMs);
    return true;
}

#if defined(__SWITCH__)
// BackgroundFsPriority (fs_priority.hpp) in Prepare: on the caller's thread (the launcher's pool job) for the rest of
// ff7_mods_prepare; on a worker thread for the worker's life.
void say_fs_priority() {   // the run's one line (the caller's)
    if (hosversionAtLeast(5, 0, 0)) {
        std::fprintf(stderr, "[mods] prepare: file priority: background\n");
    } else {
        const u32 v = hosversionGet();
        std::fprintf(stderr, "[mods] prepare: file priority: not set (fsSetPriority needs system 5.0.0 or later, this is "
                             "%u.%u.%u): normal\n", (unsigned)HOSVER_MAJOR(v), (unsigned)HOSVER_MINOR(v),
                     (unsigned)HOSVER_MICRO(v));
    }
}
#endif

// The merged queue (Task 12): the mods' lists walked as one, each step taking the next entry of the mod with the fewest
// stored bytes taken so far (ties: the earlier list, the profile's order). take(list, i) says whether entry i of that list
// was taken (false: over the budget: it does not count, and the walk goes on). Each list's own order is kept.
template <class Take>
void fair_walk(const std::vector<std::vector<const IroArchive::Entry *>> &lists, Take take) {
    std::vector<size_t> next(lists.size(), 0);
    std::vector<uint64_t> taken(lists.size(), 0);
    for (;;) {
        size_t best = lists.size();
        for (size_t i = 0; i < lists.size(); i++)
            if (next[i] < lists[i].size() && (best == lists.size() || taken[i] < taken[best])) best = i;
        if (best == lists.size()) return;
        const size_t at = next[best]++;
        if (take(best, at)) taken[best] += lists[best][at]->length;
    }
}

bool entry_compressed(const IroArchive::Entry &e) { return (e.flags & 0xFu) != 0; }
// Left to first use by its stored length alone: an LZMA entry may still be, by the unpacked size at its head.
bool too_big_stored(const IroArchive::Entry &e) {
    const uint32_t c = e.flags & 0xFu;
    return c == 1u ? e.length > kLzsTooBig : c != 0u && e.length > kTooBig;
}

// cond_active without the game's memory: true when no run-time condition of the folder applies to key, so the override
// is active whatever the game's state (and nothing below it can be served for that key)
bool always_active(const ConditionalFolder *cf, const std::string &key) {
    return !cf || cf->conditions.empty() || (!cf->conditions.count(key) && !cf->conditions.count(""));
}

// Whether a file's name (its path in a cache folder) is one FAT and exFAT cards refuse: one of "*<>?| or a control
// character, a dot or a space at the end of a part, or a part of over 255 letters (the file's own counts the .part it is
// written as). Asked only once a write failed, so a card that takes the name anyway gets the file.
bool card_refuses_name(const std::string &rel) {
    size_t letters = 0;
    for (size_t i = 0; i <= rel.size(); i++) {
        const unsigned char c = i < rel.size() ? (unsigned char)rel[i] : '/';
        if (c == '/') {
            if (letters > (i < rel.size() ? 255u : 250u) || (letters && (rel[i - 1] == '.' || rel[i - 1] == ' '))) return true;
            letters = 0;
            continue;
        }
        if (c < 0x20 || std::strchr("\"*<>?|", c)) return true;
        if ((c & 0xC0) != 0x80) letters += c >= 0xF0 ? 2 : 1;   // UTF-16 units, as the card counts them
    }
    return false;
}

// D6, the set: for each game path, its overrides in priority order up to and including the first one active whatever
// the game's state (a Conditional's run-time condition can make any of those above it the one served, nothing below
// it ever is); a path under flevel.lgp/ takes every override, since ff7_mods_redirect_nth falls back to lower mods'
// field files (#122); a path the redirect refuses (refused_locked) takes none. Each archive mod's entries once, in D6's order: compressed (LZS, LZMA) first, then by stored
// length, smallest first (ties: the archive's own order). Folder mods and patched copies (o.host) are files already.
// Entries read in place are not in it: *in_place (may be null) gets their number.
// Indexed like g.mods. Under g.lock; reads nothing from the card.
std::vector<std::vector<const IroArchive::Entry *>> prepare_plan_locked(unsigned *in_place) {
    if (in_place) *in_place = 0;
    std::vector<std::vector<const IroArchive::Entry *>> plan(g.mods.size());
    std::vector<std::set<const IroArchive::Entry *>> seen(g.mods.size());
    for (const auto &kv : g.map) {
        const std::string &key = kv.first;
        // a shader FFNx asks for as shaders/<name>: the key itself (a mod's root shaders/ folder), or <name> under the
        // watched shaders/ folder. Refused there: never served, never prepared.
        if (key.find("ffnx.") != std::string::npos && (refused_locked(key) || refused_locked("shaders/" + key))) continue;
        const bool every = key.compare(0, 11, "flevel.lgp/") == 0 || key.compare(0, 18, "direct/flevel.lgp/") == 0;
        for (const Override &o : kv.second) {
            const Mod &m = *g.mods[o.mod];
            if (m.iro && !o.host)
                if (const IroArchive::Entry *e = m.iro->find(o.file); e && seen[o.mod].insert(e).second) {
                    if (!m.reads_in_place(*e)) plan[o.mod].push_back(e);
                    else if (in_place) ++*in_place;
                }
            if (!every && always_active(o.cond, key)) break;
        }
    }
    for (auto &v : plan)
        std::sort(v.begin(), v.end(), [](const IroArchive::Entry *a, const IroArchive::Entry *b) {
            if (entry_compressed(*a) != entry_compressed(*b)) return entry_compressed(*a);
            if (a->length != b->length) return a->length < b->length;
            return a->offset < b->offset;
        });
    return plan;
}

// Tests (ff7_mods_test_free_bytes): the card's free space as ff7_mods_prepare sees it; null = the real one
long long (*g_free_probe)(const char *) = nullptr;

// Free bytes on the filesystem holding path, or -1 if it cannot be told.
int64_t free_bytes(const std::string &path) {
    if (g_free_probe) return g_free_probe(path.c_str());
#if defined(_WIN32)
    std::error_code ec;
    const std::filesystem::space_info si = std::filesystem::space(path, ec);
    return ec ? -1 : (int64_t)si.available;
#else
    struct statvfs sv;
    if (statvfs(path.c_str(), &sv) == 0 && sv.f_blocks != 0) return (int64_t)sv.f_bavail * (int64_t)sv.f_frsize;
#if defined(__SWITCH__)
    // statvfs on the SD card can fail or say 0 blocks (launcher M4b-R24): the card's own count, on fsdev's open session
    FsFileSystem *fs = fsdevGetDeviceFileSystem("sdmc");
    s64 b = 0;
    if (fs && R_SUCCEEDED(fsFsGetFreeSpace(fs, "/", &b)) && b > 0) return (int64_t)b;
#endif
    return -1;
#endif
}

// The first line of a small file (a stamp, a marker), or "" if it cannot be read.
std::string read_small(const std::string &path) {
    std::FILE *f = std::fopen(path.c_str(), "rb");
    if (!f) return std::string();
    char b[160];
    const size_t n = std::fread(b, 1, sizeof b, f);
    std::fclose(f);
    return std::string(b, n);
}

// FNV-1a, 64 bits: the plan's hash
struct Fnv {
    uint64_t h = 1469598103934665603ull;
    void add(const void *p, size_t n) { for (size_t i = 0; i < n; i++) h = (h ^ static_cast<const uint8_t *>(p)[i]) * 1099511628211ull; }
    void add(const std::string &s) { add(s.data(), s.size() + 1); }   // with its NUL: "ab","c" is not "a","bc"
    void add(uint64_t v) { add(&v, sizeof v); }
};

// ---- S1c Task 17: a mod cache folder's .ff7r-sizes, the unpacked sizes Prepare's plan read from its archive
// Q-S1c-8c (Switch 1): the plan took 39-40 s, most of it 16,474 LZMA heads in 10,314 reads, though only 3 of the 6 mods
// had changed. An archive's heads cannot change while its stamp holds, so the plan reads them once per copy of the
// archive and keeps them here; the next plan of that copy reads this one small file instead. Little-endian:
//   header, 32 bytes: "ff7rsize"; u32 the format version (kSizesVersion); u32 the entry count; u64 the FNV-1a hash of
//     the folder's stamp line (stamp_line: valid only for the copy of the archive that made it); u64 the FNV-1a hash of
//     the body;
//   body: per LZMA entry, in rising offset order, u64 its offset in the archive and u32 its unpacked size.
// Keyed by the entry's offset in the archive, not its index: the size is the 4 bytes at that offset, so the key names
// exactly what a head read would read (two entries at one offset would share their bytes, and so their size), whatever
// the order of the archive's directory. Only sizes read whole are kept (a head that could not be read is never written).
constexpr uint32_t kSizesVersion = 1;
constexpr size_t kSizesHeader = 32, kSizesRow = 12;
const char kSizesMagic[8] = { 'f', 'f', '7', 'r', 's', 'i', 'z', 'e' };

uint64_t sizes_stamp_hash(const std::string &stamp) {
    Fnv h;
    h.add(stamp);
    return h.h;
}
void put_le(std::string &d, uint64_t v, int n) { for (int i = 0; i < n; i++) d += (char)(uint8_t)(v >> (8 * i)); }
uint64_t get_le(const std::string &d, size_t at, int n) {
    uint64_t v = 0;
    for (int i = 0; i < n; i++) v |= (uint64_t)(uint8_t)d[at + i] << (8 * i);
    return v;
}

// A folder's .ff7r-sizes, each file operation one paced turn of the gate: "" with `out` filled (the file holds sizes of
// this copy of the archive), or why it cannot be used (out left empty).
std::string read_sizes(const std::string &folder, uint64_t stamp_hash, std::unordered_map<uint64_t, int64_t> &out,
                       PaceGate *gate) {
    out.clear();
    const std::string path = join(folder, kSizesName);
    std::FILE *f;
    int err;
    {
        PaceGate::Op op(gate);
        errno = 0;
        f = std::fopen(path.c_str(), "rb");
        err = errno;
    }
    if (!f) return err == ENOENT ? std::string("there is none yet") : "it cannot be opened: errno " + std::to_string(err);
    std::string d;
    std::vector<char> buf(64 * 1024);
    for (;;) {
        size_t n;
        {
            PaceGate::Op op(gate);
            n = std::fread(buf.data(), 1, buf.size(), f);
        }
        d.append(buf.data(), n);
        if (n < buf.size()) break;
    }
    const bool read_error = std::ferror(f) != 0;
    {
        PaceGate::Op op(gate);
        std::fclose(f);
    }
    if (read_error) return "it cannot be read";
    if (d.size() < kSizesHeader)
        return "it is short: " + std::to_string(d.size()) + " bytes, less than its " + std::to_string(kSizesHeader) + "-byte header";
    if (std::memcmp(d.data(), kSizesMagic, sizeof kSizesMagic) != 0) return "it is not a sizes file";
    const uint32_t version = (uint32_t)get_le(d, 8, 4), count = (uint32_t)get_le(d, 12, 4);
    if (version != kSizesVersion)
        return "it is format version " + std::to_string(version) + ", not " + std::to_string(kSizesVersion);
    if (get_le(d, 16, 8) != stamp_hash) return "it was made for another copy of the archive: its stamp hash differs";
    const uint64_t want = kSizesHeader + (uint64_t)count * kSizesRow;
    if (d.size() < want)
        return "it is short: " + std::to_string(d.size()) + " bytes, its " + std::to_string(count) + " entries need " +
               std::to_string(want);
    if (d.size() > want)
        return "its entry count, " + std::to_string(count) + ", does not match its length, " + std::to_string(d.size()) + " bytes";
    Fnv h;
    h.add(d.data() + kSizesHeader, d.size() - kSizesHeader);
    if (h.h != get_le(d, 24, 8)) return "its checksum does not match";
    out.reserve(count);
    for (size_t at = kSizesHeader; at < d.size(); at += kSizesRow) {
        const uint64_t size = get_le(d, at + 8, 4);
        if (size > 0x7FFFFFFFu) { out.clear(); return "it holds a size no head can have"; }
        out[get_le(d, at, 8)] = (int64_t)size;
    }
    return std::string();
}

// A folder's .ff7r-sizes written whole or not at all: as .part, then renamed (as the extraction does: a cut-off write
// leaves only the .part, never read), each file operation one paced turn of the gate; noted to the path index once
// there. `sizes`: offset -> unpacked size, each read whole (0 or more).
bool write_sizes(const std::string &folder, uint64_t stamp_hash, const std::map<uint64_t, int64_t> &sizes, PaceGate *gate) {
    std::string body;
    body.reserve(sizes.size() * kSizesRow);
    for (const auto &kv : sizes) { put_le(body, kv.first, 8); put_le(body, (uint64_t)kv.second, 4); }
    Fnv h;
    h.add(body.data(), body.size());
    std::string d(kSizesMagic, sizeof kSizesMagic);
    put_le(d, kSizesVersion, 4);
    put_le(d, sizes.size(), 4);
    put_le(d, stamp_hash, 8);
    put_le(d, h.h, 8);
    d += body;
    const std::string out = join(folder, kSizesName), tmp = join(folder, kSizesPartName);
    std::FILE *f;
    {
        PaceGate::Op op(gate);
        f = std::fopen(tmp.c_str(), "wb");
    }
    if (!f) return false;
    bool ok;
    {
        PaceGate::Op op(gate);
        ok = std::fwrite(d.data(), 1, d.size(), f) == d.size();
    }
    {
        PaceGate::Op op(gate);
        ok = ff7_fclose_written(f) == 0 && ok;
    }
    bool renamed = false;
    {
        PaceGate::Op op(gate);
        if (ok) {
            if (std::rename(tmp.c_str(), out.c_str()) == 0) {
                renamed = true;
            } else {                                       // Horizon and Windows will not rename over a file
                std::remove(out.c_str());
                renamed = std::rename(tmp.c_str(), out.c_str()) == 0;
            }
        }
        if (!renamed) std::remove(tmp.c_str());
    }
    if (!renamed) {
        if (ok) ff7_pathindex_note(out.c_str(), FF7PI_CHANGED);   // the old one may be gone now
        return false;
    }
    ff7_pathindex_note_moved(tmp.c_str(), out.c_str(), FF7PI_FILE);
    return true;
}

}  // namespace
}  // namespace ff7mods

using namespace ff7mods;

// AppWrapper Wrap.cs: mods lowest priority first; each mod's hext file names from its root,
// active Conditionals and active ModFolders; each name applied from every one of those
// folders that has it (Conditionals, ModFolders, root).
extern "C" void ff7_mods_hext(ff7_mods_hext_cb cb, void *ctx) {
    std::lock_guard<std::mutex> lk(g.lock);
    for (size_t i = g.mods.size(); i-- > 0;) {
        const Mod &m = *g.mods[i];
        std::vector<std::string> names, order;
        order.push_back("");
        for (const std::string &f : m.hext_folders) if (!f.empty()) order.push_back(f);
        const std::vector<HextFile> all = hext_all(m);
        std::map<std::string, std::vector<HextFile>> files;   // folder -> its hext files
        std::set<std::string> seen;
        for (const std::string &f : order) {
            auto it = files.find(f);
            if (it == files.end()) it = files.emplace(f, hext_files(m, f, all)).first;
            for (const HextFile &h : it->second) if (seen.insert(h.key).second) names.push_back(h.key);
        }
        for (const std::string &n : names)
            for (const std::string &f : m.hext_folders) {
                const std::vector<HextFile> &in = files[f];
                auto h = std::find_if(in.begin(), in.end(), [&](const HextFile &x) { return x.key == n; });
                std::string text;
                if (h == in.end() || !read_hext(m, *h, text)) continue;
                std::string label = (f.empty() ? std::string("hext/") : f + "/hext/") + n;
                cb(m.name.c_str(), label.c_str(), text.data(), (unsigned)text.size(), ctx);
            }
    }
    g_dirs.clear();
}

// ---- Animations with their own in-between frames (GitHub #63, #70) ----
// The game adds in-between frames to every field and battle animation itself at 60 and 120 FPS
// (ffnx_smooth_animation, tools/ffnx_edit_android.py): original frame k becomes frame k * m.
// "60 FPS" animation mods (60/30 FPS Gameplay, 60 FPS Animations for ChaOS, ...) ship the same
// animations with those frames already in: (n - 1) * m + 1 frames for n. On top of the game's
// own, every motion played at half speed (a quarter in battles) and the scripts' frame numbers
// pointed at the wrong poses: a scene replayed a fall and then waited for an animation end that
// never came (#70). A mod animation that is the file below it (the next mod's, else the game's
// own) with m in-between frames is left out, so the game's frames are added once, at any frame
// rate. Found by the files' frame counts, not by mod names.

// Reads `n` bytes at `off` of one file (false past its end).
using ByteReader = std::function<bool(uint64_t off, void *buf, size_t n)>;

// Frame counts of an animation file: a field animation (char/*.a: version 1, frames, bones) has
// one; a battle animation pack (battle/??da, magic/*.a0?: count, then per animation bones,
// frames, block size, block) one per animation. Empty if it is not one.
std::vector<uint32_t> anim_frame_counts(const ByteReader &rd, uint64_t size, bool field) {
    std::vector<uint32_t> out;
    if (field) {
        uint32_t h[3];
        if (size < 36 || !rd(0, h, sizeof h) || h[0] != 1 || h[2] > 256 || h[1] == 0 || h[1] > 100000) return out;
        out.push_back(h[1]);
        return out;
    }
    uint32_t cnt;
    if (size < 4 || !rd(0, &cnt, 4) || cnt == 0 || cnt > 1024) return out;
    uint64_t p = 4;
    for (uint32_t i = 0; i < cnt; i++) {
        uint32_t h[3];
        if (p + 12 > size || !rd(p, h, sizeof h) || h[0] > 256 || h[1] > 100000) return {};
        out.push_back(h[1]);
        p += 12 + (uint64_t)h[2];
    }
    if (p > size) return {};
    return out;
}

// m (2, 4 or 8) if `mod` is `below` with m in-between frames per original frame (each animation
// (n - 1) * m + 1 or n * m frames long, for most of them), else 0.
int interpolated_by(const std::vector<uint32_t> &mod, const std::vector<uint32_t> &below) {
    if (mod.empty() || mod.size() != below.size()) return 0;
    int votes[9] = {}, counted = 0;
    for (size_t i = 0; i < mod.size(); i++) {
        const int64_t a = mod[i], b = below[i];
        if (b < 2) continue;                       // one-frame poses say nothing
        counted++;
        int best = 0;
        int64_t best_err = 1 << 30;
        for (int m : { 2, 4, 8 }) {
            int64_t err = std::min(std::llabs(a - ((b - 1) * m + 1)), std::llabs(a - b * m));
            if (err < best_err) { best_err = err; best = m; }
        }
        if (best_err <= (b < 3 ? 0 : 1)) votes[best]++;
    }
    if (!counted) return 0;
    for (int m : { 2, 4, 8 }) if (votes[m] * 4 >= counted * 3) return m;
    return 0;
}

// One of the game's LGP archives (name table only; entries read in place).
struct Lgp {
    std::FILE *f = nullptr;
    std::unordered_map<std::string, uint32_t> at;   // lower-case name -> entry header offset
    ~Lgp() { if (f) std::fclose(f); }
    bool open(const std::string &path) {
        f = std::fopen(path.c_str(), "rb");
        if (!f) return false;
        uint8_t hdr[16];
        if (std::fread(hdr, 1, 16, f) != 16) return false;
        uint32_t n;
        std::memcpy(&n, hdr + 12, 4);
        if (n == 0 || n > 200000) return false;
        std::vector<uint8_t> tab((size_t)n * 27);
        if (std::fread(tab.data(), 1, tab.size(), f) != tab.size()) return false;
        for (uint32_t i = 0; i < n; i++) {
            const uint8_t *e = tab.data() + (size_t)i * 27;
            std::string name((const char *)e, strnlen((const char *)e, 20));
            uint32_t off;
            std::memcpy(&off, e + 20, 4);
            at.emplace(lower(name), off);
        }
        return true;
    }
    // A reader over entry `name` and its size, or false.
    bool entry(const std::string &name, ByteReader &rd, uint64_t &size) {
        auto it = at.find(name);
        if (!f || it == at.end()) return false;
        uint32_t len;
        if (std::fseek(f, (long)it->second + 20, SEEK_SET) != 0 || std::fread(&len, 1, 4, f) != 4) return false;
        const uint64_t base = (uint64_t)it->second + 24;
        std::FILE *fp = f;
        size = len;
        rd = [fp, base, len](uint64_t off, void *buf, size_t n) {
            return off + n <= len && std::fseek(fp, (long)(base + off), SEEK_SET) == 0 && std::fread(buf, 1, n, fp) == n;
        };
        return true;
    }
};

// The frame counts read before, kept in <files>/modanims.bin: the mods' thousands of animations
// were otherwise read again at every launch, a seek each, which takes long with the mods on an SD
// card (issue #76). Each file they come from (an archive, a game LGP, a folder mod's file) is known
// by its path, size and time; a changed file's counts are read anew.
// Only what was really read is kept, never the result of a read error.
struct AnimCache {
    static constexpr uint32_t kMagic = 0x31414637u;      // "7FA1": bump on a change of what is kept
    using Counts = std::unordered_map<std::string, std::vector<uint32_t>>;
    std::string path;
    std::unordered_map<std::string, Counts> files;       // file signature -> entry -> counts
    std::unordered_map<std::string, std::string> sigs;   // host path -> signature, this load
    std::set<std::string> used;
    size_t reads = 0;

    const std::string &sig(const std::string &p) {
        auto it = sigs.find(p);
        if (it != sigs.end()) return it->second;
        std::string v;
        struct stat st;
        if (stat(p.c_str(), &st) == 0) {
            unsigned long long size = (unsigned long long)st.st_size;
#if defined(_WIN32)
            struct _stati64 s64;                          // stat's size is 32-bit on Windows
            if (_stati64(p.c_str(), &s64) == 0) size = (unsigned long long)s64.st_size;
#endif
            v = p + "|" + std::to_string(size) + "|" + std::to_string((long long)st.st_mtime);
            used.insert(v);
        }
        return sigs.emplace(p, v).first->second;
    }
    const std::vector<uint32_t> *find(const std::string &s, const std::string &entry) const {
        auto f = files.find(s);
        if (f == files.end()) return nullptr;
        auto e = f->second.find(entry);
        return e == f->second.end() ? nullptr : &e->second;
    }
    void put(const std::string &s, const std::string &entry, const std::vector<uint32_t> &v) {
        reads++;
        if (!s.empty()) files[s][entry] = v;
    }
    void load(const std::string &p) {
        path = p;
        std::vector<uint8_t> d;
        std::FILE *f = std::fopen(p.c_str(), "rb");
        if (!f) return;
        std::vector<uint8_t> buf(65536);
        size_t n;
        while ((n = std::fread(buf.data(), 1, buf.size(), f)) > 0) d.insert(d.end(), buf.data(), buf.data() + n);
        std::fclose(f);
        // the last 4 bytes: a checksum, so a damaged file is made anew instead of believed
        if (d.size() < 12) return;
        uint32_t sum;
        std::memcpy(&sum, d.data() + d.size() - 4, 4);
        d.resize(d.size() - 4);
        if (checksum(d) != sum) return;
        size_t at = 0;
        bool ok = true;
        auto u32 = [&]() -> uint32_t {
            uint32_t v = 0;
            if (d.size() - at < 4) { ok = false; return 0; }
            std::memcpy(&v, d.data() + at, 4);
            at += 4;
            return v;
        };
        auto str = [&]() -> std::string {
            const uint32_t len = u32();
            if (!ok || d.size() - at < len) { ok = false; return std::string(); }
            std::string v((const char *)d.data() + at, len);
            at += len;
            return v;
        };
        if (u32() != kMagic) return;
        const uint32_t nf = u32();
        for (uint32_t i = 0; ok && i < nf; i++) {
            const std::string s = str();
            const uint32_t ne = u32();
            for (uint32_t k = 0; ok && k < ne; k++) {
                const std::string e = str();
                const uint32_t nc = u32();
                if (!ok || (d.size() - at) / 4 < nc) { ok = false; break; }
                std::vector<uint32_t> v(nc);
                if (nc) std::memcpy(v.data(), d.data() + at, (size_t)nc * 4);
                at += (size_t)nc * 4;
                files[s][e] = std::move(v);
            }
        }
        if (!ok) files.clear();
    }
    void save() {
        if (!reads) return;                               // nothing new
        // mods that are off for now keep theirs while the file is the same
        for (auto it = files.begin(); it != files.end();) {
            const std::string s = it->first;
            size_t b = s.rfind('|');
            b = b == std::string::npos || b == 0 ? std::string::npos : s.rfind('|', b - 1);
            const bool keep = used.count(s) || (b != std::string::npos && sig(s.substr(0, b)) == s);
            it = keep ? std::next(it) : files.erase(it);
        }
        std::vector<uint8_t> d;
        auto u32 = [&](uint32_t v) {
            uint8_t w[4];
            std::memcpy(w, &v, 4);
            d.insert(d.end(), w, w + 4);
        };
        auto str = [&](const std::string &v) { u32((uint32_t)v.size()); d.insert(d.end(), v.begin(), v.end()); };
        u32(kMagic);
        u32((uint32_t)files.size());
        for (const auto &f : files) {
            str(f.first);
            u32((uint32_t)f.second.size());
            for (const auto &e : f.second) {
                str(e.first);
                u32((uint32_t)e.second.size());
                for (uint32_t c : e.second) u32(c);
            }
        }
        u32(checksum(d));
        // the launcher and the game may both be loading: each writes its own file, then renames
#if defined(_WIN32)
        const std::string tmp = path + ".part";
#else
        const std::string tmp = path + "." + std::to_string((long)getpid()) + ".part";
#endif
        std::FILE *f = std::fopen(tmp.c_str(), "wb");
        if (!f) return;
        bool ok = std::fwrite(d.data(), 1, d.size(), f) == d.size();
        ok = ff7_fclose_written(f) == 0 && ok;
#if defined(_WIN32)
        if (ok) std::remove(path.c_str());
        if (!ok || std::rename(tmp.c_str(), path.c_str()) != 0) std::remove(tmp.c_str());
#else
        // (rename over an existing file fails on Horizon: ff7_rename_replace is rename() everywhere else)
        if (!ok || ff7_rename_replace(tmp.c_str(), path.c_str()) != 0) std::remove(tmp.c_str());
#endif
    }
    static uint32_t checksum(const std::vector<uint8_t> &d) {
        uint32_t h = 2166136261u;
        for (uint8_t c : d) h = (h ^ c) * 16777619u;
        return h;
    }
};

// Frame counts through a reader; `ok` false when a read inside the file failed.
std::vector<uint32_t> checked_counts(const ByteReader &rd, uint64_t size, bool field, bool &ok) {
    ok = true;
    return anim_frame_counts([&](uint64_t off, void *buf, size_t n) {
        if (rd(off, buf, n)) return true;
        ok = false;
        return false;
    }, size, field);
}

// Frame counts of one override (an archive entry read in place, or a folder mod's file).
std::vector<uint32_t> override_frames(const Override &o, bool field, AnimCache &ac) {
    const Mod &m = *g.mods[o.mod];
    const std::string sig = ac.sig(m.iro ? m.path : o.file), key = m.iro ? o.file : std::string();
    if (const std::vector<uint32_t> *c = ac.find(sig, key)) return *c;
    std::vector<uint32_t> r;
    bool ok = true;
    if (m.iro) {
        const IroArchive::Entry *e = m.iro->find(o.file);
        if (!e) return {};
        if ((e->flags & 0xFu) == 0) {
            const IroArchive *iro = m.iro.get();
            r = checked_counts([iro, e](uint64_t off, void *buf, size_t n) { return iro->read_stored(*e, off, buf, n); },
                               e->length, field, ok);
        } else {
            std::vector<uint8_t> d;                      // compressed: unpacked whole
            if (!m.iro->read(o.file, d)) return {};
            r = checked_counts([&d](uint64_t off, void *buf, size_t n) {
                if (off + n > d.size()) return false;
                std::memcpy(buf, d.data() + off, n);
                return true;
            }, d.size(), field, ok);
        }
    } else {
        std::FILE *f = std::fopen(o.file.c_str(), "rb");
        if (!f) return {};
        std::fseek(f, 0, SEEK_END);
        const long size = std::ftell(f);
        if (size > 0)
            r = checked_counts([f](uint64_t off, void *buf, size_t n) {
                return std::fseek(f, (long)off, SEEK_SET) == 0 && std::fread(buf, 1, n, f) == n;
            }, (uint64_t)size, field, ok);
        std::fclose(f);
    }
    if (ok) ac.put(sig, key, r);
    return r;
}

// ---- The field before Bizarro Sephiroth with a mod's scripts (GitHub #115) ----
// A mod's field script (flevel.lgp/<field>.chunk.1) replaces the whole script section. lastmap's
// "disp" entity starts the field with background layers 3 and 4 on; layer 3 is 187 half-transparent
// tiles that show as grey blocks. The 2026 Steam release has the scene's first request switch them
// off and layer 5 (state 1) on; mods made from the older PC release (Enhanced Stock UI, New Threat)
// lack that request. In such a copy disp's first script now starts with the same layers the 2026
// scene shows: "on 3" and "on 4" become "on 5, state 1" (same length). Everything else in the mod's
// script is kept, New Threat's own scenes and characters too. Nothing else in the field turns
// layers 3 or 4 on.
// (Upstream b8df688 (2.0.36), these three functions unedited. The fork's adaptation is the call in
// ff7_mods_load: upstream passes 2.0.29's files = join(base, ".."); the fork builds no ".." path, so
// it passes sibling(base, ""), the same folder. 6218a39's drop_outdated_field_scripts, which this
// replaced upstream, was never taken.)

// Every byte of one override.
bool read_override(const Override &o, std::vector<uint8_t> &out) {
    const Mod &m = *g.mods[o.mod];
    out.clear();
    if (m.iro && !o.host) return m.iro->read(o.file, out);
    std::FILE *f = std::fopen(o.file.c_str(), "rb");
    if (!f) return false;
    uint8_t b[16384];
    size_t n;
    while ((n = std::fread(b, 1, sizeof b, f)) > 0) out.insert(out.end(), b, b + n);
    const bool ok = !std::ferror(f);
    std::fclose(f);
    return ok;
}

// Number of layer switches changed in a lastmap script section; 0 = not a copy that needs it.
int patch_lastmap_script(std::vector<uint8_t> &s) {
    if (s.size() < 32) return 0;
    const size_t ne = s[2], nakao = s[6] | s[7] << 8, tab = 32 + 8 * ne + 4 * nakao;
    if (tab + 64 * ne > s.size()) return 0;
    for (size_t e = 0; e < ne; e++) {
        if (std::strncmp((const char *)&s[32 + 8 * e], "disp", 8) != 0) continue;
        const size_t start = s[tab + 64 * e] | s[tab + 64 * e + 1] << 8;
        std::vector<size_t> on;
        // only BGCLR (E4), BGON (E0) and BGOFF (E1) up to the RET: anything else is not this script
        for (size_t i = start; i < s.size();) {
            if (s[i] == 0x00) {
                for (size_t at : on) { s[at + 2] = 5; s[at + 3] = 1; }
                return (int)on.size();
            }
            const size_t len = s[i] == 0xE4 ? 3 : s[i] == 0xE0 || s[i] == 0xE1 ? 4 : 0;
            if (len == 0 || i + len > s.size()) return 0;
            if (s[i] == 0xE0 && s[i + 1] == 0 && (s[i + 2] == 3 || s[i + 2] == 4) && s[i + 3] == 0) on.push_back(i);
            i += len;
        }
        return 0;
    }
    return 0;
}

// The patched copies go to <files>/modfix, not the mod cache: its size limit could delete them.
void fix_lastmap_scripts(const std::string &files) {
    for (const char *key : { "flevel.lgp/lastmap.chunk.1", "direct/flevel.lgp/lastmap.chunk.1" }) {
        auto it = g.map.find(key);
        if (it == g.map.end()) continue;
        for (size_t i = 0; i < it->second.size(); i++) {
            Override &o = it->second[i];
            std::vector<uint8_t> d;
            if (!read_override(o, d)) continue;
            const int n = patch_lastmap_script(d);
            if (n == 0) continue;
            const std::string dir = join(files, "modfix");
            const std::string out = join(dir, std::string(key[0] == 'd' ? "d" : "f") + std::to_string(i) + "-lastmap.chunk.1"), tmp = out + ".part";
            mkdirs(dir);
            std::FILE *f = std::fopen(tmp.c_str(), "wb");
            bool ok = f && std::fwrite(d.data(), 1, d.size(), f) == d.size();
            if (f) ok = ff7_fclose_written(f) == 0 && ok;
            if (ok && std::rename(tmp.c_str(), out.c_str()) != 0) {   // Windows will not rename over a file
                std::remove(out.c_str());
                ok = std::rename(tmp.c_str(), out.c_str()) == 0;
            }
            if (!ok) {
                std::remove(tmp.c_str());
                std::fprintf(stderr, "[mods] %s: cannot write %s\n", g.mods[o.mod]->name.c_str(), out.c_str());
                continue;
            }
            o.file = out;
            o.host = true;
            std::fprintf(stderr, "[mods] %s: field script lastmap: %d background layer(s) off at the start, as in this release of the game\n",
                         g.mods[o.mod]->name.c_str(), n);
        }
    }
}

// Leave out every mod animation that is the file below it with in-between frames (see above).
// `game`: the game folder (data/field/char.lgp, data/battle/battle.lgp, data/battle/magic.lgp).
void drop_interpolated_animations(const std::string &game, const std::string &cache_file) {
    AnimCache ac;
    ac.load(cache_file);
    // the game's archives, opened only for counts not known yet
    struct GameLgp { std::string path; Lgp lgp; bool tried = false, have = false; };
    GameLgp chr, btl, mag;
    chr.path = join(game, "data/field/char.lgp");
    btl.path = join(game, "data/battle/battle.lgp");
    mag.path = join(game, "data/battle/magic.lgp");
    struct Anim { std::string key, name; GameLgp *lgp; bool field; };
    std::vector<Anim> anims;
    std::map<int, std::pair<int, int>> dropped;          // mod -> (files, m)
    for (const auto &kv : g.map) {
        std::string k = kv.first;
        if (k.compare(0, 7, "direct/") == 0) k = k.substr(7);
        size_t slash = k.find('/');
        if (slash == std::string::npos || k.find('/', slash + 1) != std::string::npos) continue;
        const std::string dir = k.substr(0, slash), name = k.substr(slash + 1);
        GameLgp *lgp = nullptr;
        bool field = false;
        if (dir == "char" && name.size() > 2 && name.compare(name.size() - 2, 2, ".a") == 0) { lgp = &chr; field = true; }
        else if (dir == "battle" && name.size() == 4 && name.compare(2, 2, "da") == 0) lgp = &btl;
        else if (dir == "magic" && name.size() > 4 && name.compare(name.size() - 4, 3, ".a0") == 0) lgp = &mag;
        else continue;
        anims.push_back({ kv.first, name, lgp, field });
    }
    // What is not known yet is read in the archives' own order, not the map's: an SD card reads a
    // run of small pieces far faster than the same ones scattered over gigabytes.
    {
        struct Entry { int mod; uint64_t off; const Override *o; bool field; };
        std::vector<Entry> in_order;
        for (const Anim &a : anims)
            for (const Override &o : g.map[a.key]) {
                const Mod &m = *g.mods[o.mod];
                const IroArchive::Entry *e = m.iro ? m.iro->find(o.file) : nullptr;
                if (e) in_order.push_back({ o.mod, e->offset, &o, a.field });
            }
        std::sort(in_order.begin(), in_order.end(), [](const Entry &a, const Entry &b) { return a.mod != b.mod ? a.mod < b.mod : a.off < b.off; });
        for (const Entry &u : in_order) override_frames(*u.o, u.field, ac);
    }
    for (const Anim &a : anims) {
        const std::string &name = a.name;
        const bool field = a.field;
        GameLgp *lgp = a.lgp;
        std::vector<Override> &chain = g.map[a.key];
        std::vector<uint32_t> base;
        bool base_read = false;
        // bottom up, so a file is compared with what is really below it once the others are out
        for (size_t i = chain.size(); i-- > 0;) {
            std::vector<uint32_t> mine = override_frames(chain[i], field, ac);
            if (mine.empty()) continue;
            int m = 0;
            if (i + 1 < chain.size()) m = interpolated_by(mine, override_frames(chain[i + 1], field, ac));
            if (!m) {
                if (!base_read) {
                    const std::string sig = ac.sig(lgp->path);
                    if (const std::vector<uint32_t> *c = ac.find(sig, name)) base = *c;
                    else {
                        if (!lgp->tried) { lgp->tried = true; lgp->have = lgp->lgp.open(lgp->path); }
                        ByteReader rd;
                        uint64_t size = 0;
                        bool ok = lgp->have;
                        if (ok && lgp->lgp.at.count(name)) {
                            if (lgp->lgp.entry(name, rd, size)) base = checked_counts(rd, size, field, ok);
                            else ok = false;
                        }
                        if (ok) ac.put(sig, name, base);
                    }
                    base_read = true;
                }
                m = interpolated_by(mine, base);
            }
            if (!m) continue;
            auto &d = dropped[chain[i].mod];
            d.first++;
            d.second = std::max(d.second, m);
            chain.erase(chain.begin() + (long)i);
        }
    }
    ac.save();
    if (!anims.empty())
        std::fprintf(stderr, "[mods] %zu mod animation(s), %zu frame count(s) read from the files\n", anims.size(), ac.reads);
    for (auto it = g.map.begin(); it != g.map.end();) it = it->second.empty() ? g.map.erase(it) : std::next(it);
    for (const auto &d : dropped)
        std::fprintf(stderr, "[mods] %s: %d animation(s) with their own in-between frames (x%d) left out; the game adds them itself at every frame rate\n",
                     g.mods[d.first]->name.c_str(), d.second.first, d.second.second);
}

extern "C" int ff7_mods_load(const char *profile_path, const char *cache_dir) {
    const auto t_begin = std::chrono::steady_clock::now();
    std::lock_guard<std::mutex> lk(g.lock);
    g_dirs.clear();
    iro_device_clear();   // before the archives go: nothing here holds their files open after an unload
    g.mods.clear();
    g.map.clear();
    g.order_moves.clear();
    g.setting_changes.clear();
    g.said_writes.clear();
    g.vars = RuntimeVars();
    g.cache = cache_dir ? cache_dir : "";
    g_cache_stats = g_cache_indexed = 0;
    if (!profile_path || !is_file(profile_path)) return 0;
    pugi::xml_document doc;
    if (!doc.load_file(profile_path)) { std::fprintf(stderr, "[mods] cannot parse %s\n", profile_path); return -1; }
    pugi::xml_node prof = doc.child("Profile");
    if (const char *lang = prof.attribute("Language").value(); lang && *lang) g.language = lower(lang);
    std::string base = profile_path;
    for (char &c : base) if (c == '\\') c = '/';
    base = base.find('/') == std::string::npos ? std::string(".") : base.substr(0, base.rfind('/'));

    g.files = sibling(base, "");

    // 7th Heaven's variable aliases (Time, FieldID, ...), next to the profile.
    if (std::FILE *vf = std::fopen(join(base, "7thHeaven.var").c_str(), "rb")) {
        std::string text;
        char vb[4096];
        size_t r;
        while ((r = std::fread(vb, 1, sizeof vb, vf)) > 0) text.append(vb, r);
        std::fclose(vf);
        g.vars.load_aliases(text);
    }

    // FFNx's settings for "ffnx_<key> = N" conditions (Profile.cs IsConfigActive reads
    // Sys.FFNxConfig): <files>/game/FFNx.toml, next to the mods folder. Integer values only, as
    // there (int.Parse). Tsunamods' widescreen battle layouts are chosen on ffnx_aspect_ratio = 2.
    OptionValues ffnx;
    auto trim = [](std::string s) {
        size_t a = s.find_first_not_of(" \t\r\n\""), b = s.find_last_not_of(" \t\r\n\"");
        return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
    };
    if (std::FILE *tf = std::fopen(sibling(base, "game/FFNx.toml").c_str(), "rb")) {
        char line[512];
        while (std::fgets(line, sizeof line, tf)) {
            std::string l = line;
            size_t eq = l.find('=');
            if (l.empty() || l[0] == '#' || l[0] == '[' || eq == std::string::npos) continue;
            std::string key = lower(trim(l.substr(0, eq))), val = trim(l.substr(eq + 1));
            size_t hash = val.find('#');
            if (hash != std::string::npos) val = trim(val.substr(0, hash));
            char *end = nullptr;
            long v = std::strtol(val.c_str(), &end, 10);
            if (key.empty() || val.empty() || *end) continue;
            ffnx["ffnx_" + key] = (int)v;
        }
        std::fclose(tf);
    }

    struct Pending { std::unique_ptr<Mod> mod; OptionValues chosen; long long open_ms; };
    auto since_ms = [](std::chrono::steady_clock::time_point t) {
        return (long long)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t).count();
    };
    std::vector<Pending> pending;
    std::set<std::string> keep;              // cache folders of the profile's mods, on or off
    for (pugi::xml_node mn : prof.children("Mod")) {
        std::string p = mn.attribute("Path").value();
        for (char &c : p) if (c == '\\') c = '/';
        if (p.empty()) continue;
        keep.insert(cache_name(p.substr(p.rfind('/') + 1)));
        // The launcher keeps disabled mods in the profile (their order and options survive).
        if (pugi::xml_attribute en = mn.attribute("Enabled"); en && !en.as_bool(true)) continue;
        // absolute: "/...", a drive ("C:..."), or a device path ("sdmc:/..."): never joined to the profile's folder
        if (p[0] != '/' && !(p.size() > 1 && p[1] == ':') && !ff7_paths_device_prefix(p.c_str())) p = join(base, p);
        auto m = std::make_unique<Mod>();
        m->path = p;
        m->name = p.substr(p.rfind('/') + 1);
        if (struct stat pst; stat(p.c_str(), &pst) == 0) { m->mtime = (int64_t)pst.st_mtime; m->size = (int64_t)pst.st_size; }
        else m->mtime = -1;
        const auto t_open = std::chrono::steady_clock::now();
        if (lower(p).size() > 4 && lower(p).compare(p.size() - 4, 4, ".iro") == 0) {
            m->iro = std::make_unique<IroArchive>();
            if (!m->iro->open(p)) { std::fprintf(stderr, "[mods] skipped %s: %s\n", p.c_str(), m->iro->error().c_str()); continue; }
            leave_out(*m);
        } else if (!is_dir(p)) {
            std::fprintf(stderr, "[mods] skipped %s: not found\n", p.c_str());
            continue;
        }
        std::string err;
        if (!load_modinfo(*m, err)) { std::fprintf(stderr, "[mods] skipped %s: %s\n", p.c_str(), err.c_str()); continue; }
        OptionValues chosen;
        for (pugi::xml_node o : mn.children("Option")) chosen[lower(o.attribute("ID").value())] = o.attribute("Value").as_int();
        pending.push_back({ std::move(m), std::move(chosen), since_ms(t_open) });
    }

    // The mods' <OrderConstraints>, as 7th Heaven's auto-sort applies them (MyModsViewModel
    // AutoSortBasedOnCategory: each mod in turn moved below its After mods, then above its Before
    // mods). 7th Heaven also refuses to start with such an order unless the player insists; here
    // the order is fixed and logged. Finishing Touch declares Before Enhanced Stock UI: below it,
    // ESUI's battle hext overwrote one byte of FT's rewritten call at 0x6DD49F and every battle
    // crashed (issue #12).
    auto find_id = [&](const std::string &id) {
        for (size_t k = 0; k < pending.size(); k++) if (lower(pending[k].mod->info.id) == id) return (int)k;
        return -1;
    };
    std::vector<Mod *> by_turn;
    for (const Pending &pm : pending) by_turn.push_back(pm.mod.get());
    for (Mod *who : by_turn) {
        auto move = [&](const std::string &other, bool after) {
            int o = find_id(other), me = -1;
            for (size_t k = 0; k < pending.size(); k++) if (pending[k].mod.get() == who) me = (int)k;
            if (o < 0 || o == me || (after ? o < me : o > me)) return;
            Pending pm = std::move(pending[me]);
            pending.erase(pending.begin() + me);
            int to = find_id(other);                         // its place after the removal
            pending.insert(pending.begin() + (after ? to + 1 : to), std::move(pm));
            const Mod *o2 = pending[after ? to : to + 1].mod.get();
            g.order_moves.push_back({ who, o2, after });
            std::fprintf(stderr, "[mods] %s moved %s %s (its mod.xml load order)\n", who->name.c_str(),
                         after ? "below" : "above", o2->name.c_str());
        };
        for (const std::string &id : who->info.order_after) move(id, true);
        for (const std::string &id : who->info.order_before) move(id, false);
    }

    // The mods' <Compatibility><Setting>s, as 7th Heaven applies them at launch (GetConstraints
    // with the options as chosen, then Constraint.Verify on each): the other mod's option is set to
    // the Require, or off a Forbid value. Finishing Touch's theme sets a dozen of Enhanced Stock
    // UI's (its battle view, battle boxes, ...); without them both mods drew their own battle
    // layout, names over the HP numbers.
    // 7th Heaven writes each change into the profile, so over launches the values settle (Finishing
    // Touch's theme off sets its own battle view to Theme Off, and from then on its "battle view 11"
    // rules no longer apply). The profile is not written here, so the same is reached in passes:
    // each pass applies, to the options as chosen, the rules that the previous pass's values call for.
    {
        struct Need { std::vector<int> require; std::vector<int> forbid; };
        std::vector<OptionValues> orig, vals;
        for (const Pending &pm : pending) orig.push_back(pm.chosen);
        vals = orig;
        for (int pass = 0; pass < 8; pass++) {
            const bool last = pass == 7;
            std::map<std::pair<int, std::string>, Need> needs;
            for (size_t a = 0; a < pending.size(); a++) {
                const ModInfo &info = pending[a].mod->info;
                const OptionValues mine = info.values(vals[a]);
                for (const ModInfo::CompatSetting &cs : info.compat_settings) {
                    if (!cs.my_id.empty()) {
                        auto it = mine.find(cs.my_id);
                        if (it == mine.end() || it->second != cs.my_value) continue;
                    }
                    int b = find_id(cs.mod_id);
                    if (b < 0) continue;
                    Need &n = needs[{ b, cs.their_id }];
                    if (cs.has_require) n.require.push_back(cs.require);
                    n.forbid.insert(n.forbid.end(), cs.forbid.begin(), cs.forbid.end());
                }
            }
            std::vector<OptionValues> next = orig;
            for (const auto &kv : needs) {
                const int ti = kv.first.first;
                const ModInfo &tinfo = pending[ti].mod->info;
                const ConfigOption *opt = nullptr;
                for (const ConfigOption &o : tinfo.options) if (lower(o.id) == kv.first.second) opt = &o;
                if (!opt) continue;                                  // 7th Heaven: the option no longer exists
                std::vector<std::pair<int, std::string>> allowed = opt->values;
                if (allowed.empty()) allowed = { { 0, "Off" }, { 1, "On" } };
                const Need &n = kv.second;
                auto forbidden = [&](int v) { return std::find(n.forbid.begin(), n.forbid.end(), v) != n.forbid.end(); };
                const int cur = tinfo.values(next[ti])[kv.first.second];
                int want = cur;
                bool clash = false;
                if (!n.require.empty()) {
                    want = n.require[0];
                    for (int r : n.require) clash |= (r != want);
                    clash |= forbidden(want);
                    bool exists = false;
                    for (const auto &v : allowed) exists |= (v.first == want);
                    clash |= !exists;
                } else if (forbidden(cur)) {
                    clash = true;
                    for (const auto &v : allowed) if (!forbidden(v.first)) { want = v.first; clash = false; break; }
                }
                if (clash) {     // 7th Heaven refuses to start; here the option stays as chosen
                    if (last) std::fprintf(stderr, "[mods] %s: option %s: the other mods ask for values that clash, left as chosen\n",
                                           pending[ti].mod->name.c_str(), opt->id.c_str());
                    continue;
                }
                next[ti][kv.first.second] = want;
            }
            if (next == vals) break;
            vals = std::move(next);
        }
        // what changed against the options as chosen
        for (size_t i = 0; i < pending.size(); i++) {
            const ModInfo &info = pending[i].mod->info;
            const OptionValues before = info.values(orig[i]), after = info.values(vals[i]);
            for (const ConfigOption &o : info.options) {
                const std::string id = lower(o.id);
                auto bi = before.find(id), ai = after.find(id);
                if (bi == before.end() || ai == after.end() || bi->second == ai->second) continue;
                std::string vname = std::to_string(ai->second);
                for (const auto &v : o.values) if (v.first == ai->second && !v.second.empty()) vname = v.second;
                g.setting_changes.push_back({ pending[i].mod.get(), o.name.empty() ? o.id : o.name, vname });
                std::fprintf(stderr, "[mods] %s: option %s set to %s (another mod's compatibility settings)\n",
                             pending[i].mod->name.c_str(), o.id.c_str(), vname.c_str());
            }
            pending[i].chosen = vals[i];
        }
    }

    // The frame rate is the launcher's (Settings > Frame rate; it ignores the mods' ff7_fps_limiter,
    // GitHub #63, #70). A mod that picks ff7_fps_limiter with one of its own options (60/30 FPS
    // Gameplay's FPS Mode: 1 original, 2 30 FPS battles, 3 60 FPS) gets that option set to match,
    // so the folders and flags it ties to a frame rate are the ones for the frame rate the game runs
    // at: the same value, else the highest below it (120 FPS takes the 60 FPS choice).
    if (auto lim = ffnx.find("ffnx_ff7_fps_limiter"); lim != ffnx.end()) {
        for (Pending &pm : pending) {
            const ModInfo &info = pm.mod->info;
            std::string opt;
            int pick = 0, pick_lim = -1;
            for (size_t i = 0; i < info.ffnx_config.size() && i < info.ffnx_config_when.size(); i++) {
                if (lower(info.ffnx_config[i].first) != "ff7_fps_limiter" || info.ffnx_config_when[i].size() != 1) continue;
                const auto &w = info.ffnx_config_when[i][0];
                char *e1 = nullptr, *e2 = nullptr;
                const long l = std::strtol(info.ffnx_config[i].second.c_str(), &e1, 10);
                const long v = std::strtol(w.second.c_str(), &e2, 10);
                if (*e1 || *e2 || w.second.empty() || (!opt.empty() && opt != w.first)) continue;
                opt = w.first;
                if (l <= lim->second && l > pick_lim) { pick_lim = (int)l; pick = (int)v; }
            }
            if (pick_lim < 0) continue;
            const OptionValues now = info.values(pm.chosen);
            auto cur = now.find(opt);
            if (cur != now.end() && cur->second == pick) continue;
            pm.chosen[opt] = pick;
            std::fprintf(stderr, "[mods] %s: option %s set to %d to match the frame rate in Settings (ff7_fps_limiter %d)\n",
                         pm.mod->name.c_str(), opt.c_str(), pick, lim->second);
        }
    }

    {   // the folders add_folder will list below
        std::vector<std::string> dirs;
        for (const Pending &pm : pending) {
            const Mod &mod = *pm.mod;
            if (mod.iro) continue;
            OptionValues opts = mod.info.values(pm.chosen);
            for (const auto &kv : ffnx) opts.emplace(kv.first, kv.second);
            auto want = [&](const std::string &folder) {
                std::string dir = norm_key(folder).empty() ? mod.path : resolve_ci(mod.path, folder);
                if (!dir.empty()) dirs.push_back(std::move(dir));
            };
            for (const ConditionalFolder &c : mod.info.conditionals)
                if (is_active(c.active_when.get(), opts, g.language)) want(c.folder);
            for (const ModFolder &f : mod.info.mod_folders)
                if (is_active(f.active_when.get(), opts, g.language)) want(f.folder);
            if (mod.info.conditionals.empty() && mod.info.mod_folders.empty()) want("");
        }
        const auto t_ahead = std::chrono::steady_clock::now();
        const size_t before = g_dirs.size();
        read_dirs_ahead(std::move(dirs));
        if (g_dirs.size() > before)
            std::fprintf(stderr, "[mods] %zu folder(s) of unpacked mods listed in %lld ms\n", g_dirs.size() - before, since_ms(t_ahead));
    }

    for (Pending &pm : pending) {
        OptionValues opts = pm.mod->info.values(pm.chosen);
        for (const auto &kv : ffnx) opts.emplace(kv.first, kv.second);   // a mod's own option wins
        int mi = (int)g.mods.size();
        const auto t_mod = std::chrono::steady_clock::now();
        g.mods.push_back(std::move(pm.mod));
        Mod &mod = *g.mods[mi];
        mod.cache_dir = cache_name(mod.name);
        for (int k = 0; k < mi; k++)                 // two mods of the same name (other folders)
            if (g.mods[k]->cache_dir == mod.cache_dir) { mod.cache_dir += "_" + std::to_string(mi); keep.insert(mod.cache_dir); break; }
        for (const auto &v : mod.info.variables) g.vars.add_alias(v.first, v.second);
        // AppCore Profile.GetRuntime: active Conditionals and ModFolders; the mod root only
        // when it has neither (Wrap.cs). Conditionals come first, as there.
        int folders = 0;
        auto outside = [&](const std::string &folder) {   // never read from the card beside the mod
            if (!climbs_out(folder)) return false;
            std::fprintf(stderr, "[mods] %s: mod.xml's folder %s is outside the mod: left out\n", mod.name.c_str(), folder.c_str());
            return true;
        };
        for (const ConditionalFolder &c : mod.info.conditionals) {
            if (!is_active(c.active_when.get(), opts, g.language) || outside(c.folder)) continue;
            add_folder(mi, c.folder, &c);   // its run-time conditions are checked at each open
            mod.hext_folders.push_back(c.folder);
            folders++;
        }
        for (const ModFolder &f : mod.info.mod_folders) {
            if (!is_active(f.active_when.get(), opts, g.language) || outside(f.folder)) continue;
            add_folder(mi, f.folder);
            mod.hext_folders.push_back(f.folder);
            folders++;
        }
        if (mod.info.conditionals.empty() && mod.info.mod_folders.empty()) add_folder(mi, "");
        mod.hext_folders.push_back("");
        for (const std::string &w : mod.info.windows_code)
            std::fprintf(stderr, "[mods] %s: %s -- Windows code, not supported on Android\n", mod.name.c_str(), w.c_str());
        std::fprintf(stderr, "[mods] %s \"%s\" %s: %d active folder(s) (%lld + %lld ms)\n", mod.name.c_str(), mod.info.name.c_str(),
                     mod.info.version.c_str(), folders, pm.open_ms, since_ms(t_mod));
    }
    // The mod.xml at a mod's root is metadata, never a game file.
    g.map.erase("mod.xml");
    std::set<int> shadow_mods;   // GitHub #96 (refused_locked): said once per mod and load, in the profile's order
    for (const auto &kv : g.map)   // in shaders/, or at a mod's root (served as shaders/<name> were it not refused)
        if (kv.first.compare(0, 26, "shaders/ffnx.field.shadow.") == 0 || kv.first.compare(0, 18, "ffnx.field.shadow.") == 0)
            for (const Override &o : kv.second) shadow_mods.insert(o.mod);
    for (int mi : shadow_mods)
        std::fprintf(stderr, "[mods] %s: its shaders/FFNx.field.shadow.* are not used: FFNx's own stay (they keep a shadow off the "
                             "floors below)\n", g.mods[mi]->name.c_str());
    const auto t_listed = std::chrono::steady_clock::now();
    {
        const std::string game_dir = sibling(base, "game"), anim_cache = sibling(base, "modanims.bin");
        if (!game_dir.empty() && !anim_cache.empty()) drop_interpolated_animations(game_dir, anim_cache);
        // #115 (upstream b8df688): <files> is the mods folder's parent, named without ".." (sibling(), as game/ above)
        if (const std::string files = sibling(base, ""); !files.empty()) fix_lastmap_scripts(files);
    }
    const auto t_end = std::chrono::steady_clock::now();
    auto ms = [](auto d) { return (long long)std::chrono::duration_cast<std::chrono::milliseconds>(d).count(); };
    std::fprintf(stderr, "[mods] %zu mod(s), %zu game paths replaced (file lists %lld ms, animations %lld ms)\n",
                 g.mods.size(), g.map.size(), ms(t_listed - t_begin), ms(t_end - t_listed));
    // The archives' cache folders: stamped, and the trusted ones listed into the path index. The game's mod cache only:
    // the launcher's own (cache/modfiles, index off) and the tools' never use the stamps, and a stamp read per archive
    // per call there would be card time for nothing. Not tied to FF7_PATH_INDEX: an index-off run still stamps the
    // folders it makes, so a later run with the index on can trust them.
    // Read in place, in the game's mod cache only too: the launcher keeps the paths of its menu files over later loads.
    if (is_game_cache(g.cache)) {
        bring_saves_back();   // before anything below trusts, renews or empties a folder
        start_in_place();
        int archives = 0, trusted = 0, made = 0;
        for (const auto &mp : g.mods)
            if (mp->iro) {
                const int t = trust_cache_folder(*mp);
                archives++;
                trusted += t > 0;
                made += t == 2;
            }
        if (archives)
            std::fprintf(stderr, "[mods] mod cache stamps: %d of %d archive folder(s) trusted (%d new)\n", trusted, archives, made);
        // no trusted folder (no archive mod at all, too): nothing added, nothing listed, no time at boot
        if (trusted && ff7_pathindex_on()) {
            ff7_pathindex_add_root(g.cache.c_str());
            prelist_cache();
        }
    }
    prune_cache(g.cache, keep, g.files);
    if (const std::string root = sibling(base, ""); !root.empty()) start_cache_limit(root, g.cache, keep);
    return 0;
}

extern "C" void ff7_mods_test_folder_probe(int (*probe)(const char *path)) {
    std::lock_guard<std::mutex> lk(g.lock);
    g_folder_probe = probe;
}

extern "C" void ff7_mods_test_free_bytes(long long (*probe)(const char *path)) {
    std::lock_guard<std::mutex> lk(g.lock);
    g_free_probe = probe;
}

extern "C" void ff7_mods_cache_lookups(unsigned long long *stats, unsigned long long *indexed) {
    std::lock_guard<std::mutex> lk(g.lock);
    if (stats) *stats = g_cache_stats;
    if (indexed) *indexed = g_cache_indexed;
}

extern "C" void ff7_mods_in_place_stats(ff7_mods_in_place_use *u) {
    const ff7mods::IroDeviceStats s = ff7mods::iro_device_stats();
    *u = { s.opens, s.reads, s.bytes, s.ns };
}

extern "C" unsigned long long ff7_mods_cache_bytes(void) {
    std::lock_guard<std::mutex> lk(cl.lock);
    return cl.total;
}

// mods.h. Under g.lock throughout (as materialize, under the redirect's): nothing else serves or loads mods meanwhile.
// The workers (Task 12) never take g.lock; they read the mods (never changed during the run) and the cache's root.
extern "C" int ff7_mods_prepare(const ff7_mods_prepare_opts *o_in, ff7_mods_prepare_result *r_out) {
    const auto t0 = std::chrono::steady_clock::now();
    const ff7_mods_prepare_opts o = o_in ? *o_in : ff7_mods_prepare_opts{};
    ff7_mods_prepare_result r_none{};
    ff7_mods_prepare_result &r = r_out ? *r_out : r_none;
    r = ff7_mods_prepare_result{};
    auto mb = [](uint64_t b) { return (double)b / (1024.0 * 1024.0); };
    auto ms_of = [](uint64_t ns) { return (long long)(ns / 1000000u); };
    std::lock_guard<std::mutex> lk(g.lock);
    if (g.mods.empty()) { std::fprintf(stderr, "[mods] prepare: no mods loaded: nothing prepared\n"); return -1; }
    if (!is_game_cache(g.cache)) {
        std::fprintf(stderr, "[mods] prepare: %s is not the game's mod cache (<files>/modcache): nothing prepared\n",
                     g.cache.empty() ? "(no cache folder)" : g.cache.c_str());
        return -1;
    }
    const uint64_t reserve = o.reserve_bytes ? o.reserve_bytes : (1ull << 30);
    uint64_t limit;
    { std::lock_guard<std::mutex> cl_lk(cl.lock); limit = cl.limit; }
    // the budget the plan is shared from: the setting, or 0.8 x the cache's size limit (so what is prepared is not
    // deleted for the limit straight after: its eviction starts above the limit)
    uint64_t budget = o.budget_bytes;
    if (limit && budget > limit / 5 * 4) {
        budget = limit / 5 * 4;
        std::fprintf(stderr, "[mods] prepare: budget %.1f MB, not the setting's %.1f MB: 0.8 x the mod cache's %.1f MB size "
                             "limit\n", mb(budget), mb(o.budget_bytes), mb(limit));
    }
    const std::vector<std::vector<const IroArchive::Entry *>> plan = prepare_plan_locked(&r.in_place);
    const std::string more = r.in_place ? " (" + std::to_string(r.in_place) + " more read in place)" : std::string();
    // progress in one measure: the planned entries' stored bytes, each counted once it is dealt with (whatever became
    // of it), so bytes_done reaches bytes_total at the end of a whole run. Atomics: the workers add to them.
    std::atomic<unsigned> files_done{0};
    std::atomic<uint64_t> bytes_done{0};
    std::atomic<const char *> cur_mod{nullptr};
    unsigned files_total = 0;
    uint64_t bytes_total = 0;
    unsigned mods_total = 0;   // the archive mods with a plan: Checking's count (mods.h)
    for (size_t i = 0; i < g.mods.size(); i++)
        if (g.mods[i]->iro) {
            files_total += (unsigned)plan[i].size();
            for (const IroArchive::Entry *e : plan[i]) bytes_total += e->length;
            if (!plan[i].empty()) mods_total++;
        }
    // S1c Task 15: the phase, Checking's mods, and Unpacking's own measure: the queued entries' stored bytes (extract_total,
    // set with extract_files and the two bases before the phase turns to Unpacking, never after), done = bytes_done and
    // files_done less what they were when the unpacking began (every entry outside the queue is dealt with by then)
    std::atomic<int> phase{FF7_MODS_PREPARE_CHECKING};
    std::atomic<unsigned> mods_done{0};
    uint64_t extract_total = 0, extract_base = 0;
    unsigned extract_files = 0, extract_files_base = 0;
    // The caller's callbacks, one thread at a time (cb): whichever thread asks, the caller's or a worker's.
    std::mutex cb;
    std::atomic<bool> cancel_seen{false};
    auto last = t0;   // under cb
    auto report = [&](bool end) {
        if (!o.progress) return;
        std::lock_guard<std::mutex> l(cb);
        const auto now = std::chrono::steady_clock::now();
        if (!end && now - last < std::chrono::milliseconds(250)) return;
        last = now;
        ff7_mods_prepare_progress q{};
        q.files_done = files_done.load();
        q.files_total = files_total;
        q.bytes_done = std::min(bytes_done.load(), bytes_total);
        q.bytes_total = bytes_total;
        q.mod = cur_mod.load();
        q.phase = phase.load();
        q.mods_done = mods_done.load();
        q.mods_total = mods_total;
        if (q.phase == FF7_MODS_PREPARE_UNPACKING) {
            const uint64_t d = bytes_done.load();
            q.extract_done = std::min(d > extract_base ? d - extract_base : 0, extract_total);
            q.extract_total = extract_total;
            q.extract_files = extract_files;
            q.extract_files_done = std::min(q.files_done - extract_files_base, extract_files);
        }
        o.progress(&q, o.ctx);
    };
    auto stop_asked = [&] {
        if (cancel_seen.load()) return true;
        if (!o.cancelled) return false;
        std::lock_guard<std::mutex> l(cb);
        if (!cancel_seen.load() && o.cancelled(o.ctx)) cancel_seen.store(true);
        return cancel_seen.load();
    };
    auto dealt = [&](const IroArchive::Entry &e) { files_done += 1; bytes_done += e.length; };

    // The run's inputs (fix round 1): the format, the budget, the reserve, FFNx's post shaders, and each archive mod in the
    // profile's order with its archive's stamp line and its plan's rows. Read from the directories, not the archives: no
    // LZMA head is read for it. Each marker a run writes carries it. When every archive mod with a plan has a marker of
    // this run's inputs (the size limit's eviction removes a mod's marker when it deletes one of its files), nothing
    // changed since: no head is read, no folder is listed, one line.
    char run_hex[17];
    {
        Fnv rh;
        rh.add((uint64_t)kPrepareVersion);
        rh.add(budget);
        rh.add(reserve);
        rh.add((uint64_t)(g_keep_post_shaders ? 1 : 0));
        for (size_t mi = 0; mi < g.mods.size(); mi++) {
            const Mod &m = *g.mods[mi];
            if (!m.iro) continue;
            rh.add(m.name);
            rh.add(stamp_line(m));
            rh.add((uint64_t)plan[mi].size());
            for (const IroArchive::Entry *e : plan[mi]) { rh.add(e->name); rh.add((uint64_t)e->length); rh.add((uint64_t)e->flags); }
        }
        std::snprintf(run_hex, sizeof run_hex, "%016llx", (unsigned long long)rh.h);
    }
    // A mod's marker: "ff7r-prepared <version> <picks' hash> <bytes> <files> <too big> <over> <unreadable> <run's inputs>"
    struct Marker { bool ok = false; std::string picks, run; unsigned long long used = 0; unsigned files = 0, big = 0, over = 0, unreadable = 0; };
    auto read_marker = [](const std::string &folder) {
        Marker mk;
        const std::string line = read_small(join(folder, kPreparedName));
        int ver = 0;
        char ph[17] = {}, rh[17] = {};
        mk.ok = std::sscanf(line.c_str(), "ff7r-prepared %d %16s %llu %u %u %u %u %16s", &ver, ph, &mk.used, &mk.files, &mk.big,
                            &mk.over, &mk.unreadable, rh) == 8 && ver == kPrepareVersion;
        mk.picks = ph;
        mk.run = rh;
        return mk;
    };
    // S1c Task 16: Prepare's file work paced, one gate for the whole run: the fast path's marker reads, the plan's
    // (stamps, LZMA heads, markers, listings) and the workers'. Its line after the fast path (which says only its own).
    PaceGate gate(o.budget_bytes ? prepare_pace(false) : false);
    g_prepare_plan_paced = 0;
#if defined(__SWITCH__)
    // S1c Task 16: this thread's file requests at the background priority from its first file operation (the fast
    // path's marker reads) to the return (the plan's reads, a stale folder's removal, its share of the extraction),
    // restored on every way out. Its line is said after the fast path, which says only its own.
    BackgroundFsPriority fs_priority(o.budget_bytes != 0);
#endif
    if (o.budget_bytes) {
        std::vector<Marker> marks(g.mods.size());
        bool same = true;
        for (size_t mi = 0; mi < g.mods.size() && same; mi++) {
            const Mod &m = *g.mods[mi];
            if (!m.iro) continue;
            if (!m.aside.empty()) same = false;   // its old files are to be deleted, whether it has a plan or not
            if (plan[mi].empty() || !same) continue;
            Marker &mk = marks[mi];
            if (m.cache_trusted) {
                PaceGate::Op op(&gate);
                mk = read_marker(join(g.cache, m.cache_dir));
            }
            same = m.cache_trusted && mk.ok && mk.run == run_hex &&
                   (uint64_t)mk.files + mk.big + mk.over + mk.unreadable == plan[mi].size();
        }
        if (same) {
            for (size_t mi = 0; mi < g.mods.size(); mi++) {
                const Mod &m = *g.mods[mi];
                if (!m.iro) continue;
                r.mods++;
                r.planned += (unsigned)plan[mi].size();
                if (plan[mi].empty()) continue;
                const Marker &mk = marks[mi];
                r.present += mk.files;
                r.too_big += mk.big + mk.unreadable;
                r.over_budget += mk.over;
                if (mk.unreadable)   // said at each run, not only the one that found them
                    std::fprintf(stderr, "[mods] prepare: %s: %u file(s) could not be unpacked when it was "
                                         "prepared (unreadable in the archive, or a name the card refuses): left to first "
                                         "use\n", m.name.c_str(), mk.unreadable);
                for (const IroArchive::Entry *e : plan[mi]) dealt(*e);
                // its files counted by the size limit count as used now (which of the plan's rows are its picks is not
                // known without the heads: every row counted already is touched, none is added)
                std::lock_guard<std::mutex> cl_lk(cl.lock);
                if (cl.limit)
                    for (const IroArchive::Entry *e : plan[mi]) touch_cache_use_locked(cache_path(m, e->name), 0, false);
            }
            r.ms = (long long)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
            g_prepare_plan_paced = gate.ops();
            mods_done = mods_total;
            report(true);
            const std::string why = mods_total ? std::string("unchanged since the last run (inputs ") + run_hex + ")" : "nothing to unpack";
            std::fprintf(stderr, "[mods] prepare: %u mod(s), %u files planned%s, %u present, 0 extracted (0.0 MB), %u over the "
                                 "budget, %u left to first use, %lld ms, %s: no size read, no folder listed\n", r.mods, r.planned,
                         more.c_str(), r.present, r.over_budget, r.too_big, r.ms, why.c_str());
            return 0;
        }
    }
    const int threads = o.budget_bytes ? prepare_threads() : 1;
    const bool part_rename = o.budget_bytes ? prepare_rename() : true;
    // S1c Task 16: the pace's and the file priority's lines (the gate and fs_priority: above, before the fast path)
    if (o.budget_bytes) prepare_pace(true);
#if defined(__SWITCH__)
    if (o.budget_bytes) say_fs_priority();
#endif
    report(true);   // Checking, 0 of mods_total: shown at once (the plan's first mod can take seconds)

    // An archive mod's part of the run.
    struct Pick { const IroArchive::Entry *e; uint64_t size; };
    struct Work {
        size_t mi = 0;
        std::string folder;
        std::vector<Pick> cands;            // its entries Prepare may unpack, in D6's order, each with its size
        std::vector<Pick> picks;            // those within the budget, in the merged queue's order
        std::vector<char> todo;             // per pick: to be extracted (not there)
        unsigned big = 0, over = 0, unreadable = 0, failed = 0, present = 0, extracted = 0, queued = 0;
        size_t left = 0;                    // picks not yet there, unreadable or failed (cancelled, stopped, not started)
        uint64_t used = 0, bytes = 0, ns = 0;
        bool marker_ok = false, reader_said = false;
        std::string hex;                    // its plan's hash
        std::vector<std::string> kept;      // the picks on the card at the end: present or extracted
        std::set<std::string> dirs;         // its folders on the card (relative), under dir_mu while workers run
    };
    std::vector<Work> works;
    const auto plan_t0 = std::chrono::steady_clock::now();
    unsigned sizes_read = 0, head_reads = 0, sizes_cached = 0;   // sizes_cached: from .ff7r-sizes (Task 17)
    uint64_t heads_ns = 0, list_ns = 0;                           // the head reads' and the listings' wall time
    const uint64_t listings0 = g_prepare_listings;

    // 1. Per archive mod, in the profile's order: its folder's stamp, and its entries' sizes (an LZMA entry's unpacked
    // size heads it), the 64 MB rule. An entry that cannot be read is left to first use (said, and counted in the marker:
    // a damaged archive does not make every Play list this mod again).
    // First every folder that is not this copy's out of the way (a rename each; one that cannot be moved is marked as
    // nobody's), before anything is deleted: B while the first one's files go leaves no other mod with its old files either.
    if (o.budget_bytes)
        for (size_t mi = 0; mi < g.mods.size(); mi++) {
            Mod &m = *g.mods[mi];
            if (!m.iro || plan[mi].empty() || m.cache_trusted || !m.aside.empty() || m.size < 0 || m.mtime < 0) continue;
            PaceGate::Op op(&gate);
            const std::string folder = join(g.cache, m.cache_dir);
            if (read_small(join(folder, kStampName)) != stamp_line(m) && is_dir(folder) && !renew_folder(m)) mark_stale(m);
        }
    unsigned checking = 0;   // the mods with a plan reached so far: the ones before this one have been checked
    for (size_t mi = 0; mi < g.mods.size(); mi++) {
        Mod &m = *g.mods[mi];
        if (!m.iro) continue;
        const std::vector<const IroArchive::Entry *> &todo = plan[mi];
        r.mods++;
        r.planned += (unsigned)todo.size();
        // (nothing to unpack: only the old files that the load has moved aside are deleted)
        if (cancel_seen.load() || (todo.empty() && (m.aside.empty() || !o.budget_bytes))) continue;
        if (!todo.empty()) mods_done = checking++;
        report(false);
        cur_mod = m.name.c_str();
        if (!o.budget_bytes) {   // plan and report only: nothing read or written
            for (const IroArchive::Entry *e : todo) { (too_big_stored(*e) ? r.too_big : r.over_budget)++; dealt(*e); }
            continue;
        }
        if (stop_asked()) continue;
        const std::string folder = join(g.cache, m.cache_dir);
        auto give_up = [&](const std::string &why) {
            std::fprintf(stderr, "[mods] prepare: %s: %s: not prepared\n", m.name.c_str(), why.c_str());
            r.failed += (unsigned)todo.size();
            for (const IroArchive::Entry *e : todo) dealt(*e);
        };
        // The stamp. A folder with another archive's stamp, or none (made before stamps), may hold files of another
        // copy of the archive: moved aside (by the load, or above) and stamped anew, once, so its files are trusted from now
        // on (D7), and the old ones deleted here.
        const char *const why_old = m.other_copy ? "its stamp is another copy of the archive's" : "it has no stamp: made before stamps";
        // shown: "Removing old files of <mod>…" (a pre-stamp folder can be gigabytes), then Checking again
        auto removing = [&](const std::string &path, const std::function<bool()> &stop) {
            phase = FF7_MODS_PREPARE_REMOVING;
            report(true);
            const bool whole = remove_tree_paced(path, folder, g.files, stop);   // notes what it removes to the path index
            phase = FF7_MODS_PREPARE_CHECKING;
            report(true);
            return whole;
        };
        auto emptied = [&] {
            r.wiped++;
            std::fprintf(stderr, "[mods] prepare: %s: mod cache folder %s emptied (%s)%s\n", m.name.c_str(), folder.c_str(), why_old,
                         todo.empty() ? "" : ": its files are extracted again");
        };
        if (!m.cache_trusted && !todo.empty()) {
            if (m.size < 0 || m.mtime < 0) { give_up("the archive's size and time cannot be read"); continue; }
            const std::string stamp = join(folder, kStampName), want = stamp_line(m);
            bool stamped = false;
            {
                PaceGate::Op op(&gate);
                stamped = read_small(stamp) == want;
            }
            if (!stamped) {
                bool there;
                {
                    PaceGate::Op op(&gate);
                    there = is_dir(folder);
                }
                if (there && m.aside.empty()) {
                    // It cannot be moved (above): emptied where it is. B does not stop this, only the exit does. Its stamp is
                    // nobody's and goes last, so what an exit leaves is never served (trust_cache_folder), and the next run
                    // empties the rest.
                    const bool whole = removing(folder, [&] {
                        std::lock_guard<std::mutex> l(cb);
                        return o.exiting && o.exiting(o.ctx);
                    });
                    forget_cache_folder(folder);
                    if (!whole) {
                        std::fprintf(stderr, "[mods] prepare: %s: stopped emptying its mod cache folder: the next Play goes on\n",
                                     m.name.c_str());
                        cancel_seen = true;
                        continue;
                    }
                    if (is_dir(folder)) {   // something in it cannot be deleted
                        mark_stale(m);
                        give_up("its mod cache folder " + folder + " cannot be emptied");
                        continue;
                    }
                    emptied();
                }
                {
                    PaceGate::Op op(&gate);
                    mkdirs(folder);
                    stamped = write_stamp(stamp, want);
                }
                if (!stamped) {
                    give_up("its mod cache folder " + folder + " cannot be made and stamped");
                    continue;
                }
            }
            m.cache_trusted = true;   // every file in it from now on comes from this archive
            m.cache_stale = false;
            m.fresh.clear();
        }
        if (!m.aside.empty()) {   // B and the exit stop this one: the mod's own folder is new and empty already
            if (!removing(m.aside, stop_asked)) {
                std::fprintf(stderr, "[mods] prepare: %s: stopped removing its old files, moved aside to %s: the next Play goes "
                                     "on\n", m.name.c_str(), m.aside.c_str());
                continue;
            }
            m.aside.clear();
            emptied();
        }
        if (todo.empty()) continue;
        Work w;
        w.mi = mi;
        w.folder = folder;
        // the LZMA heads in the archive's order, 64 KB at a time (neighbours share a read), then used in D6's order
        std::vector<const IroArchive::Entry *> heads;
        for (const IroArchive::Entry *e : todo) if ((e->flags & 0xFu) == 2u && !too_big_stored(*e)) heads.push_back(e);
        std::sort(heads.begin(), heads.end(), [](const IroArchive::Entry *a, const IroArchive::Entry *b) { return a->offset < b->offset; });
        std::vector<int64_t> head_size;
        if (!heads.empty()) {
            // S1c Task 17: from the folder's .ff7r-sizes when it holds every one of them for this copy of the archive
            // (the stamp above matches it: m.cache_trusted). Else read as before, one line saying why, and the file
            // written again (only when every head was read whole).
            const uint64_t stamp_hash = sizes_stamp_hash(stamp_line(m));
            std::unordered_map<uint64_t, int64_t> known;
            std::string why = m.cache_trusted ? read_sizes(folder, stamp_hash, known, &gate)
                                              : std::string("the folder's stamp does not match the archive");
            if (why.empty()) {
                head_size.assign(heads.size(), -1);
                size_t missing = 0;
                for (size_t i = 0; i < heads.size(); i++) {
                    const auto it = known.find(heads[i]->offset);
                    if (it == known.end()) missing++;
                    else head_size[i] = it->second;
                }
                if (missing)
                    why = "it has no size for " + std::to_string(missing) + " of the plan's " + std::to_string(heads.size()) +
                          " compressed entries";
            }
            if (why.empty()) {
                sizes_cached += (unsigned)heads.size();
            } else {
                std::fprintf(stderr, "[mods] prepare: %s: %s not used (%s): its %zu compressed size(s) read from the "
                                     "archive\n", m.name.c_str(), kSizesName, why.c_str(), heads.size());
                const uint64_t h0 = steady_ns();
                head_reads += m.iro->lzma_sizes(heads, head_size, &gate);
                heads_ns += steady_ns() - h0;
                sizes_read += (unsigned)heads.size();
                g_prepare_heads += heads.size();
                // what the file held for this copy (other plans' entries: another option, another budget) is kept
                std::map<uint64_t, int64_t> keep(known.begin(), known.end());
                size_t unread = 0;
                for (size_t i = 0; i < heads.size(); i++) {
                    if (head_size[i] < 0) unread++;
                    else keep[heads[i]->offset] = head_size[i];
                }
                if (unread)
                    std::fprintf(stderr, "[mods] prepare: %s: %s not written (%zu compressed size(s) could not be read): "
                                         "the next Play reads them again\n", m.name.c_str(), kSizesName, unread);
                else if (!write_sizes(folder, stamp_hash, keep, &gate))
                    std::fprintf(stderr, "[mods] prepare: %s: cannot write %s: the next Play reads its sizes again\n",
                                 m.name.c_str(), join(folder, kSizesName).c_str());
            }
        }
        std::unordered_map<const IroArchive::Entry *, int64_t> unpacked_of;
        for (size_t i = 0; i < heads.size(); i++) unpacked_of[heads[i]] = head_size[i];
        for (const IroArchive::Entry *e : todo) {
            uint64_t size = e->length;
            if (too_big_stored(*e)) { w.big++; dealt(*e); continue; }
            if ((e->flags & 0xFu) == 2u) {
                const int64_t unpacked = unpacked_of[e];
                if (unpacked < 0) {
                    std::fprintf(stderr, "[mods] %s: cannot read %s: left to first use\n", m.name.c_str(), e->name.c_str());
                    w.unreadable++;
                    dealt(*e);
                    continue;
                }
                size = (uint64_t)unpacked;
                if (size > kTooBig) { w.big++; dealt(*e); continue; }
            }
            w.cands.push_back({ e, size });
        }
        works.push_back(std::move(w));
    }
    mods_done = checking;
    report(false);

    // 2. The merged queue (Task 12): each step takes the next entry of the mod with the fewest stored bytes taken so far
    // (ties: the profile's order), so no mod is starved when the budget or the card runs out. Each entry counts at its
    // unpacked size against the budget (an LZS entry at its stored length); one that does not fit is over the budget,
    // and the walk goes on: smaller ones that still fit are taken.
    std::vector<std::pair<size_t, size_t>> order;   // (work, its pick) in the merged queue's order
    {
        std::vector<std::vector<const IroArchive::Entry *>> lists(works.size());
        for (size_t wi = 0; wi < works.size(); wi++)
            for (const Pick &c : works[wi].cands) lists[wi].push_back(c.e);
        uint64_t used = 0;
        fair_walk(lists, [&](size_t wi, size_t i) {
            Work &w = works[wi];
            const Pick &c = w.cands[i];
            if (c.size > budget - used) { w.over++; dealt(*c.e); return false; }
            used += c.size;
            w.used += c.size;
            order.push_back({ wi, w.picks.size() });
            w.picks.push_back(c);
            return true;
        });
    }

    // 3. Per mod: the plan's hash (its picks, the format) against its marker: equal, the mod is done (one small read).
    // Else what is there: the folders the picks are in, each listed once, a folder after its parent (a std::set orders
    // "a" before "a/b"), none below one not there. Picks there count as used now (the size limit deletes files used
    // longer ago first: not the plan's just because they were extracted at an earlier Play); the others are queued.
    for (Work &w : works) {
        const Mod &m = *g.mods[w.mi];
        w.todo.assign(w.picks.size(), 0);
        w.left = w.picks.size();
        Fnv h;
        h.add((uint64_t)kPrepareVersion);
        h.add(stamp_line(m));
        for (const Pick &pk : w.picks) { h.add(pk.e->name); h.add((uint64_t)pk.e->length); h.add((uint64_t)pk.e->flags); }
        char hex[17];
        std::snprintf(hex, sizeof hex, "%016llx", (unsigned long long)h.h);
        w.hex = hex;
        if (stop_asked()) continue;   // its picks left as they are: no marker
        cur_mod = m.name.c_str();
        const size_t todo_n = plan[w.mi].size();
        {
            Marker mk;
            {
                PaceGate::Op op(&gate);
                mk = read_marker(w.folder);
            }
            if (mk.ok && mk.picks == hex && (uint64_t)mk.files + mk.big + mk.over + mk.unreadable == todo_n) {
                w.marker_ok = true;
                w.left = 0;
                w.present = mk.files;
                w.big = mk.big;
                w.over = mk.over;
                w.unreadable = mk.unreadable;
                if (mk.unreadable)   // said at each run, not only the one that found them
                    std::fprintf(stderr, "[mods] prepare: %s: %u file(s) could not be unpacked when it was "
                                         "prepared (unreadable in the archive, or a name the card refuses): left to first "
                                         "use\n", m.name.c_str(), mk.unreadable);
                for (const Pick &pk : w.picks) dealt(*pk.e);
                // its files counted by the size limit count as used now: deleted after files used longer ago (only
                // those counted already: which of the plan is on the card is not read here)
                std::unique_lock<std::mutex> cl_lk(cl.lock);
                if (cl.limit)
                    for (const Pick &pk : w.picks) touch_cache_use_locked(cache_path(m, pk.e->name), 0, false);
                // the same picks under other run inputs (another mod, budget or reserve): its marker takes this run's,
                // so the next run can be the fast path. Under cl.lock, and only while it is there: the eviction removes it
                // under cl.lock when it deletes one of the mod's files, and it is never written back for a file gone.
                const std::string marker = join(w.folder, kPreparedName);
                if (mk.run != run_hex) {
                    bool wrote = true;
                    {
                        PaceGate::Op op(&gate);   // the file work only (not the report below)
                        if (is_file(marker)) {
                            char line[192];
                            std::snprintf(line, sizeof line, "ff7r-prepared %d %s %llu %u %u %u %u %s\n", kPrepareVersion, hex,
                                          mk.used, mk.files, mk.big, mk.over, mk.unreadable, run_hex);
                            wrote = write_stamp(marker, line);
                        }
                    }
                    if (!wrote)
                        std::fprintf(stderr, "[mods] prepare: %s: cannot write %s: the next Play lists its folders again\n",
                                     m.name.c_str(), marker.c_str());
                }
                cl_lk.unlock();
                report(false);
                continue;
            }
        }
        // Compared in lower case: the card does not tell Dir/x from dir/x, and an archive may spell one folder both ways
        std::set<std::string> files, want;
        std::map<std::string, std::string> there = { { "", "" } };   // a folder on the card -> as the card spells it
        w.dirs.insert("");
        for (const Pick &pk : w.picks) {
            const std::string rel = clean_rel(pk.e->name);
            for (size_t at = rel.find('/'); at != std::string::npos; at = rel.find('/', at + 1)) want.insert(lower(rel.substr(0, at)));
        }
        auto list = [&](const std::string &rel) {
            g_prepare_listings++;
            const uint64_t l0 = steady_ns();
            for (const DirEnt &d : read_dir(rel.empty() ? w.folder : w.folder + "/" + rel, &gate)) {
                const std::string p = rel.empty() ? d.name : rel + "/" + d.name;
                if (!d.dir) { files.insert(lower(p)); continue; }
                there.emplace(lower(p), p);
                w.dirs.insert(p);
            }
            list_ns += steady_ns() - l0;
        };
        if (!w.picks.empty()) list("");
        for (const std::string &d : want) if (const auto at = there.find(d); at != there.end()) list(at->second);
        for (size_t i = 0; i < w.picks.size(); i++) {
            const Pick &pk = w.picks[i];
            if (!files.count(lower(clean_rel(pk.e->name)))) { w.todo[i] = 1; w.queued++; continue; }
            const std::string out = cache_path(m, pk.e->name);
            w.present++;
            w.left--;
            dealt(*pk.e);
            w.kept.push_back(out);
            std::unique_lock<std::mutex> cl_lk(cl.lock);
            if (cl.limit) { touch_cache_use_locked(out, pk.size, true); check_cache_limit_locked(cl_lk); }
        }
        report(false);
    }
    const long long plan_ms =
        (long long)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - plan_t0).count();
    // what the plan took (the LZMA heads read, the folders listed), before any entry is extracted
    // (S1c Task 16) the plan's own pauses on its line; the summary's "paused" is the extraction's
    // (S1c Task 17) the compressed sizes split: from the folders' .ff7r-sizes, and read from the archives; the head reads'
    // and the listings' wall time each (the pace's waits in them included)
    const long long plan_paused_ms = gate.paused_ms();
    g_prepare_plan_paced = gate.ops();
    if (o.budget_bytes && !works.empty())
        std::fprintf(stderr, "[mods] prepare: plan %lld ms (%u compressed size(s): %u from %s, %u read in %u read(s) taking "
                             "%llu ms, %llu folder(s) listed taking %llu ms), paused %lld ms\n", plan_ms,
                     sizes_cached + sizes_read, sizes_cached, kSizesName, sizes_read, head_reads,
                     (unsigned long long)(heads_ns / 1000000), (unsigned long long)(g_prepare_listings - listings0),
                     (unsigned long long)(list_ns / 1000000), plan_paused_ms);

    // 4. The queued picks extracted in the merged queue's order by `threads` workers (the caller's thread one of them; all
    // joined before this returns), each with its own handle on each archive (IroReader: the archive's FILE* is never
    // shared). A worker takes the next entry in order when the unpacked bytes in flight leave room for it (kInflightCap;
    // an entry always runs when nothing else is in flight), and when the card's room (its free space less the reserve)
    // holds it: else the run stops (no new entry starts; those in flight finish). Cancel: polled before each entry and
    // every 1 MB of a stored copy (a copy cut short leaves no .part).
    // The room is the card's own answer, asked here for the first time (after the stale folders are gone: what they held
    // counts) and again every kAskFiles files or kAskBytes bytes, and before a stop: a file takes whole clusters (up to
    // 128 KB each), so tens of thousands of small ones take gigabytes more than their bytes. With less than kNearBytes
    // left, every kNearFiles files: what clusters take unseen between two asks stays a few MB. An entry in flight at an ask
    // may have no cluster yet, so it counts for the asks after it too.
    struct Job { size_t w, pick; uint64_t charge; };
    std::vector<Job> jobs;
    for (const auto &op : order) {
        Work &w = works[op.first];
        if (!w.todo[op.second]) continue;
        const Pick &pk = w.picks[op.second];
        const uint32_t kind = pk.e->flags & 0xFu;
        // what it holds in memory at once: a stored copy its 1 MB piece; a compressed entry its stored bytes and its
        // unpacked ones (an LZMA entry the size at its head; an LZS entry 3 x its worst ratio's bound (lzs.c), as the
        // vector it is unpacked into grows by doubling, the old block still held while the new one fills)
        const uint64_t lzs_bound = std::min<uint64_t>(kTooBig, ((uint64_t)pk.e->length + 16) / 17 * 144);
        const uint64_t charge = kind == 0u ? std::min<uint64_t>(pk.e->length, 1u << 20)
                              : kind == 1u ? pk.e->length + 3 * lzs_bound
                                           : pk.e->length + pk.size;
        jobs.push_back({ op.first, op.second, charge });
    }
    std::mutex qmu;                     // the queue, the room, the works' results, r's extraction counts
    std::condition_variable qcv;
    size_t next = 0;
    uint64_t inflight = 0;
    constexpr unsigned kAskFiles = 256, kNearFiles = 16;
    constexpr uint64_t kAskBytes = 256ull << 20, kNearBytes = 64ull << 20;
    bool room_known = false;
    uint64_t room = 0;                      // at the last ask
    uint64_t taken = 0;                     // since then: bytes written, and the sizes of the entries in flight
    uint64_t flying = 0;                    // the sizes of the entries in flight
    unsigned taken_files = 0;               // entries started since the last ask, and those in flight at it
    unsigned flying_files = 0;              // the entries in flight
    bool stop = false;
    std::mutex dir_mu;                  // the works' folder sets, and mkdirs
    ExtractTimes times;                 // all workers', summed at each one's end (under qmu)
    const size_t want = jobs.empty() || cancel_seen.load() ? 0 : std::min<size_t>((size_t)threads, jobs.size());
#if defined(__SWITCH__)
    // libnx's threads start on the process's default core, and stay there: each started worker is moved to a core of its
    // own (the process's core mask; the caller's core last), with the whole mask as its affinity. One line per run.
    u64 core_mask = 0;
    const Result mask_rc = want > 1 ? svcGetInfo(&core_mask, InfoType_CoreMask, CUR_PROCESS_HANDLE, 0) : 0;
    const int caller_core = (int)svcGetCurrentProcessorNumber();
    std::vector<int> core_of(want, -1);                 // per worker (0: the caller, left where it is)
    std::vector<Result> core_rc(want, 0);
    if (want > 1 && R_SUCCEEDED(mask_rc)) {
        std::vector<int> order_cores;
        for (int c = 0; c < 64; c++) if (c != caller_core && (core_mask >> c & 1)) order_cores.push_back(c);
        if (core_mask >> caller_core & 1) order_cores.push_back(caller_core);
        for (size_t k = 1; k < want && !order_cores.empty(); k++) core_of[k] = order_cores[(k - 1) % order_cores.size()];
    }
#endif
    // the run stops (qmu held): no entry starts after it, and the gate holds no one back again (a worker waiting for its
    // turn goes at once, finishes the entry it has, and sees the stop)
    auto halt_locked = [&] {
        stop = true;
        gate.stop();
        qcv.notify_all();
    };
    // (qmu held, or no worker started yet; the gate's wait under qmu is safe: no Op takes qmu)
    auto ask_room_locked = [&] {
        int64_t now_free;
        {
            PaceGate::Op op(&gate);
            now_free = free_bytes(g.cache);
        }
        if (now_free >= 0) {
            room_known = true;
            room = (uint64_t)now_free > reserve ? (uint64_t)now_free - reserve : 0;
            taken = flying;
        }
        taken_files = flying_files;
    };
    if (want) {
        ask_room_locked();
        if (!room_known)
            std::fprintf(stderr, "[mods] prepare: the free space on %s cannot be read: the %.1f MB to keep free is not "
                                 "checked\n", g.cache.c_str(), mb(reserve));
    }
    auto worker = [&](size_t k) {
        (void)k;
#if defined(__SWITCH__)
        if (k > 0 && core_of[k] >= 0) core_rc[k] = svcSetThreadCoreMask(CUR_THREAD_HANDLE, core_of[k], (u32)core_mask);
        // before its first file operation (the caller's thread, k 0, has had it since the fast path: fs_priority)
        BackgroundFsPriority worker_priority(k > 0);
#endif
        ExtractTimes tm;
        try {
            std::vector<std::unique_ptr<IroReader>> readers(g.mods.size());
            std::vector<size_t> open;       // the mods whose reader is open, the one used last at the back
            auto reader_for = [&](size_t mi) -> const IroReader * {
                auto at = std::find(open.begin(), open.end(), mi);
                if (at != open.end()) { open.erase(at); open.push_back(mi); return readers[mi].get(); }
                if (open.size() >= kReadersPerWorker) {
                    PaceGate::Op op(&gate);   // its close
                    readers[open.front()].reset();
                    open.erase(open.begin());
                }
                PaceGate::Op op(&gate);       // its open
                const uint64_t r0 = steady_ns();
                readers[mi] = std::make_unique<IroReader>(*g.mods[mi]->iro);
                tm.read_ns += steady_ns() - r0;
                if (!readers[mi]->ok()) { readers[mi].reset(); return nullptr; }
                open.push_back(mi);
                return readers[mi].get();
            };
            for (;;) {
                {   // the cancel callback is asked only before an entry that is there to take
                    std::lock_guard<std::mutex> l(qmu);
                    if (stop || next >= jobs.size()) break;
                }
                if (stop_asked()) {
                    std::lock_guard<std::mutex> l(qmu);
                    halt_locked();
                    break;
                }
                std::unique_lock<std::mutex> l(qmu);
                qcv.wait(l, [&] {
                    return stop || cancel_seen.load() || next >= jobs.size() || inflight == 0 ||
                           inflight + jobs[next].charge <= kInflightCap;
                });
                if (cancel_seen.load()) halt_locked();   // asked while this one waited: none starts
                if (stop || next >= jobs.size()) break;
                const Job j = jobs[next];
                Work &w = works[j.w];
                const Pick pk = w.picks[j.pick];
                if (room_known) {
                    const auto fits = [&] { return taken < room && pk.size <= room - taken; };
                    if (taken_files >= (room < kNearBytes ? kNearFiles : kAskFiles) || taken - std::min(taken, flying) >= kAskBytes ||
                        (!fits() && taken_files)) ask_room_locked();
                    if (!fits()) {
                        r.space_stop = 1;
                        halt_locked();
                        break;
                    }
                }
                next++;
                inflight += j.charge;
                taken += pk.size;
                flying += pk.size;
                taken_files++;
                flying_files++;
                l.unlock();

                const Mod &m = *g.mods[w.mi];
                cur_mod = m.name.c_str();
                const uint64_t e0 = steady_ns();
                const IroReader *rd = nullptr;
                int rd_errno = 0;
                uint64_t partial = 0, piece = 0, bytes = 0;
                Extracted x = Extracted::cannot_write;
                bool oom = false;
                std::string out;
                try {
                    const std::string rel = clean_rel(pk.e->name);
                    out = cache_path(m, pk.e->name);
                    const size_t slash = rel.rfind('/');
                    if (slash != std::string::npos) {
                        std::lock_guard<std::mutex> dl(dir_mu);
                        if (!w.dirs.count(rel.substr(0, slash))) {
                            // waits for the gate holding dir_mu: safe while no thread takes dir_mu inside an Op
                            // (pace_gate.hpp: no lock is waited for with an op in flight)
                            PaceGate::Op op(&gate);
                            const uint64_t d0 = steady_ns();
                            mkdirs(w.folder + "/" + rel.substr(0, slash));
                            tm.mkdir_ns += steady_ns() - d0;
                            for (size_t at = rel.find('/'); at != std::string::npos && at <= slash; at = rel.find('/', at + 1))
                                w.dirs.insert(rel.substr(0, at));
                        }
                    }
                    rd = reader_for(w.mi);
                    rd_errno = rd ? 0 : errno;
                    if (rd)
                        x = extract_entry(m, *pk.e, out, [&] {
                            if (stop_asked()) return true;
                            const uint64_t now = std::min<uint64_t>(piece++ << 20, pk.e->length);
                            bytes_done += now - partial;
                            partial = now;
                            report(false);
                            return false;
                        }, &bytes, rd, &tm, !part_rename, &gate);
                } catch (const std::bad_alloc &) {
                    oom = true;   // its .part (if it was made) removed below: none is left
                }
                bytes_done -= partial;
                if (oom && !out.empty()) {   // (direct: the file itself, which was not there before: it was queued)
                    try {
                        PaceGate::Op op(&gate);
                        remove_tree(part_rename ? out + ".part" : out);
                    } catch (const std::bad_alloc &) {}
                }
                // a name the card cannot hold: no Play could write it, so it is left to first use like an unreadable entry
                const bool refused = !oom && rd && x == Extracted::cannot_write && card_refuses_name(clean_rel(pk.e->name));
                // the card filled up under it: stopped, as for the free space it keeps (asked outside the queue's lock)
                int64_t now_free = -1;
                if (!oom && rd && x == Extracted::cannot_write && !refused) {
                    PaceGate::Op op(&gate);
                    now_free = free_bytes(g.cache);
                }
                bool done = false;
                {
                    std::lock_guard<std::mutex> l2(qmu);
                    inflight -= j.charge;
                    taken -= std::min(taken, pk.size);
                    flying -= pk.size;
                    flying_files--;
                    w.ns += steady_ns() - e0;
                    if (oom) {
                        w.failed++;   // no marker: the next Play tries again
                        w.left--;
                        done = true;
                        std::fprintf(stderr, "[mods] prepare: %s: out of memory extracting %s: not prepared (the next Play "
                                             "tries again)\n", m.name.c_str(), pk.e->name.c_str());
                    } else if (!rd) {
                        w.failed++;   // no marker: the next Play tries again
                        w.left--;
                        done = true;
                        if (!w.reader_said) {
                            w.reader_said = true;
                            std::fprintf(stderr, "[mods] prepare: %s: the archive cannot be opened again for a worker (%s): "
                                                 "its files are not prepared\n", m.name.c_str(), std::strerror(rd_errno));
                        }
                    } else if (x == Extracted::ok) {
                        taken += bytes;
                        w.extracted++;
                        w.bytes += bytes;
                        w.kept.push_back(out);
                        w.left--;
                        r.extracted++;
                        r.bytes_extracted += bytes;
                        done = true;
                    } else if (x == Extracted::cancelled) {
                        halt_locked();    // left as it is: no marker
                    } else if (x == Extracted::cannot_read || refused) {
                        w.unreadable++;   // its line said so ("cannot read", "cannot write"): left to first use
                        w.left--;
                        done = true;
                    } else if (now_free >= 0 && (uint64_t)now_free < reserve + pk.size) {
                        r.space_stop = 1;
                        halt_locked();
                    } else {
                        w.failed++;       // a write failed (its line said why): no marker, so the next Play tries again
                        w.left--;
                        done = true;
                    }
                    qcv.notify_all();
                }
                if (done) dealt(*pk.e);
                if (x == Extracted::ok && !oom) {
                    std::unique_lock<std::mutex> cl_lk(cl.lock);
                    if (cl.limit) { note_cache_use_locked(out, bytes); check_cache_limit_locked(cl_lk); }
                }
                report(false);
            }
            PaceGate::Op op(&gate);   // the archives' handles closed
            readers.clear();
        } catch (const std::exception &ex) {
            // anything else a worker cannot go on from: the run stops (no entry starts after it; the mods it leaves
            // unfinished get no marker); never out of the worker, so every thread is joined
            std::fprintf(stderr, "[mods] prepare: a worker stopped (%s): the run stops\n", ex.what());
            std::lock_guard<std::mutex> l(qmu);
            halt_locked();
        }
        std::lock_guard<std::mutex> l(qmu);
        times.read_ns += tm.read_ns;
        times.unpack_ns += tm.unpack_ns;
        times.write_ns += tm.write_ns;
        times.create_ns += tm.create_ns;
        times.close_ns += tm.close_ns;
        times.rename_ns += tm.rename_ns;
        times.mkdir_ns += tm.mkdir_ns;
    };
    int ran = 1;   // the threads that extracted: the caller's, and the workers started
    const auto x_t0 = std::chrono::steady_clock::now();
    if (want) {
        // Unpacking (S1c Task 15): its measure set before the phase turns, and before any worker starts
        for (const Job &j : jobs) extract_total += works[j.w].picks[j.pick].e->length;
        extract_files = (unsigned)jobs.size();
        extract_base = bytes_done.load();
        extract_files_base = files_done.load();
        phase = FF7_MODS_PREPARE_UNPACKING;
        report(true);   // at once: "Unpacking" replaces "Checking" when the first entry starts
        std::vector<std::thread> pool;
        for (size_t i = 1; i < want; i++) {
            try {
                pool.emplace_back(worker, i);
            } catch (const std::exception &ex) {
                std::fprintf(stderr, "[mods] prepare: worker thread %zu of %zu not started (%s): %zu thread(s)\n", i + 1, want,
                             ex.what(), i);
                break;
            }
        }
        ran = 1 + (int)pool.size();
        worker(0);
        for (std::thread &t : pool) t.join();
#if defined(__SWITCH__)
        if (!pool.empty()) {
            if (R_FAILED(mask_rc)) {
                std::fprintf(stderr, "[mods] prepare: the process's core mask cannot be read (rc 0x%x): the workers run on the "
                                     "default core\n", (unsigned)mask_rc);
            } else {
                std::string cores;
                for (size_t k = 1; k <= pool.size(); k++) {
                    char b[48];
                    if (core_of[k] < 0) std::snprintf(b, sizeof b, "%sdefault", cores.empty() ? "" : ", ");
                    else if (R_FAILED(core_rc[k]))
                        std::snprintf(b, sizeof b, "%s%d refused (rc 0x%x): default", cores.empty() ? "" : ", ", core_of[k],
                                      (unsigned)core_rc[k]);
                    else std::snprintf(b, sizeof b, "%s%d", cores.empty() ? "" : ", ", core_of[k]);
                    cores += b;
                }
                std::fprintf(stderr, "[mods] prepare: cores: the caller's %d, the workers' %s (process core mask 0x%llx)\n",
                             caller_core, cores.c_str(), (unsigned long long)core_mask);
            }
        }
#endif
    }
    const long long extract_ms =
        (long long)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - x_t0).count();
    if (cancel_seen.load()) r.cancelled = 1;

    // 5. Per mod: its counts, its line, and its marker when every pick is there or unreadable, none failed
    for (Work &w : works) {
        const Mod &m = *g.mods[w.mi];
        r.present += w.present;
        r.too_big += w.big + w.unreadable;
        r.over_budget += w.over;
        r.failed += w.failed;
        if (w.queued)
            std::fprintf(stderr, "[mods] prepare: %s: %u extracted, %.1f MB, %lld ms\n", m.name.c_str(), w.extracted, mb(w.bytes),
                         ms_of(w.ns));
        if (w.marker_ok || w.left || w.failed) continue;   // no marker: the next Play lists this mod's folders again
        char line[192];
        std::snprintf(line, sizeof line, "ff7r-prepared %d %s %llu %u %u %u %u %s\n", kPrepareVersion, w.hex.c_str(),
                      (unsigned long long)w.used, (unsigned)w.kept.size(), w.big, w.over, w.unreadable, run_hex);
        // Written under cl.lock, after checking that the size limit's eviction (it deletes, and removes this marker,
        // under cl.lock) took none of the plan's files during the run: a marker never claims a file that is gone.
        const std::string marker = join(w.folder, kPreparedName);
        std::unique_lock<std::mutex> cl_lk(cl.lock);
        bool all_there = true;
        if (cl.limit)
            for (const std::string &k : w.kept) if (!cl.files.count(k)) { all_there = false; break; }
        if (!all_there)
            std::fprintf(stderr, "[mods] prepare: %s: a file of it was deleted for the size limit while it was prepared: "
                                 "no marker, the next Play prepares it again\n", m.name.c_str());
        else if (!write_stamp(marker, line))
            std::fprintf(stderr, "[mods] prepare: %s: cannot write %s: the next Play lists its folders again\n", m.name.c_str(),
                         marker.c_str());
    }
    r.ms = (long long)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    report(true);
    char failed_s[40] = "";
    if (r.failed) std::snprintf(failed_s, sizeof failed_s, ", %u failed", r.failed);
    const double secs = extract_ms > 0 ? (double)extract_ms / 1000.0 : 0.001;
    std::fprintf(stderr, "[mods] prepare: %u mod(s), %u files planned%s, %u present, %u extracted (%.1f MB), %u over the budget, "
                         "%u left to first use, %lld ms%s%s%s, %d thread(s), extraction %lld ms, read %lld ms, unpack %lld ms, "
                         "write %lld ms, create %lld ms, close %lld ms, rename %lld ms, mkdir %lld ms, paused %lld ms, "
                         "%.1f MB/s written\n",
                 r.mods, r.planned, more.c_str(), r.present, r.extracted, mb(r.bytes_extracted), r.over_budget, r.too_big, r.ms,
                 r.cancelled ? ", cancelled" : "", r.space_stop ? ", stopped: card nearly full" : "", failed_s, ran, extract_ms,
                 ms_of(times.read_ns), ms_of(times.unpack_ns), ms_of(times.write_ns), ms_of(times.create_ns),
                 ms_of(times.close_ns), ms_of(times.rename_ns), ms_of(times.mkdir_ns), gate.paused_ms() - plan_paused_ms,
                 mb(r.bytes_extracted) / secs);
    return 0;
}

extern "C" void ff7_mods_test_prepare_plan(ff7_mods_plan_cb cb, void *ctx) {
    std::lock_guard<std::mutex> lk(g.lock);
    const std::vector<std::vector<const IroArchive::Entry *>> plan = prepare_plan_locked(nullptr);
    std::vector<size_t> idx;   // the archive mods' indices in g.mods (fair_walk's lists: theirs)
    std::vector<std::vector<const IroArchive::Entry *>> lists;
    for (size_t i = 0; i < plan.size(); i++)
        if (g.mods[i]->iro) { idx.push_back(i); lists.push_back(plan[i]); }
    fair_walk(lists, [&](size_t li, size_t at) {
        const IroArchive::Entry *e = lists[li][at];
        cb(g.mods[idx[li]]->name.c_str(), e->name.c_str(), e->length, entry_compressed(*e), ctx);
        return true;
    });
}

extern "C" unsigned long long ff7_mods_test_prepare_plan_paced(void) {
    std::lock_guard<std::mutex> lk(g.lock);
    return g_prepare_plan_paced;
}

extern "C" unsigned long long ff7_mods_test_prepare_listings(void) {
    std::lock_guard<std::mutex> lk(g.lock);
    return g_prepare_listings;
}

extern "C" unsigned long long ff7_mods_test_prepare_heads(void) {
    std::lock_guard<std::mutex> lk(g.lock);
    return g_prepare_heads;
}

namespace {
std::string jesc(const std::string &s) {
    std::string o;
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') { o += '\\'; o += (char)c; }
        else if (c == '\n') o += "\\n";
        else if (c < 0x20) continue;
        else o += (char)c;
    }
    return o;
}
// Files in a mod's active folders that are not game files: its own metadata.
bool is_game_file(const std::string &key) {
    if (key == "mod.xml" || key.compare(0, 5, "hext/") == 0 || key.compare(0, 7, "preview") == 0) return false;
    if (key.find('/') != std::string::npos) return true;
    static const char *const meta[] = { ".png", ".jpg", ".jpeg", ".gif", ".txt", ".md", ".pdf", ".url", ".html", ".htm" };
    for (const char *e : meta) {
        size_t n = std::strlen(e);
        if (key.size() > n && key.compare(key.size() - n, n, e) == 0) return false;
    }
    return true;
}
std::string area_of(const std::string &key) {
    size_t s = key.find('/');
    return s == std::string::npos ? std::string("(root)") : key.substr(0, s);
}
}  // namespace

// The enabled mods of a profile, loaded as the game loads them, and where they collide:
// game files two mods both replace (the first in the profile wins, as in the game), and the
// mods' own <Compatibility> declarations. JSON; the caller frees it.
extern "C" char *ff7_mods_conflicts_json(const char *profile_path) {
    ff7_mods_load(profile_path, "");
    { std::lock_guard<std::mutex> dl(g.lock); g_dirs.clear(); }   // no hext pass follows
    std::lock_guard<std::mutex> lk(g.lock);
    struct Pair { int files = 0; std::map<std::string, int> areas; std::vector<std::string> examples; bool conditional = false; };
    std::map<std::pair<int, int>, Pair> pairs;               // (winner, loser)
    for (const auto &kv : g.map) {
        if (!is_game_file(kv.first) || kv.second.size() < 2) continue;
        const int w = kv.second[0].mod;
        std::vector<int> seen{ w };
        for (size_t i = 1; i < kv.second.size(); i++) {
            const int l = kv.second[i].mod;
            if (std::find(seen.begin(), seen.end(), l) != seen.end()) continue;
            seen.push_back(l);
            Pair &p = pairs[{ w, l }];
            p.files++;
            p.areas[area_of(kv.first)]++;
            if (p.examples.size() < 6) p.examples.push_back(kv.first);
            if (kv.second[0].cond && kv.second[0].cond->has_runtime_conditions) p.conditional = true;
        }
    }
    std::string j = "{\"mods\":[";
    for (size_t i = 0; i < g.mods.size(); i++) {
        const Mod &m = *g.mods[i];
        j += std::string(i ? "," : "") + "{\"file\":\"" + jesc(m.name) + "\",\"id\":\"" + jesc(lower(m.info.id)) +
             "\",\"name\":\"" + jesc(m.info.name.empty() ? m.name : m.info.name) + "\"}";
    }
    j += "],\"overlaps\":[";
    bool first = true;
    for (const auto &kv : pairs) {
        const Pair &p = kv.second;
        std::vector<std::pair<int, std::string>> areas;
        for (const auto &a : p.areas) areas.push_back({ a.second, a.first });
        std::sort(areas.rbegin(), areas.rend());
        j += std::string(first ? "" : ",") + "{\"winner\":" + std::to_string(kv.first.first) + ",\"loser\":" +
             std::to_string(kv.first.second) + ",\"files\":" + std::to_string(p.files) + ",\"conditional\":" +
             (p.conditional ? "true" : "false") + ",\"areas\":[";
        for (size_t i = 0; i < areas.size() && i < 5; i++)
            j += std::string(i ? "," : "") + "{\"area\":\"" + jesc(areas[i].second) + "\",\"files\":" + std::to_string(areas[i].first) + "}";
        j += "],\"examples\":[";
        for (size_t i = 0; i < p.examples.size(); i++) j += std::string(i ? "," : "") + "\"" + jesc(p.examples[i]) + "\"";
        j += "]}";
        first = false;
    }
    // <Compatibility>: Forbid against another enabled mod; Require of a mod not enabled
    j += "],\"forbids\":[";
    first = true;
    for (size_t i = 0; i < g.mods.size(); i++)
        for (const auto &f : g.mods[i]->info.compat_forbids)
            for (size_t k = 0; k < g.mods.size(); k++)
                if (k != i && lower(g.mods[k]->info.id) == f.mod_id) {
                    j += std::string(first ? "" : ",") + "{\"mod\":" + std::to_string(i) + ",\"other\":" + std::to_string(k) +
                         ",\"why\":\"" + jesc(f.description) + "\"}";
                    first = false;
                }
    j += "],\"requires\":[";
    first = true;
    for (size_t i = 0; i < g.mods.size(); i++)
        for (const auto &r : g.mods[i]->info.compat_requires) {
            bool have = false;
            for (const auto &o : g.mods) if (lower(o->info.id) == r.mod_id) have = true;
            if (have) continue;
            j += std::string(first ? "" : ",") + "{\"mod\":" + std::to_string(i) + ",\"id\":\"" + jesc(r.mod_id) +
                 "\",\"why\":\"" + jesc(r.description) + "\"}";
            first = false;
        }
    // <OrderConstraints> the profile's order broke; the game loads them in the mods' order
    j += "],\"reordered\":[";
    first = true;
    for (const auto &mv : g.order_moves) {
        int a = -1, b = -1;
        for (size_t i = 0; i < g.mods.size(); i++) {
            if (g.mods[i].get() == mv.who) a = (int)i;
            if (g.mods[i].get() == mv.other) b = (int)i;
        }
        if (a < 0 || b < 0) continue;
        j += std::string(first ? "" : ",") + "{\"mod\":" + std::to_string(a) + ",\"other\":" + std::to_string(b) +
             ",\"below\":" + (mv.below ? "true" : "false") + "}";
        first = false;
    }
    j += "],\"settings\":[";
    first = true;
    for (const auto &sc : g.setting_changes) {
        int a = -1;
        for (size_t i = 0; i < g.mods.size(); i++) if (g.mods[i].get() == sc.mod) a = (int)i;
        if (a < 0) continue;
        j += std::string(first ? "" : ",") + "{\"mod\":" + std::to_string(a) + ",\"option\":\"" + jesc(sc.option) +
             "\",\"value\":\"" + jesc(sc.value) + "\"}";
        first = false;
    }
    j += "]}";
    char *out = (char *)std::malloc(j.size() + 1);
    if (out) std::memcpy(out, j.c_str(), j.size() + 1);
    return out;
}

extern "C" unsigned ff7_mods_count(void) {
    std::lock_guard<std::mutex> lk(g.lock);
    return (unsigned)g.map.size();
}

// The folders 7th Heaven watches, most specific first (GameLauncher MonitorPaths: the
// data folder and FFNx's texture folder, then Settings.ExtraFolders -- FFNx's direct/
// (LGP entries: a mod's char/x.hrc is read as direct/char/x.hrc), music/, sfx/, ... --
// then the game root). A game path under one of them is looked up with that prefix taken off. Under g.lock.
static std::vector<std::string> watched_prefixes() {
    static const char *const kExtra[] = { "ambient/", "direct/", "lighting/", "mesh/", "music/", "override/",
                                          "save/", "sfx/", "shaders/", "time/", "voice/", "widescreen/" };
    std::vector<std::string> prefixes = { "data/lang-" + g.language + "/", "data/", "mods/textures/" };
    for (const char *e : kExtra) prefixes.push_back(e);
    prefixes.push_back("");
    return prefixes;
}

// Could an active mod supply a file under rel_prefix? The same prefixes as ff7_mods_redirect, every override counted
// (a Conditional folder's files too: their conditions are decided at run time). One pass over the keys.
extern "C" int ff7_mods_has_prefix(const char *rel_prefix) {
    if (!rel_prefix) return 0;
    std::lock_guard<std::mutex> lk(g.lock);
    if (g.map.empty()) return 0;
    const std::string rp = norm_key(rel_prefix);
    std::vector<std::string> keys;   // what a key must start with to be served under rel_prefix
    for (const std::string &p : watched_prefixes()) {
        if (rp.compare(0, p.size(), p) == 0) keys.push_back(rp.substr(p.size()));
        else if (p.compare(0, rp.size(), rp) == 0) return 1;   // a watched folder inside it ("mods/" holds mods/textures/)
    }
    for (const std::string &k : keys) if (k.empty()) return 1;   // the watched folder itself: any key is served there
    for (const auto &e : g.map)
        for (const std::string &k : keys)
            if (e.first.compare(0, k.size(), k) == 0) return 1;
    return 0;
}

extern "C" int ff7_mods_cache_sync(int on) {
    return g_cache_sync.exchange(on < 0 ? -1 : on ? 1 : 0);
}

extern "C" void ff7_mods_cache_stop(int (*stop)(void *ctx), void *ctx) {
    g_cache_stop.store(nullptr);
    g_cache_stop_ctx.store(ctx);
    g_cache_stop.store(stop);
}

extern "C" void ff7_mods_keep_post_shaders(int on) {
    std::lock_guard<std::mutex> lk(g.lock);
    g_keep_post_shaders = on != 0;
}

// Under g.lock: the override that serves rel (normalised) now, after `skip` active ones; null when no active mod
// replaces it. ff7_mods_redirect and ff7_mods_source both choose through here, so they always agree.
static const Override *pick_locked(const std::string &rel, unsigned skip) {
    if (refused_locked(rel)) return nullptr;   // the game's own file, whatever the mods (Prepare's plan refuses alike)
    for (const std::string &p : watched_prefixes()) {
        if (rel.compare(0, p.size(), p) != 0) continue;
        const std::string key = rel.substr(p.size());
        auto it = g.map.find(key);
        if (it == g.map.end()) continue;
        // VFile.MapFile: the first override whose folder is active for this file wins.
        // (ff7_mods_redirect_nth: the nth active one, for a caller that needs the one below.)
        unsigned left = skip;
        for (const Override &c : it->second) if (cond_active(c.cond, key)) { if (left) { left--; continue; } return &c; }
    }
    return nullptr;
}

// Under g.lock: an override's name as ff7_mods_source gives it, "<mod index><a: archive entry | h: host file>:<file>".
// 1, or -1 if buf is too small.
static int source_name_locked(const Override &o, char *buf, unsigned n) {
    const bool entry = g.mods[o.mod]->iro && !o.host;
    const int w = std::snprintf(buf, n, "%d%c:%s", o.mod, entry ? 'a' : 'h', o.file.c_str());
    return w > 0 && (unsigned)w < n ? 1 : -1;
}

static thread_local unsigned long long g_served_hash = 0;   // ff7_mods_served_hash: this thread's last redirect

// rel is one of the game's save files: save/saveNN.ff7 of the game folder
static bool game_save(const std::string &rel) {
    const std::string p = clean_rel(rel);
    return p.size() == 15 && p.compare(0, 5, "save/") == 0 && save_number(p) >= 0;
}

// skip: the active mods passed over (_nth); write: the file may be written, so it is one on the card; own: mods.h
// ff7_mods_redirect_own, or null
static const char *redirect(const char *rel_in, const char *own, unsigned skip, bool write, char *buf, unsigned n) {
    g_served_hash = 0;
    if (!rel_in || !n) return nullptr;
    std::lock_guard<std::mutex> lk(g.lock);
    if (g.map.empty()) return nullptr;
    const std::string rel = norm_key(rel_in);
    const Override *pick = pick_locked(rel, skip);
    if (!pick) return nullptr;
    const Override &o = *pick;
    Mod &m = *g.mods[o.mod];
    const bool save = own && game_save(rel);
    if (save && save_there(own)) return nullptr;   // the player's own file wins
    std::string host = m.iro && !o.host ? entry_path(m, o.mod, o.file, write || below_save(rel)) : o.file;
    if (host.empty()) return nullptr;
    if (save && write) {   // the mod's is never written: it becomes the player's own first. If it cannot, own opens all the same
        const std::string to = own;
        if (const size_t slash = to.rfind('/'); slash != std::string::npos) mkdirs(to.substr(0, slash));
        std::fprintf(stderr, copy_save(host, to) ? "[mods] %s: copied to %s, the player's own save file from now on\n"
                                                 : "[mods] %s: cannot be copied to %s: the game starts that file anew\n", host.c_str(), own);
        return nullptr;
    }
    char name[600];
    if (source_name_locked(o, name, sizeof name) > 0) g_served_hash = ff7_paths_hash(name, 0);
    std::snprintf(buf, n, "%s", host.c_str());
    return buf;
}

extern "C" const char *ff7_mods_redirect(const char *rel, char *buf, unsigned n) { return redirect(rel, nullptr, 0, false, buf, n); }
extern "C" const char *ff7_mods_redirect_own(const char *rel, const char *own, int write, char *buf, unsigned n) {
    return redirect(rel, own, 0, write != 0, buf, n);
}

extern "C" int ff7_mods_save_number(const char *path) { return path ? save_number(path) : -1; }
extern "C" int ff7_mods_keep_save(const char *file, const char *trash) {
    std::lock_guard<std::mutex> lk(g_keep_lock);
    return keep_save(file, trash);
}
extern "C" void ff7_mods_aside_of(const char *path, const char *cache, char *buf, unsigned n) {
    const std::string p = path, pre = std::string(cache) + "/";
    const std::string name = p.compare(0, pre.size(), pre) == 0 && p.find('/', pre.size()) == std::string::npos ? p.substr(pre.size()) : "";
    std::snprintf(buf, n, "%s%s", name.size() > 200 ? "" : "@", name.size() > 200 ? "" : name.c_str());
}
extern "C" int ff7_mods_rescue_save(const char *file, const char *files) { return rescue_deleted(file, files); }
extern "C" void ff7_mods_rescue_archive(const char *archive, const char *files) {
    const std::string path = archive;
    const std::string folder = join(files, "modcache/" + cache_name(path.substr(path.rfind('/') + 1)));
    IroArchive a;
    if (is_dir(folder) && a.open(path)) rescue_entries(a, nullptr, folder, files, true);
}
extern "C" void ff7_mods_test_save_fault(int (*fault)(const char *step, const char *path)) { g_save_fault.store(fault); }

extern "C" unsigned long long ff7_mods_served_hash(void) { return g_served_hash; }

extern "C" int ff7_mods_copy_unused(const char *copy) {
    if (!copy) return 0;
    std::lock_guard<std::mutex> lk(g.lock);
    int mi = 0;
    const IroArchive::Entry *e = entry_at(copy, &mi);
    return e && g.mods[mi]->reads_in_place(*e);
}

extern "C" int ff7_mods_direct(void) { return direct_off() == nullptr; }

extern "C" void ff7_mods_in_place_folders(ff7_mods_folder_cb cb, void *ctx) {
    std::lock_guard<std::mutex> lk(g.lock);
    if (!is_game_cache(g.cache) || direct_off()) return;
    for (const auto &mp : g.mods) {
        const Mod &m = *mp;
        if (!m.iro) continue;
        const std::vector<IroArchive::Entry> &es = m.iro->entries();
        if (m.in_place.empty() && std::any_of(es.begin(), es.end(), [](const IroArchive::Entry &e) { return (e.flags & 0xFu) == 0; })) continue;
        cb(m.cache_dir.c_str(), m.cache_trusted, (unsigned)std::count(m.in_place.begin(), m.in_place.end(), 1), ctx);
    }
}

extern "C" const char *ff7_mods_path_now(const char *path, char *buf, unsigned n) {
    if (!path || !n) return nullptr;
    std::lock_guard<std::mutex> lk(g.lock);
    int mi = 0;
    const IroArchive::Entry *e = entry_at(path, &mi);
    const std::string p = e ? entry_path(*g.mods[mi], mi, e->name, false) : std::string();
    if (p.empty() || p.size() >= n) return nullptr;
    std::memcpy(buf, p.c_str(), p.size() + 1);
    return buf;
}

// Which mod file ff7_mods_redirect would serve rel with right now, named without touching the card (no stat, no
// extraction). For a cache keyed on what a path opens (FFNx nx-0024's kept textures): a Conditional folder can change
// the answer during the run, the mods themselves cannot. Whether the open then really served it (the extraction can
// fail) is ff7_mods_served_hash's.
extern "C" int ff7_mods_source(const char *rel_in, char *buf, unsigned n) {
    if (!rel_in || !n) return -1;
    std::lock_guard<std::mutex> lk(g.lock);
    if (g.map.empty()) return 0;
    const Override *o = pick_locked(norm_key(rel_in), 0);
    if (!o) return 0;
    return source_name_locked(*o, buf, n);
}

// The nth mod's copy of a game file (0 = the one ff7_mods_redirect gives), for FFNx's field chunk
// loader: a model list that is too short for the scripts falls back to the next mod's (#122).
extern "C" const char *ff7_mods_redirect_nth(const char *rel, unsigned nth, char *buf, unsigned n) {
    return redirect(rel, nullptr, nth, false, buf, n);
}
