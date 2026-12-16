// test_conflicts.cpp: Task 5 of M4b: ConflictChecker (ConflictChecker.java).
#include "check.hpp"

#include <cstdlib>

#include "conflict_checker.hpp"
#include "fsutil.hpp"

using namespace ff7l;
using namespace ff7l::ConflictChecker;
using ff7l_test::TempDir;

extern "C" int ff7l_test_rename(const char *a, const char *b) { return rename(a, b); }

static std::string data() { return std::getenv("FF7L_TEST_DATA") ? std::getenv("FF7L_TEST_DATA") : "build/launcher-test/data"; }
static void put(const std::string &p, const std::string &text) {
    std::string e;
    CHECK(write_atomic(p, text, &e));
}
static void cp(const std::string &from, const std::string &to) {
    make_dirs(to.substr(0, to.rfind('/')));
    CHECK_EQ(std::system(("cp -R '" + from + "' '" + to + "'").c_str()), 0);
}

// an installed, enabled mod
static Mod have(const std::string &id, const std::string &name, const std::string &category = "") {
    Mod m;
    m.file = name + ".iro";
    m.enabled = true;
    m.id = id;
    m.name = name;
    m.category = category;
    return m;
}
static CatalogMod want(const std::string &id, const std::string &name, const std::string &category = "") {
    CatalogMod c;
    c.id = id;
    c.name = name;
    c.category = category;
    return c;
}

TEST(before_install_forbids) {
    TempDir td;
    ModLibrary lib(Paths{td.path()});
    Mod h = have("h1", "H");
    h.forbids = {{"C1", "why"}};
    lib.mods = {h};
    CatalogMod c = want("c1", "C");
    auto w = before_install(CatalogView{}, lib, {&c});
    CHECK_EQ(w.size(), (size_t)1);
    CHECK_EQ(w[0].text, "H says it does not work with C: why");
    CHECK(w[0].serious);
    lib.mods[0].forbids = {{"c1", ""}};
    w = before_install(CatalogView{}, lib, {&c});
    CHECK_EQ(w.size(), (size_t)1);
    CHECK_EQ(w[0].text, "H says it does not work with C.");
    // a disabled or broken mod says nothing; an update of the same mod says nothing; a mod meant to go with it says nothing
    lib.mods[0].enabled = false;
    CHECK(before_install(CatalogView{}, lib, {&c}).empty());
    lib.mods[0].enabled = true;
    CatalogMod same = want("H1", "H");
    CHECK(before_install(CatalogView{}, lib, {&same}).empty());
    c.requirements = {{"H1", "needs it"}};
    CHECK(before_install(CatalogView{}, lib, {&c}).empty());
}

TEST(before_install_gameplay_pair) {   // :115-149
    TempDir td;
    ModLibrary lib(Paths{td.path()});
    lib.mods = {have("h1", "H", "Gameplay")};
    CatalogMod c = want("c1", "C", "Gameplay");
    auto w = before_install(CatalogView{}, lib, {&c});
    CHECK_EQ(w.size(), (size_t)1);
    CHECK_EQ(w[0].text, "C and H both change the game data (stats, enemies, items). Two gameplay mods usually replace the same "
                        "files, so one of them will mostly not apply -- use one unless C's page says it works with H.");
    CHECK(w[0].serious);
}

