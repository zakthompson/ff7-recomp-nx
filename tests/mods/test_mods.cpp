// test_mods.cpp - the mod overlay on the PC: IRO reading (raw / LZS / LZMA), mod.xml
// conditions, profile priority and the game-path mapping. Data from make_test_mods.py.
// usage: test_mods <dir made by make_test_mods.py>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>
#include "iro.hpp"
#include "modinfo.hpp"
#include "mods.h"
#include "runtimevar.hpp"
#include "hext.hpp"
#include "../hle/ff7_paths.h"
#include "../hle/ff7_path_index.h"
#include "guest_mem.h"
#include <map>

static int g_fail, g_pass;
#define CHECK(cond) do { if (cond) g_pass++; else { g_fail++; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)

static std::string slurp(const std::string &p) {
    std::ifstream f(p, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(f), {});
}
static std::string as_str(const std::vector<uint8_t> &v) { return std::string(v.begin(), v.end()); }
#include <sys/stat.h>
#if !defined(_WIN32)
#include <unistd.h>
#endif
#if defined(_WIN32)
#include <direct.h>
static void mkdir_one(const std::string &d) { _mkdir(d.c_str()); }
#else
static void mkdir_one(const std::string &d) { mkdir(d.c_str(), 0775); }
#endif
static void mkdir_p(const std::string &p) {
    for (size_t i = 1; i <= p.size(); i++) if (i == p.size() || p[i] == '/') mkdir_one(p.substr(0, i));
}
static bool exists(const std::string &p) { struct stat st; return stat(p.c_str(), &st) == 0; }
static void setenv_(const char *k, const char *v) {
#if defined(_WIN32)
    _putenv_s(k, v);
#else
    setenv(k, v, 1);
#endif
}

static std::string redirect(const char *rel) {
    char buf[1024];
    const char *r = ff7_mods_redirect(rel, buf, sizeof buf);
    return r ? slurp(r) : std::string("<none>");
}

#if !defined(_WIN32)   // the path index is off in Windows host builds (src/hle/ff7_path_index.c)
// ---- S1c Task 5: the mod cache's stamps, and a trusted folder's files found in the path index without a stat
#include <atomic>
#include <chrono>
#include <dirent.h>
// libc, counted: what the path index asks the card (listings, and the stats that type an entry or probe the case)
static std::atomic<int> g_fs_opendirs{0}, g_fs_stats{0};
static void *cnt_opendir(const char *p) { g_fs_opendirs++; return opendir(p); }
static int cnt_readdir(void *d, char *name, size_t n, int *type) {
    for (;;) {
        dirent *e = readdir(static_cast<DIR *>(d));
        if (!e) return 0;
        const size_t l = std::strlen(e->d_name);
        if (l >= n) continue;
        std::memcpy(name, e->d_name, l + 1);
        *type = e->d_type == DT_DIR ? FF7PI_DIR : e->d_type == DT_REG ? FF7PI_FILE : FF7PI_UNKNOWN;
        return 1;
    }
}
static void cnt_closedir(void *d) { closedir(static_cast<DIR *>(d)); }
static int cnt_stat_is_dir(const char *p) {
    g_fs_stats++;
    struct stat st;
    return stat(p, &st) != 0 ? -1 : S_ISDIR(st.st_mode) ? 1 : 0;
}
static const ff7pi_fs kCountingFs = { cnt_opendir, cnt_readdir, cnt_closedir, cnt_stat_is_dir };

// The fixture (make_test_mods.py make_stamp_mods): stamp/mods/cached.iro, cached into stamp/modcache/cached.iro.
struct StampFixture {
    std::string sd, prof, cache, game, arch, folder, stamp;
    explicit StampFixture(const std::string &dir)
        : sd(dir + "/stamp"), prof(sd + "/mods/profile.xml"), cache(sd + "/modcache"), game(sd + "/game"),
          arch(sd + "/mods/cached.iro"), folder(cache + "/cached.iro"), stamp(folder + "/.ff7r-stamp") {}
    std::string want_stamp() const {   // mods.h: "ff7r-modcache 1 <archive size> <archive mtime>\n"
        struct stat st;
        if (stat(arch.c_str(), &st) != 0) return "<no archive>";
        return "ff7r-modcache 1 " + std::to_string((long long)st.st_size) + " " + std::to_string((long long)st.st_mtime) + "\n";
    }
    // a load with its log (stderr) caught, the path index made anew over the game folder first (a new run)
    std::string load(const char *log_name, int *rc) const {
        ff7_pathindex_init(1, game.c_str(), &kCountingFs);
        const std::string logp = sd + "/" + log_name;
        std::fflush(stderr);
        if (!std::freopen(logp.c_str(), "w", stderr)) return "<no log>";
        *rc = ff7_mods_load(prof.c_str(), cache.c_str());
        std::fflush(stderr);
        return slurp(logp);
    }
};
static bool has(const std::string &log, const std::string &line) { return log.find(line) != std::string::npos; }
static void cache_lookups(unsigned long long &stats, unsigned long long &indexed) { ff7_mods_cache_lookups(&stats, &indexed); }

// The first load makes the folder and writes its stamp; an extracted entry's next open is answered by the path index:
// no stat, no listing. A new run (the stamp matches) lists the folders at load, and its opens make no card access.
static void test_mods_fresh_cache_trusted(const std::string &dir) {
    const StampFixture f(dir);
    std::filesystem::remove_all(f.cache);
    int rc = -1;
    std::string log = f.load("fresh1.log", &rc);
    CHECK(rc == 0);
    CHECK(slurp(f.stamp) == f.want_stamp());
    CHECK(has(log, "[mods] mod cache stamps: 1 of 1 archive folder(s) trusted (1 new)"));
    CHECK(has(log, "[mods] cache index: 1 folders, 1 files listed in "));   // the new folder: its stamp
    CHECK(!has(log, "not trusted"));
    unsigned long long s0, i0, s1, i1;
    cache_lookups(s0, i0);
    CHECK(s0 == 0 && i0 == 0);
    CHECK(redirect("data/field/raw.bin") == "raw contents");                 // stored
    CHECK(redirect("data/field/abc.bin") == "ABCABCABC");                    // LZS
    CHECK(redirect("data/kernel/big.bin") == slurp(dir + "/lzma_expected.bin"));   // LZMA
    cache_lookups(s1, i1);
    CHECK(s1 == 0 && i1 == 3);                     // first uses: the index says not there, extracted without a stat
    const std::string raw = f.folder + "/field/raw.bin";
    CHECK(ff7_pathindex_lookup(raw.c_str()) == FF7PI_FILE);
    ff7pi_stats p0, p1;
    ff7_pathindex_stats(&p0);
    const int od = g_fs_opendirs, st = g_fs_stats;
    CHECK(redirect("data/field/raw.bin") == "raw contents");                 // the second open
    cache_lookups(s1, i1);
    ff7_pathindex_stats(&p1);
    CHECK(s1 == 0 && i1 == 4);                                               // no stat on the card
    CHECK(p1.lists == p0.lists && g_fs_opendirs == od && g_fs_stats == st);  // and no listing
    // a new run: the stamp matches; the folders the archive's entries are in are listed at load, then nothing more
    log = f.load("fresh2.log", &rc);
    CHECK(rc == 0);
    CHECK(has(log, "[mods] mod cache stamps: 1 of 1 archive folder(s) trusted (0 new)"));
    CHECK(has(log, "[mods] cache index: 3 folders, 4 files listed in "));    // cached.iro, field, kernel (sub/ not there)
    CHECK(slurp(f.stamp) == f.want_stamp());
    ff7_pathindex_stats(&p0);
    const int od2 = g_fs_opendirs, st2 = g_fs_stats;
    CHECK(redirect("data/field/raw.bin") == "raw contents");
    CHECK(redirect("data/field/abc.bin") == "ABCABCABC");
    CHECK(redirect("data/kernel/big.bin") == slurp(dir + "/lzma_expected.bin"));
    cache_lookups(s1, i1);
    ff7_pathindex_stats(&p1);
    CHECK(s1 == 0 && i1 == 3);
    CHECK(p1.lists == p0.lists && g_fs_opendirs == od2 && g_fs_stats == st2);
}

