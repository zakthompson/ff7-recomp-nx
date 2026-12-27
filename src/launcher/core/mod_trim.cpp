// mod_trim.cpp - Mod Trimmer (GitHub #106): delete, for good, the files of a mod that its chosen
// options never use, to save storage. Launcher only (libff7launcher.so); the game never runs it.
//
// A mod.xml lists its folders (ModFolder / Conditional), each active or not by its ActiveWhen. The
// game reads a mod's files from its active folders only (src/mods/mods.cpp, as 7th Heaven), so a
// file that lies only under folders that are inactive for the chosen options is never read. Those
// are the files removed. Kept, whatever the options:
//   - everything outside the declared folders (mod.xml, previews, hext/ at the root, readme...),
//     and a mod with no declared folders is not trimmed at all (its root is the mod);
//   - folders whose ActiveWhen can change without the player touching the options: FFNx.toml
//     values (ffnx_*), the game language, options the launcher sets to match the frame rate
//     (FFNxConfig ff7_fps_limiter) and options other installed mods' <Compatibility> Settings set;
//   - the pictures mod.xml names (PreviewFile), wherever they are.
// An .iro is rewritten to a new file next to it (entries copied as stored, never recompressed),
// read back and checked against what was copied, and only then put in place of the old one.
//
// NX (M4b-R27): copied from upstream's src/android/mod_trim.cpp (c5209b6; the same text at upstream/main) without its JNI
// glue. run_trim, trim_progress and trim_cancel are in ff7l (mod_trim.hpp). Departures, each marked NX below: free space
// through ff7l::free_space (M4b-R24); the new archive replaces the old through rename_replace (Horizon's rename never
// replaces); a mod must lie directly in mods/ and not be a link; a ModFolder or PreviewFile that is not a path inside the
// mod is never matched. Nothing is deleted by a path built from mod.xml: files are listed from the mod's own tree.
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <functional>
#include <mutex>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>
#include "fs_priority.hpp"
#include "fsutil.hpp"
#include "log.hpp"
#include "iro.hpp"
#include "mod_trim.hpp"
#include "modinfo.hpp"
#include "mods.h"   // ff7_mods_save_number
#include "pace_gate.hpp"

namespace {
using namespace ff7mods;

std::atomic<unsigned long long> g_done{0}, g_total{0};
std::atomic<bool> g_cancel{false};
std::function<bool()> g_step_hook;   // NX: tests only: false = the write fails here
std::atomic<bool> g_rewriting{false};   // NX: an archive rewrite is writing its .trimming
std::mutex g_swap;                    // NX: the swap of an archive and recover_trim do not interleave

std::string lower(std::string s) {
    for (char &c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}
// A path inside a mod as a key: lower case, '/', no leading or trailing '/' or "./".
std::string key_of(std::string s) {
    for (char &c : s) c = c == '\\' ? '/' : (char)std::tolower((unsigned char)c);
    while (s.compare(0, 2, "./") == 0) s.erase(0, 2);
    while (!s.empty() && s[0] == '/') s.erase(0, 1);
    while (!s.empty() && s.back() == '/') s.pop_back();
    return s == "." ? std::string() : s;
}
bool under(const std::string &key, const std::string &folder) {
    return folder.empty() || (key.size() > folder.size() && key.compare(0, folder.size(), folder) == 0 && key[folder.size()] == '/');
}
std::string esc(const std::string &s) {
    std::string o;
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') { o += '\\'; o += (char)c; }
        else if (c == '\n') o += "\\n";
        else if (c < 0x20) continue;
        else o += (char)c;
    }
    return o;
}
std::string read_file(const std::string &p) {
    std::FILE *f = std::fopen(p.c_str(), "rb");
    if (!f) return std::string();
    std::string s;
    char buf[65536];
    size_t r;
    while ((r = std::fread(buf, 1, sizeof buf, f)) > 0) s.append(buf, r);
    std::fclose(f);
    return s;
}
bool is_dir(const std::string &p) { struct stat st; return stat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode); }