TEST(before_install_overlap) {
    TempDir td;
    ModLibrary lib(Paths{td.path()});
    lib.mods = {have("h1", "H", "Field Models")};
    CatalogMod c = want("c1", "C", "Field Models");
    auto w = before_install(CatalogView{}, lib, {&c});
    CHECK_EQ(w.size(), (size_t)1);
    CHECK_EQ(w[0].text, "C and H both replace field models. C goes to the bottom of your Mods list, so H's files win where they "
                        "overlap (move C up to prefer it).");
    CHECK(!w[0].serious);
    // the batch sees itself: a second wanted mod is compared with the first
    CatalogMod d = want("d1", "D", "Field Models");
    w = before_install(CatalogView{}, lib, {&c, &d});
    CHECK_EQ(w.size(), (size_t)3);   // C-H, D-H, D-C
    // words: a soundtrack in Media, found by name and tags; "remake" is a word of its own
    lib.mods = {have("h1", "Remake Tunes", "Media")};
    CatalogMod m = want("m1", "Orchestra", "Media");
    w = before_install(CatalogView{}, lib, {&m});
    CHECK_EQ(w.size(), (size_t)1);
    CHECK(w[0].text.find("both replace music") != std::string::npos);
    CatalogMod n = want("n1", "Premakeover", "Media");   // not a word
    CHECK(before_install(CatalogView{}, lib, {&n}).empty());
    // the catalog fills in what an installed mod's mod.xml lacks
    lib.mods = {have("", "H")};
    CatalogMod hc = want("hid", "H", "Field Models");
    CatalogView view;
    view.installed_by_file = [&](const std::string &f) { return f == "H.iro" ? &hc : nullptr; };
    w = before_install(view, lib, {&c});
    CHECK_EQ(w.size(), (size_t)1);
}

TEST(area_names) {
    CHECK_EQ(area("CHAR"), "field models");
    CHECK_EQ(area("high"), "minigames");
    CHECK_EQ(area("(root)"), "game folder files");
    CHECK_EQ(area("unheard"), "unheard");
}

static CatalogView view_of(std::vector<CatalogMod> *mods, std::map<std::string, std::string> installed = {}) {
    CatalogView v;
    v.by_id = [mods](const std::string &id) -> const CatalogMod * {
        for (const CatalogMod &m : *mods) if (lower_ascii(m.id) == lower_ascii(id)) return &m;
        return nullptr;
    };
    v.all = [mods]() { std::vector<const CatalogMod *> o; for (const CatalogMod &m : *mods) o.push_back(&m); return o; };
    v.installed_file = [installed](const std::string &id) { auto it = installed.find(id); return it == installed.end() ? "" : it->second; };
    return v;
}

TEST(report_from_native_json) {
    TempDir td;
    Paths p{td.path()};
    cp(data() + "/library/alpha.iro", p.mods() + "/alpha.iro");
    cp(data() + "/library/beta_ui", p.mods() + "/beta_ui");
    put(p.mods() + "/profile.xml",
        "<Profile Language=\"en\">\n  <Mod Path=\"beta_ui\"/>\n  <Mod Path=\"alpha.iro\"/>\n</Profile>\n");
    ModLibrary lib(p);
    lib.load();
    std::vector<CatalogMod> none;
    const std::string json = conflicts_json(lib.profile_path());
    Report r = report(json, view_of(&none), lib);
    CHECK_EQ(r.overlaps, 1);
    CHECK_EQ(r.pairs.size(), (size_t)1);
    CHECK_EQ(r.pairs[0][0], "beta_ui");   // listed first: wins
    CHECK_EQ(r.pairs[0][1], "alpha.iro");
    CHECK_EQ(r.pair_names[0][0], "Beta Folder");
    bool overlap = false, needs = false;
    for (const Warning &w : r.lines) {
        if (w.text == "Beta Folder and Alpha Pack both replace 2 game files (sound effects, field files). Beta Folder is higher in "
                      "the list, so its version is used.") overlap = true;
        if (w.text == "Alpha Pack needs another mod (cccccccc-1111-0000-0000-000000000003), which is not enabled: Needs the Gamma pack") needs = true;
    }
    CHECK(overlap);
    CHECK(needs);
    CHECK_EQ(r.problems, 1);
    CHECK_EQ(r.per_mod["beta_ui"][0], "Overrides Alpha Pack in 2 files");
    CHECK_EQ(r.per_mod["alpha.iro"].back(), "2 files overridden by Beta Folder");
    // the catalog names the missing mod
    std::vector<CatalogMod> cat = {want("CCCCCCCC-1111-0000-0000-000000000003", "Gamma Pack")};
    r = report(json, view_of(&cat), lib);
    bool named = false;
    for (const Warning &w : r.lines) if (w.text.find("Alpha Pack needs Gamma Pack, which is not enabled") == 0) named = true;
    CHECK(named);
    // beta (a UI mod) is above: no interface-order complaint
    CHECK(!r.interface_below);
    // swapped: the content mod wins over the UI mod's files, which are the "field" ones, not menus: still none
    CHECK(report("", view_of(&none), lib).lines.empty());
    CHECK(report("not json", view_of(&none), lib).lines.empty());
    CHECK(report("{}", view_of(&none), lib).lines.empty());
}