// The archive replaced under the same name (here its mtime + 1): the stamp no longer matches, the folder is not
// trusted (one line naming the mod), and each file is checked on the card as before: one older than the archive is
// extracted again, a newer one is used after its stat.
static void test_mods_stamp_mismatch_untrusted(const std::string &dir) {
    namespace fs = std::filesystem;
    const StampFixture f(dir);
    const std::string old_stamp = slurp(f.stamp), raw = f.folder + "/field/raw.bin", abc = f.folder + "/field/abc.bin";
    CHECK(old_stamp == f.want_stamp());
    const fs::file_time_type t = fs::last_write_time(f.arch);
    fs::last_write_time(f.arch, t + std::chrono::seconds(1));
    { std::ofstream o(raw, std::ios::binary); o << "old bytes"; }            // extracted from the old archive
    fs::last_write_time(raw, t - std::chrono::seconds(10));
    fs::last_write_time(abc, t + std::chrono::seconds(100));
    int rc = -1;
    const std::string log = f.load("mismatch.log", &rc);
    CHECK(rc == 0);
    CHECK(has(log, "[mods] cached.iro: mod cache folder " + f.folder + " not trusted (its stamp is another copy of the "
                   "archive's): each of its files is checked on the card\n"));
    CHECK(has(log, "[mods] mod cache stamps: 0 of 1 archive folder(s) trusted (0 new)"));
    CHECK(!has(log, "[mods] cache index:"));                                   // nothing trusted: nothing listed
    unsigned long long s0, i0, s1, i1;
    cache_lookups(s0, i0);
    CHECK(redirect("data/field/raw.bin") == "raw contents");                 // older than the archive: extracted again
    CHECK(redirect("data/field/abc.bin") == "ABCABCABC");
    cache_lookups(s1, i1);
    CHECK(s1 == s0 + 2 && i1 == i0);                                         // both stat'ed, as before stamps
    CHECK(slurp(f.stamp) == old_stamp);              // left as it was: not trusted until the folder is made anew
    fs::last_write_time(f.arch, t);
}

// The size limit deletes files of a trusted folder: the index forgets each (ABSENT), the next open extracts it again,
// the folder's Prepare marker goes, and the stamp is never one of the files deleted or counted.
static void test_mods_evict_notifies_index(const std::string &dir) {
    namespace fs = std::filesystem;
    const StampFixture f(dir);
    fs::remove_all(f.cache);
    setenv_("FF7_MODCACHE_GUARD_S", "0");
    setenv_("FF7_MODCACHE_LIMIT_BYTES", "2620");   // FF7_MODS_PRUNE_SYNC=1 (main): the eviction runs in the redirect
    int rc = -1;
    std::string log = f.load("evict1.log", &rc);
    CHECK(rc == 0 && has(log, "trusted (1 new)"));
    const std::string prepared = f.folder + "/.ff7r-prepared", raw = f.folder + "/field/raw.bin",
                      abc = f.folder + "/field/abc.bin", big = f.folder + "/kernel/big.bin";
    { std::ofstream o(prepared); o << "prepared"; }                          // the launcher's Prepare marker (Task 6)
    ff7_pathindex_note(prepared.c_str(), FF7PI_CREATED_FILE);
    CHECK(ff7_pathindex_lookup(prepared.c_str()) == FF7PI_FILE);
    CHECK(redirect("data/field/raw.bin") == "raw contents");                 // 12 bytes
    CHECK(redirect("data/field/abc.bin") == "ABCABCABC");                    // 9
    CHECK(redirect("data/kernel/big.bin").size() == 2600);                  // 2621 > 2620: raw and abc go
    CHECK(!exists(raw) && ff7_pathindex_lookup(raw.c_str()) == FF7PI_ABSENT);
    CHECK(!exists(abc) && ff7_pathindex_lookup(abc.c_str()) == FF7PI_ABSENT);
    CHECK(exists(big) && ff7_pathindex_lookup(big.c_str()) == FF7PI_FILE);
    CHECK(!exists(prepared) && ff7_pathindex_lookup(prepared.c_str()) == FF7PI_ABSENT);
    CHECK(exists(f.stamp) && ff7_pathindex_lookup(f.stamp.c_str()) == FF7PI_FILE);
    CHECK(ff7_mods_cache_bytes() == 2600);
    unsigned long long s0, i0, s1, i1;
    cache_lookups(s0, i0);
    CHECK(redirect("data/field/raw.bin") == "raw contents");                 // extracted again
    cache_lookups(s1, i1);
    CHECK(s1 == s0 && i1 == i0 + 1);                                         // the index's "not there": no stat
    CHECK(exists(raw) && ff7_pathindex_lookup(raw.c_str()) == FF7PI_FILE);
    // a new run counts the files there, not the stamp: 2600 + 12
    log = f.load("evict2.log", &rc);
    CHECK(rc == 0 && has(log, "trusted (0 new)"));
    CHECK(ff7_mods_cache_bytes() == 2612);
    // a file the limit has not counted yet (on the console the cache scan runs on its own thread): its stat gives the
    // size, not the archive (no entry decoded under the locks); counted after, it is answered by the index
    setenv_("FF7_MODCACHE_LIMIT_BYTES", "1000000");
    log = f.load("evict3.log", &rc);
    CHECK(rc == 0 && ff7_mods_cache_bytes() == 2612);
    { std::ofstream o(abc, std::ios::binary); o << "ABCABCABC"; }           // there now, after the scan
    ff7_pathindex_note(abc.c_str(), FF7PI_CREATED_FILE);
    CHECK(ff7_pathindex_lookup(abc.c_str()) == FF7PI_FILE);
    cache_lookups(s0, i0);
    CHECK(redirect("data/field/abc.bin") == "ABCABCABC");
    cache_lookups(s1, i1);
    CHECK(s1 == s0 + 1 && i1 == i0 && ff7_mods_cache_bytes() == 2621);
    CHECK(redirect("data/field/abc.bin") == "ABCABCABC");
    cache_lookups(s0, i0);
    CHECK(s0 == s1 && i0 == i1 + 1);
    setenv_("FF7_MODCACHE_LIMIT_BYTES", "");
    setenv_("FF7_MODCACHE_GUARD_S", "");
}