// A mod's mod.xml (folder or archive); false if it has none or it can't be read.
bool load_info(const std::string &path, ModInfo &m, std::string &err) {
    std::string xml;
    if (is_dir(path)) {
        xml = read_file(path + "/mod.xml");
        if (xml.empty()) xml = read_file(path + "/Mod.xml");
    } else {
        IroArchive a;
        if (!a.open(path)) { err = a.error(); return false; }
        std::vector<uint8_t> v;
        if (a.read("mod.xml", v)) xml.assign(v.begin(), v.end());
    }
    if (xml.size() >= 3 && (uint8_t)xml[0] == 0xEF && (uint8_t)xml[1] == 0xBB && (uint8_t)xml[2] == 0xBF) xml.erase(0, 3);
    if (xml.empty()) { err = "this mod has no mod.xml, so all of it is used"; return false; }
    return parse_mod_xml(xml, m, err);
}

// The option ids of `self` that can change at game start without the player: set to match the
// frame rate (src/mods/mods.cpp, ff7_fps_limiter) or by another mod's <Compatibility> Setting.
std::set<std::string> volatile_options(const ModInfo &self, const std::string &self_path, const std::string &mods_dir) {
    std::set<std::string> v;
    for (size_t i = 0; i < self.ffnx_config.size() && i < self.ffnx_config_when.size(); i++)
        if (lower(self.ffnx_config[i].first) == "ff7_fps_limiter")
            for (const auto &w : self.ffnx_config_when[i]) v.insert(lower(w.first));
    const std::string id = lower(self.id);
    if (id.empty() || mods_dir.empty()) return v;
    DIR *d = opendir(mods_dir.c_str());
    if (!d) return v;
    while (dirent *e = readdir(d)) {
        std::string n = e->d_name;
        if (n == "." || n == "..") continue;
        std::string p = mods_dir + "/" + n;
        if (p == self_path) continue;
        const bool iro = n.size() > 4 && lower(n.substr(n.size() - 4)) == ".iro";
        if (!iro && !is_dir(p)) continue;
        ModInfo o;
        std::string err;
        if (!load_info(p, o, err)) continue;
        for (const auto &cs : o.compat_settings)
            if (cs.mod_id == id) v.insert(cs.their_id);
    }
    closedir(d);
    return v;
}

enum Tri { False, True, Unknown };

struct Eval {
    const OptionValues &opts;
    const std::set<std::string> &vol;
    Tri leaf(const std::string &spec) const {
        static const char *ops[] = { "!=", "<=", ">=", "=", "<", ">" };
        size_t at = std::string::npos;
        for (const char *o : ops) { size_t p = spec.find(o); if (p != std::string::npos && p < at) at = p; }
        std::string id = at == std::string::npos ? std::string() : lower(spec.substr(0, at));
        id.erase(0, id.find_first_not_of(" \t\r\n"));
        if (!id.empty()) id.erase(id.find_last_not_of(" \t\r\n") + 1);
        if (id.compare(0, 5, "ffnx_") == 0 || vol.count(id)) return Unknown;
        return option_spec_active(spec, opts) ? True : False;
    }
    Tri operator()(const ActiveWhen *aw) const {
        if (!aw) return True;
        switch (aw->kind) {
        case ActiveWhen::And: {
            Tri r = True;
            for (auto &c : aw->children) { Tri t = (*this)(c.get()); if (t == False) return False; if (t == Unknown) r = Unknown; }
            return r;
        }
        case ActiveWhen::Or: {
            Tri r = False;
            for (auto &c : aw->children) { Tri t = (*this)(c.get()); if (t == True) return True; if (t == Unknown) r = Unknown; }
            return r;
        }
        case ActiveWhen::Not: {
            if (aw->children.empty()) return False;
            Tri t = (*this)(aw->children[0].get());
            return t == Unknown ? Unknown : (t == True ? False : True);
        }
        case ActiveWhen::GameLanguage: return Unknown;   // Settings can change the language
        case ActiveWhen::Option:
        default: return leaf(aw->text);
        }
    }
};

struct Plan {
    std::string error;
    bool iro = false;
    std::vector<std::string> folders_kept, folders_dropped;   // declared folders (as written)
    std::vector<std::string> keep_folders, drop_folders;       // their keys
    std::set<std::string> previews;                            // keys never removed
    bool trims = false;                                        // the mod declares folders at all
    bool removable(const std::string &key) const {
        if (!trims || previews.count(key) || key == "mod.xml") return false;
        bool in_drop = false;
        for (const std::string &f : keep_folders) if (under(key, f)) return false;
        for (const std::string &f : drop_folders) if (under(key, f)) in_drop = true;
        return in_drop;
    }
};

