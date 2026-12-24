// test_cache_count.cpp: the mod cache's size in Settings (fix E: opening Settings froze a Switch 1 with large unpacked mods for
// 10+ seconds, HOME too), and the launcher's other walks of folders with thousands of files. A walk takes types and sizes from
// the listing (fsutil's list_entries), with no lookup per file; there is one count at a time (cache_count.hpp).
#include "check.hpp"

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <atomic>

#include "cache_count.hpp"
#include "cache_refresh.hpp"
#include "cancel.hpp"
#include "file_browser.hpp"
#include "log.hpp"
#include "mod_trim.hpp"
#include "paths.hpp"

using namespace ff7l;
using ff7l_test::TempDir;

extern "C" int ff7l_test_rename(const char *a, const char *b) { return rename(a, b); }

// Every lookup by path that the core makes: this binary's own stat and lstat stand in for libc's
static std::atomic<int> g_lookups{0};
extern "C" int stat(const char *p, struct stat *st) { g_lookups++; return fstatat(AT_FDCWD, p, st, 0); }
extern "C" int lstat(const char *p, struct stat *st) { g_lookups++; return fstatat(AT_FDCWD, p, st, AT_SYMLINK_NOFOLLOW); }

namespace {
void put(const std::string &p, const std::string &text) {
    std::string e;
    CHECK(write_atomic(p, text, &e));
}

// The console's listing: each entry with its type and size, no lookup by path counted
std::atomic<int> g_listed{0};
Listed console_list(const std::string &dir, const EachEntry &each) {
    g_listed++;
    DIR *d = opendir(dir.c_str());
    if (!d) return Listed::Failed;
    Listed r = Listed::Whole;
    while (const dirent *e = readdir(d)) {
        const std::string n = e->d_name;
        if (n == "." || n == "..") continue;
        struct stat st;
        if (fstatat(dirfd(d), e->d_name, &st, AT_SYMLINK_NOFOLLOW) != 0) continue;
        const bool file = S_ISREG(st.st_mode);
        if (!each({n, file ? 'f' : S_ISDIR(st.st_mode) ? 'd' : '\0', file ? (uint64_t)st.st_size : 0})) { r = Listed::Stopped; break; }
    }
    closedir(d);
    return r;
}
struct ConsoleList {
    ConsoleList() { g_listed = 0; g_lookups = 0; set_dir_lister_for_tests(console_list); }
    ~ConsoleList() { set_dir_lister_for_tests(nullptr); }
};

// tree_bytes as it was before the fix: the totals must not change
uint64_t old_tree_bytes(const std::string &path) {
    struct stat st;
    if (fstatat(AT_FDCWD, path.c_str(), &st, AT_SYMLINK_NOFOLLOW) != 0) return 0;
    if (S_ISREG(st.st_mode)) return (uint64_t)st.st_size;
    if (!S_ISDIR(st.st_mode)) return 0;
    uint64_t sum = 0;
    for (const std::string &n : list_dir(path)) sum += old_tree_bytes(path + "/" + n);
    return sum;
}

std::vector<std::string> g_lines;
struct Lines {
    Lines() { g_lines.clear(); set_log_hook_for_tests([](const char *l) { g_lines.push_back(l); }); }
    ~Lines() { set_log_hook_for_tests(nullptr); }
};
int lines_with(const std::string &part) {
    int n = 0;
    for (const std::string &l : g_lines) n += l.find(part) != std::string::npos;
    return n;
}

// 20 folders of 30 files in modcache/, one in cache/modfiles/
void fill(const Paths &p) {
    for (int d = 0; d < 20; d++)
        for (int f = 0; f < 30; f++) put(p.modcache() + "/m" + std::to_string(d) + "/f" + std::to_string(f), "abc");
    put(p.cache("modfiles") + "/m/x", "12345");
}
}  // namespace

TEST(count_makes_no_lookup_per_file) {
    TempDir td;
    const Paths p{td.path()};
    fill(p);
    {
        ConsoleList c;
        CHECK_EQ(CacheRefresh::cache_bytes(p), 20LL * 30 * 3 + 5);
        CHECK_EQ(g_listed.load(), 1 + 20 + 1 + 1);   // each folder listed once
        CHECK(g_lookups.load() <= 2);                // the two folders themselves (a link there is not followed)
    }
}

