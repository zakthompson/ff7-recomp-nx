// test_trim.cpp: Task 11 of M4b: the Mod Trimmer (mod_trim.cpp, ModTrimmer.java) and the cache refresh. Every fixture is
// generated here (no game bytes): folder mods and .iro archives whose mod.xml has folders keyed on an option.
#include "check.hpp"

#include <cstdio>
#include <cstdlib>
#include <atomic>
#include <chrono>
#include <functional>
#include <map>
#include <thread>
#include <sys/stat.h>
#include <unistd.h>

#include "cache_refresh.hpp"
#include "cancel.hpp"
#include "mods.h"
#include "fsutil.hpp"
#include "iro.hpp"
#include "json.hpp"
#include "log.hpp"
#include "mod_catalog.hpp"
#include "mod_library.hpp"
#include "mod_trim.hpp"
#include "mod_trimmer.hpp"
#include "paths.hpp"
#include "settings.hpp"
#include "uninstall.hpp"

// the Mac's rename replaces, as ff7_rename_replace wants (tools/test_launcher.sh: -DFF7_RENAME_IMPL)
// The default is a plain rename. A test can install a stand-in for Horizon's: it refuses to replace an existing target
// (EEXIST, which ff7_rename_replace answers by unlinking the target and retrying) and can fail chosen renames.
static std::function<int(const char *, const char *)> g_rename_hook;
extern "C" int ff7l_test_rename(const char *a, const char *b) { return g_rename_hook ? g_rename_hook(a, b) : rename(a, b); }

using namespace ff7l;
using nlohmann::json;
using ff7l_test::TempDir;

namespace {

void put(const std::string &p, const std::string &text) {
    std::string e;
    CHECK(write_atomic(p, text, &e));
}
std::string slurp(const std::string &p) { bool ok = false; std::string s = read_file(p, &ok); CHECK(ok); return s; }

// "Style" picks alt (1); Fps is set to match the frame rate; ffnx_foo is an FFNx.toml value; the language can change in
// Settings. base is always on. previews\* are pictures mod.xml names.
const char *MOD_XML =
    "<?xml version=\"1.0\"?><ModInfo><ID>trim-a</ID><Name>Trim A</Name><PreviewFile>previews\\a.png</PreviewFile>"
    "<ConfigOption><Type>List</Type><Default>0</Default><ID>Style</ID><Name>Style</Name>"
    "<Option Value=\"0\" Name=\"A\" PreviewFile=\"previews\\s0.png\"/><Option Value=\"1\" Name=\"B\" PreviewFile=\"alt\\pic.png\"/></ConfigOption>"
    "<ConfigOption><Type>Bool</Type><Default>0</Default><ID>Fps</ID><Name>Fps</Name></ConfigOption>"
    "<ModFolder Folder=\"base\"/>"
    "<ModFolder Folder=\"alt\" ActiveWhen=\"Style = 1\"/>"
    "<ModFolder Folder=\"ffx\" ActiveWhen=\"ffnx_foo = 1\"/>"
    "<ModFolder Folder=\"fps60\" ActiveWhen=\"Fps = 1\"/>"
    "<ModFolder Folder=\"lang\"><ActiveWhen><GameLanguage>fr</GameLanguage></ActiveWhen></ModFolder>"
    "<FFNxConfig><ff7_fps_limiter Fps=\"1\">1</ff7_fps_limiter></FFNxConfig>"
    "</ModInfo>";

using Files = std::vector<std::pair<std::string, std::string>>;   // name (with '/'), bytes
Files mod_files() {
    return {{"mod.xml", MOD_XML},
            {"readme.txt", "read me"},
            {"previews/a.png", "pic a"},
            {"previews/s0.png", "pic s0"},
            {"alt/pic.png", "alt picture"},
            {"alt/y.bin", "dropped y bytes"},
            {"alt/sub/z.bin", "dropped z"},
            {"base/x.bin", "base bytes"},
            {"ffx/f.bin", "ffnx folder"},
            {"fps60/g.bin", "frame rate folder"},
            {"lang/l.bin", "language folder"},
            {"other/o.bin", "outside declared folders"}};
}
const OptionValues STYLE0 = {{"style", 0}};

void make_folder_mod(const std::string &path) {
    for (const auto &f : mod_files()) put(path + "/" + f.first, f.second);
}

// IRO 0x10002 (what tests/mods/make_test_mods.py writes), names with backslashes, every entry stored raw
void make_iro(const std::string &path, const Files &files, const std::string &filler = "") {
    std::string data(16, '\0');
    struct E { std::string name; size_t off, len; };
    std::vector<E> es;
    for (const auto &f : files) {
        es.push_back({f.first, data.size(), f.second.size()});
        data += f.second;
    }
    if (!filler.empty()) { es.push_back({"base\\big.bin", data.size(), filler.size()}); data += filler; }
    const uint32_t dir = (uint32_t)data.size();
    auto le = [&](uint64_t v, int n) { for (int i = 0; i < n; i++) data += (char)(v >> (8 * i)); };
    le((uint32_t)es.size(), 4);
    for (const E &e : es) {
        std::string n;
        for (char c : e.name) { n += c == '/' ? '\\' : c; n += '\0'; }
        le(4 + n.size() + 16, 2);
        le(n.size(), 2);
        data += n;
        le(0, 4);
        le(e.off, 8);
        le(e.len, 4);
    }
    const uint32_t hdr[4] = {0x534F5249, 0x10002, 0, dir};
    for (int i = 0; i < 4; i++) for (int b = 0; b < 4; b++) data[i * 4 + b] = (char)(hdr[i] >> (8 * b));
    put(path, data);
}
Files iro_files() {
    Files v;
    for (const auto &f : mod_files()) {
        std::string n = f.first;
        for (char &c : n) if (c == '/') c = '\\';
        v.push_back({n, f.second});
    }
    return v;
}

// every file under dir -> its size, to see that nothing changed
void snapshot(const std::string &dir, const std::string &rel, std::map<std::string, std::string> &out) {
    for (const std::string &n : list_dir(dir)) {
        const std::string p = dir + "/" + n, r = rel.empty() ? n : rel + "/" + n;
        if (is_dir(p)) { out[r] = "<dir>"; snapshot(p, r, out); }
        else out[r] = slurp(p);
    }
}
std::map<std::string, std::string> snap(const std::string &dir) {
    std::map<std::string, std::string> m;
    snapshot(dir, "", m);
    return m;
}
json run(const std::string &path, const OptionValues &o, const std::string &mods, bool go) {
    trim_begin();
    return json::parse(run_trim(path, o, mods, go));
}

}  // namespace

