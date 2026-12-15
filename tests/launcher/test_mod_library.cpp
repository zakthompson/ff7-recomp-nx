// test_mod_library.cpp: Task 5 of M4b: ModLibrary (ModLibrary.java:104-702): load order, auto-sort, hext status, profiles.
#include "check.hpp"

#include <cstdlib>
#include <regex>

#include "fsutil.hpp"
#include "mod_library.hpp"

using namespace ff7l;
using ff7l_test::TempDir;

extern "C" int ff7l_test_rename(const char *a, const char *b) { return rename(a, b); }

static std::string data() { return std::getenv("FF7L_TEST_DATA") ? std::getenv("FF7L_TEST_DATA") : "build/launcher-test/data"; }
static void put(const std::string &p, const std::string &text) {
    std::string e;
    CHECK(write_atomic(p, text, &e));
}
static void cp(const std::string &from, const std::string &to) {   // a generated mod into a library
    make_dirs(to.substr(0, to.rfind('/')));
    CHECK_EQ(std::system(("cp -R '" + from + "' '" + to + "'").c_str()), 0);
}
static std::vector<std::string> files(const ModLibrary &l) {
    std::vector<std::string> v;
    for (const Mod &m : l.mods) v.push_back(m.file);
    return v;
}
static Mod mod(const std::string &file, bool enabled = false) {
    Mod m;
    m.file = file;
    m.enabled = enabled;
    return m;
}
static std::string profile_xml(const std::string &body) { return "<Profile Language=\"en\">\n" + body + "</Profile>\n"; }

TEST(library_load_new_files_appended_off) {
    TempDir td;
    Paths p{td.path()};
    cp(data() + "/library/alpha.iro", p.mods() + "/a.iro");
    make_dirs(p.mods() + "/b");
    put(p.mods() + "/profile.xml", profile_xml("  <Mod Path=\"b\" Enabled=\"true\"/>\n"));
    ModLibrary lib(p);
    CHECK(lib.load());
    CHECK_EQ(files(lib), (std::vector<std::string>{"b", "a.iro"}));
    CHECK(lib.mods[0].enabled);
    CHECK(!lib.mods[1].enabled);
    CHECK_EQ(lib.mods[1].name, "Alpha Pack");
    CHECK_EQ(lib.mods[1].id, "aaaaaaaa-1111-0000-0000-000000000001");
    CHECK_EQ(lib.mods[1].options.size(), (size_t)2);
    CHECK_EQ(lib.mods[1].options[0].previews[1], "preview\\two.png");
    CHECK_EQ(lib.mods[1].ffnx.size(), (size_t)2);
    CHECK_EQ(lib.mods[1].ffnx[1].when, "look=2;extra=1");
    CHECK_EQ(lib.mods[1].requires_.size(), (size_t)1);
    CHECK_EQ(lib.mods[1].forbids.size(), (size_t)2);
    CHECK_EQ(lib.mods[1].order_after[0], "ffffffff-1111-0000-0000-000000000006");
    CHECK_EQ(lib.mods[1].unsupported.size(), (size_t)1);
}

TEST(library_load_case_insensitive) {
    TempDir td;
    Paths p{td.path()};
    cp(data() + "/library/alpha.iro", p.mods() + "/a.iro");
    put(p.mods() + "/profile.xml", profile_xml("  <Mod Path=\"A.IRO\" Enabled=\"true\"><Option ID=\"Look\" Value=\"2\"/></Mod>\n"));
    ModLibrary lib(p);
    lib.load();
    CHECK_EQ(files(lib), (std::vector<std::string>{"a.iro"}));
    CHECK(lib.mods[0].enabled);
    CHECK_EQ(lib.mods[0].chosen.at("look"), 2);
}

TEST(library_load_missing_mod_dropped) {
    TempDir td;
    Paths p{td.path()};
    make_dirs(p.mods() + "/here");
    put(p.mods() + "/profile.xml", profile_xml("  <Mod Path=\"gone.iro\"/>\n  <Mod Path=\"here\"/>\n"));
    ModLibrary lib(p);
    lib.load();
    CHECK_EQ(files(lib), (std::vector<std::string>{"here"}));
}

TEST(library_load_unreadable_profile_starts_fresh) {
    TempDir td;
    Paths p{td.path()};
    make_dirs(p.mods() + "/here");
    put(p.mods() + "/profile.xml", "<Profile><Mod Path=\"here\"");
    ModLibrary lib(p);
    lib.load();
    CHECK_EQ(files(lib), (std::vector<std::string>{"here"}));
    CHECK(!lib.mods[0].enabled);
}