// NX: a mod.xml path is inside the mod: no "..", no absolute path, no ':' (a device on Horizon), no NUL
bool inside_mod(const std::string &s) {
    if (s.find(':') != std::string::npos || s.find('\0') != std::string::npos) return false;
    if (!s.empty() && (s[0] == '/' || s[0] == '\\')) return false;
    for (size_t at = 0; at <= s.size();) {
        size_t e = s.find_first_of("/\\", at);
        if (e == std::string::npos) e = s.size();
        if (s.compare(at, e - at, "..") == 0) return false;
        at = e + 1;
    }
    return true;
}

Plan make_plan(const std::string &path, const OptionValues &chosen, const std::string &mods_dir) {
    Plan p;
    ModInfo m;
    if (!load_info(path, m, p.error)) return p;
    p.iro = !is_dir(path);
    if (m.mod_folders.empty() && m.conditionals.empty()) { p.error = "this mod has no optional folders: all of its files are used"; return p; }
    p.trims = true;
    const OptionValues opts = m.values(chosen);
    const std::set<std::string> vol = volatile_options(m, path, mods_dir);
    Eval ev{ opts, vol };
    auto add = [&](const std::string &folder, const ActiveWhen *aw) {
        const std::string k = key_of(folder);
        // the mod's root as a folder: never dropped (its mod.xml, hext and pictures are there). NX: nor a folder that is
        // not a path inside the mod (mod.xml is untrusted): it is kept, whatever its ActiveWhen
        if (!k.empty() && inside_mod(folder) && ev(aw) == False) { p.drop_folders.push_back(k); p.folders_dropped.push_back(folder); }
        else { p.keep_folders.push_back(k); p.folders_kept.push_back(folder); }
    };
    for (const ConditionalFolder &c : m.conditionals) add(c.folder, c.active_when.get());
    for (const ModFolder &f : m.mod_folders) add(f.folder, f.active_when.get());
    if (!m.preview_file.empty()) p.previews.insert(key_of(m.preview_file));
    for (const ConfigOption &o : m.options)
        for (const std::string &pf : o.value_previews) if (!pf.empty()) p.previews.insert(key_of(pf));
    return p;
}

// ---------------------------------------------------------------- folder mods
struct DiskFile { std::string rel, key; unsigned long long size; };
// NX: sizes from the listing, no lookup per file (fsutil.hpp list_entries); a cancel ends it (the caller deletes nothing then)
void list_tree(const std::string &root, const std::string &rel, std::vector<DiskFile> &out, std::vector<std::string> &dirs,
               PaceGate &gate) {
    const size_t first = dirs.size();
    ff7l::list_entries(rel.empty() ? root : root + "/" + rel, &gate, [&](const ff7l::DirEntry &e) {
        const std::string r = rel.empty() ? e.name : rel + "/" + e.name;
        if (e.type == 'd') dirs.push_back(r);
        else if (e.type == 'f') out.push_back({ r, key_of(r), (unsigned long long)e.size });
        return !g_cancel;
    });
    const std::vector<std::string> below(dirs.begin() + (long)first, dirs.end());
    for (const std::string &r : below) {
        if (g_cancel) return;
        list_tree(root, r, out, dirs, gate);
    }
}

// ---------------------------------------------------------------- archives
void utf8_to_utf16le(const std::string &s, std::string &out) {
    out.clear();
    auto put = [&](uint32_t u) { out += (char)(u & 0xFF); out += (char)(u >> 8); };
    for (size_t i = 0; i < s.size();) {
        unsigned char c = (unsigned char)s[i];
        uint32_t cp; int n;
        if (c < 0x80) { cp = c; n = 1; }
        else if ((c >> 5) == 6) { cp = c & 0x1F; n = 2; }
        else if ((c >> 4) == 14) { cp = c & 0x0F; n = 3; }
        else { cp = c & 0x07; n = 4; }
        for (int k = 1; k < n && i + k < s.size(); k++) cp = (cp << 6) | ((unsigned char)s[i + k] & 0x3F);
        i += n;
        if (cp >= 0x10000) { cp -= 0x10000; put(0xD800 + (cp >> 10)); put(0xDC00 + (cp & 0x3FF)); }
        else put(cp);
    }
}