TEST(trim_dry_run_lists) {
    TempDir td;
    const std::string mods = td.at("mods"), m = mods + "/fold";
    make_folder_mod(m);
    const auto before = snap(td.path());
    json j = run(m, STYLE0, mods, false);
    CHECK(!j.contains("error"));
    CHECK_EQ(j["kind"].get<std::string>(), "folder");
    CHECK_EQ(j["files"].get<int>(), 2);   // alt/y.bin and alt/sub/z.bin; the preview alt/pic.png stays
    CHECK_EQ(j["bytes"].get<int>(), 15 + 9);
    CHECK_EQ(j["dropped"].size(), (size_t)1);
    CHECK_EQ(j["dropped"][0].get<std::string>(), "alt");
    CHECK(snap(td.path()) == before);   // nothing on disk changed
    // the archive form: the file is byte-identical and no .trimming appears
    make_iro(mods + "/pack.iro", iro_files());
    const std::string iro_before = slurp(mods + "/pack.iro");
    json k = run(mods + "/pack.iro", STYLE0, mods, false);
    CHECK_EQ(k["kind"].get<std::string>(), "iro");
    CHECK_EQ(k["files"].get<int>(), 2);
    CHECK_EQ(slurp(mods + "/pack.iro"), iro_before);
    CHECK(!is_file(mods + "/pack.iro.trimming"));
}

TEST(trim_run_folder) {
    TempDir td;
    const std::string mods = td.at("mods"), m = mods + "/fold";
    make_folder_mod(m);
    json j = run(m, STYLE0, mods, true);
    CHECK(!j.contains("error"));
    CHECK_EQ(j["files"].get<int>(), 2);
    CHECK(!is_file(m + "/alt/y.bin"));
    CHECK(!is_dir(m + "/alt/sub"));   // emptied folders go
    // kept: the previews (also the one inside alt), mod.xml, what lies outside the declared folders, the ffnx_* folder,
    // the language folder, the frame-rate option's folder, the always-on folder
    for (const char *k : {"mod.xml", "readme.txt", "previews/a.png", "previews/s0.png", "alt/pic.png", "base/x.bin", "ffx/f.bin",
                          "fps60/g.bin", "lang/l.bin", "other/o.bin"})
        CHECK(is_file(m + "/" + k));
    CHECK_EQ(j["keptFiles"].get<int>(), 10);
    // chosen Style=1 keeps alt, drops nothing else that is keyed on Style
    TempDir t2;
    make_folder_mod(t2.at("mods/f2"));
    json k = run(t2.at("mods/f2"), OptionValues{{"style", 1}}, t2.at("mods"), true);
    CHECK_EQ(k["files"].get<int>(), 0);
    CHECK(is_file(t2.at("mods/f2/alt/y.bin")));
}

TEST(trim_run_iro_rewrites) {
    TempDir td;
    const std::string mods = td.at("mods"), path = mods + "/pack.iro";
    make_iro(path, iro_files(), std::string(70000, 'q'));
    json j = run(path, STYLE0, mods, true);
    CHECK(!j.contains("error"));
    CHECK_EQ(j["files"].get<int>(), 2);
    CHECK(!is_file(path + ".trimming"));   // renamed over the original
    ff7mods::IroArchive a;
    CHECK(a.open(path));
    CHECK(a.find("alt\\y.bin") == nullptr);
    CHECK(a.find("alt\\sub\\z.bin") == nullptr);
    size_t kept = 0;
    for (const auto &f : iro_files()) {
        if (f.first.rfind("alt\\y", 0) == 0 || f.first.rfind("alt\\sub", 0) == 0) continue;
        std::vector<uint8_t> v;
        CHECK(a.read(f.first, v));
        CHECK_EQ(std::string(v.begin(), v.end()), f.second);
        kept++;
    }
    std::vector<uint8_t> big;
    CHECK(a.read("base\\big.bin", big));
    CHECK_EQ(big.size(), (size_t)70000);
    CHECK_EQ(a.entries().size(), kept + 1);
}

TEST(trim_cancel) {
    TempDir td;
    const std::string mods = td.at("mods"), path = mods + "/pack.iro";
    make_iro(path, iro_files(), std::string(3 << 20, 'q'));
    const std::string before = slurp(path);
    set_trim_step_hook_for_tests([] { trim_cancel(); return true; });   // mid-run: the first copy step
    json j = run(path, STYLE0, mods, true);
    set_trim_step_hook_for_tests(nullptr);
    CHECK_EQ(j["error"].get<std::string>(), "cancelled");
    CHECK_EQ(slurp(path), before);   // byte-identical
    CHECK(!is_file(path + ".trimming"));
    // a write that fails (no space) leaves the same state
    set_free_space_for_tests([](const std::string &) { return (uint64_t)1000; });
    json k = run(path, STYLE0, mods, true);
    set_free_space_for_tests(nullptr);
    CHECK(k["error"].get<std::string>().find("not enough free space") == 0);
    CHECK_EQ(slurp(path), before);
    CHECK(!is_file(path + ".trimming"));
    // and a later run, not cancelled, works
    CHECK(!run(path, STYLE0, mods, true).contains("error"));
}

TEST(trim_confined_to_the_mod) {
    TempDir td;
    const std::string mods = td.at("mods"), m = mods + "/evil";
    // ModFolders from a hostile mod.xml: climbing out, absolute, a device
    put(m + "/mod.xml",
        "<ModInfo><ID>evil</ID><ConfigOption><Type>Bool</Type><Default>0</Default><ID>Style</ID><Name>S</Name></ConfigOption>"
        "<ModFolder Folder=\"../../x\" ActiveWhen=\"Style = 1\"/><ModFolder Folder=\"..\" ActiveWhen=\"Style = 1\"/>"
        "<ModFolder Folder=\"/\" ActiveWhen=\"Style = 1\"/><ModFolder Folder=\"sdmc:/x\" ActiveWhen=\"Style = 1\"/>"
        "<ModFolder Folder=\"alt/../../../x\" ActiveWhen=\"Style = 1\"/><PreviewFile>../../x/p.png</PreviewFile></ModInfo>");
    put(m + "/inside.bin", "inside");
    put(td.at("x/victim.txt"), "outside the mod");
    put(mods + "/other/keep.bin", "another mod");
    put(td.at("victim2.txt"), "root");
    const auto outside = snap(td.path());
    for (bool go : {false, true}) {
        json j = run(m, OptionValues{{"style", 0}}, mods, go);
        CHECK(!j.contains("error"));
        CHECK_EQ(j["files"].get<int>(), 0);   // none of them is a folder of this mod: all are kept
        CHECK_EQ(j["dropped"].size(), (size_t)0);
        CHECK(snap(td.path()) == outside);
    }
    // a path that is not a mod directly inside mods/, and a link out of mods/, are refused with nothing touched
    json k = run(td.at("x"), OptionValues{}, mods, true);
    CHECK(k.contains("error"));
    CHECK(is_file(td.at("x/victim.txt")));
    make_folder_mod(td.at("outside_mod"));
    CHECK_EQ(symlink(td.at("outside_mod").c_str(), (mods + "/link").c_str()), 0);
    json l = run(mods + "/link", STYLE0, mods, true);
    CHECK(l.contains("error"));
    CHECK(is_file(td.at("outside_mod/alt/y.bin")));
}

