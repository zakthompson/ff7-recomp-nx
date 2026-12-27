// test_old_copies.cpp: Play deletes the copies of mod files that the game now reads from their archives in place
// (CacheRefresh::remove_unused_copies, play.cpp's "prepare" step), with the device on (src/mods/iro_device.hpp). What
// 0.2.1 left is made by a Play with the device off. The archives are written here (no game bytes).
#include "check.hpp"

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <map>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <unistd.h>

#include "cache_refresh.hpp"
#include "cancel.hpp"
#include "fsutil.hpp"
#include "iro_device.hpp"
#include "log.hpp"
#include "mod_info.hpp"
#include "mod_library.hpp"
#include "mods.h"
#include "paths.hpp"
#include "play.hpp"
#include "settings.hpp"

using namespace ff7l;
using ff7l_test::TempDir;

extern "C" int ff7l_test_rename(const char *a, const char *b) { return rename(a, b); }

static std::string slurp(const std::string &p) { bool ok = false; return read_file(p, &ok); }
static void put(const std::string &p, const std::string &s) { std::string e; CHECK(write_atomic(p, s, &e)); }
static bool there(const std::string &p) { struct stat st; return ::lstat(p.c_str(), &st) == 0; }

static std::vector<std::string> g_lines;
static void keep_line(const char *l) { g_lines.push_back(l); }
static int logged(const std::string &part) {
    return (int)std::count_if(g_lines.begin(), g_lines.end(), [&](const std::string &l) { return l.find(part) != std::string::npos; });
}

struct File { std::string name; int flags; std::string stored; };
static void write_iro(const std::string &path, const std::vector<File> &files) {   // as tests/mods/make_test_mods.py
    std::string d(16, '\0');
    auto le = [&](uint64_t v, int n) { for (int i = 0; i < n; i++) d += (char)(v >> (8 * i)); };
    std::vector<uint64_t> at;
    for (const File &f : files) { at.push_back(d.size()); d += f.stored; }
    const uint64_t dir = d.size();
    le(files.size(), 4);
    for (size_t i = 0; i < files.size(); i++) {
        const std::string &n = files[i].name;
        le(n.size() * 2 + 20, 2); le(n.size() * 2, 2);
        for (char c : n) { d += c; d += '\0'; }
        le((uint64_t)files[i].flags, 4); le(at[i], 8); le(files[i].stored.size(), 4);
    }
    std::string head;
    std::swap(head, d);
    le(0x534F5249, 4); le(0x10002, 4); le(0, 4); le(dir, 4);
    put(path, d + head.substr(16));
}
static const std::string kAbcLzs("\x07" "ABC\xEE\xF3", 6);   // unpacks to ABCABCABC

static int g_opens;   // archives opened by the device: the mods were loaded
static int g_refuse;  // of the next loads' archives, this one (1: the first) cannot be opened by the device; 0: none
static int count_opens(uint64_t, void *buf, size_t) { return !buf && ++g_opens == g_refuse ? 5 : 0; }
static int g_listed;  // folders listed by the launcher
static void device(bool on) { g_opens = 0; ff7mods::iro_device_test(on, count_opens); }