TEST(count_totals_as_before) {
    TempDir td;
    const Paths p{td.path()};
    put(p.modcache() + "/a/b/c/deep", "0123456789");
    put(p.modcache() + "/a/top", "xyz");
    put(p.modcache() + "/loose", "1");
    put(p.modcache() + "/a/zero", "");
    CHECK(make_dirs(p.modcache() + "/empty/also"));
    put(p.cache("modfiles") + "/k/f", "four");
    put(td.at("outside/big"), std::string(5000, 'o'));
    CHECK_EQ(symlink(td.at("outside").c_str(), (p.modcache() + "/a/dirlink").c_str()), 0);
    CHECK_EQ(symlink(td.at("outside/big").c_str(), (p.modcache() + "/a/filelink").c_str()), 0);
    const std::string huge = p.modcache() + "/a/huge";   // 5 GB, all of it a hole
    put(huge, "");
    CHECK_EQ(truncate(huge.c_str(), 5LL << 30), 0);
    const long long want = (long long)(old_tree_bytes(p.modcache()) + old_tree_bytes(p.cache("modfiles")));
    CHECK_EQ(want, (5LL << 30) + 10 + 3 + 1 + 4);
    CHECK_EQ(CacheRefresh::cache_bytes(p), want);   // the platform's own listing
    ConsoleList c;
    CHECK_EQ(CacheRefresh::cache_bytes(p), want);
}

TEST(count_of_nothing) {
    TempDir td;
    const Paths p{td.path()};
    CHECK_EQ(CacheRefresh::cache_bytes(p), 0LL);   // no folder yet
    put(td.at("elsewhere/f"), "outside");
    CHECK_EQ(symlink(td.at("elsewhere").c_str(), p.modcache().c_str()), 0);
    CHECK_EQ(CacheRefresh::cache_bytes(p), 0LL);   // a link in its place: not followed
}

TEST(count_stops_in_a_big_folder) {
    TempDir td;
    const Paths p{td.path()};
    CHECK(make_dirs(p.modcache() + "/big"));
    int given = 0;
    set_dir_lister_for_tests([&](const std::string &dir, const EachEntry &each) {
        if (dir != p.modcache() + "/big") return each({"big", 'd', 0}) ? Listed::Whole : Listed::Stopped;
        for (int i = 0; i < 50000; i++) {
            given++;
            if (!each({"f" + std::to_string(i), 'f', 1})) return Listed::Stopped;
        }
        return Listed::Whole;
    });
    Lines l;
    CHECK_EQ(CacheRefresh::cache_bytes(p, [&] { return given >= 100; }), -1LL);
    CHECK(given > 0 && given <= 101);
    CHECK_EQ(lines_with("stopped"), 1);
    given = 0;
    request_shutdown();   // the exit, or Play's commit
    CHECK_EQ(CacheRefresh::cache_bytes(p), -1LL);
    reset_shutdown_for_tests();
    CHECK(given <= 1);
    set_dir_lister_for_tests(nullptr);
}

TEST(count_says_one_line) {
    TempDir td;
    const Paths p{td.path()};
    fill(p);
    Lines l;
    CacheRefresh::cache_bytes(p);
    CHECK_EQ(g_lines.size(), (size_t)1);
    CHECK_EQ(lines_with("launcher: mod cache counted: 601 files, 23 folders, 1805 bytes in "), 1);
    CHECK_EQ(lines_with(" ms of it paused)"), 1);
    CHECK_EQ(lines_with("could not be read"), 0);
    g_lines.clear();
    set_dir_lister_for_tests([](const std::string &, const EachEntry &) { return Listed::Failed; });
    CacheRefresh::cache_bytes(p);
    set_dir_lister_for_tests(nullptr);
    CHECK_EQ(lines_with("2 folder(s) could not be read"), 1);
    CHECK_EQ(g_lines.size(), (size_t)1);   // the count's own line says it: no other
}