TEST(trim_cancel_before_the_run) {
    TempDir td;
    const std::string mods = td.at("mods"), m = mods + "/fold";
    make_folder_mod(m);
    make_iro(mods + "/pack.iro", iro_files());
    const auto before = snap(td.path());
    trim_begin();   // queued ...
    trim_cancel();  // ... and backed out of
    json j = json::parse(run_trim(m, STYLE0, mods, true));
    CHECK_EQ(j["error"].get<std::string>(), "cancelled");
    json k = json::parse(run_trim(mods + "/pack.iro", STYLE0, mods, true));
    CHECK_EQ(k["error"].get<std::string>(), "cancelled");
    CHECK(snap(td.path()) == before);   // nothing deleted
    // trim_begin starts a new trim: the old cancel is gone
    CHECK(!run(m, STYLE0, mods, true).contains("error"));
    CHECK(!is_file(m + "/alt/y.bin"));
}

// Cancelled while it lists (a folder mod can have tens of thousands of files): it stops there, and deletes nothing
TEST(trim_cancel_while_it_lists) {
    TempDir td;
    const std::string mods = td.at("mods"), m = mods + "/fold";
    make_folder_mod(m);
    const auto before = snap(td.path());
    for (const bool go : {false, true})
        for (const std::string &in : {m, m + "/alt"}) {   // in the mod's root, and in a folder that the trim would delete
            int given = 0, listed_after = 0;
            bool cancelled = false;
            set_dir_lister_for_tests([&](const std::string &dir, const EachEntry &each) {
                listed_after += cancelled;
                if (dir != in) {
                    for (const std::string &n : list_dir(dir))
                        if (!each({n, is_dir(dir + "/" + n) ? 'd' : 'f', 1})) return Listed::Stopped;
                    return Listed::Whole;
                }
                for (int i = 0; i < 50000; i++) {
                    given++;
                    if (i == 100) { trim_cancel(); cancelled = true; }
                    if (!each({"y.bin", 'f', 1})) return Listed::Stopped;
                }
                return Listed::Whole;
            });
            const json j = run(m, STYLE0, mods, go);
            set_dir_lister_for_tests(nullptr);
            CHECK_EQ(j["error"].get<std::string>(), "cancelled");
            CHECK_EQ(given, 101);
            CHECK_EQ(listed_after, 0);
            CHECK(snap(td.path()) == before);
        }
    CHECK(!run(m, STYLE0, mods, true).contains("error"));   // a later one works
}

TEST(trim_run_needs_a_mod_folder) {
    TempDir td;
    make_folder_mod(td.at("mods/fold"));
    const auto before = snap(td.path());
    json j = run(td.at("mods/fold"), STYLE0, "", true);
    CHECK(j.contains("error"));
    CHECK(snap(td.path()) == before);
}

TEST(trim_links_in_a_dropped_folder_are_not_followed) {
    TempDir td;
    const std::string mods = td.at("mods"), m = mods + "/fold";
    make_folder_mod(m);
    put(td.at("x/victim.txt"), "outside the mod");
    // alt is dropped; the link points out of the mod, at <td>/x: mods/fold/alt/link -> ../../../x
    CHECK_EQ(symlink("../../../x", (m + "/alt/link").c_str()), 0);
    CHECK(is_file(m + "/alt/link/victim.txt"));   // it really resolves to the victim's folder
    json j = run(m, STYLE0, mods, true);
    CHECK(!j.contains("error"));
    CHECK(!is_file(m + "/alt/y.bin"));
    CHECK(is_file(td.at("x/victim.txt")));
    CHECK_EQ(slurp(td.at("x/victim.txt")), "outside the mod");
}

TEST(trim_write_failure_keeps_the_original) {
    TempDir td;
    const std::string mods = td.at("mods"), path = mods + "/pack.iro";
    make_iro(path, iro_files(), std::string(3 << 20, 'q'));
    const std::string before = slurp(path);
    int calls = 0;
    set_trim_step_hook_for_tests([&] { return ++calls < 3; });   // the third copy step: the write fails part way
    json j = run(path, STYLE0, mods, true);
    set_trim_step_hook_for_tests(nullptr);
    CHECK(calls >= 3);
    CHECK(j["error"].get<std::string>().find("writing the trimmed mod failed") == 0);
    CHECK_EQ(slurp(path), before);
    CHECK(!is_file(path + ".trimming"));
    CHECK(!is_file(path + ".bak"));
}

// Horizon's rename: it never replaces
static int horizon_rename(const char *a, const char *b) {
    if (access(b, F_OK) == 0) { errno = EEXIST; return -1; }
    return rename(a, b);
}

TEST(trim_replace_on_horizon) {
    TempDir td;
    const std::string mods = td.at("mods"), path = mods + "/pack.iro";
    make_iro(path, iro_files());
    const std::string before = slurp(path);
    // 1) the stand-in works: the trimmed mod is in place, no .bak or .trimming left
    g_rename_hook = horizon_rename;
    json j = run(path, STYLE0, mods, true);
    g_rename_hook = nullptr;
    CHECK(!j.contains("error"));
    ff7mods::IroArchive a;
    CHECK(a.open(path));
    CHECK(a.find("alt\\y.bin") == nullptr);
    CHECK(!is_file(path + ".bak") && !is_file(path + ".trimming"));
    // 2) the new copy cannot go in (and the retry fails): the original is put back and a mod is still at path
    make_iro(path, iro_files());
    g_rename_hook = [](const char *x, const char *y) {
        if (std::string(x).size() > 9 && std::string(x).compare(std::string(x).size() - 9, 9, ".trimming") == 0) { errno = EIO; return -1; }
        return horizon_rename(x, y);
    };
    json k = run(path, STYLE0, mods, true);
    g_rename_hook = nullptr;
    CHECK(k.contains("error"));
    CHECK_EQ(slurp(path), before);
    CHECK(!is_file(path + ".trimming") && !is_file(path + ".bak"));
    // 3) even the put-back fails: path is missing, the original is at .bak and the new copy at .trimming, and recovery
    // (run_trim, ModLibrary::load) puts the original back
    int n = 0;
    g_rename_hook = [&](const char *x, const char *y) {
        const std::string xs = x;
        if (xs.size() > 9 && xs.compare(xs.size() - 9, 9, ".trimming") == 0) { errno = EIO; return -1; }
        if (xs.size() > 4 && xs.compare(xs.size() - 4, 4, ".bak") == 0) { errno = EIO; return -1; }   // bak -> path
        n++;
        return horizon_rename(x, y);
    };
    json l = run(path, STYLE0, mods, true);
    g_rename_hook = nullptr;
    CHECK(l.contains("error"));
    CHECK(!is_file(path));
    CHECK(is_file(path + ".bak"));
    CHECK(is_file(path + ".trimming"));   // kept: the mod is not at path
    Paths p{td.path()};
    ModLibrary lib(p);
    CHECK(lib.load());
    CHECK_EQ(slurp(path), before);
    CHECK(lib.by_file("pack.iro") != nullptr);
    CHECK(!is_file(path + ".bak"));
}