// Big.iro (stored files, one compressed, two the game writes), small.iro (only stored), off.iro; all three prepared by a
// version that reads nothing in place; then off.iro switched off
struct OldCache {
    TempDir td;
    Paths p;
    LauncherSettings s;
    ModLibrary lib;
    std::string big, small, off, cleared;
    std::function<Listed(const std::string &dir)> on_listing;   // null: as it is. Failed: no entry is given
    explicit OldCache(bool old_run = true) : p{td.path()}, s(p.config("launcher.json")), lib(p) {
        put(p.game() + "/FFNx.template.toml", "ff7_fps_limiter = 0\n");
        write_iro(p.mods() + "/Big.iro", {{"field\\a.bin", 0, "aaa"}, {"field\\b.bin", 0, "bbbb"}, {"field\\deep\\c.bin", 0, "c"},
                                          {"packed\\z.bin", 1, kAbcLzs}, {"save00.ff7", 0, "the mod's save"}, {"ff7input.cfg", 0, "the mod's keys"}});
        write_iro(p.mods() + "/small.iro", {{"x\\one.bin", 0, "1"}, {"two.bin", 0, "22"}});
        write_iro(p.mods() + "/off.iro", {{"o.bin", 0, "off"}});
        big = p.modcache() + "/big.iro", small = p.modcache() + "/small.iro", off = p.modcache() + "/off.iro";
        cleared = p.modcache() + "/.ff7r-cleared";
        std::string why;
        CHECK(s.load(&why));
        s.set_int("modcache_prepare_mb", Play::kPrepareEverythingMb);
        profile(true);
        ::unsetenv("FF7_MODS_DIRECT");
        if (old_run) {
            device(false);
            CHECK(play());
            CHECK_EQ(files(), (std::vector<std::string>{"big.iro/.ff7r-prepared", "big.iro/.ff7r-stamp", "big.iro/ff7input.cfg", "big.iro/field/a.bin",
                "big.iro/field/b.bin", "big.iro/field/deep/c.bin", "big.iro/packed/z.bin", "big.iro/save00.ff7", "off.iro/.ff7r-prepared", "off.iro/.ff7r-stamp",
                "off.iro/o.bin", "small.iro/.ff7r-prepared", "small.iro/.ff7r-stamp", "small.iro/two.bin", "small.iro/x/one.bin"}));
        }
        profile(false);
        device(true);
        g_refuse = 0;
    }
    ~OldCache() {
        ff7mods::iro_device_test(false);
        set_log_hook_for_tests(nullptr);
        set_dir_lister_for_tests(nullptr);
        ::unsetenv("FF7_MODS_DIRECT");
        reset_shutdown_for_tests();
    }
    void profile(bool all, const char *only = nullptr) {
        std::string t = "<Profile Language=\"en\">\n";
        for (const char *m : {"Big.iro", "small.iro", "off.iro"})
            t += std::string("  <Mod Path=\"") + m + "\" Enabled=\"" + ((only ? !strcmp(m, only) : all || strcmp(m, "off.iro")) ? "true" : "false") + "\"/>\n";
        put(p.mods() + "/profile.xml", t + "</Profile>\n");
    }
    bool play(const std::function<void(const ff7_mods_prepare_progress &)> &progress = nullptr, const std::atomic<bool> *cancel = nullptr) {
        std::string err;
        g_lines.clear();
        g_opens = g_listed = 0;
        set_log_hook_for_tests(keep_line);
        set_dir_lister_for_tests([this](const std::string &dir, const EachEntry &each) {   // counted; else as the Mac's
            g_listed++;
            if (on_listing && on_listing(dir) == Listed::Failed) return Listed::Failed;
            for (const std::string &n : list_dir(dir)) {
                struct stat st;
                if (::lstat((dir + "/" + n).c_str(), &st) != 0) continue;
                if (!each({n, S_ISDIR(st.st_mode) ? 'd' : S_ISREG(st.st_mode) ? 'f' : '\0', (uint64_t)st.st_size})) return Listed::Stopped;
            }
            return Listed::Whole;
        });
        const bool ok = Play::write_engine_files(p, s, lib, "", "v-test", &err, Console::Switch1, progress, cancel);
        set_dir_lister_for_tests(nullptr);
        set_log_hook_for_tests(nullptr);
        if (!ok) std::fprintf(stderr, "write_engine_files: %s\n", err.c_str());
        return ok && is_file(p.at("boosters.txt"));
    }
    // the mods as the game loads them, one file asked for: its path
    std::string game(const char *rel, bool write = false) {
        std::lock_guard<std::mutex> lk(overlay_mutex());
        ModsCacheSyncScope sync;
        char b[1024];
        CHECK_EQ(ff7_mods_load((p.mods() + "/profile.xml").c_str(), p.modcache().c_str()), 0);
        const char *r = write ? ff7_mods_redirect_own(rel, nullptr, 1, b, sizeof b) : ff7_mods_redirect(rel, b, sizeof b);
        const std::string at = r ? r : "";
        ff7_mods_load(nullptr, nullptr);
        return at;
    }
    std::vector<std::string> files(const std::string &below = "") {   // of the mod cache, sorted
        std::vector<std::string> out;
        for (const std::string &n : list_dir(p.modcache() + (below.empty() ? "" : "/" + below))) {
            const std::string rel = below.empty() ? n : below + "/" + n;
            if (is_dir(p.modcache() + "/" + rel)) for (const std::string &f : files(rel)) out.push_back(f);
            else if (rel != ".ff7r-cleared") out.push_back(rel);
        }
        std::sort(out.begin(), out.end());
        return out;
    }
    void old_copy() { put(small + "/two.bin", "22"); }   // one that has come back
};

