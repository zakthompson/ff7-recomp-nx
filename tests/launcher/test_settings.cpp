// test_settings.cpp: Task 3 of M4b: Paths, fsutil, cancel and LauncherSettings (config/launcher.json, M4b-R8).
#include "check.hpp"

#include "cancel.hpp"
#include "fsutil.hpp"
#include "json.hpp"
#include "paths.hpp"
#include "settings.hpp"

#include <cstring>
#include <errno.h>
#include <unistd.h>

using namespace ff7l;
using ff7l_test::TempDir;

// The stand-in for Horizon's rename (tools/test_launcher.sh passes -DFF7_RENAME_IMPL=ff7l_test_rename): with g_horizon
// set it fails over an existing target, like tests/nx/test_rename.c.
static bool g_horizon = false;
extern "C" int ff7l_test_rename(const char *a, const char *b) {
    if (g_horizon && access(b, F_OK) == 0) { errno = EEXIST; return -1; }
    return rename(a, b);
}

TEST(settings_defaults_match_android) {
    CHECK_EQ(kSettingDefaultsCount, (size_t)43);
    LauncherSettings s("/nonexistent/launcher.json");
    for (size_t i = 0; i < kSettingDefaultsCount; i++) {
        const SettingDefault &d = kSettingDefaults[i];
        CHECK(d.java && *d.java);
        if (d.kind == 'i') CHECK_EQ(s.get_int(d.key), d.i);
        else if (d.kind == 'b') CHECK_EQ(s.get_bool(d.key), d.i != 0);
        else CHECK_EQ(s.get_string(d.key), std::string(d.s));
        CHECK(!s.has(d.key));
    }
    CHECK(s.get_bool("menu_sounds"));
    CHECK_EQ(s.get_int("game_language"), 1);
    CHECK_EQ(s.get_int("fps"), 3);
    CHECK_EQ(s.get_int("speed10"), 10);
    CHECK_EQ(s.get_int("aspect"), 2);
    CHECK(s.get_bool("cache_refresh"));
    CHECK(s.get_bool("frameskip"));
    CHECK(s.get_bool("catch_up"));        // upstream 2.0.26 (#124): LauncherActivity.java:1890 (c8202c6)
    CHECK_EQ(s.get_int("sharpen"), 0);    // upstream 2.0.37 (#132): LauncherActivity.java:2038 (c8202c6)
    CHECK(!s.get_bool("quick_launch"));   // upstream 6218a39 (#118)
    CHECK_EQ(s.get_int("modcache_prepare_mb"), -1);   // NX (S1c Task 7): the console's (2048 on Switch 1, 0 on Switch 2)
    CHECK(!s.has("modcache_format"));   // NX (S1c Task 15): absent until the first Play stores this build's (cache_refresh.hpp)
    CHECK_EQ(s.get_string("pad_layout"), std::string("nintendo"));
    CHECK_EQ(s.get_string("catalog_view"), std::string("all"));
    CHECK_EQ(s.get_string("hotkey_speed"), std::string("off"));   // upstream 2.0.57 (#149)
    CHECK(s.get_bool("hotkey_notes"));
    CHECK(!s.has("crt_curvature") && !s.has("crt_vignette"));
}

TEST(settings_missing_file_defaults) {
    TempDir t;
    LauncherSettings s(t.at("config/launcher.json"));
    std::string why = "stale";
    CHECK(s.load(&why));
    CHECK(why.empty());
    CHECK_EQ(s.get_int("fps"), 3);
}

TEST(settings_roundtrip) {
    TempDir t;
    const std::string p = t.at("config/launcher.json");
    LauncherSettings a(p);
    a.set_int("fps", 5);
    a.set_int("aspect", 0);
    a.set_string("ffnx.mdef_fix", "false");
    a.set_bool("show_fps", true);
    std::string err;
    CHECK(a.save(&err));
    CHECK(err.empty());
    CHECK(!is_file(p + ".part"));
    LauncherSettings b(p);
    std::string why;
    CHECK(b.load(&why));
    CHECK_EQ(b.get_int("fps"), 5);
    CHECK_EQ(b.get_int("aspect"), 0);
    CHECK_EQ(b.get_string("ffnx.mdef_fix"), std::string("false"));
    CHECK(b.get_bool("show_fps"));
    b.erase("fps");
    CHECK(!b.has("fps"));
    CHECK_EQ(b.get_int("fps"), 3);
}

TEST(settings_unknown_keys_kept) {
    TempDir t;
    const std::string p = t.at("launcher.json");
    std::string err;
    CHECK(write_atomic(p, "{\"zzz\":[1,2],\"fps\":4}", &err));
    LauncherSettings s(p);
    std::string why;
    CHECK(s.load(&why));
    CHECK_EQ(s.get_int("fps"), 4);
    s.set_int("fps", 2);
    CHECK(s.save(&err));
    nlohmann::json j = nlohmann::json::parse(read_file(p));
    CHECK(j["zzz"] == nlohmann::json::parse("[1,2]"));
    CHECK_EQ(j["fps"].get<int>(), 2);
}