TEST(trim_recovery_leaves_what_is_not_stale_alone) {
    TempDir td;
    const std::string mods = td.at("mods");
    make_iro(td.at("t.iro"), iro_files());
    const std::string whole = slurp(td.at("t.iro"));
    // a whole .trimming beside a whole mod is stale and goes (it must not come back over a mod absent mid-placement)
    put(mods + "/s.iro", whole);
    put(mods + "/s.iro.trimming", whole);
    // a mod with a placement journal (Task 8: downloads/<name>.placing) is left to recover_old: nothing of it is touched
    put(td.at("downloads/j.iro.placing"), "x");
    put(mods + "/j.iro.bak", whole);                 // mod missing
    put(mods + "/k.iro", whole);
    put(mods + "/k.iro.trimming", whole);
    put(td.at("downloads/k.iro.placing"), "x");
    put(mods + "/k.iro.bak", whole);
    recover_trim(mods);
    CHECK(!is_file(mods + "/s.iro.trimming"));
    CHECK(is_file(mods + "/s.iro"));
    CHECK(!is_file(mods + "/j.iro") && is_file(mods + "/j.iro.bak"));
    CHECK(is_file(mods + "/k.iro.trimming") && is_file(mods + "/k.iro.bak"));
    // while a rewrite is writing its .trimming, a load's recovery leaves it alone
    const std::string path = mods + "/pack.iro";
    make_iro(path, iro_files(), std::string(1 << 20, 'q'));
    bool seen = false;
    set_trim_step_hook_for_tests([&] {
        recover_trim(mods);
        seen = is_file(path + ".trimming");
        return true;
    });
    json j = run(path, STYLE0, mods, true);
    set_trim_step_hook_for_tests(nullptr);
    CHECK(!j.contains("error"));
    CHECK(seen);
}

TEST(trim_refuses_while_a_bak_is_kept) {
    TempDir td;
    const std::string mods = td.at("mods");
    make_iro(td.at("t.iro"), iro_files());
    const std::string whole = slurp(td.at("t.iro"));
    // the mod is not whole, so recovery keeps its .bak; replacing the mod would unlink that .bak
    put(mods + "/x.iro", "not an archive");
    put(mods + "/x.iro.bak", whole);
    json j = run(mods + "/x.iro", STYLE0, mods, true);
    CHECK(j["error"].get<std::string>().find(".bak") != std::string::npos);
    CHECK(j["error"].get<std::string>().find("restart the launcher") != std::string::npos);
    CHECK_EQ(slurp(mods + "/x.iro.bak"), whole);
    // a placement journal makes recovery skip the mod: the same refusal
    make_iro(mods + "/y.iro", iro_files());
    put(mods + "/y.iro.bak", whole);
    put(td.at("downloads/y.iro.placing"), "x");
    const std::string y = slurp(mods + "/y.iro");
    json k = run(mods + "/y.iro", STYLE0, mods, true);
    CHECK(k.contains("error"));
    CHECK_EQ(slurp(mods + "/y.iro"), y);
    CHECK_EQ(slurp(mods + "/y.iro.bak"), whole);
}

TEST(trim_recovery) {
    TempDir td;
    const std::string mods = td.at("mods");
    const std::string orig = [&] { make_iro(td.at("o.iro"), iro_files()); return slurp(td.at("o.iro")); }();
    // a whole trimmed copy, and half of one
    make_iro(td.at("t.iro"), iro_files());
    ff7mods::IroArchive probe;
    const std::string whole = slurp(td.at("t.iro")), half = whole.substr(0, whole.size() / 2);
    // .bak only: restored
    put(mods + "/a.iro.bak", orig);
    // .trimming only, whole: restored
    put(mods + "/b.iro.trimming", whole);
    // .trimming only, cut short: left alone
    put(mods + "/c.iro.trimming", half);
    // both: the .bak (the original) wins, the stale .trimming goes
    put(mods + "/d.iro.bak", orig);
    put(mods + "/d.iro.trimming", whole);
    // the mod is there: its .bak goes once it reads back; an unreadable mod keeps its .bak
    put(mods + "/e.iro", whole);
    put(mods + "/e.iro.bak", orig);
    put(mods + "/f.iro", "not an archive");
    put(mods + "/f.iro.bak", orig);
    // neither: nothing; a folder mod and files that are not trim leftovers are not touched
    put(mods + "/g.iro", whole);
    put(mods + "/h/mod.xml", "<ModInfo/>");
    put(mods + "/notes.bak", "x");
    put(mods + "/z.zip.trimming", whole);
    put(td.at("outside.iro.bak"), orig);   // outside mods/: never looked at
    recover_trim(mods);
    CHECK_EQ(slurp(mods + "/a.iro"), orig);
    CHECK(!is_file(mods + "/a.iro.bak"));
    CHECK_EQ(slurp(mods + "/b.iro"), whole);
    CHECK(!is_file(mods + "/b.iro.trimming"));
    CHECK(!is_file(mods + "/c.iro"));
    CHECK(is_file(mods + "/c.iro.trimming"));
    CHECK_EQ(slurp(mods + "/d.iro"), orig);
    CHECK(!is_file(mods + "/d.iro.bak") && !is_file(mods + "/d.iro.trimming"));
    CHECK_EQ(slurp(mods + "/e.iro"), whole);
    CHECK(!is_file(mods + "/e.iro.bak"));
    CHECK_EQ(slurp(mods + "/f.iro"), "not an archive");
    CHECK(is_file(mods + "/f.iro.bak"));
    CHECK_EQ(slurp(mods + "/g.iro"), whole);
    CHECK(is_file(mods + "/h/mod.xml") && is_file(mods + "/notes.bak") && is_file(mods + "/z.zip.trimming"));
    CHECK(is_file(td.at("outside.iro.bak")));
    recover_trim("");   // no folder: nothing
    // an uninstalled mod's leftovers do not bring it back
    Paths p{td.path()};
    make_iro(p.mods() + "/u.iro", iro_files());
    put(p.mods() + "/u.iro.bak", orig);
    ModLibrary lib(p);
    lib.load();
    ModCatalog cat(p, [](const std::string &, std::string &, std::string *) { return false; });
    std::string err;
    CHECK(uninstall(p, lib, cat, "u.iro", &err));
    CHECK(!is_file(p.mods() + "/u.iro.bak"));
    lib.load();
    CHECK(lib.by_file("u.iro") == nullptr);
}

TEST(trimmed_json_roundtrip) {
    TempDir td;
    const std::string mods = td.at("mods");
    make_folder_mod(mods + "/Mod");
    make_folder_mod(mods + "/two");
    CHECK(!ModTrimmer::locked(mods, "Mod").has_value());
    std::string err;
    CHECK(ModTrimmer::mark(mods, "Mod", OptionValues{{"Style", 1}, {"FPS", 0}}, 1234, &err));
    auto v = ModTrimmer::locked(mods, "Mod");
    CHECK(v.has_value());
    CHECK((*v == OptionValues{{"style", 1}, {"fps", 0}}));   // lower-case keys
    json j = json::parse(slurp(mods + "/trimmed.json"));
    CHECK_EQ(j["mod"]["bytes"].get<long long>(), 1234LL);
    CHECK(j["mod"]["options"].contains("style"));
    CHECK(j["mod"].contains("stamp") && j["mod"].contains("when"));
    // a changed stamp (the mod installed again) is not trimmed any more
    put(mods + "/Mod/mod.xml", std::string(MOD_XML) + " ");
    CHECK(!ModTrimmer::locked(mods, "Mod").has_value());
    // forget: one entry of two keeps the file; the last one deletes it
    CHECK(ModTrimmer::mark(mods, "two", OptionValues{{"style", 0}}, 1, &err));
    ModTrimmer::forget(mods, "Mod");
    CHECK(is_file(mods + "/trimmed.json"));
    CHECK(ModTrimmer::locked(mods, "two").has_value());
    ModTrimmer::forget(mods, "two");
    CHECK(!is_file(mods + "/trimmed.json"));
    CHECK(!is_file(mods + "/trimmed.json.part"));
    ModTrimmer::forget(mods, "two");   // nothing to forget: no file made
    CHECK(!is_file(mods + "/trimmed.json"));
    // an unreadable trimmed.json is "nothing trimmed", and a mark replaces it
    put(mods + "/trimmed.json", "not json");
    CHECK(!ModTrimmer::locked(mods, "two").has_value());
    CHECK(ModTrimmer::mark(mods, "two", OptionValues{{"style", 0}}, 1, &err));
    CHECK(ModTrimmer::locked(mods, "two").has_value());
}