static const std::vector<std::string> kLeft = {"big.iro/.ff7r-stamp", "big.iro/ff7input.cfg", "big.iro/packed/z.bin", "big.iro/save00.ff7",
                                               "off.iro/.ff7r-prepared", "off.iro/.ff7r-stamp", "off.iro/o.bin", "small.iro/.ff7r-stamp"};

// Only the copies of files read in place go, and the folders they leave empty. The player's settings, a compressed file's
// copy, files that are no entry's, links and the folder of a mod that is off stay as they are. The player's save in the mod's
// copy is the player's own again, and the copy the mod's (mods.h, The player's saves).
TEST(only_unused_copies_go) {
    OldCache f;
    put(f.big + "/save00.ff7", "the player's save");
    put(f.big + "/ff7input.cfg", "the player's keys");
    put(f.big + "/field/mine.txt", "mine");
    put(f.big + "/field/a.bin.part", "a");
    put(f.td.at("outside/two.bin"), "outside");
    CHECK(::symlink(f.td.at("outside").c_str(), (f.small + "/link").c_str()) == 0);
    CHECK(::symlink(f.td.at("outside/two.bin").c_str(), (f.big + "/field/deep/link.bin").c_str()) == 0);
    const unsigned changes = CacheRefresh::changes();
    const long long before = CacheRefresh::cache_bytes(f.p);
    std::vector<std::string> texts;
    CHECK(f.play([&](const ff7_mods_prepare_progress &q) {
        if (q.phase == FF7_MODS_PREPARE_OLD_COPIES) texts.push_back(Play::prepare_text(q));
    }));
    std::vector<std::string> want = kLeft;
    for (const char *n : {"big.iro/field/a.bin.part", "big.iro/field/deep/link.bin", "big.iro/field/mine.txt", "small.iro/link/two.bin"}) want.push_back(n);
    std::sort(want.begin(), want.end());
    CHECK_EQ(f.files(), want);
    CHECK_EQ(slurp(f.p.saves() + "/save00.ff7"), std::string("the player's save"));
    CHECK_EQ(slurp(f.big + "/save00.ff7"), std::string("the mod's save"));
    CHECK_EQ(slurp(f.big + "/ff7input.cfg"), std::string("the player's keys"));
    CHECK_EQ(slurp(f.big + "/packed/z.bin"), std::string("ABCABCABC"));
    CHECK_EQ(slurp(f.big + "/field/mine.txt"), std::string("mine"));
    CHECK_EQ(slurp(f.td.at("outside/two.bin")), std::string("outside"));
    CHECK(there(f.small + "/link") && !there(f.small + "/x"));
    CHECK_EQ(texts, (std::vector<std::string>{"Looking for old mod files\xE2\x80\xA6", "Removing old mod files: 0 of 5", "Removing old mod files: 1 of 5",
        "Removing old mod files: 2 of 5", "Removing old mod files: 3 of 5", "Removing old mod files: 4 of 5", "Removing old mod files: 5 of 5"}));
    CHECK_EQ(logged("launcher: old mod files: 2 folder(s) looked at, 5 of 5 file(s) removed (11 bytes) in "), 1);
    CHECK_EQ(logged("stopped"), 0);
    CHECK(CacheRefresh::changes() != changes);
    CHECK(before > 0 && CacheRefresh::cache_bytes(f.p) < before);
    // the mods still have all of their files
    CHECK_EQ(f.game("field/a.bin"), std::string("iro:/big.iro/field/a.bin"));
    CHECK_EQ(f.game("save/save00.ff7"), f.big + "/save00.ff7");
}