TEST(library_new_ui_mod_above_content) {   // :161-219
    TempDir td;
    Paths p{td.path()};
    cp(data() + "/library/alpha.iro", p.mods() + "/a.iro");
    cp(data() + "/library/beta_ui", p.mods() + "/ui_mod");
    put(p.mods() + "/profile.xml", profile_xml("  <Mod Path=\"a.iro\" Enabled=\"true\"/>\n"));
    ModLibrary lib(p);
    lib.load();
    CHECK_EQ(files(lib), (std::vector<std::string>{"ui_mod", "a.iro"}));
    CHECK(lib.mods[0].is_ui());
    // a UI mod the profile already lists keeps its place
    put(p.mods() + "/profile.xml", profile_xml("  <Mod Path=\"a.iro\"/>\n  <Mod Path=\"ui_mod\"/>\n"));
    lib.load();
    CHECK_EQ(files(lib), (std::vector<std::string>{"a.iro", "ui_mod"}));
}

TEST(library_enabled_parse) {
    TempDir td;
    Paths p{td.path()};
    std::string body;
    const char *cases[][2] = {{"z0", "Enabled=\"0\""}, {"z1", "Enabled=\"false\""}, {"z2", "Enabled=\"FALSE\""},
                              {"z3", "Enabled=\"1\""}, {"z4", ""}, {"z5", "Enabled=\"true\""}};
    for (auto &c : cases) { make_dirs(p.mods() + "/" + c[0]); body += std::string("  <Mod Path=\"") + c[0] + "\" " + c[1] + "/>\n"; }
    put(p.mods() + "/profile.xml", profile_xml(body));
    ModLibrary lib(p);
    lib.load();
    // ModLibrary.java:174 is equalsIgnoreCase("false"): "FALSE" is off (the game's as_bool agrees)
    CHECK_EQ(lib.mods.size(), (size_t)6);
    CHECK(!lib.mods[0].enabled && !lib.mods[1].enabled && !lib.mods[2].enabled);
    CHECK(lib.mods[3].enabled && lib.mods[4].enabled && lib.mods[5].enabled);
}

TEST(library_only_cached_pending_then_warm) {   // :146-219
    TempDir td;
    Paths p{td.path()};
    cp(data() + "/library/alpha.iro", p.mods() + "/a.iro");
    ModLibrary lib(p);
    CHECK(!lib.load(true));
    CHECK(lib.mods[0].pending);
    CHECK(lib.mods[0].name.empty());
    lib.warm();
    CHECK(lib.load(true));
    CHECK(!lib.mods[0].pending);
    CHECK_EQ(lib.mods[0].name, "Alpha Pack");
    // a changed file is read again
    cp(data() + "/library/broken.iro", p.mods() + "/a.iro");
    CHECK(!lib.load(true));   // the stamp changed: the cached Alpha entry must not be served
    CHECK(lib.mods[0].pending);
    lib.warm();
    CHECK(lib.load(true));
    CHECK(!lib.mods[0].error.empty());
    CHECK(lib.mods[0].name.empty());
}

TEST(library_error_mod_kept) {
    TempDir td;
    Paths p{td.path()};
    cp(data() + "/library/broken.iro", p.mods() + "/x.iro");
    ModLibrary lib(p);
    lib.load();
    CHECK_EQ(lib.mods.size(), (size_t)1);
    CHECK(!lib.mods[0].error.empty());
    CHECK(!lib.mods[0].is_ui());
    CHECK_EQ(lib.enabled_count(), 0);
}

TEST(category_rank_order) {
    const char *names[] = {"Miscellaneous", "Animations", "Battle Models", "Battle Textures", "Field Models", "Field Textures",
                           "Gameplay", "Media", "Minigames", "Spell Textures", "User Interface", "World Models", "World Textures",
                           "Shaders", "Unknown"};
    for (int i = 0; i < 15; i++) CHECK_EQ(ModLibrary::category_rank(names[i]), i);
    CHECK_EQ(ModLibrary::category_rank("  gameplay "), 6);
    CHECK_EQ(ModLibrary::category_rank("nonsense"), ModLibrary::category_rank("Unknown"));
    CHECK_EQ(ModLibrary::category_rank(""), 14);
}

static Mod cat_mod(const std::string &file, const std::string &category, const std::string &name = "") {
    Mod m = mod(file);
    m.category = category;
    m.name = name;
    return m;
}

