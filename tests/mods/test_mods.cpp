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
#include "iro_device.hpp"
#include "pace_gate.hpp"
#include "modinfo.hpp"
#include "mods.h"
#include "runtimevar.hpp"
#include "hext.hpp"
#include "../hle/ff7_paths.h"
#include "../hle/ff7_path_index.h"
#include "guest_mem.h"
#include "write_iro.hpp"
#include <algorithm>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <regex>
#include <set>
#include <thread>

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
    CHECK(!exists(f.stamp));                         // gone: the folder now holds files of two copies
    // the old copy put back with its old date: the folder that once was its own is not trusted again
    fs::last_write_time(f.arch, t);
    const std::string back = f.load("mismatch_back.log", &rc);
    CHECK(old_stamp == f.want_stamp() && has(back, "0 of 1 archive folder(s) trusted") && !exists(f.stamp));
    CHECK(has(back, " not trusted (it has no stamp: made before stamps)"));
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

// ---- S1c Task 6: ff7_mods_prepare extracts what first use would, within a budget
// Fake game memory for the run-time conditions (main's reader): defined below main's helpers
static std::map<uint32_t, uint8_t> g_mem;
static void poke16(uint32_t va, uint16_t v) { g_mem[va] = v & 0xFF; g_mem[va + 1] = v >> 8; }

static bool is_marker(const std::string &n) { return n == ".ff7r-stamp" || n == ".ff7r-prepared" || n == ".ff7r-sizes"; }
// Every file under a folder (absolute paths), its markers and .part files apart; parts gets the .part files.
static std::set<std::string> cache_files(const std::string &dir, std::vector<std::string> *parts = nullptr) {
    namespace fs = std::filesystem;
    std::set<std::string> out;
    std::error_code ec;
    if (!fs::exists(dir, ec)) return out;
    for (auto it = fs::recursive_directory_iterator(dir, ec); it != fs::recursive_directory_iterator(); it.increment(ec)) {
        if (!it->is_regular_file()) continue;
        const std::string n = it->path().filename().string(), p = it->path().string();
        if (n.size() > 5 && n.compare(n.size() - 5, 5, ".part") == 0) { if (parts) parts->push_back(p); continue; }
        if (!is_marker(n)) out.insert(p);
    }
    return out;
}
static int count_named(const std::string &dir, const char *name) {
    namespace fs = std::filesystem;
    int n = 0;
    std::error_code ec;
    if (!fs::exists(dir, ec)) return 0;
    for (auto it = fs::recursive_directory_iterator(dir, ec); it != fs::recursive_directory_iterator(); it.increment(ec))
        if (it->path().filename() == name) n++;
    return n;
}
// a load or a prepare with its log (stderr) caught
static std::string caught(const std::string &logp, const std::function<void()> &run) {
    std::fflush(stderr);
    if (!std::freopen(logp.c_str(), "w", stderr)) return "<no log>";
    run();
    std::fflush(stderr);
    return slurp(logp);
}
static int count_of(const std::string &log, const std::string &what) {
    int n = 0;
    for (size_t at = log.find(what); at != std::string::npos; at = log.find(what, at + 1)) n++;
    return n;
}
static bool has_re(const std::string &log, const char *re) { return std::regex_search(log, std::regex(re)); }
// The files a mod folder's .ff7r-prepared claims (its 5th field), or -1 without one
static long prepare_marker_files(const std::string &folder) {
    int ver = 0;
    char hash[17] = {};
    unsigned long long used = 0;
    unsigned files = 0, big = 0, over = 0, unreadable = 0;
    if (std::sscanf(slurp(folder + "/.ff7r-prepared").c_str(), "ff7r-prepared %d %16s %llu %u %u %u %u", &ver, hash, &used, &files,
                    &big, &over, &unreadable) != 7) return -1;
    return (long)files;
}
static ff7_mods_prepare_opts prep_opts(unsigned long long budget) {
    ff7_mods_prepare_opts o{};
    o.budget_bytes = budget;
    o.reserve_bytes = 1;   // the test machine's free space is whatever it is: only test_prepare_space_stop keeps more
    return o;
}
static std::string prepare_logged(const std::string &logp, const ff7_mods_prepare_opts &o, ff7_mods_prepare_result &r, int *rc) {
    return caught(logp, [&] { *rc = ff7_mods_prepare(&o, &r); });
}
static int load_logged(const std::string &logp, const std::string &prof, const std::string &cache) {
    int rc = -1;
    caught(logp, [&] { rc = ff7_mods_load(prof.c_str(), cache.c_str()); });
    return rc;
}

struct PlanRow { std::string mod, entry; unsigned long long stored; int compressed; };
static std::vector<PlanRow> prepare_plan() {
    std::vector<PlanRow> rows;
    ff7_mods_test_prepare_plan([](const char *mod, const char *entry, unsigned long long stored, int compressed, void *ctx) {
        static_cast<std::vector<PlanRow> *>(ctx)->push_back({ mod, entry, stored, compressed });
    }, &rows);
    return rows;
}

// D6's set and order: each mod's compressed entries first, then by stored length; an entry below an unconditional one
// is out, a Conditional's entry and the unconditional one below it are both in, a field file (flevel.lgp/) takes all.
// Task 12: the mods' lists merged into one queue, each step from the mod with the fewest stored bytes taken so far (ties:
// the profile's order).
static void test_prepare_plan_order(const std::string &dir) {
    const std::string cache = dir + "/prepare/modcache";
    std::filesystem::remove_all(cache);
    CHECK(load_logged(dir + "/prepare_plan.log", dir + "/profile_prepare.xml", cache) == 0);
    const std::vector<PlanRow> rows = prepare_plan();
    std::map<std::string, std::vector<PlanRow>> by_mod;
    for (const PlanRow &r : rows) by_mod[r.mod].push_back(r);
    CHECK(by_mod.size() == 3);
    {   // the merged order: each row's mod has the fewest stored bytes taken among the mods with rows left
        const std::vector<std::string> profile = { "prep_hi.iro", "test.iro", "prep_lo.iro" };
        std::map<std::string, unsigned long long> taken;
        std::map<std::string, size_t> left;
        for (const PlanRow &r : rows) left[r.mod]++;
        bool fair = true;
        for (const PlanRow &r : rows) {
            for (const std::string &m : profile) {
                if (!left[m]) continue;
                // the first mod (profile order) with the fewest bytes taken is the one this row must come from
                bool fewer = true;
                for (const std::string &n : profile) if (left[n] && taken[n] < taken[m]) fewer = false;
                if (fewer) { if (m != r.mod) fair = false; break; }
            }
            taken[r.mod] += r.stored;
            left[r.mod]--;
        }
        CHECK(fair);
        CHECK(rows.size() == 17 && rows[0].mod == "prep_hi.iro" && rows[1].mod == "test.iro" && rows[2].mod == "prep_lo.iro");
    }
    for (const auto &kv : by_mod) {                                          // the order, in every mod
        const std::vector<PlanRow> &v = kv.second;
        for (size_t i = 1; i < v.size(); i++) {
            CHECK(v[i - 1].compressed >= v[i].compressed);                   // compressed first
            if (v[i - 1].compressed == v[i].compressed) CHECK(v[i - 1].stored <= v[i].stored);   // then smallest first
        }
    }
    std::vector<std::string> hi;
    for (const PlanRow &r : by_mod["prep_hi.iro"]) hi.push_back(r.entry);
    CHECK(hi == (std::vector<std::string>{ "main\\field\\hi_lzs.bin", "main\\kernel\\hi_lzma.bin", "main\\field\\abc.bin",
                                           "eve\\kernel\\big.bin", "main\\flevel.lgp\\md1_1.chunk.1", "main\\field\\hi_big.bin" }));
    auto in = [&](const char *mod, const char *entry) {
        for (const PlanRow &r : by_mod[mod]) if (r.entry == entry) return true;
        return false;
    };
    CHECK(!in("test.iro", "base\\field\\abc.bin"));                          // below prep_hi's unconditional abc.bin
    CHECK(!in("prep_lo.iro", "field\\raw.bin"));                             // below test.iro's unconditional raw.bin
    CHECK(in("test.iro", "night\\field\\raw.bin") && in("test.iro", "base\\field\\raw.bin"));   // Conditional, then the one below
    CHECK(in("test.iro", "base\\kernel\\big.bin"));                          // below prep_hi's eve/ (Time = 3)
    CHECK(in("prep_hi.iro", "main\\flevel.lgp\\md1_1.chunk.1") && in("prep_lo.iro", "flevel.lgp\\md1_1.chunk.1"));
    CHECK(in("test.iro", "perfile\\field\\perfile.bin") && in("test.iro", "custom\\field\\custom.bin"));
    CHECK(!in("test.iro", "alt\\field\\raw.bin") && !in("test.iro", "ignored\\x.bin"));   // folders not active
    CHECK(by_mod["test.iro"].size() == 9 && by_mod["test.iro"][0].entry == "base\\kernel\\big.bin");
    CHECK(by_mod["prep_lo.iro"].size() == 2);
    // budget 0: planned and reported only, nothing written
    ff7_mods_prepare_result r{};
    int rc = -1;
    const std::string log = prepare_logged(dir + "/prepare_plan2.log", prep_opts(0), r, &rc);
    CHECK(rc == 0 && r.mods == 3 && r.planned == 17 && r.over_budget == 17 && r.extracted == 0 && r.present == 0);
    CHECK(cache_files(cache).empty() && count_named(cache, ".ff7r-prepared") == 0);
    CHECK(has(log, "[mods] prepare: 3 mod(s), 17 files planned, 0 present, 0 extracted (0.0 MB), 17 over the budget, 0 left "
                   "to first use, "));
    CHECK(!has(log, "[mods] prepare: plan ") && !has(log, "FF7_PREPARE_THREADS"));   // plan only: no plan line, no knob
}

// The correctness anchor: for every state the run-time variables can take (7thHeaven.var's Time and FieldID, test.iro's
// own Custom), every file ff7_mods_redirect serves, and _nth(..., 1) for the field files (FFNx's fallback, #122), is
// one Prepare extracted: nothing is extracted after it.
static void test_prepare_covers_redirect(const std::string &dir) {
    const std::string cache = dir + "/prepare/modcache";
    std::filesystem::remove_all(cache);
    CHECK(load_logged(dir + "/prepare_cover.log", dir + "/profile_prepare.xml", cache) == 0);
    ff7_mods_prepare_result r{};
    int rc = -1;
    prepare_logged(dir + "/prepare_cover2.log", prep_opts(1ull << 40), r, &rc);
    CHECK(rc == 0 && r.planned == 17 && r.extracted == 17 && r.failed == 0 && !r.cancelled && !r.space_stop);
    const std::set<std::string> prepared = cache_files(cache);
    CHECK(prepared.size() == 17);
    // the game paths to ask: every entry of the profile's archives, as a whole and with each leading folder taken off
    // (a superset of the keys whatever folders are active), lower case, '/' separators
    std::set<std::string> key_set;
    for (const char *arch : { "prep_hi.iro", "test.iro", "prep_lo.iro" }) {
        ff7mods::IroArchive ia;
        CHECK(ia.open(dir + "/" + arch));
        for (const ff7mods::IroArchive::Entry &e : ia.entries()) {
            std::string k = ff7mods::IroArchive::key(e.name);
            for (char &c : k) if (c == '\\') c = '/';
            for (size_t at = 0; at != std::string::npos; at = k.find('/', at + 1)) key_set.insert(k.substr(at ? at + 1 : 0));
        }
    }
    CHECK(key_set.count("field/raw.bin") && key_set.count("flevel.lgp/md1_1.chunk.1") && key_set.count("hext/n.txt"));
    std::vector<std::string> keys(key_set.begin(), key_set.end());
    int served = 0, outside = 0;
    for (int time : { 0, 1, 2, 3 })
        for (int field : { 1, 116, 117 })
            for (int custom : { 4, 5 }) {
                g_mem[0xDC08EB] = (uint8_t)time;
                poke16(0xCC15D0, (uint16_t)field);
                g_mem[0xDC1000] = (uint8_t)custom;
                for (const std::string &k : keys)
                    for (const char *pre : { "data/", "direct/", "" }) {
                        const std::string rel = std::string(pre) + k;
                        char buf[1024];
                        for (unsigned nth : { 0u, 1u }) {
                            if (nth && k.compare(0, 11, "flevel.lgp/") != 0) continue;
                            const char *got = ff7_mods_redirect_nth(rel.c_str(), nth, buf, sizeof buf);
                            if (!got) continue;
                            served++;
                            if (!prepared.count(got)) { outside++; std::printf("  not prepared: %s -> %s\n", rel.c_str(), got); }
                        }
                    }
            }
    CHECK(served > 0 && outside == 0);
    CHECK(cache_files(cache) == prepared);                                    // and nothing extracted by the redirects
    g_mem[0xDC08EB] = 3;
    g_mem[0xDC1000] = 4;
    poke16(0xCC15D0, 1);
}

// A budget of the three smallest entries extracts exactly those; the rest are over it. The next run is the fast path:
// the marker's plan matches, nothing listed, nothing extracted. A larger budget is another plan; 0.8 x the cache's
// size limit caps the budget, and nothing prepared is deleted for the limit.
static void test_prepare_budget(const std::string &dir) {
    const std::string cache = dir + "/prepare/modcache", folder = cache + "/prep_sizes.iro", prof = dir + "/profile_prepare_sizes.xml";
    std::filesystem::remove_all(cache);
    CHECK(load_logged(dir + "/prepare_budget.log", prof, cache) == 0);
    ff7_mods_prepare_result r{};
    int rc = -1;
    std::string log = prepare_logged(dir + "/prepare_budget1.log", prep_opts(60), r, &rc);
    CHECK(rc == 0 && r.mods == 1 && r.planned == 6 && r.extracted == 3 && r.over_budget == 3 && r.present == 0 && r.bytes_extracted == 60);
    CHECK(cache_files(cache) == (std::set<std::string>{ folder + "/s/e10.bin", folder + "/s/e20.bin", folder + "/s/e30.bin" }));
    CHECK(slurp(folder + "/s/e20.bin") == std::string(20, (char)20));
    CHECK(exists(folder + "/.ff7r-prepared"));
    CHECK(count_of(log, " files planned, ") == 1);
    CHECK(has(log, "[mods] prepare: 1 mod(s), 6 files planned, 0 present, 3 extracted (0.0 MB), 3 over the budget, 0 left to "
                   "first use, ") && !has(log, "cancelled") && !has(log, "stopped"));
    // Task 12's timers: the steps' times summed across the workers, the run's MB/s; one line per mod with work
    CHECK(has_re(log, R"(\[mods\] prepare: 1 mod\(s\), .* \d+ ms, \d thread\(s\), extraction \d+ ms, read \d+ ms, unpack \d+ ms, write \d+ ms, )"
                      R"(create \d+ ms, close \d+ ms, rename \d+ ms, mkdir \d+ ms, paused \d+ ms, \d+\.\d MB/s written\n)"));
    CHECK(!has(log, "FF7_PREPARE_RENAME"));                                   // unset: no line
    CHECK(has_re(log, R"(\[mods\] prepare: prep_sizes\.iro: 3 extracted, 0\.0 MB, \d+ ms\n)"));
    CHECK(has_re(log, R"(\[mods\] prepare: plan \d+ ms \(0 compressed size\(s\): 0 from \.ff7r-sizes, 0 read in 0 read\(s\) taking \d+ ms, )"
                      R"(\d+ folder\(s\) listed taking \d+ ms\), paused \d+ ms\n)"));
    // the fast path: one small read of the marker
    const unsigned long long l0 = ff7_mods_test_prepare_listings();
    log = prepare_logged(dir + "/prepare_budget2.log", prep_opts(60), r, &rc);
    CHECK(rc == 0 && r.extracted == 0 && r.present == 3 && r.over_budget == 3 && r.planned == 6);
    CHECK(ff7_mods_test_prepare_listings() == l0);                           // 0 listings
    CHECK(has(log, "6 files planned, 3 present, 0 extracted (0.0 MB), 3 over the budget"));
    CHECK(!has(log, "prep_sizes.iro: ") && has(log, ", unchanged since the last run (inputs "));   // fix round 1's fast path
    CHECK(count_of(log, "[mods] prepare: ") == 1);
    // a new run of the game (a new load) is the fast path too
    CHECK(load_logged(dir + "/prepare_budget3.log", prof, cache) == 0);
    prepare_logged(dir + "/prepare_budget4.log", prep_opts(60), r, &rc);
    CHECK(r.extracted == 0 && r.present == 3 && ff7_mods_test_prepare_listings() == l0);
    // a larger budget: another plan, its folders listed, the rest extracted
    prepare_logged(dir + "/prepare_budget5.log", prep_opts(1000), r, &rc);
    CHECK(r.extracted == 3 && r.present == 3 && r.over_budget == 0 && ff7_mods_test_prepare_listings() > l0);
    CHECK(cache_files(cache).size() == 6);
    // the cache's size limit: 100 bytes caps the budget at 80 (one line), so the limit's eviction never starts
    std::filesystem::remove_all(cache);
    setenv_("FF7_MODCACHE_GUARD_S", "0");
    setenv_("FF7_MODCACHE_LIMIT_BYTES", "100");
    CHECK(load_logged(dir + "/prepare_budget6.log", prof, cache) == 0);
    log = prepare_logged(dir + "/prepare_budget7.log", prep_opts(1000), r, &rc);
    CHECK(rc == 0 && r.extracted == 3 && r.bytes_extracted == 60 && r.over_budget == 3);   // 10 + 20 + 30; 40 is over 80
    CHECK(has(log, "[mods] prepare: budget 0.0 MB, not the setting's 0.0 MB: 0.8 x the mod cache's 0.0 MB size limit\n"));
    CHECK(ff7_mods_cache_bytes() == 60 && cache_files(cache).size() == 3 && exists(folder + "/.ff7r-prepared"));
    CHECK(!has(log, "over its"));                                             // no eviction
    setenv_("FF7_MODCACHE_LIMIT_BYTES", "");
    setenv_("FF7_MODCACHE_GUARD_S", "");
}

// A folder whose stamp is another copy's (or that has none) is emptied, once, and stamped anew: one line, wiped 1; its
// old files are gone from the card and the path index, the plan's files are extracted into it, and the next run trusts it.
static void test_prepare_wipes_stale_folder(const std::string &dir) {
    namespace fs = std::filesystem;
    const StampFixture f(dir);
    for (int no_stamp = 0; no_stamp < 2; no_stamp++) {
        fs::remove_all(f.cache);
        mkdir_p(f.folder + "/field");
        { std::ofstream o(f.folder + "/field/raw.bin", std::ios::binary); o << "old bytes"; }
        { std::ofstream o(f.folder + "/field/gone.bin", std::ios::binary); o << "a file of another copy"; }
        if (!no_stamp) { std::ofstream o(f.stamp, std::ios::binary); o << "ff7r-modcache 1 1 1\n"; }
        { std::ofstream o(f.folder + "/.ff7r-prepared", std::ios::binary); o << "ff7r-prepared 1 0 0 0 0 0\n"; }
        int rc = -1;
        std::string log = f.load(no_stamp ? "wipe_nostamp.log" : "wipe.log", &rc);
        // another copy's (its size differs): the load has moved it aside already; no stamp: it stays until Prepare
        if (no_stamp) CHECK(rc == 0 && has(log, "trusted (0 new)") && has(log, "not trusted"));
        else CHECK(rc == 0 && has(log, "1 of 1 archive folder(s) trusted (1 new)") && has(log, " moved aside to ") && !has(log, "removing "));
        // the cache in the index (as a run with another trusted folder has it), the stale folder listed
        ff7_pathindex_add_root(f.cache.c_str());
        CHECK(ff7_pathindex_list(f.folder.c_str()) == 1 && ff7_pathindex_list((f.folder + "/field").c_str()) == no_stamp);
        const std::string gone = f.folder + "/field/gone.bin", raw = f.folder + "/field/raw.bin";
        CHECK(ff7_pathindex_lookup(gone.c_str()) == (no_stamp ? FF7PI_FILE : FF7PI_ABSENT));
        ff7_mods_prepare_result r{};
        // S1c Task 15 fix 1: the wipe is shown (Removing, with the mod) and paced, with its lines
        struct Seen { int phase; std::string mod; };
        std::vector<Seen> seen;
        ff7_mods_prepare_opts po = prep_opts(1ull << 30);
        po.progress = [](const ff7_mods_prepare_progress *p, void *c) {
            static_cast<std::vector<Seen> *>(c)->push_back({ p->phase, p->mod ? p->mod : "" });
        };
        po.ctx = &seen;
        log = prepare_logged(f.sd + "/wipe_prep.log", po, r, &rc);
        CHECK(rc == 0 && r.wiped == 1 && r.failed == 0 && r.extracted == r.planned && r.planned == 4);
        size_t removing = seen.size();
        for (size_t i = 0; i < seen.size(); i++) if (seen[i].phase == FF7_MODS_PREPARE_REMOVING && removing == seen.size()) removing = i;
        CHECK(removing < seen.size() && removing > 0);
        if (removing < seen.size()) {
            CHECK(seen[removing].mod == "cached.iro");
            CHECK(removing + 1 < seen.size() && seen[removing + 1].phase == FF7_MODS_PREPARE_CHECKING);   // then Checking again
            CHECK(seen[removing - 1].phase == FF7_MODS_PREPARE_CHECKING);
        }
        int removings = 0;
        for (const Seen &x : seen) removings += x.phase == FF7_MODS_PREPARE_REMOVING;
        CHECK(removings == 1);
        // raw.bin, gone.bin, field, the marker, the folder (and the other copy's stamp)
        CHECK(has(log, "[mods] removing " + f.folder + ": paced (20 ms on, 5 ms off); at "));
        CHECK(has(log, "[mods] removed " + f.folder + ": " + (no_stamp ? "5" : "6") + " entries in "));
        CHECK(log.find("[mods] removed " + f.folder) < log.find(" emptied ("));
        const std::string why = no_stamp ? "it has no stamp: made before stamps" : "its stamp is another copy of the archive's";
        CHECK(has(log, "[mods] prepare: cached.iro: mod cache folder " + f.folder + " emptied (" + why + "): its files are "
                       "extracted again\n"));
        CHECK(count_of(log, " emptied (") == 1);
        CHECK(slurp(f.stamp) == f.want_stamp());
        CHECK(!exists(gone) && ff7_pathindex_lookup(gone.c_str()) == FF7PI_ABSENT);   // the index forgot it
        CHECK(slurp(raw) == "raw contents" && ff7_pathindex_lookup(raw.c_str()) == FF7PI_FILE);
        CHECK(ff7_pathindex_lookup(f.stamp.c_str()) == FF7PI_FILE);
        CHECK(slurp(f.folder + "/.ff7r-prepared").compare(0, 16, "ff7r-prepared 2 ") == 0);
        // the next run trusts the folder, and Prepare is its fast path
        log = f.load("wipe_after.log", &rc);
        CHECK(has(log, "trusted (0 new)") && !has(log, "not trusted"));
        log = prepare_logged(f.sd + "/wipe_prep2.log", prep_opts(1ull << 30), r, &rc);
        CHECK(r.wiped == 0 && r.extracted == 0 && r.present == 4 && !has(log, "emptied"));
    }
    ff7_pathindex_init(0, nullptr, nullptr);
}

// Cancelled once two entries are there: no .part; a marker only for a mod whose picks are all there (with 3 workers, the
// entries in flight when it is asked finish); the next run extracts the rest.
static void test_prepare_cancel(const std::string &dir) {
    const std::string cache = dir + "/prepare/modcache";
    std::filesystem::remove_all(cache);
    CHECK(load_logged(dir + "/prepare_cancel.log", dir + "/profile_prepare.xml", cache) == 0);
    ff7_mods_prepare_opts o = prep_opts(1ull << 40);
    struct Ctx { std::string cache; int polls = 0; } ctx{ cache };
    o.cancelled = [](void *c) {
        Ctx &x = *static_cast<Ctx *>(c);
        x.polls++;
        return cache_files(x.cache).size() >= 2 ? 1 : 0;
    };
    o.ctx = &ctx;
    ff7_mods_prepare_result r{};
    int rc = -1;
    std::string log = prepare_logged(dir + "/prepare_cancel2.log", o, r, &rc);
    std::vector<std::string> parts;
    const unsigned first = r.extracted;
    CHECK(rc == 0 && r.cancelled == 1 && first >= 2 && first < 17 && cache_files(cache, &parts).size() == first);
    CHECK(parts.empty() && first <= 2 + 3);                                  // the two, and those in flight
    for (const char *mod : { "prep_hi.iro", "test.iro", "prep_lo.iro" })     // a marker claims only what is there
        if (exists(cache + "/" + mod + "/.ff7r-prepared")) CHECK(prepare_marker_files(cache + "/" + mod) == cache_files(cache + "/" + mod).size());
    CHECK(has(log, ", cancelled, ") && count_of(log, " files planned, ") == 1);
    log = prepare_logged(dir + "/prepare_cancel3.log", prep_opts(1ull << 40), r, &rc);
    CHECK(rc == 0 && !r.cancelled && r.present + r.extracted == 17 && r.extracted == 17 - first && r.planned == 17);
    CHECK(count_named(cache, ".ff7r-prepared") == 3 && cache_files(cache).size() == 17);
}