// B stops it at the next file, and so does the exit. .ff7r-prepared of a folder goes before its first copy; the next Play
// goes on, and the one after it lists nothing
TEST(stop_and_go_on) {
    for (const bool exit : {false, true}) {
        OldCache f;
        std::atomic<bool> cancel{false};
        CHECK(f.play([&](const ff7_mods_prepare_progress &q) {
            if (q.phase != FF7_MODS_PREPARE_OLD_COPIES || q.files_done == 0) return;
            CHECK(!there(f.big + "/.ff7r-prepared"));
            if (exit) request_shutdown();
            else cancel = true;
        }, &cancel));
        reset_shutdown_for_tests();
        CHECK_EQ(f.files().size(), (size_t)13);   // of 15: big.iro's marker and one copy
        CHECK(!there(f.big + "/.ff7r-prepared") && is_file(f.small + "/.ff7r-prepared") && is_file(f.small + "/two.bin"));
        CHECK_EQ(logged("1 of 5 file(s) removed ("), 1);
        CHECK_EQ(logged(", stopped: the next Play goes on"), 1);
        CHECK(f.play());
        CHECK_EQ(f.files(), kLeft);   // (big.iro/.ff7r-prepared, written again by this Play's Prepare, has gone with the rest)
        CHECK_EQ(logged(", stopped: the next Play goes on"), 0);
        CHECK(f.play());
        CHECK_EQ(g_listed, 0);
        CHECK_EQ(logged("old mod files"), 0);
        CHECK(is_file(f.big + "/.ff7r-prepared"));   // this version's, for the files it unpacks
        f.profile(true);                             // off.iro on: only its folder is looked at
        CHECK(f.play());
        CHECK_EQ(g_listed, 1);
        CHECK(!there(f.off + "/o.bin") && is_file(f.off + "/.ff7r-stamp"));
    }
}

// Stopped in the first folder's last file: what is done is known, what is not is looked at again
TEST(stop_between_folders) {
    OldCache f;
    std::atomic<bool> cancel{false};
    CHECK(f.play([&](const ff7_mods_prepare_progress &q) { if (q.phase == FF7_MODS_PREPARE_OLD_COPIES && q.files_done == 4) cancel = true; }, &cancel));
    CHECK_EQ(logged("4 of 5 file(s) removed ("), 1);
    CHECK(f.play());
    CHECK_EQ(g_listed, 2);   // small.iro and its x/
    CHECK_EQ(logged("launcher: old mod files: 1 folder(s) looked at, 1 of 1 file(s) removed ("), 1);
}

// The console switched off in the middle: some copies gone, .ff7r-prepared gone, no list. The next Play finishes
TEST(killed_and_go_on) {
    OldCache f;
    const pid_t child = ::fork();
    if (child == 0) {
        f.play([](const ff7_mods_prepare_progress &q) { if (q.phase == FF7_MODS_PREPARE_OLD_COPIES && q.files_done == 2) ::_exit(7); });
        ::_exit(1);
    }
    int st = 0;
    CHECK(child > 0 && ::waitpid(child, &st, 0) == child && WIFEXITED(st) && WEXITSTATUS(st) == 7);
    CHECK_EQ(f.files().size(), (size_t)12);   // of 15: big.iro's marker and two copies
    CHECK(!there(f.big + "/.ff7r-prepared") && is_file(f.small + "/.ff7r-prepared") && !there(f.cleared));
    CHECK(f.play());
    CHECK_EQ(logged("launcher: old mod files: 2 folder(s) looked at, 3 of 3 file(s) removed ("), 1);
    CHECK_EQ(f.files(), kLeft);
    CHECK(f.play());
    CHECK_EQ(g_listed, 0);
}