TEST(auto_sort_rank_then_title) {   // :373-402
    TempDir td;
    ModLibrary lib(Paths{td.path()});
    lib.mods = {cat_mod("z.iro", "Gameplay", "Zed"), cat_mod("b.iro", "Field Models", "bravo"), cat_mod("a.iro", "Field Models", "Alpha"),
                cat_mod("m.iro", "", "Mystery"), cat_mod("u.iro", "User Interface", "Ui")};
    // m.iro has no category: the catalog says Animations
    auto from_catalog = [](const Mod &m) { return std::string(m.file == "m.iro" ? "Animations" : ""); };
    CHECK(lib.auto_sort(from_catalog));
    CHECK_EQ(files(lib), (std::vector<std::string>{"m.iro", "a.iro", "b.iro", "z.iro", "u.iro"}));
    CHECK(!lib.auto_sort(from_catalog));   // already in order
}

TEST(auto_sort_order_constraints) {
    TempDir td;
    ModLibrary lib(Paths{td.path()});
    Mod a = cat_mod("a.iro", "Gameplay", "A"), b = cat_mod("b.iro", "Gameplay", "B"), c = cat_mod("c.iro", "Gameplay", "C");
    a.id = "ida"; b.id = "idb"; c.id = "idc";
    a.order_after = {"IDC"};   // a goes below c
    lib.mods = {a, b, c};
    CHECK(lib.auto_sort(nullptr));
    CHECK_EQ(files(lib), (std::vector<std::string>{"b.iro", "c.iro", "a.iro"}));
    // before: c above b
    ModLibrary l2(Paths{td.path()});
    Mod a2 = a, b2 = b, c2 = c;
    a2.order_after.clear();
    c2.order_before = {"idb"};
    l2.mods = {a2, b2, c2};
    CHECK(l2.auto_sort(nullptr));
    CHECK_EQ(files(l2), (std::vector<std::string>{"a.iro", "c.iro", "b.iro"}));
    // an unknown id and a mod already in place change nothing
    ModLibrary l3(Paths{td.path()});
    Mod a3 = a, b3 = b;
    a3.order_after = {"nope"};
    b3.order_before = {"ida"};
    b3.order_after = {};
    l3.mods = {a3, b3};
    CHECK(l3.auto_sort(nullptr));   // b above a by constraint: [b, a]
    CHECK_EQ(files(l3), (std::vector<std::string>{"b.iro", "a.iro"}));
    CHECK(!l3.auto_sort(nullptr));
}

TEST(interface_first_and_move) {
    TempDir td;
    ModLibrary lib(Paths{td.path()});
    lib.mods = {cat_mod("a", "Gameplay"), cat_mod("ui1", "User Interface"), cat_mod("b", "Media"), cat_mod("ui2", "user interface")};
    CHECK(lib.interface_first());
    CHECK_EQ(files(lib), (std::vector<std::string>{"ui1", "ui2", "a", "b"}));
    CHECK(!lib.interface_first());
    lib.move(3, 0);
    CHECK_EQ(files(lib), (std::vector<std::string>{"b", "ui1", "ui2", "a"}));
    lib.move(9, 0);   // out of range: nothing
    lib.move(0, 9);
    CHECK_EQ(files(lib), (std::vector<std::string>{"b", "ui1", "ui2", "a"}));
}

TEST(stamp_format) {   // :125-132
    TempDir td;
    make_dirs(td.at("d"));
    put(td.at("d/Mod.xml"), "<ModInfo/>");
    put(td.at("f.iro"), "12345");
    const std::string d = ModLibrary::stamp(td.at("d")), f = ModLibrary::stamp(td.at("f.iro"));
    CHECK(std::regex_match(d, std::regex("d[0-9]+/10/[0-9]+")));
    CHECK(std::regex_match(f, std::regex("f5/[0-9]+")));
    CHECK_EQ(d, "d" + std::to_string(mtime_ms(td.at("d"))) + "/10/" + std::to_string(mtime_ms(td.at("d/Mod.xml"))));
    CHECK_EQ(f, "f5/" + std::to_string(mtime_ms(td.at("f.iro"))));
    // a folder with no mod.xml: length and time 0
    make_dirs(td.at("e"));
    CHECK(std::regex_match(ModLibrary::stamp(td.at("e")), std::regex("d[0-9]+/0/0")));
}