// Free space less the reserve below what is to be written: stopped before writing anything, one line.
static void test_prepare_space_stop(const std::string &dir) {
    const std::string cache = dir + "/prepare/modcache";
    std::filesystem::remove_all(cache);
    CHECK(load_logged(dir + "/prepare_space.log", dir + "/profile_prepare.xml", cache) == 0);
    ff7_mods_prepare_opts o = prep_opts(1ull << 40);
    o.reserve_bytes = 1ull << 62;                                             // more than any card has
    ff7_mods_prepare_result r{};
    int rc = -1;
    const std::string log = prepare_logged(dir + "/prepare_space2.log", o, r, &rc);
    CHECK(rc == 0 && r.space_stop == 1 && r.extracted == 0 && !r.cancelled);
    CHECK(cache_files(cache).empty() && count_named(cache, ".ff7r-prepared") == 0);
    CHECK(count_of(log, "stopped: card nearly full") == 1 && has(log, " ms, stopped: card nearly full, "));
}

// ---- S1c Task 12: the budget shared fairly across mods, worker threads
// prep_fair_big.iro (30 stored entries of 1000 bytes) above prep_fair_small.iro (10 of 100 bytes), a budget of 6000: in
// the profile's order (Task 6) the big mod took it all; along the merged queue the small one gets all of its 1000 bytes
// and the big one the other 5000.
static void test_prepare_fair_share(const std::string &dir) {
    const std::string cache = dir + "/prepare/modcache";
    std::filesystem::remove_all(cache);
    CHECK(load_logged(dir + "/fair1.log", dir + "/profile_prepare_fair.xml", cache) == 0);
    ff7_mods_prepare_result r{};
    int rc = -1;
    const std::string log = prepare_logged(dir + "/fair2.log", prep_opts(6000), r, &rc);
    CHECK(rc == 0 && r.mods == 2 && r.planned == 40 && r.extracted == 15 && r.over_budget == 25 && r.bytes_extracted == 6000);
    CHECK(cache_files(cache + "/prep_fair_small.iro").size() == 10);         // not starved: all of it
    CHECK(cache_files(cache + "/prep_fair_big.iro").size() == 5);
    CHECK(prepare_marker_files(cache + "/prep_fair_small.iro") == 10 && prepare_marker_files(cache + "/prep_fair_big.iro") == 5);
    CHECK(has(log, "[mods] prepare: prep_fair_big.iro: 5 extracted, ") && has(log, "[mods] prepare: prep_fair_small.iro: 10 extracted, "));
    // 2500: the big mod's first 1000 (the tie goes to the profile's order), then the small one's ten (fewer bytes taken
    // until its last), then none of the big one's fits the 500 left
    std::filesystem::remove_all(cache);
    CHECK(load_logged(dir + "/fair3.log", dir + "/profile_prepare_fair.xml", cache) == 0);
    prepare_logged(dir + "/fair4.log", prep_opts(2500), r, &rc);
    CHECK(rc == 0 && cache_files(cache + "/prep_fair_small.iro").size() == 10 && cache_files(cache + "/prep_fair_big.iro").size() == 1);
}

// Fix round 1: the run's inputs in every marker. Nothing changed: no LZMA head read, no folder listed, one line. A mod's
// marker gone (the size limit's eviction removes it), a file of it gone with it, another budget, a mod switched off:
// the slow path, which fills what is missing and writes the markers again; the run after it is the fast path again.
static void test_prepare_fast_path(const std::string &dir) {
    const std::string cache = dir + "/prepare/modcache", prof = dir + "/profile_prepare.xml";
    std::filesystem::remove_all(cache);
    CHECK(load_logged(dir + "/fast1.log", prof, cache) == 0);
    ff7_mods_prepare_result r{};
    int rc = -1;
    unsigned long long h0 = ff7_mods_test_prepare_heads(), l0 = ff7_mods_test_prepare_listings();
    std::string log = prepare_logged(dir + "/fast2.log", prep_opts(1ull << 40), r, &rc);
    CHECK(rc == 0 && r.extracted == 17 && ff7_mods_test_prepare_heads() - h0 == 2 && ff7_mods_test_prepare_listings() > l0);
    CHECK(has(log, "[mods] prepare: plan ") && has(log, "2 compressed size(s): 0 from .ff7r-sizes, 2 read in 2 read(s) taking "));
    CHECK(count_named(cache, ".ff7r-prepared") == 3);
    auto fast = [&](const char *name, unsigned present, unsigned planned = 17, unsigned mods = 3) {   // 0 heads, 0 listings, 1 line
        const unsigned long long h = ff7_mods_test_prepare_heads(), l = ff7_mods_test_prepare_listings();
        const std::string lg = prepare_logged(dir + "/" + name, prep_opts(1ull << 40), r, &rc);
        CHECK(rc == 0 && r.extracted == 0 && r.present == present && r.planned == planned && r.mods == mods);
        CHECK(ff7_mods_test_prepare_heads() == h && ff7_mods_test_prepare_listings() == l);
        CHECK(count_of(lg, "[mods] prepare: ") == 1 && has(lg, ", unchanged since the last run (inputs "));
        return lg;
    };
    fast("fast3.log", 17);
    CHECK(load_logged(dir + "/fast4.log", prof, cache) == 0);                // a new load (a new Play): the same
    fast("fast5.log", 17);
    // one mod's marker gone (as the eviction leaves it), with one of its files: the slow path refills it
    std::filesystem::remove(cache + "/prep_lo.iro/.ff7r-prepared");
    std::filesystem::remove(cache + "/prep_lo.iro/field/lo_only.bin");
    h0 = ff7_mods_test_prepare_heads();
    l0 = ff7_mods_test_prepare_listings();
    log = prepare_logged(dir + "/fast6.log", prep_opts(1ull << 40), r, &rc);
    // (Task 17: the sizes from the folders' .ff7r-sizes, no head read)
    CHECK(rc == 0 && r.extracted == 1 && r.present == 16 && ff7_mods_test_prepare_heads() == h0 && ff7_mods_test_prepare_listings() > l0);
    CHECK(!has(log, "unchanged since") && count_named(cache, ".ff7r-prepared") == 3 && has(log, "2 compressed size(s): 2 from .ff7r-sizes, 0 read"));
    fast("fast7.log", 17);
    // another budget: the slow path (every mod's picks the same: no folder listed, the markers take the new inputs)
    h0 = ff7_mods_test_prepare_heads();
    l0 = ff7_mods_test_prepare_listings();
    log = prepare_logged(dir + "/fast8.log", prep_opts(1ull << 39), r, &rc);
    CHECK(rc == 0 && r.extracted == 0 && r.present == 17 && ff7_mods_test_prepare_heads() == h0 && ff7_mods_test_prepare_listings() == l0);
    CHECK(!has(log, "unchanged since") && has(log, "2 compressed size(s): 2 from .ff7r-sizes, 0 read"));
    const unsigned long long h1 = ff7_mods_test_prepare_heads();
    prepare_logged(dir + "/fast9.log", prep_opts(1ull << 39), r, &rc);
    CHECK(r.present == 17 && ff7_mods_test_prepare_heads() == h1);          // and the next run with it is fast
    // a mod switched off: the slow path; then fast again
    const std::string off = dir + "/profile_prepare_lo_off.xml";
    std::ofstream(off) << "<Profile Language=\"en\">\n  <Mod Path=\"prep_hi.iro\"/>\n  <Mod Path=\"test.iro\"/>\n"
                          "  <Mod Path=\"prep_lo.iro\" Enabled=\"false\"/>\n</Profile>\n";
    CHECK(load_logged(dir + "/fast10.log", off, cache) == 0);
    h0 = ff7_mods_test_prepare_heads();
    log = prepare_logged(dir + "/fast11.log", prep_opts(1ull << 40), r, &rc);
    CHECK(rc == 0 && r.failed == 0 && r.mods == 2 && r.planned == 15 && ff7_mods_test_prepare_heads() == h0 &&
          !has(log, "unchanged since") && has(log, " from .ff7r-sizes, 0 read"));   // (a mod switched off is not loaded)
    fast("fast12.log", r.present + r.extracted, 15, 2);
}

// Every file under a folder, relative, with its bytes (markers and stamps included)
static std::map<std::string, std::string> tree_of(const std::string &dir) {
    namespace fs = std::filesystem;
    std::map<std::string, std::string> out;
    std::error_code ec;
    for (auto it = fs::recursive_directory_iterator(dir, ec); it != fs::recursive_directory_iterator(); it.increment(ec))
        if (it->is_regular_file()) out[fs::relative(it->path(), dir).generic_string()] = slurp(it->path().string());
    return out;
}

// FF7_PREPARE_THREADS=1 and =3 (and 4, and 2) give the same cache tree byte for byte, the same counts and the same
// markers: the profile with LZS, LZMA and stored entries, Conditionals and a field file in two mods, and the fair pair
// under a budget. Out of range or not a number: the default, one line.
static void test_prepare_threads_identical(const std::string &dir) {
    struct Case { const char *profile; unsigned long long budget; };
    for (const Case &c : { Case{ "profile_prepare.xml", 1ull << 40 }, Case{ "profile_prepare_fair.xml", 6000 } }) {
        std::map<std::string, std::string> first;
        ff7_mods_prepare_result r1{};
        for (const char *n : { "1", "3", "4", "2" }) {
            const std::string cache = dir + "/prepare/modcache";
            std::filesystem::remove_all(cache);
            setenv_("FF7_PREPARE_THREADS", n);
            CHECK(load_logged(dir + "/threads1.log", dir + "/" + c.profile, cache) == 0);
            ff7_mods_prepare_result r{};
            int rc = -1;
            const std::string log = prepare_logged(dir + "/threads2.log", prep_opts(c.budget), r, &rc);
            CHECK(rc == 0 && r.failed == 0 && !r.cancelled && !r.space_stop && r.extracted > 0);
            CHECK(has(log, std::string("[mods] prepare: FF7_PREPARE_THREADS=") + n + ": " + n + " thread(s)\n"));
            CHECK(has(log, std::string(", ") + n + " thread(s), "));          // all of them ran (more entries than threads)
            const std::map<std::string, std::string> tree = tree_of(cache);
            if (first.empty()) { first = tree; r1 = r; continue; }
            CHECK(tree == first);
            CHECK(r.mods == r1.mods && r.planned == r1.planned && r.present == r1.present && r.extracted == r1.extracted &&
                  r.over_budget == r1.over_budget && r.too_big == r1.too_big && r.bytes_extracted == r1.bytes_extracted);
        }
        CHECK(first.size() > 3);
    }
    for (const char *bad : { "0", "5", "three", "2x", "-1" }) {
        const std::string cache = dir + "/prepare/modcache";
        std::filesystem::remove_all(cache);
        setenv_("FF7_PREPARE_THREADS", bad);
        CHECK(load_logged(dir + "/threads3.log", dir + "/profile_prepare_sizes.xml", cache) == 0);
        ff7_mods_prepare_result r{};
        int rc = -1;
        const std::string log = prepare_logged(dir + "/threads4.log", prep_opts(1000), r, &rc);
        CHECK(rc == 0 && r.extracted == 6);
        CHECK(count_of(log, std::string("[mods] prepare: FF7_PREPARE_THREADS=") + bad + " is not 1..4: 1 thread(s), the default\n") == 1);
        CHECK(has(log, ", 1 thread(s), "));
    }
    setenv_("FF7_PREPARE_THREADS", "");
}

static void write_profile(const std::string &path, const char *mod) {
    std::ofstream(path) << "<Profile Language=\"en\"><Mod Path=\"" << mod << "\"/></Profile>";
}
// ---- the free space kept by asking the card (the final review's I4 and M2)
// A made-up card: every file takes whole clusters, so many small files take far more room than their bytes. It counts
// what is really in the cache folder, and how often it was asked.
struct FakeCard { std::string cache; long long size, cluster; int asked; };
static FakeCard g_card;
static long long card_free(const char *) {
    namespace fs = std::filesystem;
    g_card.asked++;
    long long used = 0;
    std::error_code ec;
    // (other workers rename their .part files meanwhile: a file gone since it was listed takes its cluster all the same)
    for (auto it = fs::recursive_directory_iterator(g_card.cache, ec); it != fs::recursive_directory_iterator(); it.increment(ec)) {
        std::error_code e;
        if (it->is_directory(e)) continue;
        const uintmax_t bytes = fs::file_size(it->path(), e);
        used += std::max<long long>(1, ((e ? 0 : (long long)bytes) + g_card.cluster - 1) / g_card.cluster) * g_card.cluster;
    }
    return g_card.size - used;
}
// 1500 files of 100 bytes on 128 KB clusters (188 MB of card for 0.15 MB of bytes), 400 MB free, 300 MB to keep: stopped at the
// reserve, not when the bytes add up; the card is asked every 256 files at least. Then the same with room for all of them.
static void test_prepare_keeps_free_space(const std::string &dir) {
    namespace fs = std::filesystem;
    const std::string sd = dir + "/card", cache = sd + "/modcache", prof = sd + "/mods/profile.xml";
    fs::remove_all(sd);
    mkdir_p(sd + "/mods");
    std::vector<IroEntry> es;
    for (int i = 0; i < 1500; i++) es.push_back({ "f\\n" + std::to_string(i) + ".bin", 0, std::string(100, 'x') });
    write_iro(sd + "/mods/many.iro", es);
    write_profile(prof, "many.iro");
    const long long MB = 1 << 20;
    ff7_mods_prepare_opts o = prep_opts(1ull << 40);
    o.reserve_bytes = 300 * MB;
    ff7_mods_prepare_result r{};
    int rc = -1;
    for (const char *threads : { "1", "3" }) {
        setenv_("FF7_PREPARE_THREADS", threads);
        fs::remove_all(cache);
        CHECK(load_logged(sd + "/load.log", prof, cache) == 0);
        g_card = { cache, 400 * MB, 128 * 1024, 0 };
        ff7_mods_test_free_bytes(card_free);
        const std::string log = prepare_logged(sd + "/prep.log", o, r, &rc);
        CHECK(rc == 0 && r.space_stop == 1 && r.failed == 0 && !r.cancelled);
        CHECK(count_of(log, "stopped: card nearly full") == 1);
        const int asked = g_card.asked;
        const long long left = card_free("");
        CHECK(left >= 300 * MB - 16 * 128 * 1024);                           // at most a short round's clusters below it
        CHECK(left <= 301 * MB && r.extracted >= 790 && asked >= 4);          // and all the room there was is used
        CHECK(!exists(cache + "/many.iro/.ff7r-prepared"));
        // more room made meanwhile (the player deleted something): the next run goes on to the end
        g_card.size = 800 * MB;
        g_card.asked = 0;
        prepare_logged(sd + "/prep2.log", o, r, &rc);
        CHECK(rc == 0 && !r.space_stop && r.present + r.extracted == 1500);
        CHECK(g_card.asked >= 700 / 256 && g_card.asked <= 700 / 256 + 4);  // not once per file
        ff7_mods_test_free_bytes(nullptr);
    }
    setenv_("FF7_PREPARE_THREADS", "");
    // by bytes too: 14 stored files of 40 MB would be one round of 256 files; asked every 256 MB
    fs::remove_all(cache);
    es.clear();
    for (int i = 0; i < 14; i++) es.push_back({ "b" + std::to_string(i) + ".bin", 0, std::string(40u << 20, 'y') });
    write_iro(sd + "/mods/many.iro", es);
    CHECK(load_logged(sd + "/load3.log", prof, cache) == 0);
    g_card = { cache, 4096 * MB, 128 * 1024, 0 };
    ff7_mods_test_free_bytes(card_free);
    prepare_logged(sd + "/prep3.log", o, r, &rc);
    CHECK(rc == 0 && r.extracted == 14 && !r.space_stop && g_card.asked == 2);
    // M2: a stale folder's room counts once it is gone: a card whose free space is only made by the emptying
    es.clear();
    es.push_back({ "new.bin", 0, std::string(5u << 20, 'n') });
    ff7_mods_load(nullptr, nullptr);
    write_iro(sd + "/mods/many.iro", es);                                     // the archive replaced: its old folder is stale
    fs::last_write_time(sd + "/mods/many.iro", fs::last_write_time(sd + "/mods/many.iro") + std::chrono::seconds(5));
    CHECK(load_logged(sd + "/load4.log", prof, cache) == 0);
    g_card.size = 800 * MB;                                                   // 240 free now, 800 once emptied
    prepare_logged(sd + "/prep4.log", o, r, &rc);
    CHECK(rc == 0 && r.wiped == 1 && r.extracted == 1 && !r.space_stop);
    ff7_mods_test_free_bytes(nullptr);
    ff7_mods_load(nullptr, nullptr);
    fs::remove_all(sd);
}

// Between two asks the clusters of at most 16 files (kNearFiles) are taken unseen, the file in flight at the first ask among them.
// One worker is held with its file in flight and nothing of it on the card: its write fails (a folder has the .part's name), and
// the probe, asked for that failure outside the queue's lock, answers only after the other worker's second ask.
struct HeldCard { std::mutex m; std::condition_variable cv; std::vector<long long> at_ask; bool held, timed_out; };
static HeldCard g_held;
static thread_local int t_held_polls = 0;    // of this thread, in the run: the entries it has begun, and the stored ones it copied
static long long held_free(const char *) {
    std::unique_lock<std::mutex> l(g_held.m);
    const long long files = (g_card.size - card_free("")) / g_card.cluster - 1;   // (less the mod's stamp)
    if (g_held.at_ask.empty()) t_held_polls = 0;                                  // the first ask: the caller's, before any worker
    else if (t_held_polls == 1 && !g_held.held) {   // one entry begun and not copied: the first of all, whichever worker has it
        g_held.held = true;
        g_held.timed_out = !g_held.cv.wait_for(l, std::chrono::seconds(60), [] { return g_held.at_ask.size() >= 3; });
        return card_free("");
    }
    g_held.at_ask.push_back(files);
    g_held.cv.notify_all();
    return card_free("");
}
static void test_prepare_counts_files_in_flight(const std::string &dir) {
    namespace fs = std::filesystem;
    const std::string sd = dir + "/held", cache = sd + "/modcache", prof = sd + "/mods/profile.xml";
    fs::remove_all(sd);
    mkdir_p(sd + "/mods");
    std::vector<IroEntry> es;
    for (int i = 0; i < 100; i++) es.push_back({ "n" + std::to_string(i) + ".bin", 0, std::string(100, 'x') });
    write_iro(sd + "/mods/many.iro", es);
    write_profile(prof, "many.iro");
    CHECK(load_logged(sd + "/load.log", prof, cache) == 0);
    std::string first;
    for (const PlanRow &r : prepare_plan()) if (first.empty()) first = r.entry;
    mkdir_p(cache + "/many.iro/" + first + ".part");
    setenv_("FF7_PREPARE_THREADS", "2");
    setenv_("FF7_PREPARE_PACE", "0");                                            // (the held worker is inside a paced operation)
    const long long MB = 1 << 20;
    ff7_mods_prepare_opts o = prep_opts(1ull << 40);
    o.reserve_bytes = 300 * MB;
    o.cancelled = [](void *) { t_held_polls++; return 0; };
    g_card = { cache, 340 * MB, 128 * 1024, 0 };                                 // near the reserve, with room for all of them
    g_held.at_ask.clear();
    g_held.held = g_held.timed_out = false;
    ff7_mods_test_free_bytes(held_free);
    ff7_mods_prepare_result r{};
    int rc = -1;
    prepare_logged(sd + "/prep.log", o, r, &rc);
    ff7_mods_test_free_bytes(nullptr);
    setenv_("FF7_PREPARE_PACE", "");
    setenv_("FF7_PREPARE_THREADS", "");
    CHECK(rc == 0 && r.failed == 1 && r.extracted == 99 && !r.space_stop);
    CHECK(g_held.held && !g_held.timed_out && g_held.at_ask.size() >= 3);
    if (g_held.at_ask.size() >= 3) {
        const long long a = g_held.at_ask[1], b = g_held.at_ask[2];
        std::printf("held: %lld and %lld files at the asks\n", a, b);
        CHECK(a == 15 && b - a + 1 == 16);                                       // 16 started, one of them the held one; then 15 more
    }
    ff7_mods_load(nullptr, nullptr);
    fs::remove_all(sd);
}

// LZS's worst ratio (lzs.c): a flag byte of 8 references, each 18 bytes from 2: 17 stored bytes give 144
static std::string lzs_worst(size_t groups) {
    std::string g(1, '\0');
    for (int i = 0; i < 8; i++) { g += '\0'; g += '\xFF'; }
    std::string out;
    out.reserve(groups * 17);
    for (size_t i = 0; i < groups; i++) out += g;
    return out;
}

// A 40 MB stored entry is copied in 1 MB pieces, byte for byte; cancelled in the middle, it leaves no .part. Made here,
// in the test's own folder (never in the repo).
static void test_prepare_stored_streaming(const std::string &dir) {
    namespace fs = std::filesystem;
    const std::string sd = dir + "/stream", cache = sd + "/modcache", out = cache + "/stream.iro/field/big40.bin";
    fs::remove_all(sd);
    mkdir_p(sd + "/mods");
    const size_t n = 40u << 20;
    std::string blob(n, '\0');
    uint32_t x = 2463534242u;
    for (size_t i = 0; i < n; i++) { x ^= x << 13; x ^= x >> 17; x ^= x << 5; blob[i] = (char)(x >> 24); }
    write_iro(sd + "/mods/stream.iro", { { "field\\big40.bin", 0, blob } });
    write_profile(sd + "/mods/profile.xml", "stream.iro");
    CHECK(load_logged(sd + "/load.log", sd + "/mods/profile.xml", cache) == 0);
    struct Ctx { int polls = 0, stop_at = 0; ff7_mods_prepare_progress last{}; int reports = 0; } ctx;
    ff7_mods_prepare_opts o = prep_opts(1ull << 30);
    o.cancelled = [](void *c) { Ctx &k = *static_cast<Ctx *>(c); return ++k.polls == k.stop_at ? 1 : 0; };
    o.progress = [](const ff7_mods_prepare_progress *p, void *c) { Ctx &k = *static_cast<Ctx *>(c); k.last = *p; k.reports++; };
    o.ctx = &ctx;
    ctx.stop_at = 5;                                                          // inside the copy (its 4th piece)
    ff7_mods_prepare_result r{};
    int rc = -1;
    prepare_logged(sd + "/prep1.log", o, r, &rc);
    std::vector<std::string> parts;
    CHECK(rc == 0 && r.cancelled == 1 && r.extracted == 0 && cache_files(cache, &parts).empty() && parts.empty());
    CHECK(!exists(out) && !exists(out + ".part") && count_named(cache, ".ff7r-prepared") == 0);
    ctx = Ctx{};
    o.ctx = &ctx;
    prepare_logged(sd + "/prep2.log", o, r, &rc);
    CHECK(rc == 0 && r.extracted == 1 && r.bytes_extracted == n && !r.cancelled);
    CHECK(slurp(out) == blob);                                                // byte-identical
    CHECK(ctx.polls >= 41);                                                   // asked between entries and per 1 MB piece
    CHECK(ctx.reports >= 1 && ctx.last.files_done == 1 && ctx.last.files_total == 1 && ctx.last.bytes_done == n &&
          ctx.last.bytes_total == n && std::string(ctx.last.mod) == "stream.iro");   // the end's report
    fs::remove_all(sd);
}