uint64_t fnv(uint64_t h, const uint8_t *p, size_t n) {
    for (size_t i = 0; i < n; i++) { h ^= p[i]; h *= 0x100000001B3ull; }
    return h;
}

bool seek(std::FILE *f, uint64_t off) { return fseeko(f, (off_t)off, SEEK_SET) == 0; }

// Copy `len` bytes at `off` of `in` to `out`, hashing them; false on a short read/write or cancel.
bool copy_range(std::FILE *in, uint64_t off, uint32_t len, std::FILE *out, uint64_t &h) {
    static thread_local std::vector<uint8_t> buf(1 << 20);
    if (!seek(in, off)) return false;
    while (len) {
        if (g_step_hook && !g_step_hook()) return false;   // NX: tests only
        if (g_cancel) return false;
        size_t n = std::min<size_t>(len, buf.size());
        if (std::fread(buf.data(), 1, n, in) != n) return false;
        h = fnv(h, buf.data(), n);
        if (out && std::fwrite(buf.data(), 1, n, out) != n) return false;
        len -= (uint32_t)n;
        g_done += n;
    }
    return true;
}

std::string trim_iro(const std::string &path, const Plan &p, bool run, unsigned long long &files_out,
                     unsigned long long &bytes_out, unsigned long long &files_kept, unsigned long long &bytes_kept) {
    // NX: the entries are copied and the archive closed at once: its FILE* must not be open on the original when it is
    // replaced (Horizon may refuse to unlink an open file)
    std::vector<IroArchive::Entry> keep;
    {
        IroArchive a;
        if (!a.open(path)) return a.error();
        for (const auto &e : a.entries()) {
            if (p.removable(key_of(e.name))) { files_out++; bytes_out += e.length; }
            else { keep.push_back(e); files_kept++; bytes_kept += e.length; }
        }
    }
    if (!run || files_out == 0) return std::string();

    uint32_t hdr[4];
    std::FILE *in = std::fopen(path.c_str(), "rb");
    if (!in) return "cannot open the mod";
    if (std::fread(hdr, 4, 4, in) != 4) { std::fclose(in); return "cannot read the mod"; }
    const uint32_t version = hdr[1] < 0x10001u ? 0x10001u : hdr[1];   // 8-byte offsets
    // the directory: entry size, name size, UTF-16LE name, flags, i64 offset, i32 length
    std::vector<std::string> names(keep.size());
    uint64_t dir_bytes = 4;
    for (size_t i = 0; i < keep.size(); i++) {
        utf8_to_utf16le(keep[i].name, names[i]);
        if (4 + names[i].size() + 16 > 0xFFFF) { std::fclose(in); return "a file name in the mod is too long"; }
        dir_bytes += 4 + names[i].size() + 16;
    }
    const std::string dir = path.substr(0, path.find_last_of('/'));
    const unsigned long long free_b = ff7l::free_space(dir);   // NX: M4b-R24 (0 = unknown, as a failed statvfs was)
    if (free_b != 0) {
        unsigned long long need = bytes_kept + dir_bytes + (64ull << 20);
        if (free_b < need) {
            std::fclose(in);
            char b[200];
            std::snprintf(b, sizeof b, "not enough free space: trimming writes the kept part (%.1f GB) as a new file first, "
                          "and only %.1f GB is free", need / 1e9, free_b / 1e9);
            return b;
        }
    }
    const std::string tmp = path + ".trimming";
    struct Rewriting { Rewriting() { g_rewriting = true; } ~Rewriting() { g_rewriting = false; } } rewriting;   // recover_trim leaves .trimming alone
    // NX: a trimmed copy past FAT32's 4 GB is a big file on the Switch (it is renamed over the mod, and stays one)
    if (ff7l::needs_big_file(16 + dir_bytes + bytes_kept)) ff7l::create_big_file(tmp);
    std::FILE *out = std::fopen(tmp.c_str(), "wb");
    if (!out) { std::fclose(in); return "cannot write next to the mod"; }
    g_done = 0;
    g_total = bytes_kept * 2;          // copy, then read back
    std::string err;
    const uint64_t data_at = 16 + dir_bytes;
    uint32_t h2[4] = { hdr[0], version, hdr[2], 16u };
    bool ok = std::fwrite(h2, 4, 4, out) == 4;
    int32_t count = (int32_t)keep.size();
    ok = ok && std::fwrite(&count, 4, 1, out) == 1;
    uint64_t at = data_at;
    for (size_t i = 0; ok && i < keep.size(); i++) {
        uint16_t sz[2] = { (uint16_t)(4 + names[i].size() + 16), (uint16_t)names[i].size() };
        int64_t off = (int64_t)at;
        ok = std::fwrite(sz, 2, 2, out) == 2 && std::fwrite(names[i].data(), 1, names[i].size(), out) == names[i].size() &&
             std::fwrite(&keep[i].flags, 4, 1, out) == 1 && std::fwrite(&off, 8, 1, out) == 1 &&
             std::fwrite(&keep[i].length, 4, 1, out) == 1;
        at += keep[i].length;
    }
    std::vector<uint64_t> hashes(keep.size(), 0xCBF29CE484222325ull);
    for (size_t i = 0; ok && i < keep.size(); i++) ok = copy_range(in, keep[i].offset, keep[i].length, out, hashes[i]);
    std::fclose(in);
    if (std::fflush(out) != 0 || fsync(fileno(out)) != 0) ok = false;
    if (std::fclose(out) != 0) ok = false;
    if (!ok) { std::remove(tmp.c_str()); return g_cancel ? "cancelled" : "writing the trimmed mod failed (is the storage full?)"; }

    // read the new archive back: the same entries, and the same bytes in each
    {
        IroArchive b;
        if (!b.open(tmp)) err = "the trimmed mod can't be read back: " + b.error();
        else if (b.entries().size() != keep.size()) err = "the trimmed mod lists the wrong number of files";
        std::FILE *chk = err.empty() ? std::fopen(tmp.c_str(), "rb") : nullptr;
        if (err.empty() && !chk) err = "cannot read the trimmed mod back";
        for (size_t i = 0; err.empty() && i < keep.size(); i++) {
            const auto &e = b.entries()[i];
            if (e.name != keep[i].name || e.flags != keep[i].flags || e.length != keep[i].length) { err = "the trimmed mod's list differs at " + e.name; break; }
            uint64_t h = 0xCBF29CE484222325ull;
            if (!copy_range(chk, e.offset, e.length, nullptr, h)) { err = g_cancel ? "cancelled" : "cannot read " + e.name + " back"; break; }
            if (h != hashes[i]) { err = "the trimmed mod's copy of " + e.name + " differs"; break; }
        }
        if (chk) std::fclose(chk);
    }
    if (!err.empty()) { std::remove(tmp.c_str()); return err; }
    // NX: Horizon's rename never replaces, and ff7_rename_replace unlinks the target before its retry: a mod that must not be
    // lost goes through ff7_replace_keep_bak (the original set aside as <mod>.bak, put back if the new copy cannot go in).
    // The trimmed copy is removed only while the mod is at `path`: if even the put-back failed, the original is at .bak and
    // the new copy at .trimming, and recover_trim (at the next run_trim and ModLibrary::load) settles it.
    const std::string bak = path + ".bak";
    std::lock_guard<std::mutex> swap(g_swap);
    if (!ff7l::replace_keep_bak(tmp, path, bak)) {
        if (ff7l::is_file(path)) std::remove(tmp.c_str());
        return "cannot replace the mod with the trimmed copy";
    }
    bool good = false;
    {
        IroArchive c;
        good = c.open(path) && c.entries().size() == keep.size();
    }
    if (!good) {   // the new copy does not read back from its place: the original goes back
        if (ff7l::rename_replace(bak, path)) return "the trimmed mod does not read back; the original was put back";
        return "the trimmed mod does not read back; the original is kept as " + bak + " and is recovered at the next start";
    }
    std::remove(bak.c_str());
    return std::string();
}