TEST(hext_status_text) {   // :223-260
    TempDir td;
    Paths p{td.path()};
    ModLibrary lib(p);
    lib.mods = {mod("m.iro"), mod("n.iro"), mod("o.iro"), mod("q.iro")};
    put(p.mods() + "/hext_status.txt",
        "m.iro\tf\tapplied\t2\t1\t0\t0\n"
        "N.iro\ta\tapplied\t1\t0\t0\t0\r\nN.iro\tb\tstopped\t0\t0\t3\t0\n"
        "o.iro\tshort\tapplied\t1\n"
        "q.iro\tf\tdelayed\t0\t0\t0\t2\n");
    lib.read_hext_status();
    CHECK_EQ(lib.mods[0].hext, "1 hext patch: 2 data, 1 code lifted (last run)");
    CHECK(!lib.mods[0].hext_problem);
    CHECK_EQ(lib.mods[1].hext, "2 hext patches: 1 data, 3 code interpreted, 1 file stopped early (last run)");
    CHECK(lib.mods[1].hext_problem);
    CHECK_EQ(lib.mods[2].hext, "");   // fewer than 7 fields: skipped
    CHECK_EQ(lib.mods[3].hext, "1 hext patch: 2 code without effect (last run)");
    CHECK(lib.mods[3].hext_problem);   // none > 0, though the state is delayed
}

TEST(hext_status_all_zero_has_no_colon) {
    TempDir td;
    Paths p{td.path()};
    ModLibrary lib(p);
    lib.mods = {mod("m.iro")};
    put(p.mods() + "/hext_status.txt", "m.iro\tf\tapplied\t0\t0\t0\t0\n");
    lib.read_hext_status();
    CHECK_EQ(lib.mods[0].hext, "1 hext patch (last run)");
}

TEST(profiles_file_sanitise) {
    TempDir td;
    Paths p{td.path()};
    ModLibrary lib(p);
    CHECK_EQ(lib.profile_file("a/b"), p.profiles() + "/a_b.xml");
    CHECK_EQ(lib.profile_file(".x"), p.profiles() + "/_.x.xml");
    CHECK_EQ(lib.profile_file(""), p.profiles() + "/_.xml");
    CHECK_EQ(lib.profile_file("My (new) [list]-1_2.3"), p.profiles() + "/My (new) [list]-1_2.3.xml");
    CHECK_EQ(lib.profile_file("caf\xC3\xA9: \"x\"?"), p.profiles() + "/caf\xC3\xA9_ _x__.xml");
    CHECK_EQ(lib.profile_file("  pad  "), p.profiles() + "/pad.xml");
}

TEST(profiles_active_missing_default) {
    TempDir td;
    Paths p{td.path()};
    ModLibrary lib(p);
    CHECK_EQ(lib.active_profile(), "Default");
    put(p.profiles() + "/active.txt", "  \n");
    CHECK_EQ(lib.active_profile(), "Default");
    put(p.profiles() + "/active.txt", " Speedrun \n");
    CHECK_EQ(lib.active_profile(), "Speedrun");
    CHECK_EQ(lib.profile_names(), (std::vector<std::string>{"Speedrun"}));   // active, though no file yet
}

TEST(profiles_write_profile_exact) {   // :530-547
    TempDir td;
    ModLibrary lib(Paths{td.path()});
    ProfileEntry e;
    e.path = "a.iro";
    e.id = "id1";
    e.name = "N & \"M\"";
    e.enabled = true;
    e.chosen["look"] = 2;
    e.chosen["extra"] = 0;
    ProfileEntry w;
    w.id = "wait";
    std::string err;
    CHECK(lib.write_profile("P <1>", {e, w}, &err));
    CHECK_EQ(read_file(lib.profile_file("P <1>")),
             "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<Profile Name=\"P &lt;1&gt;\">\n"
             "  <Mod Path=\"a.iro\" ID=\"id1\" Name=\"N &amp; &quot;M&quot;\" Enabled=\"true\">\n"
             "    <Option ID=\"extra\" Value=\"0\"/>\n    <Option ID=\"look\" Value=\"2\"/>\n  </Mod>\n"
             "  <Mod ID=\"wait\" Enabled=\"false\"/>\n</Profile>\n");
    auto back = ModLibrary::read_profile(lib.profile_file("P <1>"));
    CHECK_EQ(back.size(), (size_t)2);
    CHECK_EQ(back[0].name, "N & \"M\"");
    CHECK(back[0].enabled);
    CHECK_EQ(back[0].chosen.at("look"), 2);
    CHECK(back[1].waiting());
    CHECK_EQ(lib.profile_names(), (std::vector<std::string>{"Default", "P <1>"}));
}