// ---- S1c Task 15: the progress's phases and Unpacking's own measure; FF7_PREPARE_RENAME
// A run reports Checking first (0 of the mods with a plan, at once), then Unpacking with only the queued entries' stored
// bytes and count (files already there do not count), never Checking again after it, and ends at extract_done =
// extract_total and extract_files_done = extract_files. A run with everything there never reaches Unpacking (extract_total 0: the dialog shows no time left).
static void test_prepare_progress_measures(const std::string &dir) {
    const std::string cache = dir + "/prepare/modcache", prof = dir + "/profile_prepare_sizes.xml";
    std::filesystem::remove_all(cache);
    CHECK(load_logged(dir + "/measures.log", prof, cache) == 0);
    ff7_mods_prepare_result r{};
    int rc = -1;
    prepare_logged(dir + "/measures1.log", prep_opts(60), r, &rc);           // e10, e20, e30 there now
    CHECK(rc == 0 && r.extracted == 3);
    std::vector<ff7_mods_prepare_progress> seen;
    ff7_mods_prepare_opts o = prep_opts(1000);
    o.progress = [](const ff7_mods_prepare_progress *p, void *c) { static_cast<std::vector<ff7_mods_prepare_progress> *>(c)->push_back(*p); };
    o.ctx = &seen;
    prepare_logged(dir + "/measures2.log", o, r, &rc);
    CHECK(rc == 0 && r.extracted == 3 && r.present == 3);
    CHECK(seen.size() >= 3);
    if (seen.size() < 3) return;
    CHECK(seen.front().phase == FF7_MODS_PREPARE_CHECKING && seen.front().mods_done == 0 && seen.front().mods_total == 1);
    CHECK(seen.front().extract_total == 0 && seen.front().extract_files == 0 && seen.front().extract_files_done == 0);
    bool unpacking = false, back = false, first_unpack_zero = false;
    for (const ff7_mods_prepare_progress &p : seen) {
        if (p.phase == FF7_MODS_PREPARE_UNPACKING) {
            if (!unpacking) first_unpack_zero = p.extract_done == 0 && p.extract_files_done == 0 && p.mods_done == 1;
            unpacking = true;
            CHECK(p.extract_total == 150 && p.extract_files == 3);            // e40 + e50 + e60: not the 60 bytes there
            CHECK(p.extract_done <= p.extract_total && p.extract_files_done <= p.extract_files);
        } else if (unpacking) {
            back = true;
        }
    }
    CHECK(unpacking && !back && first_unpack_zero);
    const ff7_mods_prepare_progress &end = seen.back();
    CHECK(end.phase == FF7_MODS_PREPARE_UNPACKING && end.extract_done == 150 && end.extract_files_done == 3 && end.bytes_done == 210 &&
          end.bytes_total == 210);
    // everything there: the fast path, Checking only, all mods checked
    seen.clear();
    prepare_logged(dir + "/measures3.log", o, r, &rc);
    CHECK(rc == 0 && r.extracted == 0 && r.present == 6);
    CHECK(!seen.empty());
    for (const ff7_mods_prepare_progress &p : seen) CHECK(p.phase == FF7_MODS_PREPARE_CHECKING && p.extract_total == 0);
    if (!seen.empty()) CHECK(seen.back().mods_done == 1 && seen.back().mods_total == 1);
}

// The prune of an unused cache folder (here at the load, FF7_MODS_PRUNE_SYNC=1) is paced and logs its pace: the start,
// every 5000 entries, the end with the totals (S1c Task 15 fix 1)
static void test_prune_paced(const std::string &dir) {
    namespace fs = std::filesystem;
    const std::string cache = dir + "/prune_paced/modcache", unused = cache + "/an unused mod.iro";
    fs::remove_all(dir + "/prune_paced");
    for (int d = 0; d < 6; d++) mkdir_p(unused + "/d" + std::to_string(d));
    for (int i = 0; i < 5200; i++) {
        std::ofstream o(unused + "/d" + std::to_string(i % 6) + "/f" + std::to_string(i), std::ios::binary);
        o << "x";
    }
    std::string log;
    int rc = -1;
    log = caught(dir + "/prune_paced.log", [&] { rc = ff7_mods_load((dir + "/profile_prepare.xml").c_str(), cache.c_str()); });
    CHECK(rc == 0);
    CHECK(!exists(unused));
    CHECK(has(log, "[mods] removing 1 unused cache folder(s) from " + cache + "\n"));
    CHECK(has(log, "[mods] removing " + unused + ": paced (20 ms on, 5 ms off); at "));
    CHECK(has(log, "[mods] removing " + unused + ": 5000 entries, "));
    CHECK(has(log, "[mods] removed " + unused + ": 5207 entries in "));   // 5200 files, 6 folders and the mod's
    CHECK(has(log, " ms of it paused), slowest entry ") && !has(log, ": 10000 entries, "));
    fs::remove_all(dir + "/prune_paced");
}

// FF7_PREPARE_RENAME=0 writes each file straight to its name: the same tree byte for byte as the default's, no .part,
// one line, the summary's rename at 0 ms; a cancel in the middle of a copy still leaves no file. Not 0 or 1: the default,
// one line.
static void test_prepare_rename_knob(const std::string &dir) {
    namespace fs = std::filesystem;
    std::map<std::string, std::string> trees[2];
    for (int direct = 0; direct < 2; direct++) {
        const std::string cache = dir + "/prepare/modcache";
        fs::remove_all(cache);
        setenv_("FF7_PREPARE_RENAME", direct ? "0" : "1");
        CHECK(load_logged(dir + "/rename1.log", dir + "/profile_prepare.xml", cache) == 0);
        ff7_mods_prepare_result r{};
        int rc = -1;
        const std::string log = prepare_logged(dir + "/rename2.log", prep_opts(1ull << 40), r, &rc);
        CHECK(rc == 0 && r.failed == 0 && !r.cancelled && r.extracted > 0);
        CHECK(count_of(log, direct ? "[mods] prepare: FF7_PREPARE_RENAME=0: each file written straight to its name, no "
                                     "rename (a measurement: a power loss mid-write can leave a truncated file)\n"
                                   : "[mods] prepare: FF7_PREPARE_RENAME=1: each file written as .part, then renamed (the "
                                     "default)\n") == 1);
        if (direct) CHECK(has(log, ", rename 0 ms, "));
        std::vector<std::string> parts;
        cache_files(cache, &parts);
        CHECK(parts.empty());
        trees[direct] = tree_of(cache);
    }
    CHECK(trees[0].size() > 3 && trees[0] == trees[1]);
    // a cancel inside a stored copy (test_prepare_stored_streaming's archive, 40 MB): the file being written is removed
    const std::string sd = dir + "/stream0", cache = sd + "/modcache", out = cache + "/stream.iro/field/big40.bin";
    fs::remove_all(sd);
    mkdir_p(sd + "/mods");
    write_iro(sd + "/mods/stream.iro", { { "field\\big40.bin", 0, std::string(40u << 20, 'z') } });
    write_profile(sd + "/mods/profile.xml", "stream.iro");
    CHECK(load_logged(sd + "/load.log", sd + "/mods/profile.xml", cache) == 0);
    struct Ctx { int polls = 0; } ctx;
    ff7_mods_prepare_opts o = prep_opts(1ull << 30);
    o.cancelled = [](void *c) { return ++static_cast<Ctx *>(c)->polls == 5 ? 1 : 0; };   // inside the copy
    o.ctx = &ctx;
    ff7_mods_prepare_result r{};
    int rc = -1;
    prepare_logged(sd + "/prep1.log", o, r, &rc);
    std::vector<std::string> parts;
    CHECK(rc == 0 && r.cancelled == 1 && r.extracted == 0 && cache_files(cache, &parts).empty() && parts.empty());
    CHECK(!exists(out) && !exists(out + ".part"));
    fs::remove_all(sd);
    // not 0 or 1: the default, said once
    for (const char *bad : { "2", "no", "00" }) {
        const std::string c2 = dir + "/prepare/modcache";
        fs::remove_all(c2);
        setenv_("FF7_PREPARE_RENAME", bad);
        CHECK(load_logged(dir + "/rename3.log", dir + "/profile_prepare_sizes.xml", c2) == 0);
        const std::string log = prepare_logged(dir + "/rename4.log", prep_opts(1000), r, &rc);
        CHECK(rc == 0 && r.extracted == 6);
        CHECK(count_of(log, std::string("[mods] prepare: FF7_PREPARE_RENAME=") + bad + " is not 0 or 1: .part, then renamed, "
                                        "the default\n") == 1);
    }
    setenv_("FF7_PREPARE_RENAME", "");
}

// ---- S1c Task 16: Prepare yields to the console (pace_gate.hpp, FF7_PREPARE_PACE, one thread by default)
// PaceRule on a clock of the test's own: virtual workers, each doing file operations of op[w] ns with cpu[w] ns of
// unpacking between them, driven event by event as PaceGate drives the rule (a waiter asks again when its wait is over,
// at once when the last operation in flight ends during a pause, and at stop). Checked against the rule as the brief
// states it, measured from the operations' own times: no operation starts once 20 ms of busy time (any operation in
// flight) has gone by since the last break (5 ms with none in flight), busy stretches between breaks stay under 20 ms
// plus the longest operation, and no worker waits longer than the longest operation plus the pause.
namespace pace_sim {
struct Out {
    int64_t end = 0, busy = 0, max_stretch = 0, max_wait = 0, paused = 0;
    unsigned long long pauses = 0;
    bool started_past_burst = false, all_done = true;
};
constexpr int64_t kMs = 1000000;
static Out run(int64_t burst, int64_t pause, const std::vector<int64_t> &op, const std::vector<int64_t> &cpu, int ops_each,
               int64_t stop_at = -1) {
    ff7mods::PaceRule rule(burst, pause);
    const size_t n = op.size();
    std::vector<int64_t> ask(n, 0), asked_since(n, 0), op_end(n, -1);
    std::vector<int> done(n, 0);
    Out o;
    int flight = 0;                       // the test's own count, from the operations' times
    int64_t flight_since = 0, quiet_since = 0, since_break = 0;
    bool quiet_seen = false, stopped = false;
    for (int guard = 0; guard < 10000000; guard++) {
        // the next event: an operation's end, then a stop, then an ask (ties: in that order, then by worker)
        int64_t t = INT64_MAX;
        int kind = -1;
        size_t who = 0;
        for (size_t w = 0; w < n; w++)
            if (op_end[w] >= 0 && op_end[w] < t) { t = op_end[w]; kind = 0; who = w; }
        if (!stopped && stop_at >= 0 && stop_at < t) { t = stop_at; kind = 1; }
        for (size_t w = 0; w < n; w++)
            if (op_end[w] < 0 && done[w] < ops_each && ask[w] < t) { t = ask[w]; kind = 2; who = w; }
        if (kind < 0) break;
        if (kind == 0) {
            rule.leave(t);
            op_end[who] = -1;
            done[who]++;
            if (--flight == 0) {
                o.busy += t - flight_since;
                since_break += t - flight_since;
                o.max_stretch = std::max(o.max_stretch, since_break);
                quiet_since = t;
                quiet_seen = true;
                if (rule.pausing())   // PaceGate::leave wakes the waiters
                    for (size_t w = 0; w < n; w++) if (op_end[w] < 0 && done[w] < ops_each && ask[w] > t) ask[w] = t;
            }
            if (done[who] < ops_each) ask[who] = asked_since[who] = t + cpu[who];
            o.end = std::max(o.end, t);
            continue;
        }
        if (kind == 1) {
            rule.stop(t);
            stopped = true;
            for (size_t w = 0; w < n; w++) if (op_end[w] < 0 && done[w] < ops_each && ask[w] > t) ask[w] = t;   // PaceGate::stop
            continue;
        }
        const int64_t wait = rule.enter(t);
        if (wait > 0) { ask[who] = t + wait; continue; }
        if (flight == 0) {
            if (quiet_seen && t - quiet_since >= pause) since_break = 0;   // a break: 5 ms with none in flight
            flight_since = t;
        }
        const int64_t busy_now = since_break + (flight ? t - flight_since : 0);
        if (!stopped && busy_now >= burst) o.started_past_burst = true;
        flight++;
        o.max_wait = std::max(o.max_wait, t - asked_since[who]);
        op_end[who] = t + op[who];
    }
    for (size_t w = 0; w < n; w++) if (done[w] != ops_each) o.all_done = false;
    o.paused = rule.paused_ns();
    o.pauses = rule.pauses();
    return o;
}
}  // namespace pace_sim

static void test_pace_rule() {
    using namespace pace_sim;
    const int64_t burst = (int64_t)ff7mods::kPaceBurstMs * kMs, pause = (int64_t)ff7mods::kPacePauseMs * kMs;
    CHECK(ff7mods::kPaceBurstMs == 20 && ff7mods::kPacePauseMs == 5);        // RemovePace's numbers, one definition
    // one worker, back-to-back 1 ms operations: 20 ms on, 5 off, so 80% of the wall time busy, the rest paused
    {
        const Out o = run(burst, pause, { 1 * kMs }, { 0 }, 1000);
        const double share = (double)o.busy / (double)o.end;
        CHECK(o.all_done && !o.started_past_burst && o.max_stretch <= burst + 1 * kMs);
        CHECK(share > 0.78 && share < 0.81);
        CHECK(o.pauses >= 45 && o.max_wait <= pause);
        CHECK(std::llabs((long long)(o.paused - (o.end - o.busy))) <= 5 * kMs);   // every idle moment was a pause
    }
    // three workers with operations of 3, 4 and 7 ms and some unpacking between: the cycle holds across them together
    {
        const Out o = run(burst, pause, { 3 * kMs, 4 * kMs, 7 * kMs }, { kMs / 2, 1 * kMs, 0 }, 300);
        const double share = (double)o.busy / (double)o.end;
        CHECK(o.all_done && !o.started_past_burst);
        CHECK(o.max_stretch <= burst + 7 * kMs);                             // what was in flight at 20 ms ends first
        CHECK(share <= (double)(burst + 7 * kMs) / (double)(burst + 7 * kMs + pause) + 0.001 && share > 0.6);
        CHECK(o.max_wait <= 7 * kMs + pause);                                // no worker starves: one drain, one pause
        CHECK(o.pauses > 50 && o.paused > 0);
    }
    // unpacking of 6 ms between 1 ms operations: a break comes by itself each time, nothing is held back
    {
        const Out o = run(burst, pause, { 1 * kMs }, { 6 * kMs }, 200);
        CHECK(o.all_done && o.pauses == 0 && o.paused == 0 && o.max_wait == 0);
    }
    // a stop in the middle of a long pause (1 s): every waiter goes at once, none is held back again, all finish
    {
        const Out o = run(burst, 1000 * kMs, { 2 * kMs, 2 * kMs, 2 * kMs }, { 0, 0, 0 }, 40, 30 * kMs);
        CHECK(o.all_done && o.pauses == 1);                                  // the one under way at the stop
        CHECK(o.end < 30 * kMs + 40 * 2 * kMs + 1);                          // no second pause
        CHECK(o.max_wait < 30 * kMs);
    }
    // the rule alone: in flight past the burst, a newcomer waits for the drain, then the pause from the last end
    {
        ff7mods::PaceRule r(burst, pause);
        CHECK(r.enter(0) == 0 && r.enter(1 * kMs) == 0 && r.in_flight() == 2);
        CHECK(r.enter(21 * kMs) == pause && r.pausing() && r.in_flight() == 2);   // drain first
        r.leave(22 * kMs);
        r.leave(23 * kMs);
        CHECK(r.enter(24 * kMs) == 4 * kMs);                                 // 5 ms from the last end (23)
        CHECK(r.enter(28 * kMs) == 0 && !r.pausing() && r.pauses() == 1);
        CHECK(r.paused_ns() == 5 * kMs);                                     // held back with none in flight: 23..28
        r.leave(29 * kMs);
        r.stop(30 * kMs);
        CHECK(r.enter(1000 * kMs) == 0 && r.stopped());                     // stopped: never again
    }
}

// PaceGate with real threads (the steady clock): three workers with 1 ms operations stay near the duty cycle and none
// starves; a stop during a pause of 10 s lets every waiter go at once (the join is quick); off, it does nothing.
static void test_pace_gate_threads() {
    using clk = std::chrono::steady_clock;
    {
        ff7mods::PaceGate gate(true);
        std::mutex mu;
        std::vector<std::pair<clk::time_point, clk::time_point>> ops;
        std::atomic<bool> quit{false};
        int count[3] = { 0, 0, 0 };
        auto body = [&](int k) {
            while (!quit.load()) {
                {
                    ff7mods::PaceGate::Op op(&gate);
                    const clk::time_point a = clk::now();
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                    const clk::time_point b = clk::now();
                    std::lock_guard<std::mutex> l(mu);
                    ops.push_back({ a, b });
                }
                count[k]++;
                std::this_thread::sleep_for(std::chrono::microseconds(200));   // its unpacking
            }
        };
        const clk::time_point t0 = clk::now();
        std::thread a(body, 0), b(body, 1), c(body, 2);
        // 300 ms, and on until the third pause: a busy host stretches a 1 ms sleep to 100 ms, and then 300 ms hold only
        // two pauses. No third pause within 20 s is a failure (the check below).
        do std::this_thread::sleep_for(std::chrono::milliseconds(300));
        while (gate.pauses() < 3 && clk::now() - t0 < std::chrono::seconds(20));
        quit = true;
        a.join(); b.join(); c.join();
        const clk::time_point t1 = clk::now();
        std::sort(ops.begin(), ops.end());
        clk::duration busy{};
        clk::time_point from{}, to{};
        bool open = false;
        for (const auto &iv : ops) {
            if (!open || iv.first > to) { if (open) busy += to - from; from = iv.first; to = iv.second; open = true; }
            else to = std::max(to, iv.second);
        }
        if (open) busy += to - from;
        const double share = std::chrono::duration<double>(busy).count() / std::chrono::duration<double>(t1 - t0).count();
        const int lo = std::min({ count[0], count[1], count[2] }), hi = std::max({ count[0], count[1], count[2] });
        CHECK(share < 0.9);                                                   // 80% planned; the host's sleeps overrun
        CHECK(gate.pauses() >= 3 && gate.paused_ms() > 0);
        CHECK(lo > 0 && lo * 3 >= hi);                                       // none starves
    }
    {
        ff7mods::PaceGate gate(true, ff7mods::PaceGate::steady_now, 20, 10000);
        std::atomic<bool> quit{false};
        std::atomic<int> held{0};
        auto body = [&] {
            while (!quit.load()) {
                ff7mods::PaceGate::Op op(&gate);
                if (op.waited > 0) held++;
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }
        };
        std::thread a(body), b(body), c(body);
        std::this_thread::sleep_for(std::chrono::milliseconds(150));         // by now all three wait in the 10 s pause
        const clk::time_point s = clk::now();
        quit = true;
        gate.stop();
        a.join(); b.join(); c.join();
        CHECK(clk::now() - s < std::chrono::seconds(2));                      // the stop let them go (not 10 s later)
        CHECK(held.load() >= 1 && gate.pauses() == 1);
    }
    {
        ff7mods::PaceGate gate(false);
        bool none_waited = true;
        for (int i = 0; i < 100; i++) { ff7mods::PaceGate::Op op(&gate); none_waited = none_waited && op.waited == 0; }
        CHECK(none_waited && gate.paused_ms() == 0 && gate.pauses() == 0 && !gate.on());
    }
}

// FF7_PREPARE_PACE through Prepare (a 40 MB stored entry, one thread by default): unset, the default's line once and the
// summary's "paused <ms> ms" (more than 0 once the file work passed 40 ms); 0, its line and paused 0 ms; the copy is the
// same byte for byte either way; anything else, the default, one line. No FF7_PREPARE_THREADS: 1 thread, no line.
static void test_prepare_pace_knob(const std::string &dir) {
    namespace fs = std::filesystem;
    const std::string sd = dir + "/pace", cache = sd + "/modcache", out = cache + "/pace.iro/field/big40.bin";
    fs::remove_all(sd);
    mkdir_p(sd + "/mods");
    const size_t n = 40u << 20;
    std::string blob(n, '\0');
    uint32_t x = 88172645u;
    for (size_t i = 0; i < n; i++) { x ^= x << 13; x ^= x >> 17; x ^= x << 5; blob[i] = (char)(x >> 24); }
    write_iro(sd + "/mods/pace.iro", { { "field\\big40.bin", 0, blob }, { "field\\small.bin", 0, std::string(1000, 's') } });
    write_profile(sd + "/mods/profile.xml", "pace.iro");
    struct Case { const char *env, *line; bool paced; };
    const Case cases[] = {
        { "", "[mods] prepare: FF7_PREPARE_PACE=1: file work paced, 20 ms on, 5 ms off, all threads together (the default)\n", true },
        { "1", "[mods] prepare: FF7_PREPARE_PACE=1: file work paced, 20 ms on, 5 ms off, all threads together\n", true },
        { "0", "[mods] prepare: FF7_PREPARE_PACE=0: file work not paced (a measurement: the console's other file users can stall)\n", false },
        { "yes", "[mods] prepare: FF7_PREPARE_PACE=yes is not 0 or 1: file work paced, 20 ms on, 5 ms off, the default\n", true },
    };
    for (const Case &c : cases) {
        fs::remove_all(cache);
        setenv_("FF7_PREPARE_PACE", c.env);
        CHECK(load_logged(sd + "/load.log", sd + "/mods/profile.xml", cache) == 0);
        ff7_mods_prepare_result r{};
        int rc = -1;
        const std::string log = prepare_logged(sd + "/prep.log", prep_opts(1ull << 30), r, &rc);
        CHECK(rc == 0 && r.extracted == 2 && r.failed == 0 && slurp(out) == blob);
        CHECK(count_of(log, "FF7_PREPARE_PACE") == 1 && count_of(log, c.line) == 1);
        CHECK(!has(log, "FF7_PREPARE_THREADS") && has(log, ", 1 thread(s), "));   // the default: one thread
        std::smatch m;
        const std::regex re(R"(read (\d+) ms, unpack \d+ ms, write (\d+) ms, create (\d+) ms, close (\d+) ms, rename (\d+) ms, )"
                            R"(mkdir (\d+) ms, paused (\d+) ms, )");
        CHECK(std::regex_search(log, m, re));
        if (m.size() == 8) {
            long long file_ms = 0;
            for (int i = 1; i <= 6; i++) file_ms += std::stoll(m[i].str());
            const long long paused = std::stoll(m[7].str());
            if (!c.paced) CHECK(paused == 0);
            else if (file_ms >= 40) CHECK(paused > 0);                       // 20 ms on, then a pause
        }
    }
    setenv_("FF7_PREPARE_PACE", "");
    // the plan alone (no budget): no knob read, no line
    fs::remove_all(cache);
    CHECK(load_logged(sd + "/load.log", sd + "/mods/profile.xml", cache) == 0);
    ff7_mods_prepare_result r{};
    int rc = -1;
    const std::string log = prepare_logged(sd + "/prep0.log", prep_opts(0), r, &rc);
    CHECK(!has(log, "FF7_PREPARE_PACE"));
    fs::remove_all(sd);
}

// The plan's file work goes through the same gate (S1c Task 16, from Q-S1c-8 boot 0b: a 32 s plan hitched the clock):
// on a fresh cache every LZMA head block read and each step of every listing (the open, each entry, the close) is one
// paced operation, and the plan line says its own pause; the fast path's marker reads go through it too, without the
// knob's line; FF7_PREPARE_PACE=0 turns it all off.
static void test_prepare_plan_paced(const std::string &dir) {
    namespace fs = std::filesystem;
    const std::string cache = dir + "/prepare/modcache", prof = dir + "/profile_prepare.xml";
    for (const char *env : { "", "0" }) {
        const bool paced = !*env;
        setenv_("FF7_PREPARE_PACE", env);
        fs::remove_all(cache);
        CHECK(load_logged(dir + "/plan_paced1.log", prof, cache) == 0);
        ff7_mods_prepare_result r{};
        int rc = -1;
        std::string log = prepare_logged(dir + "/plan_paced2.log", prep_opts(1ull << 40), r, &rc);
        CHECK(rc == 0 && r.extracted > 0 && r.failed == 0);
        std::smatch m;
        const std::regex re(R"(\[mods\] prepare: plan \d+ ms \((\d+) compressed size\(s\): (\d+) from \.ff7r-sizes, (\d+) read in )"
                            R"((\d+) read\(s\) taking \d+ ms, (\d+) folder\(s\) listed taking \d+ ms\), paused (\d+) ms\n)");
        CHECK(std::regex_search(log, m, re));
        if (m.size() == 7) {
            const unsigned long long heads = std::stoull(m[1].str()), cached = std::stoull(m[2].str()),
                                     read = std::stoull(m[3].str()), reads = std::stoull(m[4].str()),
                                     listed = std::stoull(m[5].str()), ops = ff7_mods_test_prepare_plan_paced();
            CHECK(heads > 0 && reads > 0 && listed > 0);                     // the profile has LZMA entries and folders
            CHECK(cached == 0 && read == heads);                             // a fresh cache: no .ff7r-sizes yet
            // a floor only (a listing is at least 5 operations on POSIX, so this would hold without the head reads):
            // test_lzma_sizes_gated pins the head reads exactly
            if (paced) CHECK(ops >= reads + 3 * listed);
            else CHECK(ops == 0 && m[6].str() == "0");
        }
        // the fast path: its marker reads through the gate, and no knob line (its one line only)
        log = prepare_logged(dir + "/plan_paced3.log", prep_opts(1ull << 40), r, &rc);
        CHECK(rc == 0 && r.extracted == 0 && has(log, ", unchanged since the last run (inputs "));
        CHECK(count_of(log, "[mods] prepare: ") == 1 && !has(log, "FF7_PREPARE_PACE"));
        if (paced) CHECK(ff7_mods_test_prepare_plan_paced() >= 1);
        else CHECK(ff7_mods_test_prepare_plan_paced() == 0);
    }
    setenv_("FF7_PREPARE_PACE", "");
}