std::string trim_folder(const std::string &path, const Plan &p, bool run, unsigned long long &files_out,
                        unsigned long long &bytes_out, unsigned long long &files_kept, unsigned long long &bytes_kept) {
    std::vector<DiskFile> files;
    std::vector<std::string> dirs;
    PaceGate gate(true);   // NX: an unpacked mod can be tens of thousands of files: paced, at the background file priority
    const BackgroundFsPriority priority(true);
    list_tree(path, "", files, dirs, gate);
    if (g_cancel) return "cancelled";
    std::vector<const DiskFile *> drop;
    for (const DiskFile &f : files) {
        // NX: a saveNN.ff7 stays: the game may have written the player's progress into it (mods.h, The player's saves)
        if (p.removable(f.key) && ff7_mods_save_number(f.key.c_str()) < 0) { drop.push_back(&f); files_out++; bytes_out += f.size; }
        else { files_kept++; bytes_kept += f.size; }
    }
    if (!run) return std::string();
    g_done = 0;
    g_total = drop.size();
    size_t failed = 0;
    files_out = bytes_out = 0;                  // from here: what was really removed
    std::string err;
    for (const DiskFile *f : drop) {
        if (g_cancel) { err = "cancelled"; break; }
        PaceGate::Op op(&gate);
        if (unlink((path + "/" + f->rel).c_str()) != 0) failed++;
        else { files_out++; bytes_out += f->size; }
        g_done++;
    }
    std::sort(dirs.begin(), dirs.end(), [](const std::string &a, const std::string &b) { return a.size() > b.size(); });
    // (upstream's sweep: every empty folder in the mod goes, not only those this trim emptied)
    for (const std::string &d : dirs) {
        PaceGate::Op op(&gate);
        rmdir((path + "/" + d).c_str());     // only the ones now empty go
    }
    if (failed && err.empty()) err = std::to_string(failed) + (failed == 1 ? " file" : " files") + " could not be removed";
    return err;
}

}  // namespace