TEST(profiles_switch_new_rename_delete) {
    TempDir td;
    Paths p{td.path()};
    ModLibrary lib(p);
    std::string err;
    lib.mods = {mod("x.iro", true), mod("y.iro", true)};
    lib.mods[1].chosen["look"] = 2;
    CHECK(lib.save(&err));
    CHECK(is_file(p.mods() + "/profile.xml"));
    CHECK(is_file(p.profiles() + "/Default.xml"));
    CHECK_EQ(read_file(p.mods() + "/profile.xml"),
             "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<Profile Language=\"en\">\n  <Mod Path=\"x.iro\" Enabled=\"true\"/>\n"
             "  <Mod Path=\"y.iro\" Enabled=\"true\">\n    <Option ID=\"look\" Value=\"2\"/>\n  </Mod>\n</Profile>\n");

    // new, empty: every mod off, order kept, and it is active
    CHECK(lib.new_profile("Alt", false, &err));
    CHECK_EQ(lib.active_profile(), "Alt");
    CHECK(!lib.mods[0].enabled && !lib.mods[1].enabled);
    CHECK_EQ(lib.mods[1].chosen.at("look"), 2);   // options kept
    CHECK(read_file(p.mods() + "/profile.xml").find("Enabled=\"true\"") == std::string::npos);
    lib.mods[0].enabled = true;
    lib.mods[0].chosen["extra"] = 1;
    CHECK(lib.save(&err));

    // back to Default: its state returns, and Alt keeps its changes
    CHECK(lib.switch_profile("Default", nullptr, &err));
    CHECK_EQ(lib.active_profile(), "Default");
    CHECK(lib.mods[0].enabled && lib.mods[1].enabled);
    CHECK(lib.mods[0].chosen.empty());
    CHECK_EQ(lib.profile_names(), (std::vector<std::string>{"Alt", "Default"}));
    CHECK(lib.switch_profile("Alt", nullptr, &err));
    CHECK(lib.mods[0].enabled && !lib.mods[1].enabled);
    CHECK_EQ(lib.mods[0].chosen.at("extra"), 1);

    // a copy of the active one
    CHECK(lib.new_profile("Copy", true, &err));
    CHECK(lib.mods[0].enabled && !lib.mods[1].enabled);
    // a name with no file starts with every mod off
    CHECK(lib.switch_profile("Fresh", nullptr, &err));
    CHECK(!lib.mods[0].enabled && !lib.mods[1].enabled);

    // rename the inactive Alt, then the active Fresh
    CHECK(lib.rename_profile("Alt", "Beta", &err));
    CHECK(!is_file(p.profiles() + "/Alt.xml"));
    CHECK(is_file(p.profiles() + "/Beta.xml"));
    CHECK_EQ(lib.active_profile(), "Fresh");
    CHECK(lib.rename_profile("Fresh", "Fresher", &err));
    CHECK_EQ(lib.active_profile(), "Fresher");
    CHECK_EQ(lib.profile_names(), (std::vector<std::string>{"Beta", "Copy", "Default", "Fresher"}));

    // delete: the active one is refused
    CHECK(!lib.delete_profile("fresher", &err));
    CHECK(!err.empty());
    CHECK(is_file(lib.profile_file("Fresher")));
    CHECK(lib.delete_profile("Beta", &err));
    CHECK_EQ(lib.profile_names(), (std::vector<std::string>{"Copy", "Default", "Fresher"}));
    // a rename that only changes case keeps the file
    CHECK(lib.rename_profile("Copy", "COPY", &err));
    CHECK_EQ(lib.profile_names(), (std::vector<std::string>{"COPY", "Default", "Fresher"}));
    CHECK(is_file(lib.profile_file("COPY")));
}

TEST(profiles_waiting_entries_keep_place) {   // :565-584
    TempDir td;
    Paths p{td.path()};
    ModLibrary lib(p);
    std::string err;
    ProfileEntry x, y, w1, w2;
    x.path = "x.iro"; y.path = "y.iro";
    w1.id = "g1"; w1.name = "G One";
    w2.id = "g2"; w2.name = "G Two";
    CHECK(lib.write_profile("Default", {w1, x, w2, y}, &err));
    lib.mods = {mod("y.iro", true), mod("x.iro", true)};   // the player reordered
    CHECK(lib.save_active_profile(&err));
    auto got = ModLibrary::read_profile(lib.profile_file("Default"));
    CHECK_EQ(got.size(), (size_t)4);
    // w1 had nothing above it: first. w2 follows x.
    CHECK(got[0].waiting() && got[0].id == "g1");
    CHECK_EQ(got[1].path, "y.iro");
    CHECK_EQ(got[2].path, "x.iro");
    CHECK(got[3].waiting() && got[3].id == "g2");
    CHECK_EQ(lib.waiting_for("Default").size(), (size_t)2);
}