// The plan's LZMA head reads (the bulk of Q-S1c-8 boot 0b's plan: 10,314 reads) go through the gate, one paced operation
// per 64 KB block read (S1c Task 16 fix round 1): gate.ops() is exactly the reads lzma_sizes returns; with no gate or an
// off gate nothing is counted, and the sizes are the same either way. Three LZMA entries: the first's head in one block,
// the second's 100 KB further on (a second read), the third's right after it (the same block). The gate's clock stands
// still, so it never holds a read back (the test does not wait).
static int64_t still_clock() { return 0; }
static void test_lzma_sizes_gated(const std::string &dir) {
    namespace fs = std::filesystem;
    const std::string sd = dir + "/heads";
    fs::remove_all(sd);
    mkdir_p(sd);
    auto lzma = [](int32_t dec, size_t pad) {
        std::string b(4 + pad, 'p');
        std::memcpy(&b[0], &dec, 4);
        return b;
    };
    write_iro(sd + "/heads.iro", { { "f\\a.bin", 2, lzma(1234, 100 * 1024) }, { "f\\b.bin", 2, lzma(5678, 10) },
                                   { "f\\c.bin", 2, lzma(42, 10) }, { "f\\s.bin", 0, "stored" } });
    ff7mods::IroArchive a;
    CHECK(a.open(sd + "/heads.iro"));
    std::vector<const ff7mods::IroArchive::Entry *> es;
    for (const char *n : { "f\\a.bin", "f\\b.bin", "f\\c.bin" }) {
        const ff7mods::IroArchive::Entry *e = a.find(n);
        CHECK(e != nullptr);
        if (e) es.push_back(e);
    }
    if (es.size() != 3) return;
    const std::vector<int64_t> want = { 1234, 5678, 42 };
    std::vector<int64_t> out;
    ff7mods::PaceGate on(true, still_clock), off(false, still_clock);
    const unsigned reads = a.lzma_sizes(es, out, &on);
    CHECK(reads == 2 && out == want);
    CHECK(on.ops() == reads);                      // every block read went through the gate, nothing else did
    CHECK(a.lzma_sizes(es, out, &off) == 2 && out == want && off.ops() == 0);
    CHECK(a.lzma_sizes(es, out, nullptr) == 2 && out == want);
    CHECK(on.ops() == reads);                      // the other calls did not touch it
    fs::remove_all(sd);
}

// ---- Task 6 fix round 1
// The 64 MB rule for LZS by its worst ratio: the largest LZS entry Prepare unpacks gives at most 64 MB (here, the worst
// stream of that length: 64 MB less 256 bytes); one group longer is left to first use, unread. An LZMA entry whose head
// says over 64 MB is left to first use, unpacked by nobody.
static void test_prepare_lzs_bound(const std::string &dir) {
    namespace fs = std::filesystem;
    const std::string sd = dir + "/lzsbound", cache = sd + "/modcache";
    fs::remove_all(sd);
    mkdir_p(sd + "/mods");
    const size_t groups = (64u << 20) / 144 - 1;                             // stored: groups * 17 bytes
    std::string lzma_big(16, '\0');
    const int32_t dec = (int32_t)((64u << 20) + 1), props = 5;
    std::memcpy(&lzma_big[0], &dec, 4);
    std::memcpy(&lzma_big[4], &props, 4);
    write_iro(sd + "/mods/lzs.iro", { { "f\\worst.bin", 1, lzs_worst(groups) }, { "f\\over.bin", 1, lzs_worst(groups + 1) },
                                      { "f\\lzma_big.bin", 2, lzma_big } });
    write_profile(sd + "/mods/profile.xml", "lzs.iro");
    CHECK(load_logged(sd + "/load.log", sd + "/mods/profile.xml", cache) == 0);
    ff7_mods_prepare_result r{};
    int rc = -1;
    const std::string log = prepare_logged(sd + "/prep.log", prep_opts(1ull << 40), r, &rc);
    CHECK(rc == 0 && r.planned == 3 && r.extracted == 1 && r.too_big == 2 && r.failed == 0);
    std::error_code ec;
    const uint64_t worst = (uint64_t)fs::file_size(cache + "/lzs.iro/f/worst.bin", ec);
    CHECK(!ec && worst == groups * 144 && worst <= (64u << 20));
    CHECK(!exists(cache + "/lzs.iro/f/over.bin") && !exists(cache + "/lzs.iro/f/lzma_big.bin"));
    CHECK(has(log, ", 2 left to first use, "));
    fs::remove_all(sd);
}

// Files of the plan already there count as used now: a new file over the size limit deletes the file used longest ago
// that is not the plan's, not the plan's own (their mtimes, the scan's use times, are older).
static void test_prepare_present_used(const std::string &dir) {
    namespace fs = std::filesystem;
    const std::string cache = dir + "/prepare/modcache", folder = cache + "/prep_sizes.iro", prof = dir + "/profile_prepare_sizes.xml";
    fs::remove_all(cache);
    CHECK(load_logged(dir + "/present1.log", prof, cache) == 0);
    ff7_mods_prepare_result r{};
    int rc = -1;
    prepare_logged(dir + "/present2.log", prep_opts(60), r, &rc);
    CHECK(r.extracted == 3);
    { std::ofstream o(folder + "/s/zz_old.bin", std::ios::binary); o << std::string(50, 'z'); }   // not the plan's
    const auto now = fs::file_time_type::clock::now();
    for (const char *n : { "e10", "e20", "e30" }) fs::last_write_time(folder + "/s/" + n + ".bin", now - std::chrono::hours(2));
    fs::last_write_time(folder + "/s/zz_old.bin", now - std::chrono::hours(1));
    setenv_("FF7_MODCACHE_GUARD_S", "0");
    setenv_("FF7_MODCACHE_LIMIT_BYTES", "125");                              // budget 100: e10..e40; 150 > 125
    CHECK(load_logged(dir + "/present3.log", prof, cache) == 0);
    CHECK(ff7_mods_cache_bytes() == 110);
    const std::string log = prepare_logged(dir + "/present4.log", prep_opts(1000), r, &rc);
    CHECK(rc == 0 && r.present == 3 && r.extracted == 1 && r.over_budget == 2);
    CHECK(!exists(folder + "/s/zz_old.bin"));                                // the one not the plan's went
    for (const char *n : { "e10", "e20", "e30", "e40" }) CHECK(exists(folder + "/s/" + n + ".bin"));
    CHECK(exists(folder + "/.ff7r-prepared") && ff7_mods_cache_bytes() == 100);
    CHECK(has(log, "file(s) used longest ago deleted") && !has(log, "deleted for the size limit while it was prepared"));
    setenv_("FF7_MODCACHE_LIMIT_BYTES", "");
    setenv_("FF7_MODCACHE_GUARD_S", "");
}

// The size limit deletes a file of the plan while Prepare runs (LZS entries counted at their stored length unpack to
// 8 times more): no marker claims it, one line says so.
static void test_prepare_marker_rechecked(const std::string &dir) {
    namespace fs = std::filesystem;
    const std::string sd = dir + "/recheck", cache = sd + "/modcache";
    fs::remove_all(sd);
    mkdir_p(sd + "/mods");
    std::vector<IroEntry> es;
    for (int i = 0; i < 5; i++) es.push_back({ "f\\l" + std::to_string(i) + ".bin", 1, lzs_worst(1) });   // 17 -> 144 bytes
    write_iro(sd + "/mods/lzs5.iro", es);
    write_profile(sd + "/mods/profile.xml", "lzs5.iro");
    setenv_("FF7_MODCACHE_GUARD_S", "0");
    setenv_("FF7_MODCACHE_LIMIT_BYTES", "110");                              // budget 88: all five (85 stored bytes)
    CHECK(load_logged(sd + "/load.log", sd + "/mods/profile.xml", cache) == 0);
    ff7_mods_prepare_result r{};
    int rc = -1;
    const std::string log = prepare_logged(sd + "/prep.log", prep_opts(1000), r, &rc);
    CHECK(rc == 0 && r.extracted == 5 && r.failed == 0);
    CHECK(cache_files(cache).size() < 5);                                    // the limit deleted some
    CHECK(!exists(cache + "/lzs5.iro/.ff7r-prepared"));
    CHECK(count_of(log, "[mods] prepare: lzs5.iro: a file of it was deleted for the size limit while it was prepared: no "
                        "marker, the next Play prepares it again\n") == 1);
    setenv_("FF7_MODCACHE_LIMIT_BYTES", "");
    setenv_("FF7_MODCACHE_GUARD_S", "");
    fs::remove_all(sd);
}

// An entry counted by the cache scan whose file is gone (the scan merged after Prepare emptied its folder): eviction
// drops it, frees nothing, and leaves the folder's marker alone.
static void test_evict_missing_file(const std::string &dir) {
    namespace fs = std::filesystem;
    const std::string cache = dir + "/prepare/modcache", folder = cache + "/prep_sizes.iro", prof = dir + "/profile_prepare_sizes.xml";
    fs::remove_all(cache);
    CHECK(load_logged(dir + "/phantom1.log", prof, cache) == 0);
    ff7_mods_prepare_result r{};
    int rc = -1;
    prepare_logged(dir + "/phantom2.log", prep_opts(60), r, &rc);
    CHECK(r.extracted == 3 && exists(folder + "/.ff7r-prepared"));
    const std::string phantom = folder + "/s/phantom.bin";
    { std::ofstream o(phantom, std::ios::binary); o << std::string(50, 'p'); }
    fs::last_write_time(phantom, fs::file_time_type::clock::now() - std::chrono::hours(3));   // the oldest
    setenv_("FF7_MODCACHE_GUARD_S", "0");
    setenv_("FF7_MODCACHE_LIMIT_BYTES", "120");
    CHECK(load_logged(dir + "/phantom3.log", prof, cache) == 0);
    CHECK(ff7_mods_cache_bytes() == 110);
    fs::remove(phantom);                                                     // gone behind the count's back
    const std::string log = caught(dir + "/phantom4.log", [&] { CHECK(redirect("data/s/e40.bin") == std::string(40, (char)40)); });
    CHECK(exists(folder + "/.ff7r-prepared"));                               // the marker stays
    CHECK(!has(log, "no longer fully prepared"));
    CHECK(ff7_mods_cache_bytes() == 100);                                    // 60 + 40: the phantom's 50 dropped
    for (const char *n : { "e10", "e20", "e30", "e40" }) CHECK(exists(folder + "/s/" + n + ".bin"));
    setenv_("FF7_MODCACHE_LIMIT_BYTES", "");
    setenv_("FF7_MODCACHE_GUARD_S", "");
}

// The planner refuses what the redirect refuses (one predicate): FFNx's field shadow shaders always, its post shaders
// while kept. Every planned entry is served, every refused one is not.
static void test_prepare_plan_refusals(const std::string &dir) {
    const std::string cache = dir + "/prepare/modcache";
    std::filesystem::remove_all(cache);
    CHECK(load_logged(dir + "/shaders.log", dir + "/profile_prepare_shaders.xml", cache) == 0);
    // the refusal is said once per load, with the mod's name; a profile without such shaders says nothing
    const auto refusals = [](const std::string &text) {
        int n = 0;
        for (size_t at = 0; (at = text.find("its shaders/FFNx.field.shadow.* are not used", at)) != std::string::npos; at++) n++;
        return n;
    };
    CHECK(refusals(slurp(dir + "/shaders.log")) == 1);
    {   // each mod that ships one is named, also one with it at its root only (refused too), and one below another mod
        const std::string sd = dir + "/shadow", prof = sd + "/profile.xml";
        std::filesystem::remove_all(sd);
        mkdir_p(sd);
        write_iro(sd + "/top.iro", { { "shaders\\FFNx.field.shadow.frag", 0, "a" }, { "shaders\\FFNx.field.shadow.vert", 0, "b" } });
        write_iro(sd + "/below.iro", { { "shaders\\ffnx.field.shadow.frag", 0, "c" } });
        write_iro(sd + "/root.iro", { { "FFNx.field.shadow.frag", 0, "d" } });
        write_iro(sd + "/none.iro", { { "shaders\\FFNx.lighting.frag", 0, "e" } });
        std::ofstream(prof) << "<Profile><Mod Path=\"top.iro\"/><Mod Path=\"below.iro\"/><Mod Path=\"root.iro\"/><Mod Path=\"none.iro\"/></Profile>";
        CHECK(load_logged(sd + "/load.log", prof, cache) == 0);
        const std::string log = slurp(sd + "/load.log");
        CHECK(refusals(log) == 3);
        for (const char *m : { "top.iro", "below.iro", "root.iro" })
            CHECK(count_of(log, std::string("[mods] ") + m + ": its shaders/FFNx.field.shadow.* are not used") == 1);
        CHECK(load_logged(dir + "/shaders2.log", dir + "/profile_prepare_shaders.xml", cache) == 0);
    }
    CHECK(refusals(slurp(dir + "/prepare_plan.log")) == 0);
    for (int keep : { 0, 1 }) {
        ff7_mods_keep_post_shaders(keep);
        std::set<std::string> planned;
        for (const PlanRow &r : prepare_plan()) planned.insert(r.entry);
        std::set<std::string> want = { "shaders\\FFNx.lighting.frag" };
        if (!keep) want.insert("shaders\\FFNx.post.smooth.frag");
        CHECK(planned == want);
        char buf[1024];
        for (const char *n : { "FFNx.field.shadow.frag", "FFNx.post.smooth.frag", "FFNx.lighting.frag", "FFNx.field.shadow.vert" }) {
            const bool served = ff7_mods_redirect((std::string("shaders/") + n).c_str(), buf, sizeof buf) != nullptr;
            const bool in_plan = planned.count(std::string("shaders\\") + n) > 0;
            CHECK(served == in_plan);
        }
    }
    ff7_mods_keep_post_shaders(0);
}

// An entry that cannot be read (past the archive's end: an LZMA head, a stored entry) is left to first use and counted
// in the marker: the next run is the fast path, and says so again.
static void test_prepare_unreadable(const std::string &dir) {
    namespace fs = std::filesystem;
    const std::string sd = dir + "/unreadable", cache = sd + "/modcache";
    fs::remove_all(sd);
    mkdir_p(sd + "/mods");
    write_iro(sd + "/mods/bad.iro", { { "f\\ok.bin", 0, "fine" }, { "f\\lzma_bad.bin", 2, std::string(20, 'x'), 1u << 30 },
                                      { "f\\stored_bad.bin", 0, std::string(10, 'y'), 1u << 30 } });
    write_profile(sd + "/mods/profile.xml", "bad.iro");
    CHECK(load_logged(sd + "/load.log", sd + "/mods/profile.xml", cache) == 0);
    ff7_mods_prepare_result r{};
    int rc = -1;
    ff7_mods_prepare_progress end{};
    ff7_mods_prepare_opts o = prep_opts(1ull << 30);
    o.progress = [](const ff7_mods_prepare_progress *p, void *c) { *static_cast<ff7_mods_prepare_progress *>(c) = *p; };
    o.ctx = &end;
    std::string log = prepare_logged(sd + "/prep1.log", o, r, &rc);
    const std::string log1 = log;
    CHECK(end.extract_files == 2 && end.extract_files_done == 2);             // the one that failed is done too: the end is reached
    CHECK(rc == 0 && r.extracted == 1 && r.too_big == 2 && r.failed == 0);
    CHECK(has(log, "[mods] bad.iro: cannot read f\\lzma_bad.bin: left to first use\n") && has(log, "cannot read f\\stored_bad.bin"));
    CHECK(exists(cache + "/bad.iro/.ff7r-prepared") && !exists(cache + "/bad.iro/f/stored_bad.bin.part"));
    const unsigned long long l0 = ff7_mods_test_prepare_listings();
    log = prepare_logged(sd + "/prep2.log", prep_opts(1ull << 30), r, &rc);
    CHECK(rc == 0 && r.present == 1 && r.too_big == 2 && r.extracted == 0 && ff7_mods_test_prepare_listings() == l0);
    CHECK(has(log, "[mods] prepare: bad.iro: 2 file(s) could not be unpacked when it was prepared (unreadable in the archive, or a name the "
                   "card refuses): left to first use\n") && has(log, ", 2 left to first use, "));
    // S1c Task 17: a head that could not be read is never kept in .ff7r-sizes: each plan reads it again, and says so
    CHECK(has(log1, "[mods] prepare: bad.iro: .ff7r-sizes not written (1 compressed size(s) could not be read): the next Play "
                    "reads them again\n"));
    CHECK(!exists(cache + "/bad.iro/.ff7r-sizes") && !exists(cache + "/bad.iro/.ff7r-sizes.part"));
    fs::remove(cache + "/bad.iro/.ff7r-prepared");                            // the slow path again
    const unsigned long long h0 = ff7_mods_test_prepare_heads();
    log = prepare_logged(sd + "/prep3.log", prep_opts(1ull << 30), r, &rc);
    CHECK(rc == 0 && r.present == 1 && r.too_big == 2 && ff7_mods_test_prepare_heads() - h0 == 1);
    CHECK(has(log, "[mods] prepare: bad.iro: .ff7r-sizes not used (there is none yet): its 1 compressed size(s) read from the "
                   "archive\n") && has(log, ".ff7r-sizes not written (1 compressed size(s) could not be read)"));
    CHECK(!exists(cache + "/bad.iro/.ff7r-sizes"));
    fs::remove_all(sd);
}

// A name the card cannot hold (here a part of 300 letters; on FAT a '?' or a dot at the end too) is left to first use and
// counted in the marker, as an unreadable entry: it does not cost every Play a whole plan.
static void test_prepare_refused_names(const std::string &dir) {
    namespace fs = std::filesystem;
    const std::string sd = dir + "/refused", cache = sd + "/modcache", folder = cache + "/long.iro";
    fs::remove_all(sd);
    mkdir_p(sd + "/mods");
    write_iro(sd + "/mods/long.iro", { { "f\\ok.bin", 0, "fine" }, { "f\\" + std::string(300, 'n') + ".bin", 0, "x" },
                                       { std::string(300, 'd') + "\\g.bin", 0, "y" } });
    write_profile(sd + "/mods/profile.xml", "long.iro");
    CHECK(load_logged(sd + "/load.log", sd + "/mods/profile.xml", cache) == 0);
    ff7_mods_prepare_result r{};
    int rc = -1;
    std::string log = prepare_logged(sd + "/prep1.log", prep_opts(1ull << 30), r, &rc);
    CHECK(rc == 0 && r.extracted == 1 && r.failed == 0 && r.too_big == 2 && !r.space_stop);
    CHECK(exists(folder + "/.ff7r-prepared") && slurp(folder + "/f/ok.bin") == "fine");
    const unsigned long long l0 = ff7_mods_test_prepare_listings();
    log = prepare_logged(sd + "/prep2.log", prep_opts(1ull << 30), r, &rc);   // the fast path from now on
    CHECK(rc == 0 && r.present == 1 && r.too_big == 2 && ff7_mods_test_prepare_listings() == l0);
    CHECK(has(log, "unchanged since the last run") && has(log, "2 file(s) could not be unpacked when it was prepared"));
    fs::remove_all(sd);
}

// Folders of an archive that differ only in case (Dir\\x, dir\\y) are one folder on the card: once there, nothing of them is
// extracted again by a later plan. (On a file system that tells them apart there is nothing to see.)
static void test_prepare_case_twins(const std::string &dir) {
    namespace fs = std::filesystem;
    const std::string sd = dir + "/twins", cache = sd + "/modcache";
    fs::remove_all(sd);
    mkdir_p(sd + "/mods/PROBE");
    if (!exists(sd + "/mods/probe")) { fs::remove_all(sd); return; }
    write_iro(sd + "/mods/twins.iro", { { "Dir\\x.bin", 0, "1" }, { "dir\\y.bin", 0, "22" }, { "DIR\\Sub\\z.bin", 0, "333" },
                                        { "dir\\sub\\W.bin", 0, "4444" } });
    write_profile(sd + "/mods/profile.xml", "twins.iro");
    CHECK(load_logged(sd + "/load.log", sd + "/mods/profile.xml", cache) == 0);
    ff7_mods_prepare_result r{};
    int rc = -1;
    prepare_logged(sd + "/prep1.log", prep_opts(1ull << 30), r, &rc);
    CHECK(rc == 0 && r.extracted == 4 && r.failed == 0);
    fs::remove(cache + "/twins.iro/.ff7r-prepared");                          // a plan again (another mod changed)
    prepare_logged(sd + "/prep2.log", prep_opts(1ull << 30), r, &rc);
    CHECK(rc == 0 && r.extracted == 0 && r.present == 4);
    CHECK(redirect("dir/x.bin") == "1" && redirect("DIR/Y.BIN") == "22" && redirect("dir/sub/z.bin") == "333" &&
          redirect("dir/sub/w.bin") == "4444");
    fs::remove_all(sd);
}