// Fix round 1: a folder that is there but whose probe fails (a read error on the card) is never stamped: its files
// may come from any archive. Not trusted, with its line.
static int probe_fails(const char *) { return -1; }
static void test_mods_stamp_probe_missed_folder(const std::string &dir) {
    namespace fs = std::filesystem;
    const StampFixture f(dir);
    fs::remove_all(f.cache);
    mkdir_p(f.folder + "/field");
    { std::ofstream o(f.folder + "/field/raw.bin", std::ios::binary); o << "made before stamps"; }
    ff7_mods_test_folder_probe(probe_fails);
    int rc = -1;
    const std::string log = f.load("probe.log", &rc);
    ff7_mods_test_folder_probe(nullptr);
    CHECK(rc == 0);
    CHECK(!exists(f.stamp));
    CHECK(has(log, "[mods] cached.iro: mod cache folder " + f.folder + " not trusted (its stamp cannot be read and the "
                   "folder was not made now (it may be there already)): each of its files is checked on the card\n"));
    CHECK(has(log, "[mods] mod cache stamps: 0 of 1 archive folder(s) trusted (0 new)"));
}

// Fix round 1: the launcher's own load (its cache/modfiles, the index off) reads, makes and logs no stamp.
static void test_mods_launcher_cache_no_stamp(const std::string &dir) {
    namespace fs = std::filesystem;
    const StampFixture f(dir);
    const std::string mf = f.sd + "/cache/modfiles", logp = f.sd + "/launcher.log";
    fs::remove_all(f.sd + "/cache");
    ff7_pathindex_init(0, nullptr, nullptr);
    std::fflush(stderr);
    CHECK(std::freopen(logp.c_str(), "w", stderr) != nullptr);
    CHECK(ff7_mods_load(f.prof.c_str(), mf.c_str()) == 0);
    std::fflush(stderr);
    const std::string log = slurp(logp);
    CHECK(!exists(mf + "/cached.iro") && !exists(mf));
    CHECK(!has(log, "mod cache stamps") && !has(log, "not trusted") && !has(log, "cache index"));
    CHECK(redirect("data/field/raw.bin") == "raw contents");                 // served as before (extracted on use)
    CHECK(!exists(mf + "/cached.iro/.ff7r-stamp"));
}

// An archive's own .ff7r-stamp / .ff7r-prepared at its root (any case) would land on the cache folder's markers:
// skipped with a line each, never served; the same name in a folder of the archive is an ordinary file.
static void test_mods_marker_names_skipped(const std::string &dir) {
    const StampFixture f(dir);
    std::filesystem::remove_all(f.cache);
    int rc = -1;
    const std::string log = f.load("markers.log", &rc);
    CHECK(rc == 0);
    CHECK(has(log, "[mods] cached.iro: archive entry .ff7r-stamp skipped (a name the mod cache keeps for itself)\n"));
    CHECK(has(log, "[mods] cached.iro: archive entry .FF7R-Prepared skipped (a name the mod cache keeps for itself)\n"));
    CHECK(redirect(".ff7r-stamp") == "<none>" && redirect(".ff7r-prepared") == "<none>");
    CHECK(redirect("direct/.ff7r-stamp") == "<none>" && redirect("data/.FF7R-STAMP") == "<none>");
    CHECK(redirect("sub/.ff7r-stamp") == "an ordinary file in a folder");
    CHECK(slurp(f.stamp) == f.want_stamp());                                 // the cache's own, untouched
}
#endif

// Fake game memory for the run-time conditions.
static std::map<uint32_t, uint8_t> g_mem;
static bool fake_read(uint32_t va, void *out, size_t n) {
    for (size_t i = 0; i < n; i++) { auto it = g_mem.find(va + (uint32_t)i); static_cast<uint8_t *>(out)[i] = it == g_mem.end() ? 0 : it->second; }
    return true;
}
static void poke16(uint32_t va, uint16_t v) { g_mem[va] = v & 0xFF; g_mem[va + 1] = v >> 8; }