TEST(lock_all_sets_chosen) {
    TempDir td;
    Paths p{td.path()};
    make_folder_mod(p.mods() + "/m");
    make_folder_mod(p.mods() + "/free");
    std::string err;
    CHECK(ModTrimmer::mark(p.mods(), "m", OptionValues{{"style", 1}}, 10, &err));
    ModLibrary lib(p);
    CHECK(lib.load());
    const Mod *m = lib.by_file("m"), *f = lib.by_file("free");
    CHECK(m && f);
    CHECK(m->locked.has_value());
    CHECK((m->chosen == OptionValues{{"style", 1}}));
    CHECK(!f->locked.has_value());
    CHECK(f->chosen.empty());
    // a profile that says otherwise cannot change a locked mod (ModLibrary.java:620)
    ProfileEntry e;
    e.path = "m";
    e.enabled = true;
    e.chosen = {{"style", 0}};
    CHECK(lib.write_profile("Other", {e}, &err));
    CHECK(lib.switch_profile("Other", nullptr, &err));
    CHECK((lib.by_file("m")->chosen == OptionValues{{"style", 1}}));
    // lock_all with no trimmed.json clears the lock but leaves the choices
    ModTrimmer::forget(p.mods(), "m");
    std::vector<Mod> v = lib.mods;
    ModTrimmer::lock_all(p.mods(), v);
    for (const Mod &x : v) CHECK(!x.locked.has_value());
    CHECK((v[0].chosen == OptionValues{{"style", 1}}) || (v[1].chosen == OptionValues{{"style", 1}}));
}

TEST(uninstall_forgets_the_mark) {
    TempDir td;
    Paths p{td.path()};
    make_folder_mod(p.mods() + "/m");
    make_folder_mod(p.mods() + "/n");
    std::string err;
    CHECK(ModTrimmer::mark(p.mods(), "m", OptionValues{{"style", 1}}, 1, &err));
    CHECK(ModTrimmer::mark(p.mods(), "n", OptionValues{{"style", 1}}, 1, &err));
    ModLibrary lib(p);
    lib.load();
    ModCatalog cat(p, [](const std::string &, std::string &, std::string *) { return false; });
    CHECK(uninstall(p, lib, cat, "m", &err));
    CHECK(!is_dir(p.mods() + "/m"));
    CHECK(!json::parse(slurp(p.mods() + "/trimmed.json")).contains("m"));
    CHECK(ModTrimmer::locked(p.mods(), "n").has_value());
    // a refused uninstall leaves the mark
    CHECK(!uninstall(p, lib, cat, "../n", &err));
    CHECK(ModTrimmer::locked(p.mods(), "n").has_value());
    CHECK(uninstall(p, lib, cat, "n", &err));
    CHECK(!is_file(p.mods() + "/trimmed.json"));
}

TEST(size_decimal) {
    CHECK_EQ(ModTrimmer::size(1500000000LL), "1.5 GB");
    CHECK_EQ(ModTrimmer::size(2000000LL), "2 MB");
    CHECK_EQ(ModTrimmer::size(10), "1 KB");
    CHECK_EQ(ModTrimmer::size(999999999LL), "1000 MB");   // %.0f of 999.999999 MB
    CHECK_EQ(ModTrimmer::size(2500000LL), "3 MB");        // half up
    CHECK_EQ(ModTrimmer::size(0), "1 KB");
}

// ---------------------------------------------------------------- the cache refresh
namespace {
struct CacheFix {
    TempDir td;
    Paths p{td.path()};
    LauncherSettings s{p.config("launcher.json")};
    ModLibrary lib{p};
    CacheFix() {
        for (const char *m : {"a", "Beta"}) put(p.mods() + "/" + m + "/mod.xml", "<ModInfo><ID>x</ID></ModInfo>");
        CHECK(lib.load());
        std::string e;
        CHECK(s.save(&e));
    }
    std::string stamps() const { return slurp(p.at("modcache.stamps")); }
    std::string line(const char *key, const char *file) const { return std::string(key) + "\t" + ModLibrary::stamp(p.mods() + "/" + file) + "\n"; }
    std::string expected() const {   // one line per mod, in the library's order
        std::string e;
        for (const Mod &m : lib.mods) e += line(lower_ascii(m.file).c_str(), m.file.c_str());
        return e;
    }
    void fill() {   // a file in each cache, for two mods
        for (const char *k : {"a", "beta"}) {
            put(p.modcache() + "/" + k + "/f", "m");
            put(p.cache("modfiles") + "/" + k + "/f", "mf");
        }
        put(p.cache("sfx") + "/s.ogg", "sfx");
    }
};

// the log lines and the dialog's status lines one refresh gives
std::vector<std::string> *g_refresh_log = nullptr;
struct RefreshRun {
    std::vector<std::string> log, status;
    RefreshRun(CacheFix &f, const std::string &kit) {
        g_refresh_log = &log;
        set_log_hook_for_tests([](const char *l) { g_refresh_log->push_back(l); });
        CacheRefresh::refresh(f.p, f.s, f.lib, kit, [this](const std::string &t) { status.push_back(t); });
        set_log_hook_for_tests(nullptr);
        g_refresh_log = nullptr;
    }
    bool logged(const std::string &line) const { return std::find(log.begin(), log.end(), line) != log.end(); }
    bool logged_part(const std::string &part) const {
        for (const std::string &l : log) if (l.find(part) != std::string::npos) return true;
        return false;
    }
};
}  // namespace

TEST(refresh_off_noop) {
    CacheFix f;
    f.s.set_bool("cache_refresh", false);
    f.s.set_int("modcache_format", CacheRefresh::kModCacheFormat);   // (the format is checked whatever the setting says)
    std::string e;
    CHECK(f.s.save(&e));
    f.fill();
    const auto before = snap(f.td.path());
    CacheRefresh::refresh(f.p, f.s, f.lib, "kit1");
    CHECK(snap(f.td.path()) == before);
    CHECK_EQ(f.s.get_string("cache_app_version"), "");
}