// A count that could not read a folder shows what it found, and is not kept: the next visit counts again
TEST(a_count_with_an_unread_folder_is_not_kept) {
    TempDir td;
    const Paths p{td.path()};
    fill(p);
    CacheCount c;
    c.shown = 1;
    auto visit = [&] { c.ask(CacheRefresh::changes(), false); return c.start(CacheRefresh::changes(), true); };
    CHECK(visit());
    set_dir_lister_for_tests([&](const std::string &dir, const EachEntry &each) {
        return dir == p.modcache() + "/m3" ? Listed::Failed : console_list(dir, each);
    });
    c.ended(CacheRefresh::cache_bytes(p));
    set_dir_lister_for_tests(nullptr);
    CHECK_EQ(c.bytes, 19LL * 30 * 3 + 5);                       // shown now, not started over without end
    CHECK(!c.start(CacheRefresh::changes(), true));
    CHECK(visit());
    c.ended(CacheRefresh::cache_bytes(p));
    CHECK_EQ(c.bytes, 20LL * 30 * 3 + 5);
    CHECK(!visit());                                            // a whole one is kept
}

// ---- one count at a time (cache_count.hpp)

TEST(two_visits_make_one_count) {
    CacheCount c;
    int started = 0;
    auto visit = [&] { c.shown++; c.ask(1, false); started += c.start(1, true); };
    visit();
    CHECK_EQ(started, 1);
    c.shown--;   // left while it counts, and back, and the row pressed
    visit();
    c.ask(1, true);
    started += c.start(1, true);
    CHECK_EQ(started, 1);
    CHECK(!c.stop.load());   // it goes on: the page now shown takes its result
    c.ended(70);
    CHECK_EQ(c.bytes, 70LL);
    CHECK(!c.start(1, true));
}

TEST(known_total_is_shown_at_once) {
    CacheCount c;
    c.shown = 1;
    c.ask(1, false);
    CHECK(c.start(1, true));
    c.ended(70);
    c.shown = 0;
    c.shown = 1;
    c.ask(1, false);            // the next visit
    CHECK_EQ(c.bytes, 70LL);
    CHECK(!c.start(1, true));
    c.ask(1, true);             // the row pressed: again
    CHECK_EQ(c.bytes, -1LL);
    CHECK(c.start(1, true));
    c.ended(71);
    c.ask(2, false);            // the cache changed since
    CHECK_EQ(c.bytes, -1LL);
    CHECK(c.start(2, true));
}

TEST(a_count_from_before_a_change_starts_over) {
    CacheCount c;
    c.shown = 1;
    c.ask(1, false);
    CHECK(c.start(1, true));
    c.ask(2, false);            // a visit after a change, while the old count runs: that one stops
    CHECK(c.stop.load());
    CHECK(!c.start(2, true));   // never two
    c.ended(-1);
    CHECK(c.start(2, true));
    CHECK(!c.stop.load());
}

TEST(play_and_clear_stop_the_count) {
    CacheCount c;
    c.shown = 1;
    c.ask(1, false);
    CHECK(c.start(1, true));
    c.drop();
    CHECK(c.stop.load());
    c.ended(12);                // it had just ended: its total is from before
    CHECK_EQ(c.bytes, -1LL);
    CHECK(!c.start(2, false));  // not while the clear or Play's write runs
    CHECK(c.start(2, true));    // then, if a page still shows it
    c.drop();
    c.ended(-1);
    c.shown = 0;
    CHECK(!c.start(3, true));   // nobody looks: none
}

// what makes a known total old: every delete and move of the cache's files
TEST(changes_of_the_cache) {
    TempDir td;
    const Paths p{td.path()};
    fill(p);
    unsigned was = CacheRefresh::changes();
    auto moved = [&] { const unsigned now = CacheRefresh::changes(); const bool m = now != was; was = now; return m; };
    CacheRefresh::cache_bytes(p);
    CHECK(!moved());                                        // a count changes nothing
    CHECK(CacheRefresh::remove_mod_cache(p, "m1"));         // a trim, a changed mod
    CHECK(moved());
    CHECK(CacheRefresh::set_aside(p, p.modcache() + "/m2"));   // a mod removed or updated
    CHECK(moved());
    CHECK(CacheRefresh::remove_set_aside(p));
    CHECK(moved());
    CHECK(CacheRefresh::remove_set_aside(p));               // nothing left to delete
    CHECK(!moved());
    CHECK(CacheRefresh::clear(p));
    CHECK(moved());
}

// ---- the other walks