// ---- a delete that is asked to stop (the final review's M1), and a changed archive's old files (the review of fix C, I1)
// B while a changed mod's folder is emptied, the archive older than the files unpacked from the other copy (a file put on
// the card from a PC keeps its own date): the run stops within a file, and the game is served this copy's files only. What is
// left of the old ones waits set aside for the launcher. For each stamp the folder can have: another copy's of another
// size (moved aside by the load), of the same size, none.
static size_t files_under(const std::string &dir) {
    size_t n = 0;
    std::error_code ec;
    for (auto it = std::filesystem::recursive_directory_iterator(dir, ec); it != std::filesystem::recursive_directory_iterator(); it.increment(ec))
        n += it->is_regular_file();
    return n;
}
static std::vector<std::string> set_aside_in(const std::string &cache) {
    std::vector<std::string> v;
    std::error_code ec;
    for (const auto &e : std::filesystem::directory_iterator(cache, ec))
        if (e.path().filename().string().rfind(FF7_MODS_CACHE_ASIDE, 0) == 0) v.push_back(e.path().string());
    return v;
}
static void test_prepare_wipe_stops(const std::string &dir) {
    namespace fs = std::filesystem;
    const StampFixture f(dir);
    const fs::file_time_type t = fs::last_write_time(f.arch);
    for (int kind = 0; kind < 3; kind++) {
        fs::last_write_time(f.arch, t - std::chrono::hours(48));
        fs::remove_all(f.cache);
        mkdir_p(f.folder + "/field");
        for (int i = 0; i < 400; i++) { std::ofstream o(f.folder + "/!old" + std::to_string(i) + ".bin"); o << "old"; }   // '!': before '.'
        for (const char *n : { "raw.bin", "abc.bin" }) { std::ofstream o(f.folder + "/field/" + n, std::ios::binary); o << "old bytes"; }
        { std::ofstream o(f.folder + "/.ff7r-prepared"); o << "ff7r-prepared 1 0 0 0 0 0\n"; }
        if (kind == 0) { std::ofstream o(f.stamp); o << "ff7r-modcache 1 77 1700000000\n"; }
        if (kind == 1) { std::ofstream o(f.stamp); o << "ff7r-modcache 1 " << fs::file_size(f.arch) << " 1700000000\n"; }
        int rc = -1;
        std::string log = f.load("stopwipe.log", &rc);
        CHECK(rc == 0);
        struct Ctx { bool removing = false; int polls = 0; } ctx;
        ff7_mods_prepare_opts o = prep_opts(1ull << 30);
        o.progress = [](const ff7_mods_prepare_progress *p, void *c) {
            if (p->phase == FF7_MODS_PREPARE_REMOVING) static_cast<Ctx *>(c)->removing = true;
        };
        o.cancelled = [](void *c) { Ctx &x = *static_cast<Ctx *>(c); return x.removing && ++x.polls > 100 ? 1 : 0; };
        o.ctx = &ctx;
        ff7_mods_prepare_result r{};
        log = prepare_logged(f.sd + "/stopwipe_prep.log", o, r, &rc);
        CHECK(rc == 0 && r.cancelled == 1 && r.wiped == 0 && r.failed == 0 && r.extracted == 0);
        CHECK(has(log, "[mods] stopped removing " + f.folder + ": ") && !has(log, "cannot be emptied") && !has(log, " emptied ("));
        const std::vector<std::string> aside = set_aside_in(f.cache);
        CHECK(aside.size() == 1);
        if (aside.size() == 1) CHECK(files_under(aside[0]) > 250 && files_under(aside[0]) < 403);   // stopped in the middle
        CHECK(cache_files(f.folder).empty() && slurp(f.stamp) == f.want_stamp());   // the mod's own place: this copy's, empty
        // the game after it, in the same run and in the next: this copy's files, unpacked at first use
        for (int run = 0; run < 2; run++) {
            CHECK(redirect("data/field/raw.bin") == "raw contents" && redirect("data/field/abc.bin") == "ABCABCABC");
            CHECK(redirect("data/!old399.bin") == "<none>");
            log = f.load("stopwipe2.log", &rc);
            CHECK(has(log, "1 of 1 archive folder(s) trusted (0 new)"));
        }
        // the next Play's Prepare unpacks the rest (the launcher's refresh has deleted the set-aside folder)
        prepare_logged(f.sd + "/stopwipe_prep2.log", prep_opts(1ull << 30), r, &rc);
        CHECK(rc == 0 && r.wiped == 0 && r.present == 2 && r.extracted == 2 && cache_files(f.folder).size() == 3);   // (sub/.ff7r-stamp not counted)
    }
    fs::last_write_time(f.arch, t);
    fs::remove_all(f.cache);
    ff7_pathindex_init(0, nullptr, nullptr);
}
// The same when the folder cannot be moved aside (here its parent cannot be written): emptied in its place. B does not stop
// that, the exit does; its stamp is then nobody's, so no run is served what is left, however new: each run unpacks what it
// uses again, until the folder can be moved.
static void test_prepare_wipe_in_place(const std::string &dir) {
    namespace fs = std::filesystem;
    const StampFixture f(dir);
    const fs::file_time_type t = fs::last_write_time(f.arch);
    fs::last_write_time(f.arch, t - std::chrono::hours(48));
    for (int stamped = 0; stamped < 2; stamped++)
        for (int exits = 1; exits >= 0; exits--) {
            fs::remove_all(f.cache);
            mkdir_p(f.folder + "/field");
            for (int i = 0; i < 400; i++) { std::ofstream o(f.folder + "/!old" + std::to_string(i) + ".bin"); o << "old"; }
            for (const char *n : { "raw.bin", "abc.bin" }) { std::ofstream o(f.folder + "/field/" + n, std::ios::binary); o << "old bytes"; }
            if (stamped) { std::ofstream o(f.stamp); o << "ff7r-modcache 1 77 1700000000\n"; }
            CHECK(chmod(f.cache.c_str(), 0555) == 0);
            int rc = -1;
            std::string log = f.load("inplace.log", &rc);
            CHECK(rc == 0 && has(log, "0 of 1 archive folder(s) trusted") && set_aside_in(f.cache).empty());
            if (stamped) {
                CHECK(has(log, "cannot be moved") && slurp(f.stamp) == FF7_MODS_STALE_STAMP);
                CHECK(redirect("data/field/abc.bin") == "ABCABCABC");         // not the old file, though it is newer
                CHECK(redirect("data/field/abc.bin") == "ABCABCABC");         // the second open: the one this run unpacked
                { std::ofstream o(f.folder + "/field/abc.bin", std::ios::binary); o << "old bytes"; }
            }
            struct Ctx { bool removing = false; int polls = 0, exits = 0; } ctx;
            ctx.exits = exits;
            ff7_mods_prepare_opts o = prep_opts(1ull << 30);
            o.progress = [](const ff7_mods_prepare_progress *p, void *c) {
                if (p->phase == FF7_MODS_PREPARE_REMOVING) static_cast<Ctx *>(c)->removing = true;
            };
            o.cancelled = [](void *c) { return static_cast<Ctx *>(c)->removing ? 1 : 0; };   // B at its first file
            o.exiting = [](void *c) { Ctx &x = *static_cast<Ctx *>(c); return ++x.polls > 100 && x.exits ? 1 : 0; };
            o.ctx = &ctx;
            ff7_mods_prepare_result r{};
            log = prepare_logged(f.sd + "/inplace_prep.log", o, r, &rc);
            CHECK(rc == 0 && r.extracted == 0 && r.wiped == 0);
            if (exits) {
                CHECK(r.cancelled == 1);
                CHECK(files_under(f.folder) > 250 && files_under(f.folder) < 403);
                CHECK(slurp(f.stamp) == FF7_MODS_STALE_STAMP && has(log, "[mods] stopped removing " + f.folder + ": "));
            } else {
                CHECK(cache_files(f.folder).empty());                         // B: to the end
            }
            log = f.load("inplace2.log", &rc);                                // the next start, the folder still not movable
            CHECK(redirect("data/field/raw.bin") == "raw contents" && redirect("data/field/abc.bin") == "ABCABCABC");
            CHECK(chmod(f.cache.c_str(), 0755) == 0);
            log = f.load("inplace3.log", &rc);                                // and once it can be moved
            CHECK(has(log, "1 of 1 archive folder(s) trusted"));
            CHECK(redirect("data/field/raw.bin") == "raw contents" && redirect("data/field/abc.bin") == "ABCABCABC");
        }
    fs::last_write_time(f.arch, t);
    fs::remove_all(f.cache);
    ff7_pathindex_init(0, nullptr, nullptr);
}
// Two such mods, neither movable: B while the first one's files go (to their end); the second, not reached, serves none of
// its old files either, in this run or the next.
static void test_prepare_wipe_in_place_two(const std::string &dir) {
    namespace fs = std::filesystem;
    const std::string sd = dir + "/two", cache = sd + "/modcache", prof = sd + "/mods/profile.xml";
    fs::remove_all(sd);
    mkdir_p(sd + "/mods");
    std::ofstream(prof) << "<Profile><Mod Path=\"a.iro\"/><Mod Path=\"b.iro\"/></Profile>";
    for (const char *m : { "a", "b" }) {
        const std::string arch = sd + "/mods/" + m + ".iro";
        write_iro(arch, { { std::string("f\\") + m + ".bin", 0, "new" } });
        fs::last_write_time(arch, fs::last_write_time(arch) - std::chrono::hours(48));
        mkdir_p(cache + "/" + m + ".iro/f");
        std::ofstream(cache + "/" + m + ".iro/f/" + m + ".bin") << "old";
    }
    CHECK(chmod(cache.c_str(), 0555) == 0);
    CHECK(load_logged(sd + "/1.log", prof, cache) == 0);
    bool removing = false;
    ff7_mods_prepare_opts o = prep_opts(1ull << 30);
    o.progress = [](const ff7_mods_prepare_progress *p, void *c) { if (p->phase == FF7_MODS_PREPARE_REMOVING) *static_cast<bool *>(c) = true; };
    o.cancelled = [](void *c) { return *static_cast<bool *>(c) ? 1 : 0; };
    o.ctx = &removing;
    ff7_mods_prepare_result r{};
    int rc = -1;
    prepare_logged(sd + "/p.log", o, r, &rc);
    CHECK(rc == 0 && r.cancelled == 1 && slurp(cache + "/b.iro/f/b.bin") == "old");   // b was not reached
    for (int run = 0; run < 2; run++) {
        CHECK(redirect("f/a.bin") == "new" && redirect("f/b.bin") == "new");
        if (run == 0) std::ofstream(cache + "/b.iro/f/b.bin") << "old";
        CHECK(load_logged(sd + "/2.log", prof, cache) == 0);
    }
    ff7_mods_load(nullptr, nullptr);
    CHECK(chmod(cache.c_str(), 0755) == 0);
    fs::remove_all(sd);
}
// An old copy of an archive put back with its old date, "Clear it after updates" and Prepare both off (loads only, as the
// game's): each time the copy on the card is the one served, never files unpacked from the other, which are newer. The load
// deletes nothing: the other copy's folder waits set aside.
static void test_mods_old_copy_put_back(const std::string &dir) {
    namespace fs = std::filesystem;
    const std::string sd = dir + "/putback", cache = sd + "/modcache", arch = sd + "/mods/m.iro", prof = sd + "/mods/profile.xml";
    fs::remove_all(sd);
    mkdir_p(sd + "/mods");
    write_profile(prof, "m.iro");
    const fs::file_time_type now = fs::file_time_type::clock::now();
    auto put = [&](const char *text, int hours) {
        ff7_mods_load(nullptr, nullptr);
        write_iro(arch, { { "f\\a.bin", 0, text }, { "f\\b.bin", 0, text } });
        fs::last_write_time(arch, now - std::chrono::hours(hours));
    };
    put("the old copy", 48);
    CHECK(load_logged(sd + "/1.log", prof, cache) == 0 && redirect("f/a.bin") == "the old copy");
    put("the newer copy, longer", 24);
    CHECK(load_logged(sd + "/2.log", prof, cache) == 0);
    CHECK(redirect("f/a.bin") == "the newer copy, longer" && redirect("f/b.bin") == "the newer copy, longer");
    put("the old copy", 48);
    CHECK(load_logged(sd + "/3.log", prof, cache) == 0);
    CHECK(redirect("f/a.bin") == "the old copy" && redirect("f/b.bin") == "the old copy");
    CHECK(set_aside_in(cache).size() == 2);
    CHECK(has(slurp(sd + "/3.log"), "[mods] m.iro: mod cache folder " + cache + "/m.iro held files of another copy of the archive: moved aside"));
    // the same copy with another date (the card's files copied to another card): what is unpacked stays, checked by its date
    const std::string a = cache + "/m.iro/f/a.bin";
    const fs::file_time_type unpacked = fs::last_write_time(a);
    put("the old copy", 47);
    CHECK(load_logged(sd + "/4.log", prof, cache) == 0 && redirect("f/a.bin") == "the old copy");
    CHECK(fs::last_write_time(a) == unpacked && set_aside_in(cache).size() == 2);
    ff7_mods_load(nullptr, nullptr);
    fs::remove_all(sd);
}
// The size limit's scan (one lookup per file) stops at its next file too, and deletes nothing then: its count is a part
static void test_limit_scan_stops(const std::string &dir) {
    namespace fs = std::filesystem;
    const std::string cache = dir + "/prepare/modcache", prof = dir + "/profile_prepare.xml", d = cache + "/prep_hi.iro/many";
    fs::remove_all(cache);
    CHECK(load_logged(dir + "/scanstop0.log", prof, cache) == 0);            // its folder stamped
    mkdir_p(d);
    for (int i = 0; i < 400; i++) { std::ofstream o(d + "/f" + std::to_string(i)); o << "x"; }
    setenv_("FF7_MODCACHE_GUARD_S", "0");
    setenv_("FF7_MODCACHE_LIMIT_BYTES", "1");                                // over it: a whole scan would delete them
    int polls = 0;
    ff7_mods_cache_stop([](void *c) { return ++*static_cast<int *>(c) > 100 ? 1 : 0; }, &polls);
    CHECK(load_logged(dir + "/scanstop1.log", prof, cache) == 0);
    ff7_mods_cache_stop(nullptr, nullptr);
    const std::string log = slurp(dir + "/scanstop1.log");
    CHECK(polls > 100 && polls < 110);
    CHECK(cache_files(d).size() == 400 && ff7_mods_cache_bytes() == 0);
    CHECK(count_of(log, "[mods] mod cache: the count for its size limit stopped: nothing deleted; the next load counts again\n") == 1 && !has(log, "over its limit"));
    CHECK(load_logged(dir + "/scanstop2.log", prof, cache) == 0);            // the next load counts again
    CHECK(cache_files(d).empty());
    setenv_("FF7_MODCACHE_LIMIT_BYTES", "");
    setenv_("FF7_MODCACHE_GUARD_S", "");
    ff7_mods_load(nullptr, nullptr);
    fs::remove_all(cache);
}

// The load's prune of unused folders, on the launcher's thread: stopped by ff7_mods_cache_stop, gone on with at the next
// load; the launcher's own set-aside folders are left to it.
static void test_prune_stops(const std::string &dir) {
    namespace fs = std::filesystem;
    const std::string cache = dir + "/prepare/modcache", old = cache + "/gone.iro", aside = cache + "/" FF7_MODS_CACHE_ASIDE "3";
    fs::remove_all(cache);
    mkdir_p(old);
    mkdir_p(aside);
    { std::ofstream o(aside + "/x"); o << "x"; }
    for (int i = 0; i < 400; i++) { std::ofstream o(old + "/!f" + std::to_string(i)); o << "x"; }
    { std::ofstream o(old + "/.ff7r-stamp"); o << "s"; }
    { std::ofstream o(old + "/.ff7r-prepared"); o << "p"; }
    int polls = 0;
    ff7_mods_cache_stop([](void *c) { return ++*static_cast<int *>(c) > 100 ? 1 : 0; }, &polls);
    CHECK(load_logged(dir + "/prunestop1.log", dir + "/profile_prepare.xml", cache) == 0);
    ff7_mods_cache_stop(nullptr, nullptr);
    const size_t left = cache_files(old).size();
    CHECK(left > 250 && left < 400 && !exists(old + "/.ff7r-prepared"));   // never taken for whole
    CHECK(slurp(old + "/.ff7r-stamp") == "s");                               // but still known as whose it is
    CHECK(has(slurp(dir + "/prunestop1.log"), "[mods] stopped removing " + old + ": "));
    CHECK(exists(aside + "/x"));
    CHECK(load_logged(dir + "/prunestop2.log", dir + "/profile_prepare.xml", cache) == 0);
    CHECK(!exists(old) && exists(aside + "/x"));
    CHECK(has(slurp(dir + "/prunestop2.log"), "[mods] removed " + old + ": "));
    fs::remove_all(aside);
}

// ---- names in an archive and in mod.xml that point outside the mod (the final review's I1)
// Prepare extracts every entry it plans, so a name that climbs out of the mod's cache folder would be written over the
// player's own files. Such a name is no override at all: not served, not planned, not extracted; one line per archive.
// Names that only look unusual (dots inside, spaces, accents, a leading or a forward slash) are served as before.
static void test_mods_names_outside(const std::string &dir) {
    namespace fs = std::filesystem;
    const std::string sd = dir + "/names", cache = sd + "/modcache", save = sd + "/game/save/save00.ff7";
    for (int prepare = 0; prepare < 2; prepare++) {                          // first use alone, then Prepare
        fs::remove_all(sd);
        fs::remove(dir + "/outside.txt");
        mkdir_p(sd + "/mods");
        mkdir_p(sd + "/game/save");
        { std::ofstream o(save, std::ios::binary); o << "PLAYER SAVE"; }
        write_iro(sd + "/mods/odd.iro", {
            { "char\\a.hrc", 0, "plain" }, { "field\\v1..2 beta.bin", 0, "dots" }, { "with space\\b c.bin", 0, "space" },
            { "music/fwd.ogg", 0, "forward" }, { "\\field\\lead.bin", 0, "leading" }, { "field\\caf\xE9.bin", 0, "accent" },
            { "..x\\y...bin", 0, "more dots" }, { ".hid den\\.\\. e. .bin", 0, "dots and spaces" },
            { "..\\..\\game\\save\\save00.ff7", 0, "FROM THE MOD" }, { "../../../outside.txt", 0, "OUT" },
            { "char\\..\\..\\..\\game\\save\\save01.ff7", 0, "FROM THE MOD" }, { "field/..", 0, "x" },
            { "C:\\drive.bin", 0, "x" }, { "sdmc:/device.bin", 0, "x" }, { std::string("nul\0.bin", 8), 0, "x" },
            { "", 0, "x" }, { "\\", 0, "x" }, { "folder\\", 0, "" }, { ".. \\.. \\up.bin", 0, "x" }, { "a/.../b.bin", 0, "x" },
            { " ./c.bin", 0, "x" } });
        write_profile(sd + "/mods/profile.xml", "odd.iro");
        const std::string logp = sd + "/load.log";
        CHECK(load_logged(logp, sd + "/mods/profile.xml", cache) == 0);
        const std::string log = slurp(logp);
        CHECK(count_of(log, "[mods] odd.iro: ") == 1);
        CHECK(has(log, "[mods] odd.iro: 13 archive file(s) left out: a name that leaves the mod's folder or cannot be a file's "
                       "(the first: ..\\..\\game\\save\\save00.ff7)\n"));
        CHECK(ff7_mods_count() == 8);
        CHECK(prepare_plan().size() == 8);
        if (prepare) {
            ff7_mods_prepare_result r{};
            int rc = -1;
            prepare_logged(sd + "/prep.log", prep_opts(1ull << 30), r, &rc);
            CHECK(rc == 0 && r.planned == 8 && r.extracted == 8 && r.failed == 0);
            CHECK(exists(cache + "/odd.iro/.ff7r-prepared"));
        }
        CHECK(redirect("../../game/save/save00.ff7") == "<none>" && redirect("../../../outside.txt") == "<none>");
        CHECK(redirect("char/a.hrc") == "plain" && redirect("field/v1..2 beta.bin") == "dots");
        CHECK(redirect("with space/b c.bin") == "space" && redirect("music/fwd.ogg") == "forward");
        CHECK(redirect("field/lead.bin") == "leading" && redirect("..x/y...bin") == "more dots");
        CHECK(redirect("field/caf\xC3\xA9.bin") == "accent");
        CHECK(slurp(save) == "PLAYER SAVE" && !exists(sd + "/game/save/save01.ff7"));
        CHECK(!exists(dir + "/outside.txt"));
        CHECK(cache_files(cache).size() == (prepare ? 8u : 7u));             // (the one with a "." part is not asked for above)
    }
    // a folder mod whose mod.xml names a folder outside it: that folder is left out (one line); one that stays inside is not
    mkdir_p(sd + "/mods/secret");
    mkdir_p(sd + "/mods/fold/alt/field");
    mkdir_p(sd + "/mods/fold/base");
    { std::ofstream o(sd + "/mods/secret/s.bin"); o << "secret"; }
    { std::ofstream o(sd + "/mods/fold/alt/field/in.bin"); o << "inside"; }
    { std::ofstream o(sd + "/mods/fold/mod.xml"); o << "<ModInfo><Name>F</Name><ModFolder Folder=\"..\\secret\"/>"
        "<Conditional Folder=\"base\\..\\..\\secret\"/><ModFolder Folder=\"base\\..\\alt\"/></ModInfo>"; }
    write_profile(sd + "/mods/profile.xml", "fold");
    CHECK(load_logged(sd + "/fold.log", sd + "/mods/profile.xml", cache) == 0);
    const std::string log = slurp(sd + "/fold.log");
    CHECK(has(log, "[mods] fold: mod.xml's folder ..\\secret is outside the mod: left out\n"));
    CHECK(has(log, "[mods] fold: mod.xml's folder base\\..\\..\\secret is outside the mod: left out\n"));
    CHECK(count_of(log, " is outside the mod: left out") == 2);
    CHECK(redirect("s.bin") == "<none>" && redirect("field/in.bin") == "inside" && ff7_mods_count() == 1);
    fs::remove_all(sd);
    fs::remove(dir + "/outside.txt");
}

// ---- S1c Task 17: each mod cache folder's .ff7r-sizes, the LZMA heads' unpacked sizes kept per copy of the archive
// FNV-1a 64 (mods.cpp's Fnv), and a little-endian field of a sizes file
static uint64_t fnv64(const std::string &d, size_t from) {
    uint64_t h = 1469598103934665603ull;
    for (size_t i = from; i < d.size(); i++) h = (h ^ (uint8_t)d[i]) * 1099511628211ull;
    return h;
}
static uint64_t le_at(const std::string &d, size_t at, int n) {
    uint64_t v = 0;
    for (int i = 0; i < n && at + i < d.size(); i++) v |= (uint64_t)(uint8_t)d[at + i] << (8 * i);
    return v;
}
static void le_put(std::string &d, size_t at, uint64_t v, int n) { for (int i = 0; i < n; i++) d[at + i] = (char)(uint8_t)(v >> (8 * i)); }
static void spit(const std::string &p, const std::string &d) { std::ofstream(p, std::ios::binary).write(d.data(), (std::streamsize)d.size()); }