TEST(settings_corrupt_renamed_bad) {
    TempDir t;
    const std::string p = t.at("launcher.json");
    std::string err;
    CHECK(write_atomic(p, "{\"fps\":", &err));
    LauncherSettings s(p);
    std::string why;
    CHECK(!s.load(&why));
    CHECK(why.find("parse error") != std::string::npos);
    CHECK_EQ(read_file(p + ".bad"), std::string("{\"fps\":"));
    CHECK(!is_file(p));
    CHECK_EQ(s.get_int("fps"), 3);
    // a corrupt file that is not an object is refused the same way
    CHECK(write_atomic(p, "[1]", &err));
    CHECK(!s.load(&why) && !why.empty());
}

TEST(settings_wrong_type_defaults) {
    TempDir t;
    const std::string p = t.at("launcher.json");
    std::string err;
    CHECK(write_atomic(p, "{\"fps\":\"x\",\"menu_sounds\":7,\"quickboot\":3}", &err));
    LauncherSettings s(p);
    std::string why;
    CHECK(s.load(&why));
    CHECK_EQ(s.get_int("fps"), 3);
    CHECK_EQ(s.get_bool("menu_sounds"), true);
    CHECK_EQ(s.get_string("quickboot"), std::string(""));
}

TEST(settings_ffnx_chosen) {
    TempDir t;
    LauncherSettings s(t.at("launcher.json"));
    s.set_string("ffnx.a", "1");
    s.set_string("ffnx.b", "");
    s.set_string("x", "2");
    auto m = s.ffnx_chosen();
    CHECK_EQ(m.size(), (size_t)1);
    CHECK_EQ(m["a"], std::string("1"));
    CHECK(s.ffnx_extra().empty());
    std::string err;
    CHECK(write_atomic(t.at("e.json"), "{\"ffnx_extra\":{\"k\":\"v\",\"n\":5,\"b\":true}}", &err));
    LauncherSettings e(t.at("e.json"));
    std::string why;
    CHECK(e.load(&why));
    auto x = e.ffnx_extra();
    CHECK_EQ(x.size(), (size_t)3);
    CHECK_EQ(x["k"], std::string("v"));
    CHECK_EQ(x["n"], std::string("5"));
    CHECK_EQ(x["b"], std::string("true"));
}

TEST(write_atomic_horizon_rename) {
    TempDir t;
    const std::string p = t.at("a/b/file.txt");   // parent folders are made
    std::string err;
    g_horizon = true;
    CHECK(write_atomic(p, "old", &err));
    CHECK(write_atomic(p, "new bytes", &err));   // over an existing file: the plain rename fails here
    g_horizon = false;
    CHECK_EQ(read_file(p), std::string("new bytes"));
    CHECK(!is_file(p + ".part"));
    CHECK_EQ(list_dir(t.at("a/b")).size(), (size_t)1);
    // a failure reports why and leaves no .part
    CHECK(!write_atomic(t.at("a/b/file.txt/x"), "z", &err));
    CHECK(!err.empty());
}

TEST(paths_layout) {
    Paths p{"/r"};
    CHECK_EQ(p.game(), std::string("/r/game"));
    CHECK_EQ(p.saves(), std::string("/r/game/save"));
    CHECK_EQ(p.mods(), std::string("/r/mods"));
    CHECK_EQ(p.profiles(), std::string("/r/profiles"));
    CHECK_EQ(p.downloads(), std::string("/r/downloads"));
    CHECK_EQ(p.catalogs(), std::string("/r/catalogs"));
    CHECK_EQ(p.modcache(), std::string("/r/modcache"));
    CHECK_EQ(p.cache("modfiles"), std::string("/r/cache/modfiles"));
    CHECK_EQ(p.config("launcher.json"), std::string("/r/config/launcher.json"));
    CHECK_EQ(p.savestates(), std::string("/r/savestates"));
    CHECK_EQ(p.trash(), std::string("/r/save-trash"));
    CHECK_EQ(p.at("modcache.stamps"), std::string("/r/modcache.stamps"));
    CHECK_EQ(Paths::sd().root, std::string("sdmc:/ff7-recomp-nx"));
}

TEST(cancel_token) {
    reset_shutdown_for_tests();
    CHECK(!shutdown_requested());
    request_shutdown();
    CHECK(shutdown_requested());
    reset_shutdown_for_tests();
    CHECK(!shutdown_requested());
}

TEST(free_space_test_seam) {
    set_free_space_for_tests([](const std::string &) { return (uint64_t)10 * 1024 * 1024; });
    CHECK_EQ(free_space("/x"), (uint64_t)10 * 1024 * 1024);
    set_free_space_for_tests(nullptr);
    CHECK(free_space("/") > 0);   // the real statvfs
}