// A folder that is not read to its end gives a short list: said, in one line however many there are
TEST(a_failed_listing_says_one_line) {
    TempDir td;
    for (int i = 0; i < 20; i++) put(td.at("u/d" + std::to_string(i) + "/f"), "x");
    set_dir_lister_for_tests([&](const std::string &dir, const EachEntry &each) {
        return dir == td.at("u") ? console_list(dir, each) : Listed::Failed;
    });
    Lines l;
    CHECK_EQ(find_file(td.at("u"), [](const std::string &n) { return n == "f"; }), std::string());
    CHECK_EQ(lines_with("launcher: " + td.at("u/d0") + " could not be read to its end (more within 10 s are counted, not named)"), 1);
    CHECK_EQ(g_lines.size(), (size_t)1);
    set_dir_lister_for_tests(nullptr);
    CHECK_EQ(find_file(td.at("u"), [](const std::string &n) { return n == "f"; }), td.at("u/d0/f"));
    CHECK_EQ(g_lines.size(), (size_t)1);
}

TEST(find_file_makes_no_lookup_per_file) {
    TempDir td;
    for (int i = 0; i < 300; i++) put(td.at("u/data/f" + std::to_string(i)), "x");
    put(td.at("u/zz/MOD.xml"), "deep");
    put(td.at("u/data/sub/mod.XML"), "deeper");
    put(td.at("u/zz.iro/not_it"), "a folder with the name");
    ConsoleList c;
    auto is = [](const char *n) { return [n](const std::string &l) { return l == n; }; };
    CHECK_EQ(find_file(td.at("u"), is("mod.xml")), td.at("u/data/sub/mod.XML"));   // by name, files before subfolders
    CHECK_EQ(find_file(td.at("u"), is("zz.iro")), std::string());
    CHECK_EQ(g_lookups.load(), 0);
}

TEST(browser_makes_no_lookup_per_file) {
    TempDir td;
    for (int i = 0; i < 300; i++) put(td.at("d/f" + std::to_string(i)), "x");
    put(td.at("d/saves.zip"), "12345");
    CHECK(make_dirs(td.at("d/folder")));
    ConsoleList c;
    const std::vector<BrowseEntry> es = browse(td.at("d"));
    CHECK_EQ(es.size(), (size_t)2);
    CHECK(es.size() == 2 && es[0].name == "folder" && es[0].dir && es[1].name == "saves.zip" && es[1].size == 5);
    CHECK_EQ(g_lookups.load(), 0);
}

TEST(trim_makes_no_lookup_per_file) {
    TempDir td;
    const std::string mods = td.at("mods"), m = mods + "/fold";
    put(m + "/mod.xml", "<ModInfo><ID>t</ID><Name>T</Name><ConfigOption><Type>Bool</Type><Default>0</Default><ID>S</ID><Name>S</Name>"
                        "</ConfigOption><ModFolder Folder=\"base\"/><ModFolder Folder=\"alt\" ActiveWhen=\"S = 1\"/></ModInfo>");
    for (int i = 0; i < 300; i++) put(m + "/alt/f" + std::to_string(i), "ab");
    put(m + "/base/keep", "k");
    ConsoleList c;
    trim_begin();
    const std::string dry = run_trim(m, {{"s", 0}}, mods, false);
    CHECK(dry.find("\"files\":300,\"bytes\":600") != std::string::npos);
    CHECK(g_lookups.load() < 20);
    const std::string run = run_trim(m, {{"s", 0}}, mods, true);
    CHECK(run.find("\"files\":300,\"bytes\":600") != std::string::npos);
    CHECK(g_lookups.load() < 40);
    CHECK(!is_dir(m + "/alt"));
    CHECK(is_file(m + "/base/keep"));
}

TEST(remove_tree_makes_no_lookup_per_file) {
    TempDir td;
    for (int i = 0; i < 300; i++) put(td.at("r/a/f" + std::to_string(i)), "x");
    put(td.at("outside/keep"), "k");
    CHECK_EQ(symlink(td.at("outside").c_str(), td.at("r/a/link").c_str()), 0);
    ConsoleList c;
    CHECK(remove_tree(td.at("r")));
    CHECK(g_lookups.load() <= 2);   // the folder itself, before and after
    CHECK(is_file(td.at("outside/keep")));
    CHECK(remove_tree(td.at("r")));   // already gone
}