// The first plan of a fresh cache reads every LZMA head and writes each folder's .ff7r-sizes (a mod with no LZMA entry
// has none). The next plan of the same archives (every marker gone: the slow path) reads no head, and its picks, counts
// and markers are the first's. A sizes file that is missing, short, corrupt, of another version or count, made for
// another copy of the archive, or without one of the plan's entries is not used: the heads are read, one line names
// why, and the file is written again. The file is never an extracted file: not in the present count, the size limit's
// count or its eviction, never served; a changed stamp or a prune removes it with the folder.
static void test_prepare_sizes_file(const std::string &dir) {
    namespace fs = std::filesystem;
    const std::string cache = dir + "/prepare/modcache", prof = dir + "/profile_prepare.xml";
    const std::string hi = cache + "/prep_hi.iro", ti = cache + "/test.iro", lo = cache + "/prep_lo.iro";
    fs::remove_all(cache);
    CHECK(load_logged(dir + "/sizes1.log", prof, cache) == 0);
    ff7_mods_prepare_result r1{}, r{};
    int rc = -1;
    unsigned long long h0 = ff7_mods_test_prepare_heads();
    std::string log = prepare_logged(dir + "/sizes2.log", prep_opts(1ull << 40), r1, &rc);
    CHECK(rc == 0 && r1.extracted == 17 && r1.failed == 0 && ff7_mods_test_prepare_heads() - h0 == 2);
    for (const char *mod : { "prep_hi.iro", "test.iro" })
        CHECK(has(log, std::string("[mods] prepare: ") + mod + ": .ff7r-sizes not used (there is none yet): its 1 compressed "
                       "size(s) read from the archive\n"));
    CHECK(!has(log, "prep_lo.iro: .ff7r-sizes") && !has(log, "cannot write") && !has(log, "not written"));
    CHECK(has_re(log, R"(\[mods\] prepare: plan \d+ ms \(2 compressed size\(s\): 0 from \.ff7r-sizes, 2 read in 2 read\(s\) taking )"
                      R"(\d+ ms, \d+ folder\(s\) listed taking \d+ ms\), paused \d+ ms\n)"));
    CHECK(exists(hi + "/.ff7r-sizes") && exists(ti + "/.ff7r-sizes") && !exists(lo + "/.ff7r-sizes"));
    CHECK(!exists(hi + "/.ff7r-sizes.part") && !exists(ti + "/.ff7r-sizes.part"));
    const std::string hi_sizes = slurp(hi + "/.ff7r-sizes"), ti_sizes = slurp(ti + "/.ff7r-sizes");
    // the header: "ff7rsize", version 1, 1 entry, the stamp's hash, the body's hash; the body: the entry's offset and
    // the size its head holds (make_test_mods.py: b"hi lzma " * 50)
    CHECK(hi_sizes.size() == 44 && hi_sizes.compare(0, 8, "ff7rsize") == 0 && le_at(hi_sizes, 8, 4) == 1 && le_at(hi_sizes, 12, 4) == 1);
    CHECK(le_at(hi_sizes, 24, 8) == fnv64(hi_sizes, 32) && le_at(hi_sizes, 40, 4) == 400);
    if (hi_sizes.size() != 44 || ti_sizes.size() != 44) return;              // the rest edits these files
    {
        ff7mods::IroArchive a;
        CHECK(a.open(dir + "/prep_hi.iro"));
        const ff7mods::IroArchive::Entry *e = a.find("main\\kernel\\hi_lzma.bin");
        CHECK(e && le_at(hi_sizes, 32, 8) == e->offset);
    }
    const std::string marks[3] = { slurp(hi + "/.ff7r-prepared"), slurp(ti + "/.ff7r-prepared"), slurp(lo + "/.ff7r-prepared") };
    CHECK(!marks[0].empty() && !marks[1].empty() && !marks[2].empty());
    auto unmark = [&] { for (const std::string &f : { hi, ti, lo }) fs::remove(f + "/.ff7r-prepared"); };
    // the plan of the same archives again (the slow path): no head read, the first plan's picks, counts and markers
    // (each marker holds its picks' hash and the bytes they unpack to: the sizes used)
    auto replan = [&](const char *name) {
        unmark();
        h0 = ff7_mods_test_prepare_heads();
        const std::string lg = prepare_logged(dir + "/" + name, prep_opts(1ull << 40), r, &rc);
        CHECK(rc == 0 && r.failed == 0 && r.extracted == 0 && r.present == r1.extracted && r.planned == r1.planned &&
              r.over_budget == r1.over_budget && r.too_big == r1.too_big);
        CHECK(slurp(hi + "/.ff7r-prepared") == marks[0] && slurp(ti + "/.ff7r-prepared") == marks[1] &&
              slurp(lo + "/.ff7r-prepared") == marks[2]);
        return lg;
    };
    log = replan("sizes3.log");
    CHECK(ff7_mods_test_prepare_heads() == h0 && !has(log, ".ff7r-sizes not used"));
    CHECK(has_re(log, R"(\(2 compressed size\(s\): 2 from \.ff7r-sizes, 0 read in 0 read\(s\) taking 0 ms, \d+ folder\(s\) listed )"));
    CHECK(slurp(hi + "/.ff7r-sizes") == hi_sizes && slurp(ti + "/.ff7r-sizes") == ti_sizes);   // not written again
    // a bad sizes file: prep_hi's heads read again (test.iro's from its file), one line naming why, the file written anew
    struct Bad { const char *name; std::function<std::string(std::string)> make; std::string why; };
    const std::string count_why = "its entry count, 0, does not match its length, 44 bytes";
    const Bad bads[] = {
        { "missing", [](std::string) { return std::string(); }, "there is none yet" },
        { "header", [](std::string d) { return d.substr(0, 10); }, "it is short: 10 bytes, less than its 32-byte header" },
        { "short", [](std::string d) { return d.substr(0, 40); }, "it is short: 40 bytes, its 1 entries need 44" },
        { "magic", [](std::string d) { d[0] = 'X'; return d; }, "it is not a sizes file" },
        { "version", [](std::string d) { le_put(d, 8, 9, 4); return d; }, "it is format version 9, not 1" },
        { "count", [](std::string d) { le_put(d, 12, 0, 4); return d; }, count_why },
        { "checksum", [](std::string d) { d[40] ^= 1; return d; }, "its checksum does not match" },
        { "stamp", [&](std::string) { return ti_sizes; }, "it was made for another copy of the archive: its stamp hash differs" },
    };
    for (const Bad &b : bads) {
        const std::string bad = b.make(hi_sizes);
        if (std::string(b.name) == "missing") fs::remove(hi + "/.ff7r-sizes");
        else spit(hi + "/.ff7r-sizes", bad);
        log = replan((std::string("sizes_bad_") + b.name + ".log").c_str());
        CHECK(ff7_mods_test_prepare_heads() - h0 == 1);
        const std::string line = "[mods] prepare: prep_hi.iro: .ff7r-sizes not used (" + b.why + "): its 1 compressed size(s) read "
                                 "from the archive\n";
        if (!has(log, line)) std::printf("  %s: no line \"%s\"\n", b.name, line.c_str());
        CHECK(has(log, line) && count_of(log, ".ff7r-sizes not used") == 1);
        CHECK(has(log, "(2 compressed size(s): 1 from .ff7r-sizes, 1 read in 1 read(s) taking "));
        CHECK(slurp(hi + "/.ff7r-sizes") == hi_sizes);                       // written again, whole
    }
    // a sizes file of this copy without one of the plan's entries (another plan's): read, and kept with the new one
    {
        std::string other = hi_sizes;
        le_put(other, 32, le_at(hi_sizes, 32, 8) + 1, 8);                    // an offset the plan does not have
        le_put(other, 40, 7, 4);
        le_put(other, 24, fnv64(other, 32), 8);
        spit(hi + "/.ff7r-sizes", other);
        log = replan("sizes_other.log");
        CHECK(ff7_mods_test_prepare_heads() - h0 == 1);
        CHECK(has(log, "[mods] prepare: prep_hi.iro: .ff7r-sizes not used (it has no size for 1 of the plan's 1 compressed "
                       "entries): its 1 compressed size(s) read from the archive\n"));
        const std::string both = slurp(hi + "/.ff7r-sizes");
        CHECK(both.size() == 56 && le_at(both, 12, 4) == 2 && le_at(both, 24, 8) == fnv64(both, 32));
        CHECK(le_at(both, 32, 8) == le_at(hi_sizes, 32, 8) && le_at(both, 40, 4) == 400);   // in offset order
        CHECK(le_at(both, 44, 8) == le_at(hi_sizes, 32, 8) + 1 && le_at(both, 52, 4) == 7);
        log = replan("sizes_other2.log");                                    // and used from then on
        CHECK(ff7_mods_test_prepare_heads() == h0 && !has(log, ".ff7r-sizes not used"));
        spit(hi + "/.ff7r-sizes", hi_sizes);
    }
    // never an extracted file: the present count above (17, not 19); the size limit's count; its eviction
    {
        uint64_t files_bytes = 0;
        for (const std::string &p : cache_files(cache)) files_bytes += (uint64_t)fs::file_size(p);
        setenv_("FF7_MODCACHE_GUARD_S", "0");
        setenv_("FF7_MODCACHE_LIMIT_BYTES", "1000000000");
        CHECK(load_logged(dir + "/sizes_limit1.log", prof, cache) == 0);
        CHECK(ff7_mods_cache_bytes() == files_bytes);
        setenv_("FF7_MODCACHE_LIMIT_BYTES", "1");                            // over it: the load's scan evicts every file
        const std::string lg = caught(dir + "/sizes_limit2.log", [&] { CHECK(ff7_mods_load(prof.c_str(), cache.c_str()) == 0); });
        CHECK(has(lg, "[mods] mod cache over its 0 MB limit: 17 file(s) used longest ago deleted ") && cache_files(cache).empty());
        CHECK(slurp(hi + "/.ff7r-sizes") == hi_sizes && slurp(ti + "/.ff7r-sizes") == ti_sizes);
        setenv_("FF7_MODCACHE_LIMIT_BYTES", "");
        setenv_("FF7_MODCACHE_GUARD_S", "");
    }
    // a prune (the mod gone from the profile) removes its folder, the sizes file with it
    {
        const std::string two = dir + "/profile_prepare_no_hi.xml";
        std::ofstream(two) << "<Profile Language=\"en\">\n  <Mod Path=\"test.iro\"/>\n  <Mod Path=\"prep_lo.iro\"/>\n</Profile>\n";
        CHECK(load_logged(dir + "/sizes_prune.log", two, cache) == 0);
        CHECK(!exists(hi) && exists(ti + "/.ff7r-sizes"));
    }
    // an archive's own .ff7r-sizes at its root is never served (the cache folder's own name)
    {
        const std::string sd = dir + "/sizesname";
        fs::remove_all(sd);
        mkdir_p(sd + "/mods");
        write_iro(sd + "/mods/names.iro", { { ".ff7r-sizes", 0, "an archive's" }, { ".FF7R-Sizes.part", 0, "also" },
                                            { "f\\a.bin", 0, "a file" } });
        write_profile(sd + "/mods/profile.xml", "names.iro");
        const std::string lg = caught(sd + "/load.log", [&] { CHECK(ff7_mods_load((sd + "/mods/profile.xml").c_str(), (sd + "/modcache").c_str()) == 0); });
        CHECK(has(lg, "[mods] names.iro: archive entry .ff7r-sizes skipped (a name the mod cache keeps for itself)\n"));
        CHECK(has(lg, "[mods] names.iro: archive entry .FF7R-Sizes.part skipped (a name the mod cache keeps for itself)\n"));
        CHECK(redirect(".ff7r-sizes") == "<none>" && redirect("data/.ff7r-sizes") == "<none>" && redirect("f/a.bin") == "a file");
        fs::remove_all(sd);
    }
}

// A changed archive (its stamp) empties its folder, .ff7r-sizes with it: the next plan reads the heads and writes the
// file for the new copy (another stamp hash, the same sizes).
static void test_prepare_sizes_stamp_changed(const std::string &dir) {
    namespace fs = std::filesystem;
    const StampFixture f(dir);
    fs::remove_all(f.cache);
    int rc = -1;
    std::string log = f.load("sizes_stamp1.log", &rc);
    CHECK(rc == 0);
    ff7_mods_prepare_result r{};
    log = prepare_logged(f.sd + "/sizes_stamp2.log", prep_opts(1ull << 30), r, &rc);
    CHECK(rc == 0 && r.failed == 0 && has(log, "[mods] prepare: cached.iro: .ff7r-sizes not used (there is none yet): "));
    const std::string first = slurp(f.folder + "/.ff7r-sizes");
    CHECK(first.size() >= 44 && first.compare(0, 8, "ff7rsize") == 0);
    const auto t = fs::last_write_time(f.arch);
    fs::last_write_time(f.arch, t + std::chrono::hours(1));                  // another copy of the archive
    log = f.load("sizes_stamp3.log", &rc);
    CHECK(rc == 0 && has(log, "not trusted"));
    const unsigned long long h0 = ff7_mods_test_prepare_heads();
    log = prepare_logged(f.sd + "/sizes_stamp4.log", prep_opts(1ull << 30), r, &rc);
    CHECK(rc == 0 && r.wiped == 1 && r.failed == 0 && ff7_mods_test_prepare_heads() > h0);
    CHECK(has(log, "[mods] prepare: cached.iro: .ff7r-sizes not used (there is none yet): "));
    CHECK(log.find(" emptied (") < log.find(".ff7r-sizes not used"));
    const std::string second = slurp(f.folder + "/.ff7r-sizes");
    CHECK(second.size() == first.size() && le_at(second, 16, 8) != le_at(first, 16, 8));   // the new copy's stamp
    if (second.size() == first.size() && first.size() >= 44) CHECK(second.compare(24, std::string::npos, first, 24) == 0);   // the same sizes
    fs::last_write_time(f.arch, t);
    fs::remove_all(f.cache);
    ff7_pathindex_init(0, nullptr, nullptr);
}
#endif

// Fake game memory for the run-time conditions (g_mem and poke16 are above, with the Prepare tests, off Windows).
#if defined(_WIN32)
static std::map<uint32_t, uint8_t> g_mem;
#endif
static bool fake_read(uint32_t va, void *out, size_t n) {
    for (size_t i = 0; i < n; i++) { auto it = g_mem.find(va + (uint32_t)i); static_cast<uint8_t *>(out)[i] = it == g_mem.end() ? 0 : it->second; }
    return true;
}
#if defined(_WIN32)
static void poke16(uint32_t va, uint16_t v) { g_mem[va] = v & 0xFF; g_mem[va + 1] = v >> 8; }
#endif

#if !defined(_WIN32)
// ---- 0.2.2: stored entries read from their archives in place (iro_device.hpp; on the consoles, here turned on)
#include <fcntl.h>
struct DeviceOn { DeviceOn() { ff7mods::iro_device_test(true); } ~DeviceOn() { ff7mods::iro_device_test(false); setenv_("FF7_MODS_DIRECT", ""); } };
// the path a redirect gives, and what it opens (a device path through the device)
static std::string where(const char *rel, unsigned nth = 0, bool write = false) {
    char buf[1024];
    const char *r = write ? ff7_mods_redirect_own(rel, nullptr, 1, buf, sizeof buf) : nth ? ff7_mods_redirect_nth(rel, nth, buf, sizeof buf)
                                                                                : ff7_mods_redirect(rel, buf, sizeof buf);
    return r ? r : "<none>";
}
static std::string bytes_at(const std::string &path) {
    if (path.rfind("iro:/", 0) != 0) return exists(path) ? slurp(path) : "<no file>";
    int err = 0;
    ff7mods::IroFile *f = ff7mods::iro_file_open(path.c_str(), O_RDONLY, &err);
    if (!f) return "<no entry>";
    std::string d;
    char b[1000];
    for (ssize_t n; (n = ff7mods::iro_file_read(f, b, sizeof b, &err)) > 0;) d.append(b, (size_t)n);
    ff7mods::iro_file_close(f);
    return d;
}
static std::string source_of(const char *rel) {
    char b[600];
    return ff7_mods_source(rel, b, sizeof b) == 1 ? b : "<none>";
}
static std::string path_now(const std::string &old) {
    char b[1024];
    const char *r = ff7_mods_path_now(old.c_str(), b, sizeof b);
    return r ? r : "<none>";
}
static const std::string kAbcLzs("\x07" "ABC\xEE\xF3", 6);   // unpacks to ABCABCABC

// direct/: top.iro (stored, one LZS entry, names the game writes), low.iro (all stored), packed.iro (all compressed)
struct DirectFixture {
    std::string sd, prof, cache, top, low;
    explicit DirectFixture(const std::string &dir)
        : sd(dir + "/direct"), prof(sd + "/mods/profile.xml"), cache(sd + "/modcache"), top(cache + "/top.iro"), low(cache + "/low.iro") {
        std::filesystem::remove_all(sd);
        mkdir_p(sd + "/mods");
        write_iro(sd + "/mods/Top.iro", { { "Field\\A.bin", 0, "stored a" }, { "field\\z.bin", 1, kAbcLzs }, { "save\\save05.ff7", 0, "a save" },
            { "save00.ff7", 0, "a save at the root" }, { "ff7input.cfg", 0, "settings" }, { "notes.bin", 0, "notes" }, { "\\field\\lead.bin", 0, "leading" },
            { "flevel.lgp\\md1_1.chunk.3", 0, "top list" }, { "music\\m.ogg", 0, "music" }, { ".ff7r-stamp", 0, "not a stamp" } });
        write_iro(sd + "/mods/low.iro", { { "field\\a.bin", 0, "below a" }, { "flevel.lgp\\md1_1.chunk.3", 0, "low list" }, { "field\\low.bin", 0, "low" } });
        write_iro(sd + "/mods/packed.iro", { { "battle\\p.bin", 1, kAbcLzs } });
        profile({ "Top.iro", "low.iro", "packed.iro" });
    }
    void profile(const std::vector<const char *> &mods) const {
        std::ofstream o(prof);
        o << "<Profile Language=\"en\">";
        for (const char *m : mods) o << "<Mod Path=\"" << m << "\"/>";
        o << "</Profile>";
    }
    std::string load(const char *log = "load.log") const {
        CHECK(load_logged(sd + "/" + log, prof, cache) == 0);
        return slurp(sd + "/" + log);
    }
};

// A stored entry's redirect is its path on the device, in the archive's spelling, and nothing is written; a compressed one is
// extracted; what the game may write is a file.
static void test_direct_redirect(const std::string &dir) {
    const DeviceOn on;
    const DirectFixture f(dir);
    const std::string log = f.load();
    CHECK(has_re(log, "\\[mods\\] read in place: 2 of 3 archive\\(s\\), 7 file\\(s\\) in them \\(FF7_MODS_DIRECT=1, the default\\), [0-9]+ ms\n"));
    CHECK(count_of(log, "not read in place") == 2);
    // the names it refuses, not the files that are copies on purpose (saves, settings, markers) nor the compressed one
    CHECK(has(log, "[mods] Top.iro: 1 stored file(s) not read in place (a name the device does not take, or past the archive's end; the first: "
                   "\\field\\lead.bin): unpacked into the mod cache\n"));
    CHECK(has(log, "[mods] packed.iro: not read in place (all its files are compressed): its files are unpacked into the mod cache\n"));
    for (const char *rel : { "data/field/a.bin", "DATA/FIELD/A.BIN", "direct/field/a.bin", "field/a.bin" }) CHECK(where(rel) == "iro:/top.iro/Field/A.bin");
    ff7_mods_in_place_use u0, u1;
    ff7_mods_in_place_stats(&u0);
    CHECK(bytes_at(where("field/a.bin")) == "stored a");
    ff7_mods_in_place_stats(&u1);
    CHECK(u1.opens == u0.opens + 1 && u1.reads == u0.reads + 1 && u1.bytes == u0.bytes + 8 && u1.ns >= u0.ns);
    CHECK(bytes_at(where("music/m.ogg")) == "music" && where("field/low.bin") == "iro:/low.iro/field/low.bin");
    CHECK(cache_files(f.cache).empty());
    // the same choice as ff7_mods_source, and the next mod's copy (#122)
    CHECK(source_of("field/a.bin") == "0a:Field\\A.bin");
    CHECK(where("field/a.bin") != "<none>" && ff7_mods_served_hash() == ff7_paths_hash("0a:Field\\A.bin", 0));
    CHECK(where("direct/flevel.lgp/md1_1.chunk.3") == "iro:/top.iro/flevel.lgp/md1_1.chunk.3");
    CHECK(where("direct/flevel.lgp/md1_1.chunk.3", 1) == "iro:/low.iro/flevel.lgp/md1_1.chunk.3" && ff7_mods_served_hash() == ff7_paths_hash("1a:flevel.lgp\\md1_1.chunk.3", 0));
    CHECK(where("direct/flevel.lgp/md1_1.chunk.3", 2) == "<none>" && where("field/none.bin") == "<none>");
    CHECK(cache_files(f.cache).empty());
    // files: compressed, below save/ (its own name, or asked for there), the game's own kinds, a name the device refuses
    CHECK(where("field/z.bin") == f.top + "/field/z.bin" && bytes_at(f.top + "/field/z.bin") == "ABCABCABC");
    CHECK(where("battle/p.bin") == f.cache + "/packed.iro/battle/p.bin");
    CHECK(where("save/save05.ff7") == f.top + "/save/save05.ff7" && bytes_at(f.top + "/save/save05.ff7") == "a save");
    CHECK(where("save/save00.ff7") == f.top + "/save00.ff7" && where("ff7input.cfg") == f.top + "/ff7input.cfg");
    CHECK(where("field/lead.bin") == f.top + "/field/lead.bin");
    CHECK(cache_files(f.cache).size() == 6);
    CHECK(where("notes.bin") == "iro:/top.iro/notes.bin");
    CHECK(where("save/notes.bin") == f.top + "/notes.bin" && where("notes.bin") == f.top + "/notes.bin");   // one file, one path
}

// An open for writing gets the copy, and so does every open after it: the game reads back what it wrote. A copy that was deleted is
// made anew. (The game's own DeleteFileA and MoveFileA on such a file: tests/headless/test_savestate_files.cpp.)
static void test_direct_write(const std::string &dir) {
    const DeviceOn on;
    const DirectFixture f(dir);
    f.load();
    const std::string copy = f.top + "/Field/A.bin";
    CHECK(where("field/a.bin") == "iro:/top.iro/Field/A.bin");
    CHECK(where("field/a.bin", 0, true) == copy && slurp(copy) == "stored a");
    CHECK(ff7_mods_served_hash() == ff7_paths_hash("0a:Field\\A.bin", 0));
    spit(copy, "written");
    CHECK(where("field/a.bin") == copy && bytes_at(where("data/field/a.bin")) == "written");
    CHECK(ff7_mods_copy_unused(copy.c_str()) == 0 && path_now(copy) == copy);
    CHECK(where("field/a.bin", 1) == "iro:/low.iro/field/a.bin");                // the mod below: as it was
    std::filesystem::remove(copy);                                             // gone: the mod's file again, as before
    CHECK(where("field/a.bin") == copy && slurp(copy) == "stored a");
    CHECK(where("field/none.bin", 0, true) == "<none>");
}

// A copy that cannot be made (a full card; here something in its way): that open for writing gets nothing, as before, and
// reads go on from the device. What is asked for below save/ never comes from it.
static void test_direct_write_fails(const std::string &dir) {
    const DeviceOn on;
    const DirectFixture f(dir);
    f.load();
    const std::string copy = f.top + "/Field/A.bin", dev = "iro:/top.iro/Field/A.bin";
    spit(f.top + "/Field", "in the way");
    CHECK(where("field/a.bin", 0, true) == "<none>");
    CHECK(where("field/a.bin") == dev && bytes_at(where("field/a.bin")) == "stored a");
    CHECK(where("field/a.bin", 0, true) == "<none>" && where("field/a.bin") == dev);
    std::filesystem::remove(f.top + "/Field");
    CHECK(where("field/a.bin", 0, true) == copy && where("field/a.bin") == copy && ff7_mods_copy_unused(copy.c_str()) == 0);
    mkdir_p(f.top + "/notes.bin.part/x");
    CHECK(where("save/notes.bin") == "<none>" && where("save/notes.bin") == "<none>");
    CHECK(where("notes.bin") == "iro:/top.iro/notes.bin" && where("save/notes.bin") == "<none>");
    std::filesystem::remove_all(f.top + "/notes.bin.part");
    CHECK(where("save/notes.bin") == f.top + "/notes.bin" && where("notes.bin") == f.top + "/notes.bin");
    // with a size limit the copy just made is counted, and stays the one in use
    std::filesystem::remove_all(f.cache);
    setenv_("FF7_MODCACHE_GUARD_S", "0");
    setenv_("FF7_MODCACHE_LIMIT_BYTES", "4");                                  // under its 8 bytes: an eviction runs inside the open
    f.load();
    CHECK(where("field/a.bin", 0, true) == copy && exists(copy) && ff7_mods_copy_unused(copy.c_str()) == 0 && where("field/a.bin") == copy);
    setenv_("FF7_MODCACHE_LIMIT_BYTES", "");
    setenv_("FF7_MODCACHE_GUARD_S", "");
}

// An archive cut short: the files past its end are refused too, counted in the one line; one with only files the game
// writes says so.
static void test_direct_refused(const std::string &dir) {
    const DeviceOn on;
    const DirectFixture f(dir);
    write_iro(f.sd + "/mods/low.iro", { { "ok.bin", 0, "fine" }, { "cut.bin", 0, "gone", 1u << 30 }, { "\\a.bin", 0, "a" }, { "..\\up.bin", 0, "left out" },
                                        { "twice.bin", 0, "stored" }, { "twice.bin", 1, kAbcLzs }, { "x\\Save\\s.bin", 0, "save" } });
    write_iro(f.sd + "/mods/packed.iro", { { "save00.ff7", 0, "a save" }, { "p.bin", 1, kAbcLzs } });
    const std::string log = f.load();
    CHECK(has(log, "[mods] low.iro: 2 stored file(s) not read in place (a name the device does not take, or past the archive's end; the first: "
                   "cut.bin): unpacked into the mod cache\n"));
    CHECK(has(log, "[mods] packed.iro: not read in place (its stored files are only ones the game writes): its files are unpacked into the mod cache\n"));
    CHECK(count_of(log, "not read in place") == 3 && has(log, "read in place: 2 of 3 archive(s)"));
}

// The knob, and an archive the device cannot have: extracted as before, one line.
static void test_direct_off(const std::string &dir) {
    {
        const DirectFixture f(dir);
        const std::string log = f.load();                                       // the PC and the Mac
        CHECK(has(log, "[mods] read in place: 0 of 3 archive(s) (there is no iro: device here): their files are unpacked into the mod cache\n"));
        CHECK(where("field/a.bin") == f.top + "/Field/A.bin" && ff7_mods_copy_unused((f.top + "/Field/A.bin").c_str()) == 0);
        CHECK(path_now(f.top + "/Field/A.bin") == f.top + "/Field/A.bin" && path_now("iro:/top.iro/Field/A.bin") == f.top + "/Field/A.bin");
    }
    const DeviceOn on;
    for (const char *v : { "0", "1", "maybe" }) {
        const DirectFixture f(dir);
        setenv_("FF7_MODS_DIRECT", v);
        const std::string log = f.load();
        const bool off = *v == '0';
        CHECK(has(log, off ? "[mods] read in place: 0 of 3 archive(s) (FF7_MODS_DIRECT=0): their files are unpacked into the mod cache\n"
                           : *v == '1' ? "(FF7_MODS_DIRECT=1), " : "(FF7_MODS_DIRECT=1, the default), "));
        CHECK(has(log, "[mods] FF7_MODS_DIRECT=maybe is not 0 or 1: 1, the default\n") == (*v == 'm'));
        CHECK(where("field/a.bin") == (off ? f.top + "/Field/A.bin" : "iro:/top.iro/Field/A.bin"));
        if (off) CHECK(bytes_at(where("field/a.bin")) == "stored a" && !has(log, "not read in place"));
    }
    setenv_("FF7_MODS_DIRECT", "");
    const DirectFixture f(dir);
    f.profile({ "low.iro", "../other/low.iro" });                              // two archives of one name: both served, each its own
    mkdir_p(f.sd + "/other");
    write_iro(f.sd + "/other/low.iro", { { "field\\a.bin", 0, "the other" }, { "field\\only.bin", 0, "only here" } });
    const std::string log = f.load();
    CHECK(has(log, "read in place: 2 of 2 archive(s), 5 file(s) in them"));
    CHECK(bytes_at(where("field/a.bin")) == "below a" && bytes_at(where("field/a.bin", 1)) == "the other" && bytes_at(where("field/only.bin")) == "only here");
    // the first archive cannot be opened a second time: its files are copies, the other's are not
    static int opens;
    opens = 0;
    ff7mods::iro_device_test(true, [](uint64_t, void *buf, size_t) { return !buf && opens++ == 0 ? 5 : 0; });
    const std::string log2 = f.load();
    CHECK(count_of(log2, "[mods] low.iro: not read in place (it cannot be opened a second time, or its folder's name is taken): its files are unpacked into the mod cache\n") == 1);
    CHECK(has(log2, "read in place: 1 of 2 archive(s), 2 file(s) in them") && count_of(log2, "not read in place") == 1);
    CHECK(where("field/a.bin") == f.low + "/field/a.bin" && bytes_at(where("field/a.bin")) == "below a" && bytes_at(where("field/a.bin", 1)) == "the other");
}