// A folder that is done is looked at again when copies can have come back
TEST(marker_void_after_another_archive) {
    OldCache f;
    f.s.set_bool("cache_refresh", false);   // else the refresh deletes the changed mod's folder
    CHECK(f.play());
    f.old_copy();
    CHECK(f.play());
    CHECK_EQ(g_listed, 0);                  // (not known to have come back)
    struct timeval tv[2] = {{1700000000, 0}, {1700000000, 0}};
    CHECK(::utimes((f.p.mods() + "/small.iro").c_str(), tv) == 0);
    CHECK(f.play());
    CHECK(!there(f.small + "/two.bin"));
}
TEST(marker_void_after_a_run_with_the_knob_off) {
    OldCache f;
    CHECK(f.play());
    CHECK(is_file(f.cleared));
    put(f.p.config("env.txt"), "FF7_MODS_DIRECT=0\n");
    CHECK(f.play());                        // this Play unpacks them all again
    CHECK(is_file(f.small + "/two.bin") && is_file(f.big + "/field/deep/c.bin") && !there(f.cleared));
    CHECK_EQ(logged("old mod files"), 0);
    put(f.p.config("env.txt"), "FF7_MODS_DIRECT=1\n");
    CHECK(f.play());
    CHECK(!there(f.small + "/two.bin") && !there(f.big + "/field") && is_file(f.cleared));
    ::setenv("FF7_MODS_DIRECT", "0", 1);    // the game alone
    CHECK_EQ(f.game("two.bin"), f.small + "/two.bin");
    ::unsetenv("FF7_MODS_DIRECT");
    CHECK(!there(f.cleared));
    CHECK(f.play());
    CHECK(!there(f.small + "/two.bin"));
}
TEST(marker_void_after_the_version_before) {
    OldCache f;
    CHECK(f.play());
    ::unlink(f.cleared.c_str());            // 0.2.1's load: every name in the cache that is no mod's (prune_cache)
    f.old_copy();
    put(f.small + "/.ff7r-prepared", "ff7r-prepared 2 0 0 0 0 0 0 0\n");
    CHECK(f.play());
    CHECK(!there(f.small + "/two.bin") && !there(f.small + "/.ff7r-prepared"));
}
TEST(marker_void_after_the_device_refused) {
    OldCache f;
    CHECK(f.play());
    device(true);
    g_refuse = 2;
    CHECK_EQ(f.game("two.bin"), f.small + "/two.bin");   // small.iro's files are copies in that run
    g_refuse = 0;
    CHECK(f.play());
    CHECK(!there(f.small + "/two.bin"));
    // refused in Play itself: its copies stay, and it is not taken for done
    f.old_copy();
    ::unlink(f.cleared.c_str());
    g_refuse = 2;
    CHECK(f.play());
    CHECK(is_file(f.small + "/two.bin") && is_file(f.small + "/x/one.bin"));
    g_refuse = 0;
    CHECK(f.play());
    CHECK(!there(f.small + "/two.bin") && !there(f.small + "/x"));
}
TEST(marker_void_after_a_write) {
    OldCache f;
    CHECK(f.play());
    CHECK_EQ(f.game("two.bin", true), f.small + "/two.bin");
    CHECK(!there(f.cleared));
    put(f.small + "/two.bin", "changed by the game");
    CHECK_EQ(f.game("two.bin"), std::string("iro:/small.iro/two.bin"));
    CHECK(f.play());
    CHECK(!there(f.small + "/two.bin"));
}

// The knob off, in env.txt: nothing goes. The game reads that file anew: Play goes by it, not by what it was at the launcher's start
TEST(knob_off_removes_nothing) {
    OldCache f;
    const std::vector<std::string> was = f.files();
    for (const int mb : {Play::kPrepareEverythingMb, 0}) {
        f.s.set_int("modcache_prepare_mb", mb);
        put(f.p.config("env.txt"), "# mine\nFF7_MODS_DIRECT=1\nFF7_MODS_DIRECT=0\r\n");
        CHECK(f.play());
        CHECK_EQ(f.files(), was);
        CHECK(!there(f.cleared));
    }
    f.s.set_int("modcache_prepare_mb", Play::kPrepareEverythingMb);
    put(f.p.config("env.txt"), "# FF7_MODS_DIRECT=0\n");
    ::setenv("FF7_MODS_DIRECT", "0", 1);
    CHECK(f.play());
    CHECK_EQ(f.files(), kLeft);
}