// S1c Task 15: a kit update clears the menu caches only (cache/modfiles/, cache/sfx/); the mod cache is kept (each mod's
// folder is stamped: a changed mod still loses its own folder, below)
TEST(refresh_version_change_clears) {
    CacheFix f;
    f.s.set_string("cache_app_version", "kit0");
    f.fill();
    put(f.p.mods() + "/keep.bin", "not a cache");
    put(f.p.at("downloads/x.part"), "not a cache");
    put(f.p.cache("sfx") + "/big.ogg", std::string(3u << 20, 's'));
    put(f.p.modcache() + "/a/big.dds", std::string(5u << 20, 'm'));
    const RefreshRun run(f, "kit1");
    CHECK(is_file(f.p.modcache() + "/a/f") && is_file(f.p.modcache() + "/a/big.dds"));
    CHECK(is_file(f.p.modcache() + "/beta/f"));
    CHECK(!is_dir(f.p.cache("modfiles")));
    CHECK(!is_dir(f.p.cache("sfx")));
    // the size counts only what was cleared (sfx's 3 MB and a few bytes; not the mod cache's 5 MB)
    CHECK(run.logged("launcher: kit updated: menu caches cleared (3 MB); the mod cache is kept (each mod's folder is stamped)"));
    CHECK(!run.logged_part("kit updated: caches cleared"));                   // the old line (it named the mod cache too)
    CHECK(run.status.empty());                                                  // nothing slow: no line for the dialog
    CHECK(is_file(f.p.mods() + "/keep.bin"));
    CHECK(is_file(f.p.at("downloads/x.part")));
    CHECK_EQ(f.s.get_string("cache_app_version"), "kit1");
    LauncherSettings again(f.p.config("launcher.json"));   // stored
    std::string why;
    CHECK(again.load(&why));
    CHECK_EQ(again.get_string("cache_app_version"), "kit1");
    CHECK_EQ(f.stamps(), f.expected());
    // the same version again clears nothing
    f.fill();
    CacheRefresh::refresh(f.p, f.s, f.lib, "kit1");
    CHECK(is_file(f.p.modcache() + "/a/f"));
    CHECK(is_file(f.p.cache("sfx") + "/s.ogg"));
}

TEST(refresh_stamp_change_clears_one) {
    CacheFix f;
    f.s.set_string("cache_app_version", "kit1");
    f.fill();
    put(f.p.modcache() + "/beta/deep/er/g", "more");
    put(f.p.at("modcache.stamps"), f.line("a", "a") + "beta\tf1/1\n");
    const RefreshRun run(f, "kit1");
    CHECK_EQ(run.status, (std::vector<std::string>{"Removing old files of Beta\xE2\x80\xA6"}));   // the dialog's line
    CHECK(run.logged("launcher: mod changed: Beta, its cached files cleared"));
    CHECK(is_file(f.p.modcache() + "/a/f"));
    CHECK(is_file(f.p.cache("modfiles") + "/a/f"));
    CHECK(!is_dir(f.p.modcache() + "/beta"));
    CHECK(!is_dir(f.p.cache("modfiles") + "/beta"));
    CHECK(is_file(f.p.cache("sfx") + "/s.ogg"));
    CHECK_EQ(f.stamps(), f.expected());   // rewritten as key<TAB>stamp lines
    CHECK(!is_file(f.p.at("modcache.stamps.part")));
}

TEST(refresh_new_mod) {
    CacheFix f;
    f.s.set_string("cache_app_version", "kit1");
    // no stamps file at all: nothing is cleared, the file is made
    f.fill();
    CacheRefresh::refresh(f.p, f.s, f.lib, "kit1");
    CHECK(is_file(f.p.modcache() + "/a/f") && is_file(f.p.modcache() + "/beta/f"));
    CHECK_EQ(f.stamps(), f.expected());
    // a stamps file that does not know "beta": its cache is cleared, a's is kept
    put(f.p.at("modcache.stamps"), f.line("a", "a"));
    CacheRefresh::refresh(f.p, f.s, f.lib, "kit1");
    CHECK(is_file(f.p.modcache() + "/a/f"));
    CHECK(!is_dir(f.p.modcache() + "/beta"));
    CHECK(!is_dir(f.p.cache("modfiles") + "/beta"));
    CHECK(is_file(f.p.cache("modfiles") + "/a/f"));
}

// S1c Task 15: the mod cache's format (kModCacheFormat) in the settings. Absent (an install from before it): taken as
// this build's and stored, nothing cleared. Another one: the whole mod cache cleared once (modcache/ and cache/modfiles/,
// as "Clear the mod cache"), with its own line, whatever "Clear it after updates" says; then stored, so the next refresh
// keeps it.
TEST(refresh_modcache_format) {
    CacheFix f;
    f.s.set_string("cache_app_version", "kit1");
    f.fill();
    CHECK(!f.s.has("modcache_format"));
    {
        const RefreshRun run(f, "kit1");
        CHECK(is_file(f.p.modcache() + "/a/f") && is_file(f.p.cache("modfiles") + "/a/f"));
        CHECK_EQ(f.s.get_int("modcache_format"), CacheRefresh::kModCacheFormat);
        CHECK(run.status.empty());
        LauncherSettings again(f.p.config("launcher.json"));   // stored
        std::string why;
        CHECK(again.load(&why));
        CHECK_EQ(again.get_int("modcache_format"), CacheRefresh::kModCacheFormat);
    }
    CHECK_EQ(CacheRefresh::kModCacheFormat, 1);
    f.s.set_int("modcache_format", 0);   // as a later build that unpacks differently would find this one's cache
    f.s.set_bool("cache_refresh", false);
    put(f.p.at("downloads/x.part"), "not a cache");
    {
        const RefreshRun run(f, "kit1");
        CHECK(!is_dir(f.p.modcache() + "/a") && !is_dir(f.p.modcache() + "/beta"));
        CHECK(!is_dir(f.p.cache("modfiles") + "/a"));
        CHECK(is_file(f.p.cache("sfx") + "/s.ogg"));                 // the menu sounds' cache is not the mod cache
        CHECK(is_dir(f.p.mods() + "/a") && is_file(f.p.at("downloads/x.part")));
        CHECK(run.logged("launcher: mod cache format 0, this build's is 1: the mod cache cleared (0 KB)"));
        CHECK_EQ(run.status, (std::vector<std::string>{"Clearing the mod cache\xE2\x80\xA6"}));
        CHECK_EQ(f.s.get_int("modcache_format"), 1);
        LauncherSettings again(f.p.config("launcher.json"));
        std::string why;
        CHECK(again.load(&why));
        CHECK_EQ(again.get_int("modcache_format"), 1);
    }
    f.fill();   // once: the next refresh keeps it
    {
        const RefreshRun run(f, "kit1");
        CHECK(is_file(f.p.modcache() + "/a/f"));
        CHECK(!run.logged_part("mod cache format"));
    }
}