// The size limit neither counts nor deletes what is read in place; Prepare plans only what is not, says so, and for a set
// with only stored entries does nothing.
static void test_direct_limit_and_prepare(const std::string &dir) {
    const DeviceOn on;
    const DirectFixture f(dir);
    setenv_("FF7_MODCACHE_GUARD_S", "0");
    setenv_("FF7_MODCACHE_LIMIT_BYTES", "12");
    f.load();
    for (int i = 0; i < 3; i++) for (const char *rel : { "field/a.bin", "music/m.ogg", "field/low.bin" }) CHECK(where(rel).rfind("iro:/", 0) == 0);
    CHECK(ff7_mods_cache_bytes() == 0);
    CHECK(bytes_at(where("field/z.bin")) == "ABCABCABC" && ff7_mods_cache_bytes() == 9);
    for (const char *rel : { "field/a.bin", "music/m.ogg", "field/low.bin" }) CHECK(where(rel).rfind("iro:/", 0) == 0);
    CHECK(ff7_mods_cache_bytes() == 9 && exists(f.top + "/field/z.bin"));
    setenv_("FF7_MODCACHE_LIMIT_BYTES", "");
    setenv_("FF7_MODCACHE_GUARD_S", "");

    std::filesystem::remove_all(f.cache);
    f.load();
    std::set<std::string> plan;
    for (const PlanRow &r : prepare_plan()) plan.insert(r.entry);
    CHECK(plan == (std::set<std::string>{ "field\\z.bin", "save\\save05.ff7", "save00.ff7", "ff7input.cfg", "\\field\\lead.bin", "battle\\p.bin" }));
    ff7_mods_prepare_result r{};
    int rc = -1;
    std::string log = prepare_logged(f.sd + "/prep1.log", prep_opts(1ull << 30), r, &rc);
    CHECK(rc == 0 && r.planned == 6 && r.extracted == 6 && r.failed == 0 && r.in_place == 6);
    CHECK(has(log, "[mods] prepare: 3 mod(s), 6 files planned (6 more read in place), 0 present, 6 extracted ("));
    CHECK(cache_files(f.cache).size() == 6 && !exists(f.low + "/.ff7r-prepared"));
    log = prepare_logged(f.sd + "/prep2.log", prep_opts(1ull << 30), r, &rc);
    CHECK(rc == 0 && r.extracted == 0 && r.present == 6 && r.in_place == 6);
    CHECK(has(log, "6 files planned (6 more read in place), 6 present, 0 extracted (0.0 MB)") && has(log, "unchanged since the last run"));

    f.profile({ "low.iro" });                                                  // only stored entries
    std::filesystem::remove_all(f.cache);
    f.load();
    const unsigned long long l0 = ff7_mods_test_prepare_listings(), h0 = ff7_mods_test_prepare_heads();
    log = prepare_logged(f.sd + "/prep3.log", prep_opts(1ull << 30), r, &rc);
    CHECK(rc == 0 && r.mods == 1 && r.planned == 0 && r.extracted == 0 && r.in_place == 3 && !r.wiped);
    CHECK(has(log, "[mods] prepare: 1 mod(s), 0 files planned (3 more read in place), 0 present, 0 extracted (0.0 MB)"));
    CHECK(has(log, ", nothing to unpack: no size read, no folder listed\n") && !has(log, "unchanged since"));   // (no run before this one)
    CHECK(ff7_mods_test_prepare_listings() == l0 && ff7_mods_test_prepare_heads() == h0 && ff7_mods_test_prepare_plan_paced() == 0);
    CHECK(cache_files(f.cache).empty() && !exists(f.low + "/.ff7r-prepared"));
}

// A cache the version before prepared in full: the next Prepare extracts nothing, reads no size again and deletes nothing.
// And back: that version (here the knob off) finds what is there and extracts only what is not.
static void test_direct_update_and_back(const std::string &dir) {
    const DeviceOn on;
    const DirectFixture f(dir);
    std::filesystem::copy_file(dir + "/test.iro", f.sd + "/mods/test.iro");     // it has an LZMA entry
    f.profile({ "Top.iro", "low.iro", "test.iro" });
    ff7_mods_prepare_result r{};
    int rc = -1;
    auto run = [&](const char *direct, const char *log) {
        setenv_("FF7_MODS_DIRECT", direct);
        f.load();
        return prepare_logged(f.sd + "/" + log, prep_opts(1ull << 30), r, &rc);
    };
    run("0", "old.log");
    const unsigned all = r.planned;
    CHECK(rc == 0 && all > 10 && r.extracted == all && r.in_place == 0);
    const std::set<std::string> old = cache_files(f.cache);
    CHECK(old.size() == all);
    const unsigned long long h0 = ff7_mods_test_prepare_heads();
    run("1", "new.log");
    CHECK(rc == 0 && r.extracted == 0 && r.present == r.planned && r.planned > 0 && r.planned + r.in_place == all && r.wiped == 0);
    CHECK(ff7_mods_test_prepare_heads() == h0 && cache_files(f.cache) == old);
    CHECK(has(run("1", "new2.log"), "unchanged since the last run"));
    // which copies no open uses any more: exactly those Prepare did not count
    unsigned unused = 0;
    for (const std::string &p : old) unused += ff7_mods_copy_unused(p.c_str()) != 0;
    CHECK(unused == r.in_place);
    CHECK(ff7_mods_copy_unused((f.top + "/Field/A.bin").c_str()) == 1 && ff7_mods_copy_unused((f.top + "/FIELD/a.BIN").c_str()) == 1);
    CHECK(ff7_mods_copy_unused((f.top + "/save/save05.ff7").c_str()) == 0 && ff7_mods_copy_unused((f.top + "/save00.ff7").c_str()) == 0);
    CHECK(ff7_mods_copy_unused((f.top + "/ff7input.cfg").c_str()) == 0 && ff7_mods_copy_unused((f.top + "/field/z.bin").c_str()) == 0);
    CHECK(ff7_mods_copy_unused((f.top + "/.ff7r-stamp").c_str()) == 0 && ff7_mods_copy_unused((f.top + "/field/lead.bin").c_str()) == 0);
    for (const char *no : { "", "field/a.bin", "/field/a.bin", "/top.iro", "/top.iro/", "/top.iro/none.bin", "/gone.iro/field/a.bin", "/top.iro/../low.iro/field/a.bin" })
        CHECK(ff7_mods_copy_unused((f.cache + no).c_str()) == 0);
    for (const std::string &p : old) if (ff7_mods_copy_unused(p.c_str())) std::filesystem::remove(p);
    for (const char *m : { "/top.iro", "/low.iro", "/test.iro" }) std::filesystem::remove(f.cache + m + "/.ff7r-prepared");   // (mods.h: with them)
    const std::string back = run("0", "back.log");
    CHECK(rc == 0 && r.extracted == unused && r.present == all - unused && r.in_place == 0 && cache_files(f.cache) == old);
    CHECK(bytes_at(where("field/a.bin")) == "stored a");
}

// A path an earlier run gave for an entry (a save state's open file) -> what opens it now
static void test_direct_path_now(const std::string &dir) {
    const DeviceOn on;
    const DirectFixture f(dir);
    f.load();
    CHECK(path_now(f.top + "/Field/A.bin") == "iro:/top.iro/Field/A.bin");       // its copy is not there: the device has it
    CHECK(path_now(f.top + "/field/a.bin") == "iro:/top.iro/Field/A.bin");       // any case, one name
    CHECK(path_now("iro:/top.iro/Field/A.bin") == "iro:/top.iro/Field/A.bin");
    CHECK(path_now(f.top + "/field/z.bin") == f.top + "/field/z.bin" && bytes_at(f.top + "/field/z.bin") == "ABCABCABC");   // extracted
    CHECK(path_now(f.top + "/save00.ff7") == f.top + "/save00.ff7");
    for (const std::string &no : { std::string(), f.cache, f.cache + "/", f.top, f.top + "/none.bin", f.top + "/.ff7r-stamp", f.cache + "/gone.iro/a.bin",
                                   f.top + "/../low.iro/field/a.bin", f.sd + "/mods/Top.iro", std::string("iro:/top.iro"), std::string("iro:/gone.iro/a"),
                                   std::string("data/field/a.bin") })
        CHECK(path_now(no) == "<none>");
    char tiny[8];
    CHECK(!ff7_mods_path_now((f.top + "/Field/A.bin").c_str(), tiny, sizeof tiny));
    CHECK(ff7_mods_load(nullptr, nullptr) == 0);                               // unloaded: nothing, and the device lets the archives go
    CHECK(path_now(f.top + "/Field/A.bin") == "<none>" && bytes_at("iro:/top.iro/Field/A.bin") == "<no entry>");
}

// The archive replaced between two loads: the new bytes. The launcher's own cache: files, as its callers keep the paths
// over later loads. The path index lists no folder for what is read in place.
static void test_direct_loads(const std::string &dir) {
    const DeviceOn on;
    const DirectFixture f(dir);
    ff7_pathindex_init(1, (f.sd + "/game").c_str(), &kCountingFs);
    mkdir_p(f.low + "/field");
    f.load();
    CHECK(ff7_mods_load(nullptr, nullptr) == 0);
    ff7_pathindex_init(1, (f.sd + "/game").c_str(), &kCountingFs);
    std::string log = f.load();
    CHECK(has(log, "[mods] cache index: 2 folders, "));                        // top.iro (its field/ is not there) and packed.iro; not low.iro
    ff7_pathindex_init(0, nullptr, nullptr);
    CHECK(bytes_at(where("field/low.bin")) == "low");
    write_iro(f.sd + "/mods/low.iro", { { "pad", 0, std::string(100, 'p') }, { "field\\low.bin", 0, "another" } });
    f.load();
    CHECK(where("field/low.bin") == "iro:/low.iro/field/low.bin" && bytes_at(where("field/low.bin")) == "another");
    const std::string menu = f.sd + "/cache/modfiles";
    log = caught(f.sd + "/menu.log", [&] { CHECK(ff7_mods_load(f.prof.c_str(), menu.c_str()) == 0); });
    CHECK(where("field/low.bin") == menu + "/low.iro/field/low.bin" && !has(log, "read in place"));
}
// Such an open is in the log, as it makes the next Play look through the cache folders again: a line per file, whether its copy can be
// made or not, and no more than 20 of them and a last one.
static void test_direct_write_said(const std::string &dir) {
    const DeviceOn on;
    const DirectFixture f(dir);
    std::vector<IroEntry> es;
    for (int i = 0; i < 30; i++) es.push_back({ "many\\f" + std::to_string(i) + ".bin", 0, "x" });
    write_iro(f.sd + "/mods/low.iro", es);
    const std::string line = " may be written by the game (opened for writing, or below save/): a copy is unpacked, and the next Play looks "
                             "through the mod cache's folders again\n", more = "[mods] more files read in place may be written by the game: not named\n";
    for (int run = 0; run < 2; run++) {                                        // each load anew
        std::filesystem::remove_all(f.cache);
        f.load();
        mkdir_p(f.top + "/notes.bin.part/x");                                  // this one's copy cannot be made
        std::string log = caught(f.sd + "/said.log", [&] {
            for (int i = 0; i < 3; i++) { where("field/a.bin"); where("field/a.bin", 0, true); where("notes.bin", 0, true); }
            where("save/save00.ff7", 0, true);                                 // always copies: nothing to say
            where("field/z.bin", 0, true);
        });
        CHECK(has(log, "[mods] Top.iro: Field\\A.bin" + line) && has(log, "[mods] Top.iro: notes.bin" + line) && count_of(log, line) == 2);
        log = caught(f.sd + "/said.log", [&] {
            for (int k = 0; k < 2; k++) for (int i = 0; i < 30; i++) CHECK(where(("many/f" + std::to_string(i) + ".bin").c_str(), 0, true) != "<none>");
        });
        CHECK(count_of(log, line) == 18 && has(log, "[mods] low.iro: many\\f17.bin" + line) && count_of(log, more) == 1);
    }
}

// The launcher's list of cleared folders (FF7_MODS_CACHE_CLEARED) goes before a copy that may be unused later can be made
// again, and stays otherwise, the load's prune included. And which folders it is told of.
static void test_direct_cleared(const std::string &dir) {
    const DeviceOn on;
    const DirectFixture f(dir);
    const std::string list = f.cache + "/" FF7_MODS_CACHE_CLEARED;
    auto load = [&](const char *knob) {
        mkdir_p(f.cache);
        spit(list, "a list");
        setenv_("FF7_MODS_DIRECT", knob);
        CHECK(ff7_mods_direct() == (*knob != '0'));
        f.load();
        return exists(list);
    };
    auto folders = [] {
        std::string s;
        ff7_mods_in_place_folders([](const char *folder, int trusted, unsigned files, void *c) {
            *static_cast<std::string *>(c) += std::string(folder) + (trusted ? " t " : " - ") + std::to_string(files) + "\n";
        }, &s);
        return s;
    };
    mkdir_p(f.cache + "/packed.iro");                                          // without a stamp: not trusted
    CHECK(load("1") && folders() == "top.iro t 4\nlow.iro t 3\npacked.iro - 0\n");
    CHECK(where("field/a.bin").rfind("iro:/", 0) == 0 && where("field/z.bin") == f.top + "/field/z.bin" && where("save/save00.ff7") == f.top + "/save00.ff7");
    CHECK(exists(list));                                                       // copies that are always in use
    mkdir_p(f.top + "/notes.bin.part/x");
    CHECK(where("notes.bin", 0, true) == "<none>" && !exists(list));           // before the copy, whether it can be made or not
    std::filesystem::remove_all(f.top + "/notes.bin.part");
    CHECK(load("1") && where("save/notes.bin") == f.top + "/notes.bin" && !exists(list));
    CHECK(!load("0") && folders().empty());
    CHECK(load("1"));
    ff7mods::iro_device_test(false);                                           // no device: as the knob
    CHECK(ff7_mods_direct() == 0);
    f.load();
    CHECK(!exists(list) && folders().empty());
    static int opens;
    opens = 0;
    ff7mods::iro_device_test(true, [](uint64_t, void *buf, size_t) { return !buf && opens++ == 0 ? 5 : 0; });
    CHECK(!load("1") && folders() == "low.iro t 3\npacked.iro - 0\n");        // Top.iro is not read in place in this run
    spit(list, "a list");
    CHECK(ff7_mods_load(f.prof.c_str(), (f.sd + "/cache/modfiles").c_str()) == 0 && exists(list) && folders().empty());   // the launcher's own cache
    CHECK(ff7_mods_load(nullptr, nullptr) == 0 && folders().empty());
}

// A mod with nothing to unpack whose folder held another copy's files: Prepare deletes them where the load has moved them,
// as it does for the others, and B stops it
static void test_direct_aside(const std::string &dir) {
    const DeviceOn on;
    const DirectFixture f(dir);
    for (const bool alone : { true, false }) {
        f.profile(alone ? std::vector<const char *>{ "low.iro" } : std::vector<const char *>{ "Top.iro", "low.iro" });
        for (const bool stop : { true, false }) {
            std::filesystem::remove_all(f.cache);
            mkdir_p(f.low + "/field");
            for (int i = 0; i < 20; i++) spit(f.low + "/field/old" + std::to_string(i), "old");
            spit(f.low + "/.ff7r-stamp", "ff7r-modcache 1 77 1700000000\n");
            f.load();
            CHECK(set_aside_in(f.cache).size() == 1 && exists(f.low + "/.ff7r-stamp"));
            struct Ctx { bool stop, removing; } ctx = { stop, false };
            ff7_mods_prepare_opts o = prep_opts(1ull << 30);
            o.progress = [](const ff7_mods_prepare_progress *p, void *c) { if (p->phase == FF7_MODS_PREPARE_REMOVING) static_cast<Ctx *>(c)->removing = true; };
            o.cancelled = [](void *c) { return static_cast<Ctx *>(c)->stop && static_cast<Ctx *>(c)->removing ? 1 : 0; };
            o.ctx = &ctx;
            ff7_mods_prepare_result r{};
            int rc = -1;
            const std::string log = prepare_logged(f.sd + "/aside.log", o, r, &rc);
            CHECK(rc == 0 && ctx.removing && r.mods == (alone ? 1u : 2u) && r.failed == 0);
            CHECK(set_aside_in(f.cache).size() == (stop ? 1u : 0u) && r.wiped == !stop && r.cancelled == (int)stop);
            CHECK(has(log, "[mods] prepare: low.iro: mod cache folder " + f.low + " emptied (") == !stop && !has(log, "low.iro: 0 extracted"));
        }
    }
}
// ---- 0.2.2: the player's saves (mods.h): their own file wins, progress in old copies comes back, no delete takes one
// saves/: S.iro brings four saves (one in an option's folder, one of a number the game has not), Folder/ one, in its folder
static void faults(const std::string &steps, const std::string &path = "", int cut_at = 0);
struct SaveFixture {
    std::string sd, prof, cache, copies, own, trash;
    explicit SaveFixture(const std::string &dir)
        : sd(dir + "/saves"), prof(sd + "/mods/profile.xml"), cache(sd + "/modcache"), copies(cache + "/s.iro"), own(sd + "/game/save"), trash(sd + "/save-trash") {
        std::error_code e;
        for (const std::string &d : { own, copies }) std::filesystem::permissions(d, std::filesystem::perms::owner_all, e);
        std::filesystem::remove_all(sd);
        mkdir_p(sd + "/mods/Folder");
        mkdir_p(own);
        archive("");
        spit(sd + "/mods/Folder/save05.ff7", "folder 5");
        profile("<Mod Path=\"S.iro\"/><Mod Path=\"Folder\"/>");
        faults("");
    }
    ~SaveFixture();
    void archive(const std::string &more) const {
        write_iro(sd + "/mods/S.iro", { { "save00.ff7", 0, "theirs 0" }, { "save\\save03.ff7", 0, "theirs 3" }, { "opt\\deep\\Save07.FF7", 0, "theirs 7" },
            { "save42.ff7", 0, "theirs 42" }, { "field\\a.bin", 1, kAbcLzs }, { "readme.txt", 0, more } });
    }
    void profile(const std::string &mods) const { spit(prof, "<Profile Language=\"en\">" + mods + "</Profile>"); }
    std::string load() const {
        CHECK(load_logged(sd + "/load.log", prof, cache) == 0);
        return slurp(sd + "/load.log");
    }
    std::string save(int n) const { return own + (n < 10 ? "/save0" : "/save") + std::to_string(n) + ".ff7"; }
    // what the path mapping gets for the game's save n (rel: another spelling of it)
    std::string open(int n, bool write, const char *rel = nullptr) const {
        char buf[1024], name[32];
        std::snprintf(name, sizeof name, "save/save%02d.ff7", n);
        const char *r = ff7_mods_redirect_own(rel ? rel : name, save(n).c_str(), write, buf, sizeof buf);
        return r ? r : "own";
    }
    std::vector<std::string> with(const std::string &bytes) const {   // the files that hold just that, below the app's folder
        std::vector<std::string> v;
        for (const auto &e : std::filesystem::recursive_directory_iterator(sd))
            if (e.is_regular_file() && slurp(e.path().string()) == bytes) v.push_back(e.path().string().substr(sd.size() + 1));
        std::sort(v.begin(), v.end());
        return v;
    }
    std::vector<std::string> names(const std::string &d) const {
        std::vector<std::string> v;
        if (exists(d)) for (const auto &e : std::filesystem::directory_iterator(d)) v.push_back(e.path().filename().string());
        std::sort(v.begin(), v.end());
        return v;
    }
};
using Names = std::vector<std::string>;
struct Cut {};   // the power goes
static std::string g_fail_step, g_fail_path;   // the step that fails, on a path with this in it
static int g_steps, g_cut_at;                  // steps asked for; at this one the power goes (0: never)
static int g_own_steps;                        // of those, on a file in the player's save folder
static int g_replaced;                         // renames asked for where a file is: Horizon refuses these, and so does this
static int save_fault(const char *step, const char *path) {
    g_own_steps += has(path, "/game/save/");
    if (++g_steps == g_cut_at) throw Cut();
    if ((!std::strcmp(step, "rename") || !std::strcmp(step, "place")) && exists(path)) { g_replaced++; return 1; }
    return !g_fail_step.empty() && has("," + g_fail_step + ",", "," + std::string(step) + ",") && has(path, g_fail_path);
}
static void faults(const std::string &steps, const std::string &path, int cut_at) {
    g_fail_step = steps; g_fail_path = path; g_steps = 0; g_cut_at = cut_at; g_own_steps = 0;
    ff7_mods_test_save_fault(save_fault);
}
SaveFixture::~SaveFixture() {
    ff7_mods_test_save_fault(nullptr);
    CHECK(g_replaced == 0);
    g_replaced = 0;
}
// A Play's Prepare
static ff7_mods_prepare_result save_prepare(const SaveFixture &f) {
    ff7_mods_prepare_opts o{};
    ff7_mods_prepare_result r{};
    int rc = -1;
    o.budget_bytes = 8 << 20;
    prepare_logged(f.sd + "/prepare.log", o, r, &rc);
    CHECK(rc == 0);
    return r;
}

static void test_save_number() {
    CHECK(ff7_mods_save_number("save00.ff7") == 0 && ff7_mods_save_number("a/b/SAVE09.Ff7") == 9 && ff7_mods_save_number("opt\\save42.ff7") == 42);
    for (const char *n : { "", "save0.ff7", "save000.ff7", "save00.ff7.part", "xsave00.ff7", "save00.ff8", "saveab.ff7", "crash.ff7", "save00.ff7/x", "ff7input.cfg" })
        CHECK(ff7_mods_save_number(n) == -1);
}

static void test_save_own_wins(const std::string &dir) {
    const SaveFixture f(dir);
    f.load();
    for (int n : { 0, 3, 5, 42 }) spit(f.save(n), "mine");
    for (int n : { 0, 3, 5, 42 }) CHECK(f.open(n, false) == "own" && f.open(n, true) == "own");
    CHECK(f.open(0, false, "SAVE/Save00.FF7") == "own" && f.open(0, true, "Save\\SAVE00.ff7") == "own" && f.open(0, true, "/save//./save00.ff7") == "own");
    CHECK(ff7_mods_served_hash() == 0 && !exists(f.copies + "/save00.ff7"));          // and no copy was made for it
    // in another letter case on the card
    std::filesystem::rename(f.save(0), f.own + "/SAVE00.FF7");
    CHECK(f.open(0, false) == "own" && f.open(0, true) == "own" && slurp(f.own + "/SAVE00.FF7") == "mine");
    // there, but it cannot be read, or the card does not even say whether it is there
    std::filesystem::permissions(f.save(3), std::filesystem::perms::none);
    CHECK(f.open(3, false) == "own" && f.open(3, true) == "own");
    std::filesystem::permissions(f.save(3), std::filesystem::perms::owner_all);
    faults("look");
    CHECK(f.open(7, false) == "own" && f.open(5, false) == "own" && f.open(5, true) == "own");
    faults("");
    std::filesystem::permissions(f.own, std::filesystem::perms::none);
    CHECK(f.open(5, false) == "own" && f.open(5, true) == "own");
    std::filesystem::permissions(f.own, std::filesystem::perms::owner_all);
    for (int n : { 3, 5, 42 }) CHECK(slurp(f.save(n)) == "mine");
}