TEST(profiles_waiting_entry_resolved_on_switch) {
    TempDir td;
    ModLibrary lib(Paths{td.path()});
    std::string err;
    ProfileEntry w;
    w.id = "g1"; w.enabled = true; w.chosen["look"] = 2;
    ProfileEntry x;
    x.path = "x.iro"; x.enabled = true;
    CHECK(lib.write_profile("Setup", {w, x}, &err));
    lib.mods = {mod("x.iro"), mod("G1.iro")};
    CHECK(lib.switch_profile("Setup", [](const std::string &id) { return id == "g1" ? std::string("g1.iro") : std::string(); }, &err));
    CHECK_EQ(files(lib), (std::vector<std::string>{"G1.iro", "x.iro"}));
    CHECK(lib.mods[0].enabled);
    CHECK_EQ(lib.mods[0].chosen.at("look"), 2);
    auto saved = ModLibrary::read_profile(lib.profile_file("Setup"));
    CHECK_EQ(saved[0].path, "G1.iro");   // written back with its file
    CHECK(lib.waiting_for("Setup").empty());
}

TEST(enable_new_switches_on) {   // LauncherActivity.java:1533-1537
    TempDir td;
    Paths p{td.path()};
    cp(data() + "/library/alpha.iro", p.mods() + "/a.iro");
    ModLibrary lib(p);
    lib.enable_new("A.IRO");
    ModLibrary again(p);
    again.load();
    CHECK_EQ(again.mods.size(), (size_t)1);
    CHECK(again.mods[0].enabled);
}

// L6 (Task 15 Minor 10): the Mods page's Move names a row's mod through title_of: a file the library no longer has (gone
// from mods/ since the rows were built; mod_of() null) shows its file name instead of dereferencing null
TEST(test_mods_tab_unknown_file_no_crash) {
    TempDir td;
    Paths p{td.path()};
    cp(data() + "/library/alpha.iro", p.mods() + "/a.iro");
    ModLibrary lib(p);
    lib.load();
    CHECK(lib.by_file("gone.iro") == nullptr);
    CHECK_EQ(lib.title_of("gone.iro"), std::string("gone.iro"));
    CHECK_EQ(lib.title_of("A.IRO"), std::string("Alpha Pack"));
}

// U4 (Task 15 Minor 9): a long profile name is cut to 40 characters (the Java's String.length: UTF-16 units) on a
// character's boundary, never inside a UTF-8 sequence (the cut name is a file name and a row's text)
TEST(test_profile_name_truncates_on_utf8_boundary) {
    const std::string e_acute = "\xC3\xA9";        // é: 2 bytes, 1 unit
    const std::string emoji = "\xF0\x9F\x8E\xAE";  // 🎮: 4 bytes, 2 units (a surrogate pair in Java)
    std::string typed = "a";
    for (int i = 0; i < 45; i++) typed += e_acute;
    std::string want = "a";
    for (int i = 0; i < 39; i++) want += e_acute;
    CHECK_EQ(ModLibrary::tidy_profile_name(typed), want);   // 40 characters, 79 bytes
    CHECK_EQ(ModLibrary::tidy_profile_name(std::string(39, 'b') + emoji), std::string(39, 'b'));   // the pair is not split
    CHECK_EQ(ModLibrary::tidy_profile_name(std::string(38, 'b') + emoji + "c"), std::string(38, 'b') + emoji);
    CHECK_EQ(ModLibrary::tidy_profile_name(std::string(39, 'x') + " " + e_acute), std::string(39, 'x'));   // trimmed after the cut
    CHECK_EQ(ModLibrary::tidy_profile_name("  My \t  " + e_acute + "quipe \n "), "My " + e_acute + "quipe");
    CHECK_EQ(ModLibrary::tidy_profile_name(std::string(40, 'z') + "tail"), std::string(40, 'z'));
    CHECK_EQ(ModLibrary::tidy_profile_name(" \t "), std::string());
}