// The refresh's deletes go file by file and leave nothing (a folder tree, a file, a missing path), and never follow a
// link out of the cache
TEST(refresh_delete_tree) {
    CacheFix f;
    f.s.set_string("cache_app_version", "kit1");
    for (int i = 0; i < 40; i++) put(f.p.modcache() + "/beta/d" + std::to_string(i % 4) + "/f" + std::to_string(i), "x");
    put(f.td.at("elsewhere/keep.bin"), "outside");
    CHECK_EQ(symlink(f.td.at("elsewhere").c_str(), (f.p.modcache() + "/beta/link").c_str()), 0);
    put(f.p.at("modcache.stamps"), f.line("a", "a") + "beta\tf1/1\n");
    const RefreshRun run(f, "kit1");
    CHECK(!is_dir(f.p.modcache() + "/beta"));
    CHECK(is_file(f.td.at("elsewhere/keep.bin")));
    // its lines (Task 15 fix 1): the start and the end, each with the steady clock; 46 entries: 40 files, 4 folders, the
    // link and beta. No folder under the modfiles key: no lines for it.
    const std::string beta = f.p.modcache() + "/beta";
    CHECK(run.logged_part("launcher: removing " + beta + ": paced (20 ms on, 5 ms off); at "));
    CHECK(run.logged_part("launcher: removed " + beta + ": 46 entries in "));
    CHECK(run.logged_part(", slowest entry "));
    CHECK(!run.logged_part("launcher: removing " + f.p.cache("modfiles")));
    CHECK(!run.logged_part(": 5000 entries, "));
}

// A removal of over kDeleteLogEvery entries logs its pace on the way (5000 entries: one line)
TEST(refresh_delete_logs_its_pace) {
    CacheFix f;
    f.s.set_string("cache_app_version", "kit1");
    for (int i = 0; i < 5100; i++) put(f.p.modcache() + "/beta/d" + std::to_string(i % 8) + "/f" + std::to_string(i), "x");
    put(f.p.at("modcache.stamps"), f.line("a", "a") + "beta\tf1/1\n");
    const RefreshRun run(f, "kit1");
    CHECK(!is_dir(f.p.modcache() + "/beta"));
    const std::string beta = f.p.modcache() + "/beta";
    CHECK(run.logged_part("launcher: removing " + beta + ": 5000 entries, "));
    CHECK(run.logged_part("launcher: removed " + beta + ": 5109 entries in "));
    CHECK(!run.logged_part(": 10000 entries, "));
}

// The final review's M1: B (stop) or the exit ends a delete at its next file; what is left goes on at the next refresh and
// is never taken for whole meanwhile
namespace {
size_t files_in(const std::string &dir) {
    size_t n = 0;
    for (const std::string &x : list_dir(dir)) n += is_dir(dir + "/" + x) ? files_in(dir + "/" + x) : 1;
    return n;
}
}  // namespace
TEST(refresh_stops_and_goes_on) {
    CacheFix f;
    f.s.set_string("cache_app_version", "kit1");
    for (int i = 0; i < 300; i++) put(f.p.modcache() + "/beta/!d/f" + std::to_string(i), "x");
    put(f.p.modcache() + "/beta/.ff7r-stamp", "s");
    put(f.p.modcache() + "/a/f", "m");
    put(f.p.at("modcache.stamps"), "a\tf1/1\nbeta\tf1/1\n");   // both changed
    int polls = 0;
    CacheRefresh::refresh(f.p, f.s, f.lib, "kit1", nullptr, [&] { return ++polls > 100; });
    CHECK(files_in(f.p.modcache()) > 150 && files_in(f.p.modcache()) < 301);
    CHECK(!is_dir(f.p.modcache() + "/beta") && !is_dir(f.p.modcache() + "/a"));   // moved aside: no old file can be served
    put(f.p.modcache() + "/beta/new.bin", "unpacked by the game meanwhile");
    // the next Play: the rest goes, said in the dialog, and what this copy has unpacked stays
    const RefreshRun run(f, "kit1");
    CHECK_EQ(list_dir(f.p.modcache()), (std::vector<std::string>{"beta"}));
    CHECK(is_file(f.p.modcache() + "/beta/new.bin"));
    CHECK_EQ(run.status, (std::vector<std::string>{"Removing old files\xE2\x80\xA6"}));
    CHECK_EQ(f.stamps(), f.expected());
    // also with "Clear it after updates" off
    f.s.set_bool("cache_refresh", false);
    put(f.p.modcache() + "/.ff7r-removed-7/x", "x");
    CacheRefresh::refresh(f.p, f.s, f.lib, "kit1");
    CHECK_EQ(list_dir(f.p.modcache()), (std::vector<std::string>{"beta"}));
}

// A folder that cannot be moved aside is emptied where it is: B does not stop that (the game would be served what is left of
// the old copy), the exit does. Its stamp is then nobody's and goes last, and its line in modcache.stamps stays the old one,
// so the next refresh goes on
TEST(refresh_stops_in_place) {
    CacheFix f;
    f.s.set_string("cache_app_version", "kit1");
    for (int i = 0; i < 3000; i++) put(f.p.modcache() + "/beta/!f" + std::to_string(i), "x");
    put(f.p.modcache() + "/beta/.ff7r-stamp", "s");
    put(f.p.modcache() + "/beta/.ff7r-prepared", "p");
    put(f.p.at("modcache.stamps"), f.line("a", "a") + "beta\tf1/1\n");
    CHECK_EQ(chmod(f.p.modcache().c_str(), 0555), 0);   // nothing in it can be renamed (its folders' files can go)
    struct Exit {   // HOME -> Close once some of it has gone
        std::thread th;
        explicit Exit(const std::string &dir) : th([dir] {
            for (int i = 0; i < 5000 && files_in(dir) > 2900; i++) std::this_thread::sleep_for(std::chrono::milliseconds(1));
            request_shutdown();
        }) {}
        ~Exit() { th.join(); reset_shutdown_for_tests(); }
    };
    {
        Exit e(f.p.modcache() + "/beta");
        CacheRefresh::refresh(f.p, f.s, f.lib, "kit1", nullptr, [] { return true; });   // B from the start
    }
    CHECK_EQ(chmod(f.p.modcache().c_str(), 0755), 0);
    CHECK(files_in(f.p.modcache()) > 0 && files_in(f.p.modcache()) <= 2900);
    CHECK_EQ(slurp(f.p.modcache() + "/beta/.ff7r-stamp"), std::string(FF7_MODS_STALE_STAMP));
    CHECK(!is_file(f.p.modcache() + "/beta/.ff7r-prepared"));
    CHECK_EQ(f.stamps(), "beta\tf1/1\n" + f.line("a", "a"));   // beta's as it was
    CacheRefresh::refresh(f.p, f.s, f.lib, "kit1");
    CHECK(!is_dir(f.p.modcache() + "/beta"));
    CHECK_EQ(f.stamps(), f.expected());
}

// A format change can be stopped too: no folder of the old format stays where it could be used
TEST(refresh_format_change_stops) {
    CacheFix f;
    f.s.set_string("cache_app_version", "kit1");
    for (int i = 0; i < 300; i++) put(f.p.modcache() + "/beta/f" + std::to_string(i), "x");
    f.fill();
    f.s.set_int("modcache_format", 0);
    CacheRefresh::refresh(f.p, f.s, f.lib, "kit1", nullptr, [] { return true; });
    CHECK(!is_dir(f.p.modcache() + "/a") && !is_dir(f.p.modcache() + "/beta") && !is_dir(f.p.cache("modfiles") + "/a"));
    CHECK(CacheRefresh::has_set_aside(f.p));
    CHECK_EQ(f.s.get_int("modcache_format"), CacheRefresh::kModCacheFormat);
    CacheRefresh::refresh(f.p, f.s, f.lib, "kit1");
    CHECK(!CacheRefresh::has_set_aside(f.p));
}