// Prepare off: cleaned all the same. The mods are loaded for it only as long as a folder is not done
TEST(prepare_off_still_cleans) {
    OldCache f;
    f.s.set_int("modcache_prepare_mb", 0);
    CHECK(f.play());
    CHECK_EQ(logged("launcher: Play: mods not prepared (setting off)"), 1);
    CHECK_EQ(g_opens, 2);
    CHECK_EQ(f.files(), kLeft);
    CHECK(f.play());
    CHECK_EQ(g_opens, 0);
    CHECK_EQ(g_listed, 0);
    OldCache n(false);   // no mod has a folder yet: nothing to look for
    n.s.set_int("modcache_prepare_mb", 0);
    CHECK(n.play());
    CHECK_EQ(g_opens, 0);
}

// Prepare off: the dialog hears of it before the mods are loaded (that can take long), so B works from there on
TEST(prepare_off_can_be_skipped_from_the_start) {
    OldCache f;
    const std::vector<std::string> was = f.files();
    f.s.set_int("modcache_prepare_mb", 0);
    std::atomic<bool> cancel{false};
    std::vector<std::string> texts;
    CHECK(f.play([&](const ff7_mods_prepare_progress &q) { texts.push_back(Play::prepare_text(q)); cancel = true; }, &cancel));
    CHECK_EQ(texts, (std::vector<std::string>{"Looking for old mod files\xE2\x80\xA6"}));
    CHECK_EQ(g_opens, 0);
    CHECK_EQ(f.files(), was);
    CHECK(!there(f.cleared));
}

// The card does not give env.txt and does not say that it is missing either: the knob stays as it was at the launcher's start
TEST(knob_kept_when_env_txt_cannot_be_read) {
    OldCache f;
    const std::vector<std::string> was = f.files();
    ::setenv("FF7_MODS_DIRECT", "0", 1);
    put(f.p.config("env.txt"), "FF7_MODS_DIRECT=0\n");
    CHECK(::chmod(f.td.at("config").c_str(), 0) == 0);
    f.play();   // (env.txt cannot be written either: this Play fails after the step)
    CHECK(::chmod(f.td.at("config").c_str(), 0755) == 0);
    CHECK_EQ(f.files(), was);
}

// Skip or the exit before it, the cache cleared at close, no mod on: nothing goes
TEST(not_when_skipped_or_not_wanted) {
    for (const int mb : {Play::kPrepareEverythingMb, 0}) {
        OldCache f;
        const std::vector<std::string> was = f.files();
        f.s.set_int("modcache_prepare_mb", mb);
        std::atomic<bool> cancel{true};
        CHECK(f.play(nullptr, &cancel));
        CHECK_EQ(f.files(), was);
        cancel = false;
        if (mb) {   // B while it prepares
            CHECK(f.play([&](const ff7_mods_prepare_progress &q) { if (q.mods_total) cancel = true; }, &cancel));
            CHECK_EQ(f.files(), was);
        }
        request_shutdown();
        CHECK(f.play());
        reset_shutdown_for_tests();
        CHECK_EQ(f.files(), was);
        f.s.set_bool("modcache_clear_on_close", true);
        CHECK(f.play());
        CHECK_EQ(f.files(), was);
        f.s.set_bool("modcache_clear_on_close", false);
        f.profile(false, "none");
        CHECK(f.play());
        CHECK_EQ(f.files(), was);
        CHECK_EQ(logged("old mod files"), 0);
        f.profile(false);
        CHECK(f.play());
        CHECK_EQ(f.files(), kLeft);
    }
}