TEST(report_forbids_reordered_settings_from_json) {
    TempDir td;
    ModLibrary lib(Paths{td.path()});
    std::vector<CatalogMod> none;
    const char *j = "{\"mods\":[{\"file\":\"a.iro\",\"id\":\"a\",\"name\":\"A\"},{\"file\":\"b\",\"id\":\"b\",\"name\":\"\"}],"
                    "\"overlaps\":[],\"forbids\":[{\"mod\":0,\"other\":1,\"why\":\"\"},{\"mod\":5,\"other\":1,\"why\":\"x\"}],"
                    "\"requires\":[],\"reordered\":[{\"mod\":1,\"other\":0,\"below\":true}],"
                    "\"settings\":[{\"mod\":0,\"option\":\"view\",\"value\":\"5\"}]}";
    Report r = report(j, view_of(&none), lib);
    CHECK_EQ(r.lines.size(), (size_t)3);
    CHECK_EQ(r.lines[0].text, "A says it does not work with .");   // name "" is a present key: kept, as optString
    CHECK_EQ(r.problems, 1);
}

TEST(option_needs) {   // :203-255
    TempDir td;
    ModLibrary lib(Paths{td.path()});
    Mod m = have("m", "Finishing Touch");
    ModOption o;
    o.id = "ui"; o.name = "UI Theme"; o.default_value = 0;
    o.description = "Full ESUI Theme. Enhanced Stock UI mod required. Works great.";
    m.options = {o};
    m.chosen["ui"] = 1;
    lib.mods = {m};
    std::vector<CatalogMod> cat = {want("e1", "[Menu] Enhanced Stock UI")};
    Report r;
    option_needs(r, lib, view_of(&cat));
    CHECK_EQ(r.lines.size(), (size_t)1);
    CHECK_EQ(r.lines[0].text, "Finishing Touch: the option \"UI Theme\" needs [Menu] Enhanced Stock UI, which is not installed. "
                              "Turn the option off (Options) or install it; without it the game may crash.");
    CHECK(r.lines[0].serious);
    CHECK_EQ(r.problems, 1);
    CHECK_EQ(r.per_mod["finishing touch.iro"][0], "Option \"UI Theme\" needs [Menu] Enhanced Stock UI");
    // installed but not enabled
    Report r2;
    option_needs(r2, lib, view_of(&cat, {{"e1", "esui.iro"}}));
    CHECK_EQ(r2.lines.size(), (size_t)1);
    CHECK(r2.lines[0].text.find("which is not enabled. Turn the option off (Options) or enable it;") != std::string::npos);
    // installed and enabled: fine
    Mod esui = have("e1", "esui");
    lib.mods.push_back(esui);
    Report r3;
    option_needs(r3, lib, view_of(&cat, {{"e1", "ESUI.iro"}}));
    CHECK(r3.lines.empty());
    // the option off: fine
    lib.mods.pop_back();
    lib.mods[0].chosen["ui"] = 0;
    Report r4;
    option_needs(r4, lib, view_of(&cat));
    CHECK(r4.lines.empty());
    // one choice of several ("either ... or"): not a need
    lib.mods[0].chosen["ui"] = 1;
    lib.mods[0].options[0].description = "Requires either Enhanced Stock UI enabled, or ECHOS for the rest.";
    Report r5;
    option_needs(r5, lib, view_of(&cat));
    CHECK(r5.lines.empty());
    // a short catalog name is never looked for
    cat = {want("s", "UI")};
    lib.mods[0].options[0].description = "UI mod required.";
    Report r6;
    option_needs(r6, lib, view_of(&cat));
    CHECK(r6.lines.empty());
}

