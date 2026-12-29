// test_mod_info.cpp: Task 5 of M4b: mod_json, read_mod_file and mod_files (upstream ff7_launcher_jni.cpp's
// nativeModInfo, nativeModFile and Sfx_nativeModFiles).
#include "check.hpp"

#include <cstdlib>

#include "conflict_checker.hpp"
#include "fsutil.hpp"
#include "json.hpp"
#include "mod_info.hpp"

using namespace ff7l;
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

TEST(mod_json_iro_keys) {
    nlohmann::json j = nlohmann::json::parse(mod_json(data() + "/library/alpha.iro"));
    for (const char *k : {"kind", "hasModXml", "files", "id", "name", "author", "version", "category", "description", "link",
                          "options", "ffnx", "requires", "forbids", "before", "after", "unsupported"})
        CHECK(j.contains(k));
    CHECK(!j.contains("error"));
    CHECK_EQ(j["kind"].get<std::string>(), "iro");
    CHECK(j["hasModXml"].get<bool>());
    CHECK_EQ(j["files"].get<int>(), 6);
    CHECK_EQ(j["id"].get<std::string>(), "AAAAAAAA-1111-0000-0000-000000000001");
    CHECK_EQ(j["name"].get<std::string>(), "Alpha Pack");
    CHECK_EQ(j["author"].get<std::string>(), "Gen Erator");
    CHECK_EQ(j["version"].get<std::string>(), "2.5");
    CHECK_EQ(j["category"].get<std::string>(), "Gameplay");
    CHECK_EQ(j["link"].get<std::string>(), "https://example.invalid/alpha");
    CHECK_EQ(j["options"].size(), (size_t)2);
    CHECK_EQ(j["options"][0]["id"].get<std::string>(), "Look");
    CHECK_EQ(j["options"][0]["default"].get<int>(), 1);
    CHECK_EQ(j["options"][0]["values"][1]["value"].get<int>(), 2);
    CHECK_EQ(j["options"][0]["values"][0]["preview"].get<std::string>(), "preview\\one.png");
    CHECK_EQ(j["options"][1]["type"].get<std::string>(), "Bool");
    CHECK_EQ(j["options"][1]["values"].size(), (size_t)0);
    CHECK_EQ(j["ffnx"].size(), (size_t)2);
    CHECK_EQ(j["ffnx"][0]["key"].get<std::string>(), "external_music_path");
    CHECK_EQ(j["ffnx"][0]["when"].get<std::string>(), "");
    CHECK_EQ(j["ffnx"][1]["when"].get<std::string>(), "look=2;extra=1");
    CHECK_EQ(j["ffnx"][1]["value"].get<std::string>(), "4");
    CHECK_EQ(j["requires"][0]["id"].get<std::string>(), "cccccccc-1111-0000-0000-000000000003");
    CHECK_EQ(j["requires"][0]["why"].get<std::string>(), "Needs the Gamma pack");
    CHECK_EQ(j["forbids"].size(), (size_t)2);
    CHECK_EQ(j["before"][0].get<std::string>(), "99999999-1111-0000-0000-000000000009");
    CHECK_EQ(j["after"][0].get<std::string>(), "ffffffff-1111-0000-0000-000000000006");
    CHECK_EQ(j["unsupported"][0].get<std::string>(), "LoadLibrary: plugin.dll");
}

TEST(mod_json_folder) {
    nlohmann::json j = nlohmann::json::parse(mod_json(data() + "/library/beta_ui"));
    CHECK_EQ(j["kind"].get<std::string>(), "folder");
    CHECK(j["hasModXml"].get<bool>());
    CHECK_EQ(j["files"].get<int>(), 0);
    CHECK_EQ(j["category"].get<std::string>(), "User Interface");
    TempDir td;   // no mod.xml at all: still a mod
    make_dirs(td.at("bare"));
    j = nlohmann::json::parse(mod_json(td.at("bare")));
    CHECK(!j["hasModXml"].get<bool>());
    CHECK_EQ(j["name"].get<std::string>(), "");
}

TEST(mod_json_errors) {
    CHECK_EQ(mod_json(data() + "/library/nothing.iro"), "{\"error\":\"not found\"}");
    nlohmann::json j = nlohmann::json::parse(mod_json(data() + "/library/broken.iro"));
    CHECK(j.contains("error"));
    CHECK(!j["error"].get<std::string>().empty());
    TempDir td;   // a mod.xml that is not a ModInfo document
    put(td.at("bad/mod.xml"), "<NotAMod/>");
    j = nlohmann::json::parse(mod_json(td.at("bad")));
    CHECK(j.contains("error"));
}