// A folder without a stamp ("not trusted" at every load): deleted once nothing is left in it, so the next load makes and
// stamps it; with a file in use left it stays, and stays not trusted
TEST(folder_without_a_stamp) {
    OldCache f;
    f.s.set_int("modcache_prepare_mb", 0);   // (Prepare empties and stamps one with files to unpack)
    put(f.big + "/save00.ff7", "the player's save");
    ::unlink((f.big + "/.ff7r-stamp").c_str());
    ::unlink((f.small + "/.ff7r-stamp").c_str());
    CHECK(f.play());
    CHECK(!there(f.small));
    CHECK_EQ(f.files(), (std::vector<std::string>{"big.iro/ff7input.cfg", "big.iro/packed/z.bin", "off.iro/.ff7r-prepared",
                                                 "off.iro/.ff7r-stamp", "off.iro/o.bin"}));
    CHECK_EQ(slurp(f.p.saves() + "/save00.ff7"), std::string("the player's save"));
    CHECK_EQ(f.game("two.bin"), std::string("iro:/small.iro/two.bin"));
    CHECK(is_file(f.small + "/.ff7r-stamp") && !there(f.big + "/.ff7r-stamp"));
    CHECK(f.play());
    CHECK_EQ(g_opens, 0);
}

// Something that cannot be deleted: Play goes on, no copy of that folder goes while .ff7r-prepared is there, and the next
// Play tries again
TEST(what_cannot_be_deleted) {
    OldCache f;
    CHECK(::chmod(f.small.c_str(), 0555) == 0);
    CHECK(f.play());
    CHECK(is_file(f.small + "/.ff7r-prepared") && is_file(f.small + "/two.bin") && is_file(f.small + "/x/one.bin"));
    CHECK(!there(f.big + "/field"));
    CHECK(::chmod(f.small.c_str(), 0755) == 0);
    CHECK(f.play());
    CHECK_EQ(logged("1 folder(s) looked at, 2 of 2 file(s) removed (3 bytes)"), 1);
    CHECK(!there(f.small + "/two.bin"));
}

// A folder without a stamp whose own files cannot be deleted: it is still there, so it is not done
TEST(folder_that_cannot_go_is_not_done) {
    OldCache f;
    f.s.set_int("modcache_prepare_mb", 0);
    CHECK(f.play());
    ::unlink((f.small + "/.ff7r-stamp").c_str());
    put(f.small + "/.ff7r-sizes", "sizes");
    ::unlink(f.cleared.c_str());
    CHECK(::chmod(f.small.c_str(), 0555) == 0);
    CHECK(f.play());
    CHECK(::chmod(f.small.c_str(), 0755) == 0);
    CHECK(is_file(f.small + "/.ff7r-sizes") && slurp(f.cleared).find("small.iro") == std::string::npos);
    CHECK(slurp(f.cleared).find("big.iro") != std::string::npos);
    CHECK(f.play());
    CHECK(!there(f.small) && slurp(f.cleared).find("small.iro") != std::string::npos);
}

// A subfolder that the deletes have emptied and that cannot be deleted itself: the mod's folder is not done
TEST(subfolder_that_cannot_go_is_not_done) {
    OldCache f;
    for (const char *n : {"/.ff7r-prepared", "/two.bin"}) ::unlink((f.small + n).c_str());
    f.s.set_int("modcache_prepare_mb", 0);
    CHECK(::chmod(f.small.c_str(), 0555) == 0);
    CHECK(f.play());
    CHECK(::chmod(f.small.c_str(), 0755) == 0);
    CHECK(is_dir(f.small + "/x") && !there(f.small + "/x/one.bin"));
    CHECK(slurp(f.cleared).find("small.iro") == std::string::npos && slurp(f.cleared).find("big.iro") != std::string::npos);
    CHECK(f.play());
    CHECK(!there(f.small + "/x") && slurp(f.cleared).find("small.iro") != std::string::npos);
}

// A folder that the card does not list to its end, with a stamp and without: nothing known of it, so it stays and is not done
TEST(folder_that_cannot_be_listed_is_not_done) {
    for (const bool stamp : {true, false}) {
        OldCache f;
        f.s.set_int("modcache_prepare_mb", 0);
        if (!stamp) ::unlink((f.small + "/.ff7r-stamp").c_str());
        f.on_listing = [&](const std::string &dir) { return dir == f.small ? Listed::Failed : Listed::Whole; };
        CHECK(f.play());
        CHECK(is_file(f.small + "/two.bin") && is_file(f.small + "/x/one.bin") && is_file(f.small + "/.ff7r-prepared"));
        CHECK_EQ(is_file(f.small + "/.ff7r-stamp"), stamp);
        CHECK(!there(f.big + "/field") && slurp(f.cleared).find("big.iro") != std::string::npos);
        CHECK(slurp(f.cleared).find("small.iro") == std::string::npos);
        f.on_listing = nullptr;
        CHECK(f.play());
        CHECK_EQ(is_dir(f.small), stamp);
        CHECK(!there(f.small + "/two.bin") && slurp(f.cleared).find("small.iro") != std::string::npos);
    }
}