TEST(interface_order) {   // :242-255
    TempDir td;
    ModLibrary lib(Paths{td.path()});
    Mod c = have("c", "Echo-S", "Media"), ui = have("u", "Stock UI", "User Interface");
    c.file = "c.iro";
    ui.file = "ui.iro";
    lib.mods = {c, ui};
    Report r;
    r.pairs = {{"c.iro", "ui.iro"}};
    r.pair_names = {{"Echo-S", "Stock UI"}};
    r.pair_areas = {{"field files", "menus"}};
    interface_order(r, lib);
    CHECK_EQ(r.lines.size(), (size_t)1);
    CHECK_EQ(r.lines[0].text, "Echo-S is above Stock UI, so its font replaces Stock UI's while the letter spacing stays Stock UI's: "
                              "text looks squeezed. Put interface mods first.");
    CHECK(r.lines[0].serious);
    CHECK(r.interface_below);
    CHECK_EQ(r.problems, 1);
    CHECK_EQ(r.per_mod["ui.iro"][0], "Its menu textures are hidden by Echo-S: move it up");
    // areas without menus or textures: nothing; a UI mod winning: nothing
    Report r2;
    r2.pairs = {{"c.iro", "ui.iro"}};
    r2.pair_names = {{"Echo-S", "Stock UI"}};
    r2.pair_areas = {{"music"}};
    interface_order(r2, lib);
    CHECK(r2.lines.empty());
    Report r3;
    r3.pairs = {{"ui.iro", "c.iro"}};
    r3.pair_names = {{"Stock UI", "Echo-S"}};
    r3.pair_areas = {{"menus"}};
    interface_order(r3, lib);
    CHECK(r3.lines.empty());
}

TEST(report_runs_option_needs_without_native_json) {   // LauncherActivity.java:870-872: both always run
    TempDir td;
    ModLibrary lib(Paths{td.path()});
    Mod m = have("m", "Finishing Touch");
    ModOption o;
    o.id = "ui"; o.name = "UI Theme";
    o.description = "Enhanced Stock UI mod required.";
    m.options = {o};
    m.chosen["ui"] = 1;
    lib.mods = {m};
    std::vector<CatalogMod> cat = {want("e1", "Enhanced Stock UI")};
    for (const char *json : {"", "not json", "{}"}) {
        Report r = report(json, view_of(&cat), lib);
        CHECK_EQ(r.lines.size(), (size_t)1);
        CHECK_EQ(r.problems, 1);
    }
}

TEST(notes_of_an_installed_mod) {   // its catalog page's notes (LauncherActivity.java:1423-1425)
    CHECK(notes_of(nullptr, "alpha.iro").empty());   // no report yet: nothing
    Report r;
    r.note("Alpha.iro", "Overrides Beta in 2 files");
    r.note("alpha.iro", "Does not work with Gamma");
    r.note("beta", "2 files overridden by Alpha");
    const std::vector<std::string> a = notes_of(&r, "ALPHA.iro");   // the installed file, case ignored
    CHECK_EQ(a.size(), (size_t)2);
    CHECK_EQ(a[0], "Overrides Beta in 2 files");
    CHECK_EQ(a[1], "Does not work with Gamma");
    CHECK_EQ(notes_of(&r, "beta").size(), (size_t)1);
    CHECK(notes_of(&r, "gamma.iro").empty());        // a mod the report says nothing of
    CHECK(notes_of(&r, "").empty());
}