TEST(mod_json_bom_and_bad_utf8) {
    TempDir td;
    put(td.at("m/Mod.xml"), "\xEF\xBB\xBF<ModInfo><Name>Caf\xE9 \"q\"\t</Name><Author>\xC3\xA9</Author></ModInfo>");
    std::string s = mod_json(td.at("m"));
    nlohmann::json j = nlohmann::json::parse(s);   // strict: the Latin-1 byte must not break the document
    CHECK_EQ(j["name"].get<std::string>(), "Caf\xEF\xBF\xBD \"q\"");
    CHECK_EQ(j["author"].get<std::string>(), "\xC3\xA9");
}

TEST(read_mod_file_rules) {
    std::vector<uint8_t> v;
    TempDir td;
    CHECK(!read_mod_file(data() + "/library/alpha.iro", "", v));
    CHECK(!read_mod_file(data() + "/library/alpha.iro", "preview\\..\\x", v));
    CHECK(!read_mod_file(data() + "/library/alpha.iro", "preview\\none.png", v));
    CHECK(!read_mod_file(td.at("absent"), "x", v));
    CHECK(read_mod_file(data() + "/library/alpha.iro", "preview\\one.png", v));
    CHECK_EQ(std::string(v.begin(), v.end()), "picture one");
    // a folder mod: "\" is read as "/"
    put(td.at("f/sub/file.txt"), "folder bytes");
    CHECK(read_mod_file(td.at("f"), "sub\\file.txt", v));
    CHECK_EQ(std::string(v.begin(), v.end()), "folder bytes");
    CHECK(!read_mod_file(td.at("f"), "..\\f\\sub\\file.txt", v));
    // empty, and over 32 MB
    put(td.at("f/empty.bin"), "");
    CHECK(!read_mod_file(td.at("f"), "empty.bin", v));
    put(td.at("f/big.bin"), std::string((32u << 20) + 1, 'x'));
    CHECK(!read_mod_file(td.at("f"), "big.bin", v));
    put(td.at("f/max.bin"), std::string(32u << 20, 'x'));
    CHECK(read_mod_file(td.at("f"), "max.bin", v));
    CHECK_EQ(v.size(), (size_t)(32u << 20));
}

TEST(mod_files_overlay) {
    TempDir td;
    cp(data() + "/library/alpha.iro", td.at("mods/alpha.iro"));
    cp(data() + "/library/beta_ui", td.at("mods/beta_ui"));
    const std::string profile = td.at("mods/profile.xml"), cache = td.at("cache/sfx");
    const std::vector<std::string> rels = {"sfx/1.ogg", "field/only_alpha.bin", "sfx/none.ogg"};
    put(profile, "<Profile Language=\"en\">\n  <Mod Path=\"beta_ui\"/>\n  <Mod Path=\"alpha.iro\"/>\n</Profile>\n");
    auto hit = mod_files(profile, cache, rels);
    CHECK_EQ(hit.size(), (size_t)3);
    CHECK_EQ(read_file(hit[0]), "beta sound");     // the higher mod wins
    CHECK_EQ(read_file(hit[1]), "only alpha");     // an archive entry is extracted into the cache
    CHECK(hit[1].find(cache) == 0);
    CHECK_EQ(hit[2], "");                          // no mod has it
    put(profile, "<Profile Language=\"en\">\n  <Mod Path=\"alpha.iro\"/>\n  <Mod Path=\"beta_ui\"/>\n</Profile>\n");
    hit = mod_files(profile, cache, rels);
    CHECK_EQ(read_file(hit[0]), "alpha sound");
    // a disabled mod does not count
    put(profile, "<Profile Language=\"en\">\n  <Mod Path=\"alpha.iro\" Enabled=\"false\"/>\n  <Mod Path=\"beta_ui\"/>\n</Profile>\n");
    hit = mod_files(profile, cache, rels);
    CHECK_EQ(read_file(hit[0]), "beta sound");
    CHECK_EQ(hit[1], "");
}

// Nothing in the launcher keeps an archive open once it has read it: on Horizon the mod could then not be updated, trimmed or
// removed until the launcher was closed.
TEST(mods_are_closed_after_reading) {
    TempDir td;
    const std::string iro = td.at("mods/alpha.iro"), profile = td.at("mods/profile.xml");
    cp(data() + "/library/alpha.iro", iro);
    cp(data() + "/library/beta_ui", td.at("mods/beta_ui"));
    put(profile, "<Profile Language=\"en\">\n  <Mod Path=\"alpha.iro\"/>\n  <Mod Path=\"beta_ui\"/>\n</Profile>\n");
    CHECK_EQ(read_file(mod_files(profile, td.at("cache/sfx"), {"sfx/1.ogg"})[0]), "alpha sound");
    CHECK(!ff7l_test::is_open(iro));
    CHECK(ConflictChecker::conflicts_json(profile).find("alpha.iro") != std::string::npos);
    CHECK(!ff7l_test::is_open(iro));
    mod_json(iro);
    CHECK(!ff7l_test::is_open(iro));
}