int main(int argc, char **argv) {
    ff7mods::set_memory_reader(fake_read);
    if (argc < 2) { std::printf("usage: test_mods <dir>\n"); return 2; }
    // absolute: a profile folder with no '/' has no parent ff7_paths_parent_from can name (no ".." paths)
    char real[4096];
    const std::string dir = realpath(argv[1], real) ? std::string(real) : std::string(argv[1]);
#if defined(_WIN32)
    _putenv("FF7_MODS_PRUNE_SYNC=1");                  // unused mod cache folders go at once
#else
    setenv("FF7_MODS_PRUNE_SYNC", "1", 1);
#endif

    // ---- IRO archive
    ff7mods::IroArchive a;
    CHECK(a.open(dir + "/test.iro"));
    CHECK(a.entries().size() == 15);
    std::vector<uint8_t> v;
    CHECK(a.read("BASE/field/RAW.bin", v) && as_str(v) == "raw contents");      // any case, either slash
    CHECK(a.read("base\\field\\abc.bin", v) && as_str(v) == "ABCABCABC");      // LZS with a back-reference
    CHECK(a.read("base\\kernel\\big.bin", v) && as_str(v) == slurp(dir + "/lzma_expected.bin"));   // LZMA
    CHECK(a.size("base\\kernel\\big.bin") == (int64_t)slurp(dir + "/lzma_expected.bin").size());
    CHECK(!a.find("nope.bin"));
    ff7mods::IroArchive bad;
    CHECK(!bad.open(dir + "/lzma_expected.bin") && !bad.error().empty());

    // ---- mod.xml and conditions
    std::string err;
    ff7mods::ModInfo mi;
    CHECK(a.read("mod.xml", v));
    CHECK(ff7mods::parse_mod_xml(as_str(v), mi, err));
    CHECK(mi.name == "Test Mod" && mi.version == "1.5");
    CHECK(mi.options.size() == 1 && mi.options[0].id == "Style" && mi.options[0].values.size() == 2);
    CHECK(mi.mod_folders.size() == 2 && mi.conditionals.size() == 4 && mi.variables.size() == 1);
    CHECK(mi.conditionals[1].conditions.count("field/perfile.bin") == 1);
    CHECK(mi.windows_code.size() == 1);
    ff7mods::OptionValues def = mi.values({}), alt = mi.values({ { "style", 1 } });
    // mod.xml lists alt (Style = 1) before base: as in 7th Heaven, the earlier folder wins
    CHECK(ff7mods::is_active(mi.mod_folders[1].active_when.get(), def, "en"));
    CHECK(!ff7mods::is_active(mi.mod_folders[0].active_when.get(), def, "en"));
    CHECK(ff7mods::is_active(mi.mod_folders[0].active_when.get(), alt, "en"));
    CHECK(ff7mods::is_active(mi.conditionals[3].active_when.get(), def, "en"));
    CHECK(!ff7mods::is_active(mi.conditionals[3].active_when.get(), alt, "en"));
    CHECK(ff7mods::option_spec_active("style != 3", def));
    CHECK(!ff7mods::option_spec_active("unknown = 0", def));

    // ---- profile, default option: base + cond active, alt not
    const std::string cache = dir + "/cache";
    CHECK(ff7_mods_load((dir + "/profile_default.xml").c_str(), cache.c_str()) == 0);
    CHECK(ff7_mods_count() > 0);
    CHECK(redirect("data/field/raw.bin") == "raw contents");
    CHECK(redirect("DATA/FIELD/ABC.BIN") == "ABCABCABC");
    CHECK(redirect("data/lang-en/kernel/big.bin") == slurp(dir + "/lzma_expected.bin"));   // 2026 language folder
    CHECK(redirect("data/field/cond.bin") == "conditional contents");
    CHECK(redirect("data/textures/shared.png") == "from folder mod");    // first mod in the profile wins
    CHECK(redirect("data/x.bin") == "<none>");                           // "ignored" folder not active
    CHECK(redirect("data/mod.xml") == "<none>");
    CHECK(redirect("save/save00.ff7") == "<none>");
    // FFNx's direct mode (LGP entries) and its other folders, as 7th Heaven's ExtraFolders:
    // the mod's field/raw.bin is also <basedir>/direct/field/raw.bin, music/field/raw.bin ...
    CHECK(redirect("direct/field/raw.bin") == "raw contents");
    CHECK(redirect("Music/FIELD/raw.bin") == "raw contents");
    CHECK(redirect("nothere/field/raw.bin") == "<none>");
#if !defined(_WIN32)   // the index is off in Windows host builds (src/hle/ff7_path_index.c)
    // S1c Task 3: a mod's file not in the cache yet, with the path index on over the game folder and the mod cache.
    // The redirect extracts it on this first use and notes it before returning, so the path it hands out is never
    // answered "missing" by the index (FFNx's fopen asks the index on that path, after the mapping).
    {
        char buf[1024];
        const char *r = ff7_mods_redirect("data/field/raw.bin", buf, sizeof buf);
        const std::string host = r ? r : "";
        CHECK(!host.empty() && host.compare(0, cache.size(), cache) == 0);
        const std::string game = dir + "/game";
        mkdir_p(game);
        ff7_pathindex_init(1, game.c_str(), nullptr);
        ff7_pathindex_add_root(cache.c_str());
        // the entry and its folder gone (a new install, or a cache wiped): the cache's mod folder listed without them
        const std::string folder = host.substr(0, host.rfind('/'));
        std::filesystem::remove_all(folder);
        const std::string mod_dir = folder.substr(0, folder.rfind('/'));
        CHECK(ff7_pathindex_list(mod_dir.c_str()) == 1);
        CHECK(ff7_pathindex_lookup(host.c_str()) == FF7PI_ABSENT);
        ff7pi_stats s0, s1;
        ff7_pathindex_stats(&s0);
        CHECK(redirect("data/field/raw.bin") == "raw contents");              // extracted again, opened
        CHECK(ff7_pathindex_lookup(host.c_str()) == FF7PI_FILE);              // noted: not "missing"
        CHECK(ff7_pathindex_lookup(folder.c_str()) == FF7PI_DIR);             // its folder too (mkdirs)
        ff7_pathindex_stats(&s1);
        CHECK(s1.lists == s0.lists + 1);   // the new folder listed once; mod_dir kept its listing (the notes placed it)
        // the size limit's eviction and a profile's prune notify too (tested with their own fixtures in Task 5)
        ff7_pathindex_init(0, game.c_str(), nullptr);
    }
#endif
    // ff7_mods_has_prefix (S1c Task 0): the same folders as the redirect, any case, every override counted
    CHECK(ff7_mods_has_prefix("direct/field/") == 1);             // the mod's field/ is direct/field/ too
    CHECK(ff7_mods_has_prefix("DIRECT/FIELD/") == 1);
    CHECK(ff7_mods_has_prefix("data/field/") == 1);
    CHECK(ff7_mods_has_prefix("mods/Textures/field/") == 1);
    CHECK(ff7_mods_has_prefix("direct/") == 1);                   // a watched folder itself: any mod file lands there
    CHECK(ff7_mods_has_prefix("mods/") == 1);                     // holds mods/textures/
    CHECK(ff7_mods_has_prefix("direct/battle/") == 0);            // nothing under battle/ in the test mods
    CHECK(ff7_mods_has_prefix("direct/field.lgp/") == 0);
    CHECK(ff7_mods_has_prefix("hext/ff7/en/") == 0);              // not a watched folder: only a root key would do
    CHECK(ff7_mods_has_prefix("nothere/field/") == 0);
    CHECK(ff7_mods_has_prefix(nullptr) == 0);
    // conflicts: the folder mod (first) and the iro both replace textures/shared.png
    {
        char *j = ff7_mods_conflicts_json((dir + "/profile_default.xml").c_str());
        std::string s = j ? j : "";
        std::free(j);
        CHECK(s.find("\"overlaps\":[{\"winner\":") != std::string::npos);
        CHECK(s.find("textures/shared.png") != std::string::npos);
        CHECK(s.find("\"forbids\":[]") != std::string::npos);
    }
    CHECK(ff7_mods_load((dir + "/profile_default.xml").c_str(), cache.c_str()) == 0);

    // ---- profile, Style = 1: alt replaces raw.bin, the conditional folder drops out
    CHECK(ff7_mods_load((dir + "/profile_alt.xml").c_str(), cache.c_str()) == 0);
    CHECK(redirect("data/field/raw.bin") == "alt contents");
    CHECK(redirect("data/field/cond.bin") == "<none>");
    CHECK(redirect("data/field/abc.bin") == "ABCABCABC");               // base still active

    // ---- run-time conditions (game memory through the 7thHeaven.var aliases)
    CHECK(ff7_mods_load((dir + "/profile_default.xml").c_str(), cache.c_str()) == 0);
    g_mem[0xDC08EB] = 0;                                                     // Time
    CHECK(redirect("data/field/raw.bin") == "raw contents");                 // night folder inactive
    g_mem[0xDC08EB] = 2;
    CHECK(redirect("data/field/raw.bin") == "night contents");               // Time in 1..2: night wins (conditionals first)
    g_mem[0xDC08EB] = 3;
    CHECK(redirect("data/field/raw.bin") == "raw contents");
    // S1c Task 11: ff7_mods_source names the file the redirect serves now (FFNx nx-0024 keys its kept textures on it),
    // without the card: it follows the run-time condition, agrees with the redirect, and says when no mod has the path
    {
        auto source = [](const char *rel) {
            char buf[512];
            const int r = ff7_mods_source(rel, buf, sizeof buf);
            return r == 1 ? std::string(buf) : r == 0 ? std::string("<none>") : std::string("<too long>");
        };
        const std::string day = source("data/field/raw.bin");
        g_mem[0xDC08EB] = 2;
        const std::string night = source("data/field/raw.bin");
        CHECK(redirect("data/field/raw.bin") == "night contents");
        g_mem[0xDC08EB] = 3;
        CHECK(day.find("a:") != std::string::npos && night.find("a:") != std::string::npos && day != night);
        CHECK(source("data/field/raw.bin") == day);
        CHECK(source("DATA/FIELD/RAW.BIN") == day);                          // any case, as the redirect
        CHECK(source("direct/field/raw.bin") == day);                        // the same file through another watched folder
        CHECK(source("data/x.bin") == "<none>" && redirect("data/x.bin") == "<none>");
        CHECK(source("data/textures/shared.png").find("h:") != std::string::npos);   // a folder mod's host file
        char small[4];
        CHECK(ff7_mods_source("data/field/raw.bin", small, sizeof small) == -1);
        // ff7_mods_served_hash: what this thread's last redirect served, as the name ff7_mods_source gives (the path
        // mapping checks an open against it, ff7_paths_source_opened); 0 when it served none, also when the mod's file
        // could not be extracted (the game folder's file then opens: never kept under the mod's name)
        char hb[1024];
        CHECK(ff7_mods_redirect("data/field/raw.bin", hb, sizeof hb) && ff7_mods_served_hash() == ff7_paths_hash(day.c_str(), 0));
        g_mem[0xDC08EB] = 2;
        CHECK(ff7_mods_redirect("data/field/raw.bin", hb, sizeof hb) && ff7_mods_served_hash() == ff7_paths_hash(night.c_str(), 0));
        g_mem[0xDC08EB] = 3;
        CHECK(!ff7_mods_redirect("data/x.bin", hb, sizeof hb) && ff7_mods_served_hash() == 0);
        const std::string got = ff7_mods_redirect("data/field/raw.bin", hb, sizeof hb) ? std::string(hb) : std::string();
        CHECK(!got.empty());
        std::filesystem::remove(got);                                       // not cached any more ...
        std::filesystem::create_directories(got + ".part");                 // ... and its extraction cannot write
        CHECK(!ff7_mods_redirect("data/field/raw.bin", hb, sizeof hb) && ff7_mods_served_hash() == 0);
        CHECK(source("data/field/raw.bin") == day);                          // the name alone still says the mod
        std::filesystem::remove_all(got + ".part");
        CHECK(ff7_mods_redirect("data/field/raw.bin", hb, sizeof hb) && ff7_mods_served_hash() == ff7_paths_hash(day.c_str(), 0));
    }
    poke16(0xCC15D0, 116);                                                   // FieldID, per-file ApplyTo
    CHECK(redirect("data/field/perfile.bin") == "perfile contents");
    poke16(0xCC15D0, 1);
    CHECK(redirect("data/field/perfile.bin") == "<none>");
    g_mem[0xDC1000] = 5; g_mem[0xDC1001] = 0x77;                             // Custom = Int & 0xFF == 5
    CHECK(redirect("data/field/custom.bin") == "<none>");                    // <Not> -> inactive
    g_mem[0xDC1000] = 4;
    CHECK(redirect("data/field/custom.bin") == "custom contents");
    ff7mods::RuntimeVars rv;
    CHECK(rv.eval_var("Sys:Year", "2000..3000"));
    CHECK(!rv.eval_var("Bogus:1", "1"));
    CHECK(rv.eval_var("CounterAdv:c:3", "1") && rv.eval_var("CounterAdv:c:3", "2") && rv.eval_var("CounterAdv:c:3", "0"));

    // ---- hext format (AppWrapper/HexPatch.cs)
    {
        std::map<uint32_t, uint8_t> mem;
        auto rd = [](uint32_t) -> uint32_t { return 0x7000; };
        auto wr = [&](uint32_t va, const uint8_t *b, uint32_t n) { for (uint32_t i = 0; i < n; i++) mem[va + i] = b[i]; };
        ff7mods::HextResult r = ff7mods::hext_run(
            "Title 1000=FF\n# comment\n{ comment\n{{\n2000=11\n}}\n+10\n1000=01 02,03\t04\n-10\n"
            "3000=90:3\n4000+4=AB\n5000^+2=CD\n6000:10\n  \n", true, rd, wr);
        CHECK(r.error.empty() && r.delay_ms < 0 && r.writes == 4);
        CHECK(!mem.count(0x1000) && !mem.count(0x2000));                    // title line, {{ }} block skipped
        CHECK(mem[0x1010] == 1 && mem[0x1011] == 2 && mem[0x1012] == 3 && mem[0x1013] == 4);   // +10, mixed separators
        CHECK(mem[0x2FF0] == 0x90 && mem[0x2FF2] == 0x90 && !mem.count(0x2FF3));   // -10, fill
        CHECK(mem[0x3FF4] == 0xAB);                                          // addr+4
        CHECK(mem[0x6FF2] == 0xCD);                                          // pointer read
        mem.clear();
        r = ff7mods::hext_run("t\r\nDelay=500\r\n1000=01\r\n", true, rd, wr);
        CHECK(r.delay_ms == 500 && r.writes == 0 && mem.empty());
        r = ff7mods::hext_run("t\r\nDelay=500\r\n1000=01\r\n", false, rd, wr);
        CHECK(r.writes == 1 && mem[0x1000] == 1);                            // CRLF, Delay line itself skipped
        r = ff7mods::hext_run("t\nDelay = soon\n1000=02\n", true, rd, wr);
        CHECK(r.skipped && mem[0x1000] == 1);                                // bad Delay: never applied
        r = ff7mods::hext_run("t\n1000=GG\n2000=01\n", true, rd, wr);
        CHECK(!r.error.empty() && r.writes == 0 && !mem.count(0x2000));      // an error stops the file
    }

    // ---- hext files of the enabled mods, in 7th Heaven's order
    {
        struct Got { std::vector<std::string> files; std::map<uint32_t, uint8_t> mem; } got;
        auto collect = [](const char *mod, const char *file, const char *text, unsigned len, void *ctx) {
            Got &g = *static_cast<Got *>(ctx);
            g.files.push_back(std::string(mod) + ":" + file);
            ff7mods::hext_run(std::string(text, len), true, [](uint32_t) { return 0u; },
                [&](uint32_t va, const uint8_t *b, uint32_t n) { for (uint32_t i = 0; i < n; i++) g.mem[va + i] = b[i]; });
        };
        CHECK(ff7_mods_load((dir + "/profile_default.xml").c_str(), cache.c_str()) == 0);
        ff7_mods_hext(collect, &got);
        // lowest priority mod first (test.iro, then folder_mod); names from the root first, then
        // folders; each name from Conditionals, ModFolders, root
        CHECK(got.files.size() == 4);
        if (got.files.size() == 4) {
            CHECK(got.files[0] == "test.iro:base/hext/shared.txt");
            CHECK(got.files[1] == "test.iro:hext/shared.txt");
            CHECK(got.files[2] == "test.iro:night/hext/n.txt");
            CHECK(got.files[3] == "folder_mod:hext/f.txt");
        }
        CHECK(got.mem[0x1000] == 3 && got.mem[0x1001] == 0xAA && !got.mem.count(0x1002));   // highest priority wins; alt inactive
        Got alt;
        CHECK(ff7_mods_load((dir + "/profile_alt.xml").c_str(), cache.c_str()) == 0);
        ff7_mods_hext(collect, &alt);
        CHECK(alt.mem[0x1002] == 0xBB);                                      // Style = 1 activates alt/
        Got compat;
        CHECK(ff7_mods_load((dir + "/profile_compat.xml").c_str(), cache.c_str()) == 0);
        ff7_mods_hext(collect, &compat);
        CHECK(compat.files.size() == 4);
        if (compat.files.size() == 4) {
            CHECK(compat.files[0] == "base_ui:hext/p.txt");    // listed first, but theme_mod's
            CHECK(compat.files[1] == "base_ui:v5/hext/v.txt"); // OrderConstraints put it above:
            CHECK(compat.files[3] == "theme_mod:hext/p.txt");  // its hext goes last
        }
        CHECK(compat.mem[0x2003] == 0x66 && !compat.mem.count(0x2004)); // FFNx.toml aspect_ratio = 2
        CHECK(compat.mem[0x2000] == 0x33 && compat.mem[0x2001] == 0x22);
        CHECK(compat.mem[0x2002] == 0x55);                     // theme_mod's Setting: base_ui view = 5
    }

    // ---- the mod cache (issue #51): one folder per mod file, whatever its place in the profile;
    // folders of mods no longer in the profile, and the old "<place>_<name>" ones, are removed
    {
        CHECK(ff7_mods_load((dir + "/profile_default.xml").c_str(), cache.c_str()) == 0);
        char buf[1024];
        const char *r = ff7_mods_redirect("data/field/raw.bin", buf, sizeof buf);
        std::string host = r ? r : "";
        for (char &c : host) if (c == '\\') c = '/';
        CHECK(host.find(cache + "/test.iro/") == 0);
        std::string old_dir = cache + "/1_test.iro", gone_dir = cache + "/Deleted Mod.iro";
        std::string fdir = cache + "/folder_mod";                      // kept: a folder mod's name
        for (const std::string &d : { old_dir, gone_dir, fdir }) {
            mkdir_p(d + "/sub");
            std::FILE *f = std::fopen((d + "/sub/x.bin").c_str(), "wb");
            if (f) { std::fputs("x", f); std::fclose(f); }
        }
        CHECK(ff7_mods_load((dir + "/profile_alt.xml").c_str(), cache.c_str()) == 0);
        CHECK(!exists(old_dir) && !exists(gone_dir));
        CHECK(exists(fdir) && exists(cache + "/test.iro"));
        CHECK(redirect("data/field/raw.bin") == "alt contents");
    }

    // ---- the mod cache's size limit (issue #75): over it, the files used longest ago go, down to
    // 90%, never the one used last; they are unpacked again when used. No one-minute guard here.
    {
        const std::string td = cache + "/test.iro/base/field", big = cache + "/test.iro/base/kernel/big.bin";
        std::filesystem::remove_all(cache + "/test.iro");
        std::filesystem::remove_all(cache + "/folder_mod");      // its x.bin from above
        setenv_("FF7_MODCACHE_GUARD_S", "0");
        setenv_("FF7_MODCACHE_LIMIT_BYTES", "2620");
        CHECK(ff7_mods_load((dir + "/profile_default.xml").c_str(), cache.c_str()) == 0);
        CHECK(ff7_mods_cache_bytes() == 0);
        CHECK(redirect("data/field/raw.bin") == "raw contents");             // 12 bytes
        CHECK(redirect("data/field/abc.bin") == "ABCABCABC");                // 9: 21 in all
        CHECK(ff7_mods_cache_bytes() == 21 && exists(td + "/raw.bin") && exists(td + "/abc.bin"));
        CHECK(redirect("data/kernel/big.bin").size() == 2600);              // 2621 > 2620
        CHECK(!exists(td + "/raw.bin") && !exists(td + "/abc.bin") && exists(big));   // oldest gone, newest kept
        CHECK(ff7_mods_cache_bytes() == 2600);
        CHECK(redirect("data/field/raw.bin") == "raw contents" && exists(td + "/raw.bin"));   // unpacked again
        CHECK(ff7_mods_cache_bytes() == 2612);
        // a new run counts what is there (2612); the next file over the limit evicts big.bin, used longest ago
        CHECK(ff7_mods_load((dir + "/profile_default.xml").c_str(), cache.c_str()) == 0);
        CHECK(ff7_mods_cache_bytes() == 2612);
        CHECK(redirect("data/field/raw.bin") == "raw contents");             // reused: now the newest use
        CHECK(redirect("data/field/abc.bin") == "ABCABCABC");                // 2621 > 2620
        CHECK(!exists(big) && exists(td + "/raw.bin") && exists(td + "/abc.bin"));
        CHECK(ff7_mods_cache_bytes() == 21);
        setenv_("FF7_MODCACHE_LIMIT_BYTES", "");
        CHECK(ff7_mods_load((dir + "/profile_default.xml").c_str(), cache.c_str()) == 0);
        CHECK(ff7_mods_cache_bytes() == 0);                                  // no limit: not counted
        CHECK(redirect("data/kernel/big.bin").size() == 2600 && exists(td + "/raw.bin") && exists(td + "/abc.bin"));
    }

    // ---- animations with their own in-between frames, and the frame counts kept between launches (#76)
    {
        const std::string ad = dir + "/anim", prof = ad + "/mods/profile.xml", cache = dir + "/animcache";
        const std::string known = ad + "/modanims.bin";
        auto name = [](int k) { return std::string{ (char)(97 + k / 676 % 26), (char)(97 + k / 26 % 26), (char)(97 + k % 26) }; };
        auto mine = [&](const std::string &rel) {                // replaced by the archive's copy?
            char buf[1024];
            const char *r = ff7_mods_redirect(rel.c_str(), buf, sizeof buf);
            return r && std::string(r).find("anims.iro") != std::string::npos;
        };
        auto picture = [&] {
            std::string s;
            for (int k = 0; k < 1500; k++) s += mine("direct/char/" + name(k) + "a.a") ? '1' : '0';
            for (int k = 0; k < 200; k++) s += mine("direct/battle/" + name(k).substr(1) + "da") ? '1' : '0';
            return s;
        };
        std::string want;
        for (int k = 0; k < 1500; k++) want += k % 3 ? '1' : '0';
        for (int k = 0; k < 200; k++) want += k % 3 ? '1' : '0';
        auto load = [&] { return ff7_mods_load(prof.c_str(), cache.c_str()) == 0 ? picture() : std::string(); };

        CHECK(load() == want);                                   // nothing known yet
        CHECK(redirect("data/field/texture_with_a_long_enough_name_04999.dds") == "t04999");
        const std::string kept = slurp(known);
        CHECK(kept.size() > 10000);
        CHECK(load() == want);                                   // all known
        CHECK(slurp(known) == kept);                             // nothing new: not written again

        // with the game's archive gone there is nothing to compare with: the animations stay
        namespace fs = std::filesystem;
        const std::string lgp = ad + "/game/data/field/char.lgp";
        fs::rename(lgp, lgp + "x");
        const std::string no_lgp = load();
        CHECK(no_lgp.substr(0, 1500) == std::string(1500, '1') && no_lgp.substr(1500) == want.substr(1500));
        fs::rename(lgp + "x", lgp);
        CHECK(load() == want);                                   // and the missing file was not remembered

        // a changed mod file is read again: the folder mod's is now half the archive's
        const std::string low = ad + "/mods/low/char/" + name(4) + "a.a";
        const std::string short5 = slurp(low).substr(0, 4) + std::string("\x05\0\0\0", 4) + slurp(low).substr(8, 28 + 5 * 48);
        { std::ofstream f(low, std::ios::binary); f.write(short5.data(), (std::streamsize)short5.size()); }
        std::string want2 = want;
        want2[4] = '0';                                          // the archive's 9 = (5 - 1) * 2 + 1
        CHECK(load() == want2);
        CHECK(load() == want2);

        // a damaged or cut-off file is made anew
        for (int kind = 0; kind < 4; kind++) {
            std::string d = slurp(known);
            const size_t full = d.size();
            if (kind == 0) d[full / 2] = (char)(d[full / 2] ^ 1);
            else if (kind == 1) d.resize(full / 2);
            else if (kind == 2) d.resize(5);
            else d.clear();
            { std::ofstream f(known, std::ios::binary); f.write(d.data(), (std::streamsize)d.size()); }
            CHECK(load() == want2);
            CHECK(slurp(known).size() == full);
        }
        // a mod switched off keeps its counts while its file is the same
        {
            std::ofstream f(ad + "/mods/other.xml");
            f << "<Profile Language=\"en\"><Mod Path=\"low\"/></Profile>";
        }
        { std::ofstream f(low, std::ios::binary | std::ios::app); f.put(0); }   // something new to write
        CHECK(ff7_mods_load((ad + "/mods/other.xml").c_str(), cache.c_str()) == 0);
        CHECK(slurp(known).find("anims.iro|") != std::string::npos);
        CHECK(load() == want2);
        CHECK(ff7_mods_load((ad + "/mods/other.xml").c_str(), cache.c_str()) == 0);   // closes the archive
        fs::remove(ad + "/mods/anims.iro");                      // deleted: its counts go with the next write
        { std::ofstream f(low, std::ios::binary | std::ios::app); f.put(0); }
        CHECK(ff7_mods_load((ad + "/mods/other.xml").c_str(), cache.c_str()) == 0);
        CHECK(slurp(known).find("anims.iro|") == std::string::npos);
    }

    // ---- M3 Task 7. mods_device_prefix_absolute + mods_profile_bad_entries: a profile with a missing
    // folder, an "sdmc:/" path (device-absolute: never joined to the profile's folder) and a mod
    // whose hext line does not parse. Each bad mod logs one "[mods] skipped ..." line, the good mod
    // loads, and the load still returns 0 (the boot continues).
    {
        const std::string bd = dir + "/bad_entries";
        mkdir_p(bd + "/mods/GoodMod/data/field");
        mkdir_p(bd + "/mods/HextBad/hext");
        mkdir_p(bd + "/mods/BrokenInfo");
        { std::ofstream f(bd + "/mods/BrokenInfo/mod.xml"); f << "<ModInfo><Name>x"; }   // not well-formed
        const char *info = "<?xml version=\"1.0\"?><ModInfo><ID>00000000-0000-0000-0000-0000000000b%d</ID><Name>m%d</Name><Author>t</Author><Version>1</Version></ModInfo>";
        char xml[400];
        std::snprintf(xml, sizeof xml, info, 1, 1); { std::ofstream f(bd + "/mods/GoodMod/mod.xml"); f << xml; }
        std::snprintf(xml, sizeof xml, info, 2, 2); { std::ofstream f(bd + "/mods/HextBad/mod.xml"); f << xml; }
        { std::ofstream f(bd + "/mods/GoodMod/data/field/good.bin"); f << "good"; }
        { std::ofstream f(bd + "/mods/HextBad/hext/bad.hext"); f << "t\n1000=GG\n"; }
        { std::ofstream f(bd + "/mods/profile.xml");
          f << "<Profile Language=\"en\"><Mod Path=\"MissingFolder\"/><Mod Path=\"sdmc:/ff7-recomp-nx/mods/DataTest\"/>"
               "<Mod Path=\"BrokenInfo\"/><Mod Path=\"HextBad\"/><Mod Path=\"GoodMod\"/></Profile>"; }
        const std::string logp = bd + "/load.log";
        std::fflush(stderr);
        CHECK(std::freopen(logp.c_str(), "w", stderr) != nullptr);
        const int rc = ff7_mods_load((bd + "/mods/profile.xml").c_str(), (bd + "/modcache").c_str());
        std::fflush(stderr);
        const std::string log = slurp(logp);
        CHECK(rc == 0);
        CHECK(ff7_mods_count() == 2);                                           // HextBad and GoodMod
        CHECK(redirect("data/field/good.bin") == "good");                      // the others load
        // the sdmc:/ path counts as absolute: logged as written, not joined to the profile's folder
        CHECK(log.find("[mods] skipped sdmc:/ff7-recomp-nx/mods/DataTest: not found") != std::string::npos);
        CHECK(log.find("[mods] skipped " + bd + "/mods/MissingFolder: not found") != std::string::npos);
        CHECK(log.find("[mods] skipped " + bd + "/mods/BrokenInfo:") != std::string::npos);
        size_t skipped = 0;
        for (size_t at = log.find("[mods] skipped "); at != std::string::npos; at = log.find("[mods] skipped ", at + 1)) skipped++;
        CHECK(skipped == 3);                                                    // one line each, nothing else
        // the unparsable hext line: the file is offered, hext_run stops with an error, the engine goes on
        struct Got { int files = 0, errors = 0; } got;
        ff7_mods_hext([](const char *, const char *, const char *text, unsigned len, void *ctx) {
            Got &g = *static_cast<Got *>(ctx);
            g.files++;
            ff7mods::HextResult r = ff7mods::hext_run(std::string(text, len), true, [](uint32_t) { return 0u; },
                [](uint32_t, const uint8_t *, uint32_t) {});
            if (!r.error.empty()) g.errors++;
        }, &got);
        CHECK(got.files == 1 && got.errors == 1);
    }
    // F10: the default memory reader refuses a page the guest never committed (it would fault on Horizon)
#ifndef RECOMP_FLAT_MEMORY
    {
        ff7mods::set_memory_reader(nullptr);
        CHECK(guest_mem_init(GUEST_WINDOW_SIZE, 0) == 0);
        ff7mods::RuntimeVars rv2;
        CHECK(!rv2.eval_var("Byte:0xB80000", "0"));                          // above the mapped image: unreadable, no fault
        CHECK(guest_mem_commit(0xB80000, 0xB81000) == 0);
        CHECK(rv2.eval_var("Byte:0xB80000", "0"));                           // committed: reads in place (zero)
        ff7mods::set_memory_reader(fake_read);
    }
#endif
    // sdmc:/ is an absolute path wherever the profile is
    CHECK(ff7_paths_device_prefix("sdmc:/x") && ff7_paths_device_prefix("usb:/x"));
    CHECK(!ff7_paths_device_prefix("C:/x") && !ff7_paths_device_prefix("rel/x") && !ff7_paths_device_prefix("/x"));

    {   // ---- #132: a shader mod's post shaders give way to ours while Sharpen or the CRT filter is on
        namespace fs = std::filesystem;
        const std::string sd = dir + "/postshaders", mod = sd + "/mods/psx/shaders";
        fs::create_directories(mod);
        for (const char *n : { "FFNx.post.smooth.vk.frag", "FFNx.post.ntscj.smooth.vk.vert", "FFNx.smooth.vk.frag" }) std::ofstream(mod + "/" + n) << n;
        std::ofstream(sd + "/mods/profile.xml") << "<Profile Language=\"en\"><Mod Path=\"psx\"/></Profile>";
        CHECK(ff7_mods_load((sd + "/mods/profile.xml").c_str(), cache.c_str()) == 0);
        char buf[1024];
        auto has = [&](const char *k) { return ff7_mods_redirect(k, buf, sizeof buf) != nullptr; };
        CHECK(has("shaders/FFNx.post.smooth.vk.frag") && has("shaders/FFNx.post.ntscj.smooth.vk.vert") && has("shaders/FFNx.smooth.vk.frag"));
        ff7_mods_keep_post_shaders(1);
        CHECK(!has("shaders/FFNx.post.smooth.vk.frag") && !has("shaders/FFNx.post.ntscj.smooth.vk.vert") && has("shaders/FFNx.smooth.vk.frag"));
        ff7_mods_keep_post_shaders(0);
        CHECK(has("shaders/FFNx.post.smooth.vk.frag"));
    }

    // ---- lastmap's script in a mod (#115): layers 3 and 4 off at the start, the rest kept
    // (upstream b8df688's test; the block on where the copy is, <ld>/modfix through sibling() and not "..", is the fork's)
    {
        namespace fs = std::filesystem;
        const std::string ld = dir + "/lastmap", mod = ld + "/mods/nt/flevel.lgp";
        fs::create_directories(mod);
        std::string sec(32, '\0');
        sec[2] = 2;                                              // two entities, no music
        sec += std::string("ray\0\0\0\0\0disp\0\0\0\0", 16);
        const size_t body = sec.size() + 128;
        const std::string ray("\xE0\x00\x03\x00\x00", 5);        // another entity's: never touched
        const std::string disp("\xE4\x00\x03\xE4\x00\x04\xE4\x00\x05\xE0\x00\x03\x00\xE0\x00\x04\x00\xE0\x00\x05\x01\x00", 22);
        const std::string fixed("\xE4\x00\x03\xE4\x00\x04\xE4\x00\x05\xE0\x00\x05\x01\xE0\x00\x05\x01\xE0\x00\x05\x01\x00", 22);
        for (size_t o : { body, body + ray.size() })
            for (int k = 0; k < 32; k++) { sec += (char)(o & 255); sec += (char)(o >> 8); }
        const std::string tail = "the mod's own scenes";
        auto put = [&](const std::string &p, const std::string &d) { std::ofstream f(p, std::ios::binary); f.write(d.data(), (std::streamsize)d.size()); };
        auto get = [](const std::string &p) { std::ifstream f(p, std::ios::binary); return std::string(std::istreambuf_iterator<char>(f), {}); };
        put(mod + "/lastmap.chunk.1", sec + ray + disp + tail);
        put(mod + "/md1_1.chunk.1", sec + ray + disp + tail);
        put(ld + "/mods/profile.xml", "<Profile Language=\"en\"><Mod Path=\"nt\"/></Profile>");
        char buf[1024];
        auto served = [&](const char *k) { const char *r = ff7_mods_redirect(k, buf, sizeof buf); return r ? get(r) : std::string("<none>"); };
        for (int pass = 0; pass < 2; pass++) {                   // the second load writes over the first's copy
            CHECK(ff7_mods_load((ld + "/mods/profile.xml").c_str(), cache.c_str()) == 0);
            CHECK(served("direct/flevel.lgp/lastmap.chunk.1") == sec + ray + fixed + tail);
        }
        CHECK(served("direct/flevel.lgp/md1_1.chunk.1") == sec + ray + disp + tail);      // other fields: as they are
        CHECK(get(mod + "/lastmap.chunk.1") == sec + ray + disp + tail);                  // the mod itself: untouched
        // the fork's adaptation: the copy is beside the mods folder, named without ".."
        {
            const char *r = ff7_mods_redirect("direct/flevel.lgp/lastmap.chunk.1", buf, sizeof buf);
            CHECK(r && std::string(r).find("..") == std::string::npos);
            CHECK(r && std::string(r).rfind(ld + "/modfix/", 0) == 0);
        }
        // a disp script that does anything else, and a cut-off file, are served as they are
        const std::string other = sec + ray + std::string("\xE0\x00\x03\x00\x24\x01\x00\x00", 8);
        for (const std::string &d : { other, sec.substr(0, 60), std::string("x") }) {
            put(mod + "/lastmap.chunk.1", d);
            CHECK(ff7_mods_load((ld + "/mods/profile.xml").c_str(), cache.c_str()) == 0);
            CHECK(served("direct/flevel.lgp/lastmap.chunk.1") == d);
        }
    }

    // ---- no profile: nothing redirected
    CHECK(ff7_mods_load((dir + "/missing.xml").c_str(), cache.c_str()) == 0);
    CHECK(ff7_mods_count() == 0 && redirect("data/field/raw.bin") == "<none>");
    CHECK(ff7_mods_has_prefix("direct/") == 0 && ff7_mods_has_prefix("") == 0);   // no mods: nothing can be supplied

    // ---- a profile in the working directory ("." has no parent to name): logged, not "..";
    // the profile still loads, and what needs the parent (FFNx.toml, animations, cache limit) is skipped
    {
        char here[4096];
        CHECK(getcwd(here, sizeof here) != nullptr);
        CHECK(chdir(dir.c_str()) == 0);
        CHECK(ff7_mods_load("profile_default.xml", cache.c_str()) == 0);
        CHECK(ff7_mods_count() > 0 && redirect("data/textures/shared.png") == "from folder mod");
        CHECK(chdir(here) == 0);
    }

#if !defined(_WIN32)
    test_mods_fresh_cache_trusted(dir);
    test_mods_stamp_mismatch_untrusted(dir);
    test_mods_evict_notifies_index(dir);
    test_mods_marker_names_skipped(dir);
    test_mods_stamp_probe_missed_folder(dir);
    test_mods_launcher_cache_no_stamp(dir);
    ff7_pathindex_init(0, nullptr, nullptr);
#endif

    std::printf("%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