// The same when the card cannot even say whether the folder is there
TEST(folder_that_cannot_be_looked_up_is_not_done) {
    OldCache f;
    f.on_listing = [&](const std::string &dir) {   // big.iro's last folder: small.iro is looked up next
        if (dir == f.big + "/field/deep") CHECK(::chmod(f.p.modcache().c_str(), 0600) == 0);
        return dir == f.big + "/field/deep" ? Listed::Failed : Listed::Whole;
    };
    CHECK(f.play([&](const ff7_mods_prepare_progress &q) {
        if (q.phase == FF7_MODS_PREPARE_OLD_COPIES && q.files_total) CHECK(::chmod(f.p.modcache().c_str(), 0755) == 0);
    }));
    CHECK(::chmod(f.p.modcache().c_str(), 0755) == 0);
    CHECK(is_file(f.cleared) && is_file(f.small + "/two.bin"));
    CHECK(slurp(f.cleared).find("small.iro") == std::string::npos);
    f.on_listing = nullptr;
    CHECK(f.play());
    CHECK_EQ(f.files(), kLeft);
}

// Nothing to delete: no lines of a delete
TEST(no_delete_no_lines) {
    OldCache f;
    CHECK(f.play());
    CHECK_EQ(logged("old copies of mod files in "), 2);   // its start and its end
    ::unlink(f.cleared.c_str());
    CHECK(f.play());
    CHECK_EQ(logged("old copies of mod files in "), 0);
    CHECK_EQ(logged("launcher: old mod files: 2 folder(s) looked at, 0 of 0 file(s) removed (0 bytes) in "), 1);
}

// The mod cache, or a mod's folder in it, that is a link: not followed
TEST(linked_folders_are_left) {
    OldCache f;
    CHECK(::rename(f.small.c_str(), f.td.at("elsewhere").c_str()) == 0);
    CHECK(::symlink(f.td.at("elsewhere").c_str(), f.small.c_str()) == 0);
    CHECK(f.play());
    CHECK(is_file(f.td.at("elsewhere/two.bin")) && is_file(f.td.at("elsewhere/.ff7r-prepared")));
    CHECK(!there(f.big + "/field"));
    OldCache g;
    CHECK(::rename(g.p.modcache().c_str(), g.td.at("elsewhere").c_str()) == 0);
    CHECK(::symlink(g.td.at("elsewhere").c_str(), g.p.modcache().c_str()) == 0);
    CHECK(g.play());
    CHECK(is_file(g.td.at("elsewhere/small.iro/two.bin")) && is_file(g.td.at("elsewhere/big.iro/field/a.bin")));
}

TEST(old_copies_text) {
    ff7_mods_prepare_progress q{};
    q.phase = FF7_MODS_PREPARE_OLD_COPIES;
    CHECK_EQ(Play::prepare_text(q), "Looking for old mod files\xE2\x80\xA6");
    q.files_done = 12000;
    q.files_total = 48000;
    CHECK_EQ(Play::prepare_text(q, 3), "Removing old mod files: 12,000 of 48,000");
    CHECK_EQ(std::string(Play::prepare_hint(q.phase)),
             "This is needed only once after the update. Press B to skip: the rest goes the next time you play.");
    for (const int phase : {FF7_MODS_PREPARE_CHECKING, FF7_MODS_PREPARE_UNPACKING, FF7_MODS_PREPARE_REMOVING})
        CHECK_EQ(std::string(Play::prepare_hint(phase)), "This happens once, and again only when you change mods. Press B to skip: the game then "
                                                         "unpacks the rest when it first needs them.");
}
