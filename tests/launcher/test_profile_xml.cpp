// test_profile_xml.cpp: Task 4 of M4b: write_mods (ModLibrary.java:425-440) and the game reading its output.
#include "check.hpp"

#include "fsutil.hpp"
#include "mod.hpp"
#include "mods.h"
#include "profile_xml.hpp"

#include <cstdlib>
#include <cstring>

using namespace ff7l;
using ff7l_test::TempDir;

extern "C" int ff7l_test_rename(const char *a, const char *b) { return rename(a, b); }

static std::vector<Mod> two() {
    Mod a, b;
    a.file = "a.iro"; a.enabled = true;
    b.file = "b"; b.enabled = false; b.chosen["x"] = 2;
    return {a, b};
}

TEST(write_mods_exact) {
    TempDir td;
    std::string e, p = td.at("mods/profile.xml");
    CHECK(write_mods(p, "fr", two(), &e));
    CHECK_EQ(read_file(p),
             "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<Profile Language=\"fr\">\n  <Mod Path=\"a.iro\" Enabled=\"true\"/>\n"
             "  <Mod Path=\"b\" Enabled=\"false\">\n    <Option ID=\"x\" Value=\"2\"/>\n  </Mod>\n</Profile>\n");
}

TEST(xml_escape_four) {
    CHECK_EQ(xml_escape("&\"<>"), "&amp;&quot;&lt;&gt;");
    CHECK_EQ(xml_escape("a'b"), "a'b");
    TempDir td;
    std::string e, p = td.at("profile.xml");
    std::vector<Mod> m = two();
    m[0].file = "a&\"<>.iro";
    CHECK(write_mods(p, "e\"n", m, &e));
    CHECK(read_file(p).find("Language=\"e&quot;n\"") != std::string::npos);
    CHECK(read_file(p).find("Path=\"a&amp;&quot;&lt;&gt;.iro\"") != std::string::npos);
}

TEST(write_mods_via_part) {
    TempDir td;
    std::string e, p = td.at("mods/profile.xml");
    CHECK(write_mods(p, "en", two(), &e));
    CHECK(write_mods(p, "en", {}, &e));   // replaces the existing file
    CHECK(!is_file(p + ".part"));
    CHECK_EQ(read_file(p), "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<Profile Language=\"en\">\n</Profile>\n");
}

static void mod_folder(const std::string &dir, const char *id) {
    std::string e;
    CHECK(write_atomic(dir + "/mod.xml", std::string("<ModInfo><ID>") + id + "</ID><Name>" + id + "</Name></ModInfo>", &e));
}

// the game's own loader (src/mods, linked by tools/test_launcher.sh) reads what write_mods wrote
TEST(profile_read_by_game) {
    TempDir td;
    std::string e, mods = td.at("mods");
    mod_folder(mods + "/a", "mod-a");
    mod_folder(mods + "/b", "mod-b");
    std::vector<Mod> m = two();
    m[0].file = "a";
    CHECK(write_mods(mods + "/profile.xml", "en", m, &e));
    char *j = ff7_mods_conflicts_json((mods + "/profile.xml").c_str());
    std::string js = j ? j : "";
    std::free(j);
    CHECK(js.find("\"file\":\"a\"") != std::string::npos && js.find("mod-a") != std::string::npos);
    CHECK(js.find("mod-b") == std::string::npos);   // b is disabled: kept in the profile, not applied
    m[1].enabled = true;
    CHECK(write_mods(mods + "/profile.xml", "en", m, &e));
    j = ff7_mods_conflicts_json((mods + "/profile.xml").c_str());
    js = j ? j : "";
    std::free(j);
    CHECK(js.find("mod-a") != std::string::npos && js.find("mod-b") != std::string::npos);
}