static void test_save_first_write(const std::string &dir) {
    const SaveFixture f(dir);
    f.load();
    ff7_pathindex_init(1, (f.sd + "/game").c_str(), &kCountingFs);
    CHECK(ff7_pathindex_lookup(f.save(0).c_str()) == FF7PI_ABSENT);
    // a read gets the mod's, as before; an open for writing the player's own, which has the mod's bytes from then on
    CHECK(f.open(0, false) == f.copies + "/save00.ff7" && slurp(f.open(0, false)) == "theirs 0" && !exists(f.save(0)));
    CHECK(f.open(0, true) == "own" && slurp(f.save(0)) == "theirs 0" && f.open(0, false) == "own");
    CHECK(ff7_pathindex_lookup(f.save(0).c_str()) == FF7PI_FILE);
    spit(f.save(0), "progress");
    CHECK(slurp(f.copies + "/save00.ff7") == "theirs 0");
    // a mod that is a folder: its file is never the one written
    CHECK(f.open(5, false) == f.sd + "/mods/Folder/save05.ff7" && f.open(5, true) == "own" && slurp(f.save(5)) == "folder 5");
    spit(f.save(5), "progress 5");
    CHECK(slurp(f.sd + "/mods/Folder/save05.ff7") == "folder 5" && f.names(f.own) == (Names{ "save00.ff7", "save05.ff7" }));
    CHECK(f.open(1, false) == "own" && f.open(1, true) == "own" && !exists(f.save(1)));                      // no mod brings that one
    // the save folder itself is not there yet
    std::filesystem::remove_all(f.own);
    CHECK(f.open(3, true) == "own" && slurp(f.save(3)) == "theirs 3");
    // the next start: all as it was played
    f.load();
    CHECK(f.open(3, false) == "own" && f.names(f.trash).empty());
    ff7_pathindex_init(0, nullptr, nullptr);
}

// A full card, a rename that fails, a cut at each step: the own file is whole or not there, and the mod's never written
static void test_save_first_write_fails(const std::string &dir) {
    const SaveFixture f(dir);
    f.load();
    for (const char *step : { "write", "place" }) {
        faults(step);
        CHECK(f.open(0, true) == "own" && f.open(5, true) == "own" && f.names(f.own).empty());               // not even a part of it
        CHECK(f.open(0, false) == f.copies + "/save00.ff7" && slurp(f.open(0, false)) == "theirs 0");
        CHECK(slurp(f.sd + "/mods/Folder/save05.ff7") == "folder 5");
    }
    int cuts = 0;
    for (int at = 1; at < 20; at++) {
        std::filesystem::remove(f.save(5));
        faults("", "", at);
        try { f.open(5, true); } catch (const Cut &) { cuts++; }
        CHECK(!exists(f.save(5)) || slurp(f.save(5)) == "folder 5");
        CHECK(slurp(f.sd + "/mods/Folder/save05.ff7") == "folder 5");
        faults("");
        CHECK(f.open(5, true) == "own" && slurp(f.save(5)) == "folder 5" && f.names(f.own) == Names{ "save05.ff7" });
    }
    CHECK(cuts >= 3);
    // the mod's own file cannot be read: nothing is copied
    std::filesystem::remove(f.save(5));
    std::filesystem::permissions(f.sd + "/mods/Folder/save05.ff7", std::filesystem::perms::none);
    CHECK(f.open(5, true) == "own" && !exists(f.save(5)));
    std::filesystem::permissions(f.sd + "/mods/Folder/save05.ff7", std::filesystem::perms::owner_all);
}

// Opens that are no save's, and a save no mod brings: the player's file is not looked at
static void test_save_no_extra_access(const std::string &dir) {
    const SaveFixture f(dir);
    char buf[1024];
    f.load();
    faults("");
    for (const char *rel : { "data/field/a.bin", "save/notes.txt", "save/save01.ff7", "ff7input.cfg" })
        for (int w = 0; w < 2; w++) ff7_mods_redirect_own(rel, f.save(0).c_str(), w, buf, sizeof buf);
    CHECK(g_steps == 0);
    ff7_mods_redirect_own("data/save00.ff7", f.save(0).c_str(), 1, buf, sizeof buf);   // no save file of the game's
    CHECK(g_own_steps == 0);
    f.open(0, false);
    CHECK(g_own_steps > 0);
    // and a load whose mods bring none asks nothing
    std::filesystem::remove_all(f.cache);
    f.profile("<Mod Path=\"none.iro\"/>");
    write_iro(f.sd + "/mods/none.iro", { { "field\\a.bin", 0, "a" } });
    faults("");
    f.load();
    f.open(0, false); f.open(0, true);
    CHECK(g_steps == 0);
}

// What the game wrote into the copies up to 0.2.1 comes back at the load
static void test_save_rescue(const std::string &dir) {
    const SaveFixture f(dir);
    f.load();
    CHECK(f.open(0, false) != "own" && f.open(3, false) != "own");                                           // the copies, as the archive has them
    mkdir_p(f.copies + "/opt/deep");
    spit(f.copies + "/opt/deep/Save07.FF7", "progress 7");                                                   // of an option that is off now
    ff7_pathindex_init(1, (f.sd + "/game").c_str(), &kCountingFs);
    CHECK(ff7_pathindex_lookup(f.save(7).c_str()) == FF7PI_ABSENT);
    std::string log = f.load();
    CHECK(slurp(f.save(7)) == "progress 7" && f.names(f.own) == Names{ "save07.ff7" });                       // the untouched ones stay
    CHECK(ff7_pathindex_lookup(f.save(7).c_str()) == FF7PI_FILE);
    CHECK(count_of(log, "save07.ff7") == 1 && has(log, f.save(7)) && f.with("progress 7") == Names{ "game/save/save07.ff7" });
    ff7_pathindex_init(0, nullptr, nullptr);
    log = f.load();
    CHECK(f.names(f.own) == Names{ "save07.ff7" } && !exists(f.trash) && !has(log, "save07.ff7"));            // once
    // its number is taken: the lowest that is free; a number the game has not: the lowest too
    spit(f.save(0), "mine 0"); spit(f.save(1), "mine 1");
    spit(f.copies + "/save00.ff7", "progress 0");
    spit(f.copies + "/save42.ff7", "progress 42");
    f.load();
    CHECK(slurp(f.save(0)) == "mine 0" && slurp(f.save(1)) == "mine 1" && slurp(f.save(2)) == "progress 0" && slurp(f.save(3)) == "progress 42");
    // none free: save-trash, under a name that is not taken
    for (int n = 0; n < 10; n++) spit(f.save(n), "mine " + std::to_string(n));
    mkdir_p(f.trash);
    spit(f.trash + "/save00.ff7", "deleted by the player");
    spit(f.copies + "/save00.ff7", "progress a");
    f.load();
    spit(f.copies + "/save00.ff7", "progress b");
    f.load();
    for (int n = 0; n < 10; n++) CHECK(slurp(f.save(n)) == "mine " + std::to_string(n));
    CHECK(f.names(f.own).size() == 10 && f.names(f.trash) == (Names{ "mod-save00-2.ff7", "mod-save00.ff7", "save00.ff7" }));
    CHECK(slurp(f.trash + "/mod-save00.ff7") == "progress a" && slurp(f.trash + "/mod-save00-2.ff7") == "progress b" &&
          slurp(f.trash + "/save00.ff7") == "deleted by the player");
}

// Before the folder is trusted, renewed or emptied: also when the archive has changed, or the folder has no stamp
static void test_save_rescue_before_renewal(const std::string &dir) {
    for (int c = 0; c < 3; c++) {
        const SaveFixture f(dir);
        f.load();
        f.open(0, false);
        spit(f.copies + "/save00.ff7", "progress");
        if (c == 1) f.archive("another size");
        if (c == 2) std::filesystem::remove(f.copies + "/.ff7r-stamp");
        const std::string log = f.load();
        CHECK(slurp(f.save(0)) == "progress" && has(log, "moved aside") == (c == 1));
        ff7_mods_prepare_opts o{};
        ff7_mods_prepare_result r{};
        int rc = -1;
        o.budget_bytes = 1 << 20;
        prepare_logged(f.sd + "/prepare.log", o, r, &rc);
        CHECK(rc == 0 && f.with("progress") == Names{ "game/save/save00.ff7" } && !exists(f.trash));
    }
}

// The rename fails: a whole copy, then the source goes. That fails too: the copy stays, is served, and is not written over
static void test_save_rescue_fails(const std::string &dir) {
    SaveFixture f(dir);
    f.load();
    f.open(0, false);
    const std::string copy = f.copies + "/save00.ff7";
    spit(copy, "progress");
    faults("rename");
    f.load();
    CHECK(f.with("progress") == Names{ "game/save/save00.ff7" } && f.names(f.own) == Names{ "save00.ff7" });
    std::filesystem::rename(f.save(0), copy);
    for (const char *steps : { "rename,write", "rename,place" }) {
        faults(steps);
        const std::string log = f.load();
        CHECK(slurp(copy) == "progress" && f.names(f.own).empty() && has(log, "stays"));
        // older than the archive, in a folder without a stamp: what is there is served all the same
        std::filesystem::remove(f.copies + "/.ff7r-stamp");
        std::filesystem::last_write_time(copy, std::filesystem::file_time_type::clock::now() - std::chrono::hours(100));
        f.load();
        CHECK(f.open(0, false) == copy && slurp(copy) == "progress");
        ff7_mods_prepare_opts o{};
        ff7_mods_prepare_result r{};
        int rc = -1;
        o.budget_bytes = 1 << 20;
        prepare_logged(f.sd + "/prepare.log", o, r, &rc);                                                     // empties the folder: it is kept
        CHECK(rc == 0 && f.with("progress").size() == 1);
        faults("");
        const Names at = f.with("progress");
        if (!at.empty()) std::filesystem::rename(f.sd + "/" + at[0], copy);
    }
    // the source of a whole copy cannot be deleted: in two places, and the next load makes no third of it
    faults("rename,delete");
    f.load();
    CHECK(f.with("progress") == (Names{ "game/save/save00.ff7", "modcache/s.iro/save00.ff7" }));
    f.load();
    CHECK(f.with("progress").size() == 2);
    faults("");
    f.load();
    CHECK(f.with("progress") == Names{ "game/save/save00.ff7" });
    // the save folder cannot be looked into, or not a file in it: that is not "taken". The copy stays, and the next load goes on
    spit(copy, "progress 2");
    for (int folder = 0; folder < 2; folder++) {
        if (folder) std::filesystem::permissions(f.own, std::filesystem::perms::none);
        else faults("look", "/game/save/");
        const std::string log = f.load();
        std::filesystem::permissions(f.own, std::filesystem::perms::owner_all);
        CHECK(f.with("progress 2") == Names{ "modcache/s.iro/save00.ff7" } && !exists(f.trash) && has(log, "it stays in the mod cache"));
        faults("");
    }
    f.load();
    CHECK(f.with("progress 2") == Names{ "game/save/save01.ff7" });
}

// The power goes at any step of a rescue: the progress is in at least one place, and the next start finishes, once
static void test_save_rescue_cut(const std::string &dir) {
    for (const char *fails : { "", "rename" }) {
        int cuts = 0;
        for (int at = 1; at < 40; at++) {
            SaveFixture f(dir);
            f.load();
            f.open(0, false);
            for (int n : { 0, 1 }) spit(f.save(n), "mine");
            spit(f.copies + "/save00.ff7", "progress");
            faults(fails, "", at);
            try { ff7_mods_load(f.prof.c_str(), f.cache.c_str()); } catch (const Cut &) { cuts++; }
            CHECK(!f.with("progress").empty() && f.with("mine").size() == 2);
            faults("");
            f.load();
            std::filesystem::remove(f.save(2) + ".part");                    // (what a cut while it was written leaves)
            CHECK(f.with("progress") == Names{ "game/save/save02.ff7" } && f.with("mine").size() == 2);
        }
        CHECK(cuts >= (*fails ? 5 : 2) && cuts < 39);
    }
}

// The archive's cannot be read: not compared, so it counts as progress. The copy cannot be read: it stays
static void test_save_rescue_unreadable(const std::string &dir) {
    const SaveFixture f(dir);
    write_iro(f.sd + "/mods/S.iro", { { "save00.ff7", 1, "\xFF" }, { "save01.ff7", 0, "past the end", 1ull << 30 }, { "..\\save02.ff7", 0, "outside" } });
    mkdir_p(f.copies);
    spit(f.copies + "/save01.ff7", "progress");
    spit(f.cache + "/save02.ff7", "not the mod's");
    spit(f.copies + "/save00.ff7", "locked");
    std::filesystem::permissions(f.copies + "/save00.ff7", std::filesystem::perms::none);
    const std::string log = f.load();
    std::filesystem::permissions(f.copies + "/save00.ff7", std::filesystem::perms::owner_all);
    CHECK(f.with("progress") == Names{ "game/save/save01.ff7" } && f.with("locked") == Names{ "modcache/s.iro/save00.ff7" });
    CHECK(has(log, "s.iro/save00.ff7: a save file that cannot be read: it stays in the mod cache"));
    CHECK(f.with("not the mod's") == Names{ "save-trash/mod-save02.ff7" });   // in no mod's folder
}

// What deletes in the mod cache brings progress back by the same rule; the mod's own bytes, and those the player has, just go
static void test_save_deletes(const std::string &dir) {
    const SaveFixture f(dir);
    f.load();
    // the prune: a mod taken out of the list, its archive gone too
    auto gone = [&](const std::string &rel, const std::string &bytes) {
        const std::string p = f.cache + "/gone.iro/" + rel;
        mkdir_p(p.substr(0, p.rfind('/')));
        spit(p, bytes);
        spit(f.cache + "/gone.iro/x.bin", "x");
    };
    gone("deep/er/SAVE04.ff7", "progress 4");
    f.load();
    CHECK(!exists(f.cache + "/gone.iro") && f.with("progress 4") == Names{ "game/save/save04.ff7" });
    gone("save04.ff7", "progress 4");
    f.load();
    CHECK(!exists(f.cache + "/gone.iro") && f.names(f.own) == Names{ "save04.ff7" } && !exists(f.trash));
    // it cannot be moved: it stays, and only it
    gone("save04.ff7", "progress 5");
    faults("rename,write");
    std::string log = f.load();
    CHECK(f.names(f.cache + "/gone.iro") == Names{ "save04.ff7" } && has(log, "stays"));
    // nor can the card say what is free: the same, not save-trash
    faults("look", "/game/save/");
    log = f.load();
    CHECK(f.names(f.cache + "/gone.iro") == Names{ "save04.ff7" } && has(log, "stays") && !exists(f.trash));
    faults("rename");
    f.load();
    CHECK(!exists(f.cache + "/gone.iro") && f.with("progress 5") == Names{ "game/save/save00.ff7" });
    faults("");
    // the archive is still there, only not in the list any more: its own bytes just go
    f.open(3, false);
    f.open(7, false);
    CHECK(f.with("theirs 3") == Names{ "modcache/s.iro/save/save03.ff7" });
    spit(f.copies + "/save42.ff7", "progress 42");
    f.profile("<Mod Path=\"Folder\"/>");
    f.load();
    CHECK(!exists(f.copies) && f.with("theirs 3").empty() && f.with("progress 42") == Names{ "game/save/save01.ff7" } && !exists(f.trash));
    // no number free: save-trash
    for (int n = 0; n < 10; n++) spit(f.save(n), "mine " + std::to_string(n));
    gone("save04.ff7", "progress 6");
    f.load();
    CHECK(f.with("progress 6") == Names{ "save-trash/mod-save04.ff7" });
}

// In the game the prune is on a thread of its own, and the save menu may have shown a file as empty already: nothing comes
// back then. It stays until a load or a delete of the launcher's
static void test_save_not_while_playing(const std::string &dir) {
    const SaveFixture f(dir);
    mkdir_p(f.cache + "/gone.iro");
    spit(f.cache + "/gone.iro/save04.ff7", "progress");
    spit(f.cache + "/gone.iro/x.bin", "x");
    ff7_mods_cache_sync(0);
    f.load();
    for (int i = 0; i < 2000 && exists(f.cache + "/gone.iro/x.bin"); i++) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    CHECK(f.names(f.cache + "/gone.iro") == Names{ "save04.ff7" } && f.names(f.own).empty() && !exists(f.trash));
    ff7_mods_cache_sync(1);
    f.load();
    CHECK(f.with("progress") == Names{ "game/save/save04.ff7" } && !exists(f.cache + "/gone.iro"));
    ff7_mods_cache_sync(-1);
}

// The archive was replaced by one without that save, and the load is the first to see it: this Play's Prepare deletes the old
// folder, where it was moved aside or in its place, and brings the progress back. So does the launcher, from what is left aside
static void test_save_entry_gone(const std::string &dir) {
    for (int c = 0; c < 3; c++) {
        const SaveFixture f(dir);
        f.profile("<Mod Path=\"S.iro\"/>");
        f.load();
        f.open(0, false);
        spit(f.copies + "/save00.ff7", "progress");
        write_iro(f.sd + "/mods/S.iro", { { "field\\a.bin", 1, kAbcLzs }, { "other.txt", 0, "another archive" } });
        if (c == 1) std::filesystem::permissions(f.cache, std::filesystem::perms::owner_read | std::filesystem::perms::owner_exec);
        faults("");
        f.load();
        CHECK(g_steps == 0);                                                 // the load itself asks the card nothing for it
        if (c < 2) save_prepare(f);
        std::filesystem::permissions(f.cache, std::filesystem::perms::owner_all);
        if (c == 2) {
            const std::vector<std::string> aside = set_aside_in(f.cache);
            CHECK(aside.size() == 1 && has(aside[0], "@s.iro"));             // whose it was
            for (const std::string &a : aside) CHECK(ff7_mods_rescue_save((a + "/save00.ff7").c_str(), f.sd.c_str()) == 1);
        }
        CHECK(f.with("progress") == Names{ "game/save/save00.ff7" } && !exists(f.trash));
    }
}

// The copy cannot be read, and the archive has changed: "it stays", then its folder is moved aside. The delete of that one
// brings it back
static void test_save_unread_then_renewed(const std::string &dir) {
    const SaveFixture f(dir);
    f.load();
    f.open(0, false);
    spit(f.copies + "/save00.ff7", "progress");
    f.archive("another size");
    faults("rename,write");
    f.load();
    CHECK(set_aside_in(f.cache).size() == 1 && f.with("progress").size() == 1 && has(f.with("progress")[0], ".ff7r-removed-"));
    save_prepare(f);
    CHECK(f.with("progress").size() == 1 && has(f.with("progress")[0], ".ff7r-removed-"));
    faults("");
    for (const std::string &a : set_aside_in(f.cache)) CHECK(ff7_mods_rescue_save((a + "/save00.ff7").c_str(), f.sd.c_str()) == 1);
    CHECK(f.with("progress") == Names{ "game/save/save00.ff7" } && !exists(f.trash));
}

// An interrupted swap of the Saves tab: swap.tmp is one of the ten, so one number stays free for it
static void test_save_swap_left(const std::string &dir) {
    const SaveFixture f(dir);
    f.load();
    f.open(0, false);
    spit(f.own + "/swap.tmp", "the player's own");
    for (int n = 0; n < 8; n++) spit(f.save(n), "mine " + std::to_string(n));
    spit(f.copies + "/save00.ff7", "progress a");
    f.load();                                                                // 08 and 09 are free: one of them
    CHECK(f.with("progress a") == Names{ "game/save/save08.ff7" });
    spit(f.copies + "/save00.ff7", "progress b");
    f.load();
    CHECK(f.with("progress b") == Names{ "save-trash/mod-save00.ff7" } && !exists(f.save(9)) && slurp(f.own + "/swap.tmp") == "the player's own");
}

// A folder mod's file that the player's own hides: named once per load when the bytes differ
static void test_save_folder_mod_hidden(const std::string &dir) {
    const SaveFixture f(dir);
    const std::string file = f.sd + "/mods/Folder/save05.ff7";
    CHECK(!has(f.load(), file));                                             // nothing hides it
    spit(f.save(5), "folder 5");
    CHECK(!has(f.load(), file));                                             // the same bytes
    spit(f.save(5), "mine");
    const std::string log = f.load();
    CHECK(count_of(log, file) == 1 && count_of(log, f.save(5)) == 1 && slurp(file) == "folder 5" && slurp(f.save(5)) == "mine");
}

// FF7_PREPARE_RENAME=0 writes straight to the names, but never a save: half a one would pass for progress at the next load
static void test_save_never_direct(const std::string &dir) {
    static std::string save, other;
    static bool half_save, half_other;
    const SaveFixture f(dir);
    const std::string big(3 << 20, 's');
    write_iro(f.sd + "/mods/S.iro", { { "save00.ff7", 0, big }, { "keys.cfg", 0, big } });
    f.load();
    save = f.copies + "/save00.ff7"; other = f.copies + "/keys.cfg";
    half_save = half_other = false;
    setenv_("FF7_PREPARE_RENAME", "0");
    ff7_mods_prepare_opts o{};
    ff7_mods_prepare_result r{};
    int rc = -1;
    o.budget_bytes = 64 << 20;
    o.cancelled = [](void *) {
        std::error_code e;
        for (int i = 0; i < 2; i++)
            if (const auto n = std::filesystem::file_size(i ? other : save, e); !e && n < (3u << 20)) (i ? half_other : half_save) = true;
        return 0;
    };
    prepare_logged(f.sd + "/prepare.log", o, r, &rc);
    setenv_("FF7_PREPARE_RENAME", "");
    CHECK(rc == 0 && half_other && !half_save && slurp(save) == big);
}

// The cache's size limit leaves saves where they are
static void test_save_limit(const std::string &dir) {
    const SaveFixture f(dir);
    f.load();
    f.open(0, false);
    faults("look", "/game/save/");                    // (so the load leaves the copy: nothing is free and ...
    g_fail_step = "look,rename,write"; g_fail_path = "";
    spit(f.copies + "/save00.ff7", "progress");
    setenv_("FF7_MODCACHE_GUARD_S", "0");
    setenv_("FF7_MODCACHE_LIMIT_BYTES", "4");         // ... save-trash is not to be had)
    f.load();
    char buf[1024];
    for (const char *rel : { "field/a.bin", "readme.txt" }) ff7_mods_redirect(rel, buf, sizeof buf);
    setenv_("FF7_MODCACHE_LIMIT_BYTES", "");
    setenv_("FF7_MODCACHE_GUARD_S", "");
    CHECK(f.with("progress") == Names{ "modcache/s.iro/save00.ff7" } && !exists(f.copies + "/field/a.bin"));
}

#endif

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
    test_prepare_plan_order(dir);
    test_prepare_covers_redirect(dir);
    test_prepare_budget(dir);
    test_prepare_wipes_stale_folder(dir);
    test_prepare_cancel(dir);
    setenv_("FF7_PREPARE_THREADS", "3");                                     // and the pool's cancel, paced (Task 16)
    test_prepare_cancel(dir);
    setenv_("FF7_PREPARE_THREADS", "");
    test_prepare_space_stop(dir);
    test_prepare_fair_share(dir);
    test_prepare_fast_path(dir);
    test_prepare_threads_identical(dir);
    test_prepare_stored_streaming(dir);
    test_prepare_progress_measures(dir);
    test_prepare_rename_knob(dir);
    test_pace_rule();
    test_pace_gate_threads();
    test_prepare_pace_knob(dir);
    test_prepare_plan_paced(dir);
    test_lzma_sizes_gated(dir);
    test_prune_paced(dir);
    test_prepare_lzs_bound(dir);
    test_prepare_present_used(dir);
    test_prepare_marker_rechecked(dir);
    test_evict_missing_file(dir);
    test_prepare_plan_refusals(dir);
    test_prepare_unreadable(dir);
    test_prepare_keeps_free_space(dir);
    test_prepare_counts_files_in_flight(dir);
    test_prepare_refused_names(dir);
    test_prepare_wipe_stops(dir);
    test_prepare_wipe_in_place(dir);
    test_prepare_wipe_in_place_two(dir);
    test_mods_old_copy_put_back(dir);
    test_prune_stops(dir);
    test_limit_scan_stops(dir);
    test_prepare_case_twins(dir);
    test_mods_names_outside(dir);
    test_prepare_sizes_file(dir);
    test_prepare_sizes_stamp_changed(dir);
    test_direct_redirect(dir);
    test_direct_write(dir);
    test_direct_write_fails(dir);
    test_direct_write_said(dir);
    test_direct_refused(dir);
    test_direct_off(dir);
    test_direct_limit_and_prepare(dir);
    test_direct_update_and_back(dir);
    test_direct_path_now(dir);
    test_direct_loads(dir);
    test_direct_cleared(dir);
    test_direct_aside(dir);
    test_save_number();
    test_save_own_wins(dir);
    test_save_first_write(dir);
    test_save_first_write_fails(dir);
    test_save_no_extra_access(dir);
    test_save_rescue(dir);
    test_save_rescue_before_renewal(dir);
    test_save_rescue_fails(dir);
    test_save_rescue_cut(dir);
    test_save_rescue_unreadable(dir);
    test_save_deletes(dir);
    test_save_not_while_playing(dir);
    test_save_entry_gone(dir);
    test_save_unread_then_renewed(dir);
    test_save_swap_left(dir);
    test_save_folder_mod_hidden(dir);
    test_save_never_direct(dir);
    test_save_limit(dir);
#endif

    std::printf("%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