namespace ff7l {

// NX: the mod is a file or folder directly in mods_dir (when it is given), by that name, and not a link
static bool mod_is_confined(const std::string &path, const std::string &mods_dir, std::string &why) {
    const size_t slash = path.find_last_of('/');
    const std::string name = slash == std::string::npos ? path : path.substr(slash + 1);
    if (name.empty() || name == "." || name == ".." || path.find('\0') != std::string::npos) { why = "not a mod in the mod folder"; return false; }
    if (!mods_dir.empty()) {
        std::string md = mods_dir;
        while (md.size() > 1 && md.back() == '/') md.pop_back();
        if (slash == std::string::npos || path.substr(0, slash) != md) { why = "not a mod in the mod folder"; return false; }
    }
    struct stat st;
    if (lstat(path.c_str(), &st) != 0) { why = "cannot open the mod"; return false; }
    if (S_ISLNK(st.st_mode)) { why = "a link is not trimmed"; return false; }
    return true;
}

// NX: a trimmed archive that is whole: its directory's entries end exactly at the end of the file (the copy writes the
// directory first and the data after it, in order, so a stopped copy is shorter)
static bool whole_iro(const std::string &path) {
    IroArchive a;
    if (!a.open(path)) return false;
    uint64_t end = 16;
    for (const auto &e : a.entries()) end = std::max<uint64_t>(end, e.offset + e.length);
    return (int64_t)end <= ff7l::file_size(path);
}

void recover_trim(const std::string &mods_dir) {
    if (mods_dir.empty()) return;
    std::lock_guard<std::mutex> swap(g_swap);
    // Task 8's placement journal is downloads/<mod>.placing, beside mods/ (Paths): a mod with one is mid-placement (its
    // <mod>.old is ModDownloader::recover_old's), so its .bak and .trimming are left alone
    const size_t cut = mods_dir.find_last_of('/');
    const std::string downloads = (cut == std::string::npos ? std::string(".") : mods_dir.substr(0, cut)) + "/downloads";
    auto ends = [](const std::string &n, const char *suf) {
        const std::string l = lower_ascii(n), x = std::string(".iro") + suf;
        return l.size() > x.size() && l.compare(l.size() - x.size(), x.size(), x) == 0;
    };
    for (const std::string &n : list_dir(mods_dir)) {   // single names: nothing outside mods_dir is built
        const bool bak = ends(n, ".bak"), trimming = ends(n, ".trimming");
        if (!bak && !trimming) continue;
        const std::string name = n.substr(0, n.size() - (bak ? 4 : 9)), mod = mods_dir + "/" + name, part = mods_dir + "/" + n;
        if (is_file(downloads + "/" + name + ".placing")) continue;
        if (is_file(mod)) {
            // the mod is in place: its backup goes once it reads back; so does a .trimming no rewrite is writing (it must
            // not come back later over a mod that is absent mid-placement)
            if ((bak || !g_rewriting) && whole_iro(mod) && std::remove(part.c_str()) == 0)
                log("launcher: trim: removed %s, the mod reads back", n.c_str());
        } else if (!is_dir(mod)) {
            if (bak) {
                if (rename_replace(part, mod)) {
                    log("launcher: trim: put %s back from %s", name.c_str(), n.c_str());
                    std::remove((mod + ".trimming").c_str());   // the new copy that never got in
                }
            } else if (!g_rewriting && whole_iro(part) && !is_file(mod + ".bak")) {
                if (rename_replace(part, mod)) log("launcher: trim: put %s back from %s", name.c_str(), n.c_str());
            }
        }
    }
}

void trim_begin() { g_cancel = false; }

std::string run_trim(const std::string &path, const OptionValues &chosen, const std::string &mods_dir, bool run) {
    g_done = 0;
    g_total = 0;
    if (run && mods_dir.empty()) return "{\"error\":\"no mod folder\",\"files\":0,\"bytes\":0}";   // nothing to confine to
    if (run && g_cancel) return "{\"error\":\"cancelled\",\"files\":0,\"bytes\":0}";   // backed out before it started
    if (run) recover_trim(mods_dir);
    std::string p_clean = path;
    while (p_clean.size() > 1 && p_clean.back() == '/') p_clean.pop_back();
    std::string why;
    if (!mod_is_confined(p_clean, mods_dir, why)) return "{\"error\":\"" + esc(why) + "\",\"files\":0,\"bytes\":0}";
    if (run && is_file(p_clean + ".bak"))   // recovery kept it: the mod it backs up is not whole; replacing would unlink it
        return "{\"error\":\"" + esc("a stopped trim left " + p_clean.substr(p_clean.find_last_of('/') + 1) + ".bak: restart the launcher to recover it") + "\",\"files\":0,\"bytes\":0}";
    Plan p = make_plan(p_clean, chosen, mods_dir);
    std::string j = "{";
    if (!p.error.empty()) return "{\"error\":\"" + esc(p.error) + "\",\"files\":0,\"bytes\":0}";
    if (run && p.iro) std::remove((p_clean + ".trimming").c_str());   // left by a trim the system stopped
    // NX: the entries it drops cannot be compared any more: the progress in the copies of the mod's saves comes back first
    if (run && p.iro) ff7_mods_rescue_archive(p_clean.c_str(), mods_dir.substr(0, mods_dir.find_last_of('/')).c_str());
    unsigned long long fo = 0, bo = 0, fk = 0, bk = 0;
    std::string err = p.iro ? trim_iro(p_clean, p, run, fo, bo, fk, bk) : trim_folder(p_clean, p, run, fo, bo, fk, bk);
    if (!err.empty()) j += "\"error\":\"" + esc(err) + "\",";
    j += "\"kind\":\"" + std::string(p.iro ? "iro" : "folder") + "\",\"files\":" + std::to_string(fo) + ",\"bytes\":" + std::to_string(bo) +
         ",\"keptFiles\":" + std::to_string(fk) + ",\"keptBytes\":" + std::to_string(bk) + ",\"dropped\":[";
    for (size_t i = 0; i < p.folders_dropped.size(); i++) j += std::string(i ? "," : "") + "\"" + esc(p.folders_dropped[i]) + "\"";
    j += "],\"kept\":[";
    for (size_t i = 0; i < p.folders_kept.size(); i++) j += std::string(i ? "," : "") + "\"" + esc(p.folders_kept[i]) + "\"";
    j += "]}";
    return j;
}

void trim_progress(long long *done, long long *total) {
    if (done) *done = (long long)g_done.load();
    if (total) *total = (long long)g_total.load();
}

void trim_cancel() { g_cancel = true; }

void set_trim_step_hook_for_tests(std::function<bool()> hook) { g_step_hook = std::move(hook); }

}  // namespace ff7l