// Clearing the whole cache stops too: each folder keeps its stamp until its files are gone, and is not taken for whole
TEST(clear_stops) {
    CacheFix f;
    for (const char *m : {"a", "beta", "c"}) {
        for (int i = 0; i < 100; i++) put(f.p.modcache() + "/" + m + "/!f" + std::to_string(i), "x");
        put(f.p.modcache() + "/" + std::string(m) + "/.ff7r-stamp", "s");
        put(f.p.modcache() + "/" + std::string(m) + "/.ff7r-prepared", "p");
    }
    int polls = 0;
    CHECK(!CacheRefresh::clear(f.p, [&] { return ++polls > 150; }));
    CHECK(!is_dir(f.p.modcache() + "/a"));
    CHECK(files_in(f.p.modcache() + "/beta") < 100 && is_file(f.p.modcache() + "/beta/.ff7r-stamp"));
    CHECK(!is_file(f.p.modcache() + "/beta/.ff7r-prepared"));
    CHECK_EQ(files_in(f.p.modcache() + "/c"), (size_t)102);
    f.s.set_bool("modcache_clear_on_close", true);
    CHECK(CacheRefresh::clear_on_start_wanted(f.p, f.s));
    CacheRefresh::clear_on_start_if_set(f.p, f.s, [] { return true; });
    CHECK_EQ(files_in(f.p.modcache() + "/c"), (size_t)102);
    CacheRefresh::clear_on_start_if_set(f.p, f.s);
    CHECK(list_dir(f.p.modcache()).empty() && is_dir(f.p.modcache()));
    CHECK(!CacheRefresh::clear_on_start_wanted(f.p, f.s));   // nothing in it: no dialog at the next start
    put(f.p.modcache() + "/x", "x");
    f.s.set_bool("modcache_clear_on_close", false);
    CHECK(!CacheRefresh::clear_on_start_wanted(f.p, f.s));
}

// The review of fix C's M4: two threads set folders aside at once (a trim's delete beside a remove): each finds a number
TEST(set_aside_from_two_threads) {
    CacheFix f;
    for (int i = 0; i < 400; i++) put(f.td.at("t" + std::to_string(i % 2) + "/d" + std::to_string(i) + "/x"), "x");
    std::atomic<int> failed{0};
    auto move_all = [&](int t) {
        for (int i = t; i < 400; i += 2)
            if (!CacheRefresh::set_aside(f.p, f.td.at("t" + std::to_string(t) + "/d" + std::to_string(i)))) failed++;
    };
    std::thread a(move_all, 0), b(move_all, 1);
    a.join();
    b.join();
    CHECK_EQ(failed.load(), 0);
    CHECK_EQ(files_in(f.p.modcache()), (size_t)400);
    CHECK_EQ(list_dir(f.p.modcache()).size(), (size_t)400);
}

TEST(remove_mod_cache_of_a_trimmed_mod) {
    CacheFix f;
    f.fill();
    CHECK(!CacheRefresh::remove_mod_cache(f.p, "beta", [] { return true; }));
    CHECK(!is_dir(f.p.modcache() + "/beta") && !is_dir(f.p.cache("modfiles") + "/beta") && is_file(f.p.modcache() + "/a/f"));
    CHECK(CacheRefresh::remove_mod_cache(f.p, "a"));
    CHECK(CacheRefresh::remove_set_aside(f.p) && list_dir(f.p.modcache()).empty());
}

TEST(clear_on_start_does_not_follow_a_link) {
    CacheFix f;
    put(f.td.at("elsewhere/keep.bin"), "outside");
    CHECK_EQ(symlink(f.td.at("elsewhere").c_str(), f.p.modcache().c_str()), 0);
    f.s.set_bool("modcache_clear_on_close", true);
    CacheRefresh::clear_on_start_if_set(f.p, f.s);
    CHECK(is_file(f.td.at("elsewhere/keep.bin")));
    CHECK(is_dir(f.p.modcache()));
    CHECK(list_dir(f.p.modcache()).empty());
}

TEST(clear_on_start) {
    CacheFix f;
    f.fill();
    CacheRefresh::clear_on_start_if_set(f.p, f.s);   // off: nothing
    CHECK(is_file(f.p.modcache() + "/a/f"));
    f.s.set_bool("modcache_clear_on_close", true);
    CacheRefresh::clear_on_start_if_set(f.p, f.s);
    CHECK(is_dir(f.p.modcache()));
    CHECK(list_dir(f.p.modcache()).empty());
    CHECK(is_file(f.p.cache("modfiles") + "/a/f"));   // only the mod cache
    CHECK(is_dir(f.p.mods()));
}

TEST(cache_bytes_and_clear) {
    CacheFix f;
    f.fill();
    CHECK_EQ(CacheRefresh::cache_bytes(f.p), (long long)(2 * 1 + 2 * 2));   // modcache 1 byte x2, modfiles 2 bytes x2
    CacheRefresh::clear(f.p);
    CHECK_EQ(CacheRefresh::cache_bytes(f.p), 0LL);
    CHECK(!is_dir(f.p.modcache() + "/a"));
    CHECK(!is_dir(f.p.cache("modfiles") + "/a"));
    CHECK(is_dir(f.p.mods() + "/a"));   // the mods stay
    CHECK(is_file(f.p.cache("sfx") + "/s.ogg"));
}

TEST(trim_iro_big_file_past_the_limit) {   // FAT32 fix: a trimmed copy that cannot be a plain file is made a big file
    std::vector<std::string> made;
    set_big_file_hook_for_tests([&](const std::string &p) { made.push_back(p); return true; });
    TempDir td;
    const std::string mods = td.at("mods"), path = mods + "/pack.iro";
    make_iro(path, iro_files(), std::string(70000, 'q'));
    json j = run(path, STYLE0, mods, true);   // FAT32's limit: the kept 70 KB is far under it
    CHECK(!j.contains("error"));
    CHECK(made.empty());
    TempDir t2;
    const std::string mods2 = t2.at("mods"), path2 = mods2 + "/pack.iro";
    make_iro(path2, iro_files(), std::string(70000, 'q'));
    set_big_file_limit_for_tests(1000);
    json k = run(path2, STYLE0, mods2, true);
    set_big_file_limit_for_tests(0);
    set_big_file_hook_for_tests(nullptr);
    CHECK(!k.contains("error"));
    CHECK_EQ(made, std::vector<std::string>{path2 + ".trimming"});
    ff7mods::IroArchive a;
    CHECK(a.open(path2));
    CHECK(a.find("alt\\y.bin") == nullptr);
    std::vector<uint8_t> big;
    CHECK(a.read("base\\big.bin", big));
    CHECK_EQ(big.size(), (size_t)70000);
}
