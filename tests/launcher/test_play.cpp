// test_play.cpp: Task 14 of M4b: Play (LauncherActivity.play, :3415-3466): every engine file written from launcher.json, and
// the Settings page's table (design §2.5). The templates are synthetic (no game bytes).
#include "check.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <climits>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <fcntl.h>
#include <unistd.h>

#include "console.hpp"
#include "ffnx_options.hpp"
#include "cache_refresh.hpp"
#include "cancel.hpp"
#include "log.hpp"
#include "mod_info.hpp"
#include "fsutil.hpp"
#include "mods.h"
#include "mod_library.hpp"
#include "paths.hpp"
#include "play.hpp"
#include "settings.hpp"
#include "settings_rows.hpp"

using namespace ff7l;
using ff7l_test::TempDir;

extern "C" int ff7l_test_rename(const char *a, const char *b) { return rename(a, b); }

static std::string slurp(const std::string &p) { bool ok = false; return read_file(p, &ok); }
static void put(const std::string &p, const std::string &s) { std::string e; CHECK(write_atomic(p, s, &e)); }
static bool has(const std::string &text, const std::string &part) { return text.find(part) != std::string::npos; }

static const char *kTemplate = "renderer_backend = 0\nff7_fps_limiter = 0\nshow_fps = false\naspect_ratio = 0\n"
                               "enable_uncrop = false\nspeedhack_min = 1.0\ninternal_resolution_scale = 0\n"
                               "external_audio_sample_rate = 0\ngame_language = 1\ncrt_curvature = false\n";

// A root with the game's two templates and one enabled mod (an empty folder mod, "m")
struct Fx {
    TempDir td;
    Paths p;
    LauncherSettings s;
    ModLibrary lib;
    std::string err;
    Fx() : p{td.path()}, s(p.config("launcher.json")), lib(p) {
        put(p.game() + "/FFNx.template.toml", kTemplate);
        make_dirs(p.mods() + "/m");
        put(p.mods() + "/profile.xml", "<Profile Language=\"en\">\n  <Mod Path=\"m\" Enabled=\"true\"/>\n</Profile>\n");
        std::string why;
        CHECK(s.load(&why));
    }
    bool play(const std::string &override_ = "") {
        err.clear();
        const bool ok = Play::write_engine_files(p, s, lib, override_, "v-test", &err);
        if (!ok) std::fprintf(stderr, "write_engine_files: %s\n", err.c_str());
        return ok;
    }
    std::string toml() { return slurp(p.game() + "/FFNx.toml"); }
};

TEST(play_writes_every_file) {
    Fx f;
    put(f.p.game() + "/FFNx.lighting.toml", "shadowmap_resolution = 4096\n");
    CHECK(f.play());
    CHECK(is_file(f.p.game() + "/FFNx.toml"));
    CHECK(has(f.toml(), "renderer_backend = 5"));
    CHECK_EQ(slurp(f.p.at("boosters.txt")),
             "speed=1\nspeedsteps=0\nencounters=on\nbattle=off\nframeskip=on\nsaveanywhere=off\ngil=1\nexp=1\nap=1\n"
             "autofire=off\nrumble=0\nalwaysrun=off\ncatchup=on\n");
    CHECK_EQ(slurp(f.p.at("modcache.txt")), "limit_mb=0\n");
    const std::string env = slurp(f.p.config("env.txt"));
    CHECK(has(env, "FF7_BATTLE30=0\n"));
    CHECK(has(env, "FF7NX_PAD_LAYOUT=nintendo\n"));
    CHECK(has(env, "FF7_DEBUG=0\n"));   // debug mode is off by default
    const std::string prof = slurp(f.p.mods() + "/profile.xml");
    CHECK(has(prof, "Language=\"en\""));
    CHECK(has(prof, "<Mod Path=\"m\" Enabled=\"true\"/>"));
    CHECK(is_file(f.p.game() + "/lighting/config.toml"));
    CHECK(!is_file(f.p.at("quickboot.txt")));
    CHECK(!is_file(f.p.config("buttons.txt")));   // the identity map: no file (M4b-R12)
    // an A/B swap: config/buttons.txt (Task 12's write_button_map)
    f.s.set_string("button_map", "1,0,2,3,4,5,6,7,8,9");
    CHECK(f.play());
    CHECK_EQ(slurp(f.p.config("buttons.txt")), "map=1,0,2,3,4,5,6,7,8,9\n");
    // and back to the identity: the file goes
    f.s.set_string("button_map", "0,1,2,3,4,5,6,7,8,9");
    CHECK(f.play());
    CHECK(!is_file(f.p.config("buttons.txt")));
}

TEST(play_no_lighting_template) {
    Fx f;
    CHECK(f.play());
    CHECK(!is_file(f.p.game() + "/lighting/config.toml"));
}

TEST(play_override_resume) {
    Fx f;
    CHECK(f.play("resume 3"));
    CHECK_EQ(slurp(f.p.at("quickboot.txt")), "resume 3");
    f.s.set_string("quickboot", "newgame");
    CHECK(f.play(""));
    CHECK_EQ(slurp(f.p.at("quickboot.txt")), "newgame");
    f.s.set_string("quickboot", "");
    CHECK(f.play("continue"));   // Home's Continue
    CHECK_EQ(slurp(f.p.at("quickboot.txt")), "continue");
    CHECK(f.play(""));
    CHECK(!is_file(f.p.at("quickboot.txt")));   // Normal: the file goes
}

TEST(play_fps5_battle30) {
    Fx f;
    f.s.set_int("fps", 5);
    CHECK(f.play());
    CHECK(has(f.toml(), "ff7_fps_limiter = 3\n"));
    CHECK(has(slurp(f.p.config("env.txt")), "FF7_BATTLE30=1\n"));
    f.s.set_int("fps", 4);   // 120 FPS (experimental), M4b-R13: written as it is
    CHECK(f.play());
    CHECK(has(f.toml(), "ff7_fps_limiter = 4\n"));
    CHECK(has(slurp(f.p.config("env.txt")), "FF7_BATTLE30=0\n"));
}

// Settings > Troubleshooting > Debug mode: FF7_DEBUG in env.txt, which turns on the watchdog and FF7_TRAIL in the game
TEST(play_debug_mode) {
    Fx f;
    f.s.set_bool("debug_mode", true);
    CHECK(f.play());
    CHECK(has(slurp(f.p.config("env.txt")), "FF7_DEBUG=1\n"));
    f.s.set_bool("debug_mode", false);
    CHECK(f.play());
    CHECK(has(slurp(f.p.config("env.txt")), "FF7_DEBUG=0\n"));
}

TEST(play_aspect3_as2) {
    Fx f;
    f.s.set_int("aspect", 3);
    CHECK(f.play());
    CHECK(has(f.toml(), "aspect_ratio = 2\n"));
    CHECK(has(f.toml(), "enable_uncrop = true\n"));
    CHECK_EQ(Play::aspect(f.s), 2);
    f.s.set_int("aspect", 0);
    CHECK(f.play());
    CHECK(has(f.toml(), "aspect_ratio = 0\n"));
    CHECK(has(f.toml(), "enable_uncrop = false\n"));
}

TEST(play_language) {
    Fx f;
    f.s.set_int("game_language", 2);
    make_dirs(f.p.game() + "/data/lang-fr");
    CHECK(f.play());
    CHECK(has(f.toml(), "game_language = 2\n"));
    CHECK(has(slurp(f.p.mods() + "/profile.xml"), "Language=\"fr\""));
    remove_tree(f.p.game() + "/data/lang-fr");
    CHECK(f.play());
    CHECK(has(f.toml(), "game_language = 1\n"));
    CHECK(has(slurp(f.p.mods() + "/profile.xml"), "Language=\"en\""));
}

TEST(play_speed) {
    Fx f;
    f.s.set_int("speed10", 15);
    CHECK(f.play());
    CHECK(has(slurp(f.p.at("boosters.txt")), "speed=1.5\n"));
    CHECK(!Play::turbo(f.s));
    CHECK(has(f.toml(), "speedhack_min = 1.0\n"));
    f.s.set_int("speed10", 20);
    CHECK(f.play());
    CHECK(has(slurp(f.p.at("boosters.txt")), "speed=2\n"));
    CHECK(Play::turbo(f.s));
    CHECK(has(f.toml(), "speedhack_min = 2.0\n"));
    CHECK_EQ(Play::speed_text(30), "3");
    CHECK_EQ(Play::speed_text(10), "1");
    f.s.set_int("speed10", 7);   // not one of the four: the older "speed"/"turbo" (boosterSpeed), else 1
    CHECK_EQ(Play::speed10(f.s), 10);
    f.s.set_bool("turbo", true);
    CHECK_EQ(Play::speed10(f.s), 20);
}

TEST(play_crt_derived) {
    Fx f;
    f.s.set_int("crt_style", 1);
    CHECK(Play::crt_curvature(f.s));
    CHECK(!Play::crt_vignette(f.s));
    f.s.set_int("crt_style", 0);
    CHECK(!Play::crt_curvature(f.s));
    CHECK(Play::crt_vignette(f.s));
    f.s.set_int("crt_style", 3);
    f.s.set_bool("crt_curvature", false);   // set: wins over the style
    CHECK(!Play::crt_curvature(f.s));
    f.s.set_int("crt_style", 1);
    f.s.set_bool("crt_filter", true);
    f.s.erase("crt_curvature");
    CHECK(f.play());
    CHECK(has(f.toml(), "crt_curvature = true\n"));
}

// upstream 2.0.26 (#124) and 2.0.37 (#132): play() passes prefs "catch_up" (default true) to writeBoosters and
// "sharpen" (default 0) to GameInstall.sharpen (LauncherActivity.java:3668, :3690, c8202c6)
TEST(play_catch_up_and_sharpen) {
    Fx f;
    CHECK(f.play());
    CHECK(has(slurp(f.p.at("boosters.txt")), "\ncatchup=on\n"));
    CHECK(has(f.toml(), "\nsharpen = 0\n"));
    f.s.set_bool("catch_up", false);
    f.s.set_int("sharpen", 4);
    CHECK(f.play());
    CHECK(has(slurp(f.p.at("boosters.txt")), "\ncatchup=off\n"));
    CHECK(has(f.toml(), "\nsharpen = 4\n"));
}

static std::vector<std::string> g_steps;
static void record(const char *step) { g_steps.push_back(step); }

TEST(play_refresh_caches_first) {
    Fx f;
    g_steps.clear();
    Play::set_trace_for_tests(record);
    CHECK(f.play());
    Play::set_trace_for_tests(nullptr);
    CHECK_EQ(g_steps, (std::vector<std::string>{"load", "refresh", "profile", "ffnx_toml", "modcache", "prepare",
                                                "quickboot", "boosters", "env", "buttons"}));
    // the refresh ran: the kit version is stored and modcache.stamps lists the mod
    CHECK_EQ(f.s.get_string("cache_app_version"), "v-test");
    CHECK(has(slurp(f.p.at("modcache.stamps")), "m\t"));
}

TEST(play_write_failure_reported) {
    Fx f;
    remove_tree(f.p.game() + "/FFNx.template.toml");
    CHECK(!f.play());
    CHECK(!f.err.empty());
}

TEST(fps_names_exact) {
    CHECK(Play::fps_modes(Console::Switch2) == (std::vector<int>{0, 1, 2, 5, 3, 4}));
    CHECK_EQ(Play::fps_name(0), "Original");
    CHECK_EQ(Play::fps_name(1), "Original, fixed");
    CHECK_EQ(Play::fps_name(2), "30 FPS battles");
    CHECK_EQ(Play::fps_name(3), "60 FPS");
    CHECK_EQ(Play::fps_name(4), "120 FPS (experimental)");
    CHECK_EQ(Play::fps_name(5), "60 FPS, battles at 30");
}

static std::vector<std::string> values(const SettingsRow &r) {
    std::vector<std::string> v;
    for (auto &c : r.choices) v.push_back(c.first);
    return v;
}
static std::vector<std::string> labels(const SettingsRow &r) {
    std::vector<std::string> v;
    for (auto &c : r.choices) v.push_back(c.second);
    return v;
}
static std::string lower(std::string s) {
    for (char &c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

// #118 (S1b Task 4): Play at once only for a cold start from hbmenu after a clean last run, and only with the setting on
TEST(quick_launch_rules) {
    LauncherSettings on("/nonexistent/launcher.json");
    on.set_bool("quick_launch", true);
    CHECK(Play::quick_launch_now(on, true, false));    // cold, on, last run clean: Play
    CHECK(!Play::quick_launch_now(on, true, true));    // cold, on, last run unclean (a crash): stay
    CHECK(!Play::quick_launch_now(on, false, false));  // a --launcher return: stay
    CHECK(!Play::quick_launch_now(on, false, true));
    LauncherSettings off("/nonexistent/launcher.json");
    CHECK(!Play::quick_launch_now(off, true, false));  // off: stay
    CHECK(!Play::quick_launch_now(off, true, true));
}

TEST(quick_launch_row) {
    const SettingsRow *r = settings_row("quick_launch");
    CHECK(r != nullptr);
    CHECK_EQ(r->kind, 't');
    CHECK_EQ(std::string(r->section), "Start");
    CHECK_EQ(std::string(r->title), "Quick Launch");
    CHECK_EQ(std::string(r->detail),
             "Opening ff7-recomp-nx from the homebrew menu starts the game straight away. Quit to launcher brings you "
             "back here without starting it again. If the game didn't close properly last time, the launcher stays open instead.");
    CHECK_EQ(r - &settings_rows()[0], settings_row("quickboot") - &settings_rows()[0] + 1);
}

TEST(settings_rows_cover_design) {
    std::vector<std::string> want = {
        "menu_sounds", "game_language", "fps", "speed10", "speed_steps", "no_encounters", "battle_plus", "save_anywhere",
        "gil", "exp", "ap", "frameskip", "autofire", "always_run", "rumble", "aspect", "show_fps", "resolution",
        "crt_filter", "crt_style", "crt_curvature", "crt_vignette", "pad_layout", "button_map", "analog_controls",
        "quickboot", "modcache_limit_mb", "cache_refresh", "modcache_clear_on_close", "subscriptions", "modcache_size",
        "modcache_clear", "catch_up", "sharpen", "quick_launch", "modcache_prepare_mb"};
    for (const auto *t : {&FfnxOptions::sound(), &FfnxOptions::game()})
        for (const FfnxOptions::Row &o : *t) want.push_back(std::string(FfnxOptions::PREFIX) + o.key);
    std::vector<std::string> keys;
    for (const SettingsRow &r : settings_rows()) keys.push_back(r.key);
    for (const std::string &k : want) {
        if (std::find(keys.begin(), keys.end(), k) == keys.end()) ff7l_test::fail(__FILE__, __LINE__, "no row for " + k);
    }
    std::vector<std::string> sorted = keys;
    std::sort(sorted.begin(), sorted.end());
    CHECK(std::adjacent_find(sorted.begin(), sorted.end()) == sorted.end());   // each key once
    for (const char *k : {"subscriptions", "modcache_size", "modcache_clear", "button_map"}) CHECK_EQ(settings_row(k)->kind, 'a');
    for (const SettingsRow &r : settings_rows()) {
        CHECK(r.kind == 't' || r.kind == 'c' || r.kind == 'a');
        CHECK(r.kind == 'c' ? !r.choices.empty() : r.choices.empty());
        CHECK(std::strlen(r.title) > 0);
        const std::string text = lower(std::string(r.section) + " " + r.title + " " + r.detail);
        std::string all = text;
        for (auto &c : r.choices) all += " " + lower(c.second);
        for (const char *banned : {"frame gen", "framegen", "renderer", "vulkan", "opengl", "performance", "second screen",
                                   "bottom screen", "touch"})
            if (all.find(banned) != std::string::npos)
                ff7l_test::fail(__FILE__, __LINE__, std::string(r.key) + " mentions " + banned);
    }
    // M4b-R10's aspect choices; :1866's speed steps; :2369's limits; :4614's multipliers; :2269-2291's rumble and start
    CHECK_EQ(values(*settings_row("aspect")), (std::vector<std::string>{"0", "2", "1"}));
    CHECK_EQ(labels(*settings_row("aspect")),
             (std::vector<std::string>{"4:3, original", "16:9 widescreen", "Everything stretched to fill"}));
    CHECK_EQ(labels(*settings_row("speed_steps")),
             (std::vector<std::string>{"1\xC3\x97 2\xC3\x97 3\xC3\x97", "1\xC3\x97 1.5\xC3\x97 2\xC3\x97 3\xC3\x97",
                                       "1.5\xC3\x97 on / off", "2\xC3\x97 on / off"}));
    CHECK_EQ(values(*settings_row("modcache_limit_mb")), (std::vector<std::string>{"0", "500", "1024", "2048", "4096"}));
    for (const char *k : {"gil", "exp", "ap"}) CHECK_EQ(values(*settings_row(k)), (std::vector<std::string>{"1", "2", "5", "10"}));
    CHECK_EQ(labels(*settings_row("rumble")), (std::vector<std::string>{"No rumble", "Light rumble", "Strong rumble"}));
    CHECK_EQ(values(*settings_row("quickboot")), (std::vector<std::string>{"", "newgame", "continue", "resume"}));
    CHECK_EQ(labels(*settings_row("quickboot")),
             (std::vector<std::string>{"Normal", "Straight into a new game", "Continue straight away",
                                       "Resume the current save-state slot"}));
    // upstream 2.0.26 (#124): LauncherActivity.java:1885-1892 (c8202c6), a switch in the Java's Performance section; NX has
    // no Performance section (M4b-R8), so it sits in Frame rate after the frame rate (settings_rows.cpp's departures)
    const SettingsRow &cu = *settings_row("catch_up");
    CHECK_EQ(cu.kind, 't');
    CHECK_EQ(std::string(cu.section), "Frame rate");
    CHECK_EQ(std::string(cu.title), "Skip frames to keep normal speed");
    CHECK_EQ(std::string(cu.detail), "When the device can't draw every frame, some are left undrawn so the game keeps its "
                                     "speed. Off: every frame is drawn, and heavy scenes play slower.");
    CHECK_EQ(&cu - &settings_rows()[0], settings_row("fps") - &settings_rows()[0] + 1);
    // upstream 2.0.37 (#132): LauncherActivity.java:2034-2052 (c8202c6), a 0..10 SeekBar shown "off" or 10% steps,
    // in Display after the resolution and before the CRT filter
    const SettingsRow &sh = *settings_row("sharpen");
    CHECK_EQ(sh.kind, 'c');
    CHECK_EQ(std::string(sh.section), "Display");
    CHECK_EQ(std::string(sh.title), "Sharpen");
    CHECK_EQ(std::string(sh.detail), "Makes small details crisper, with hardly any work for the device. The TV, Sharp "
                                     "monitor and Soft TV styles below don't use it");
    CHECK_EQ(values(sh), (std::vector<std::string>{"0", "1", "2", "3", "4", "5", "6", "7", "8", "9", "10"}));
    CHECK_EQ(labels(sh), (std::vector<std::string>{"off", "10%", "20%", "30%", "40%", "50%", "60%", "70%", "80%",
                                                   "90%", "100%"}));
    CHECK_EQ(&sh - &settings_rows()[0], settings_row("resolution") - &settings_rows()[0] + 1);
    CHECK_EQ(settings_row("crt_filter") - &settings_rows()[0], &sh - &settings_rows()[0] + 1);
    // 120 FPS is offered (M4b-R13), in the Java's order
    CHECK_EQ(values(*settings_row("fps")), (std::vector<std::string>{"0", "1", "2", "5", "3", "4"}));
    CHECK_EQ(std::string(labels(*settings_row("fps")).back()), "120 FPS (experimental)");
}

TEST(settings_value_and_set) {
    TempDir td;
    Paths p{td.path()};
    LauncherSettings s(p.config("launcher.json"));
    const SettingsRow &fps = *settings_row("fps");
    CHECK_EQ(settings_value(s, fps), "3");
    CHECK_EQ(settings_choice_index(s, fps), 4);   // 60 FPS, the default, is fifth
    settings_set(s, fps, "5");
    CHECK_EQ(s.get_int("fps"), 5);
    const SettingsRow &ms = *settings_row("menu_sounds");
    CHECK_EQ(settings_value(s, ms), "true");
    settings_set(s, ms, "false");
    CHECK(!s.get_bool("menu_sounds"));
    const SettingsRow &qb = *settings_row("quickboot");
    settings_set(s, qb, "resume");
    CHECK_EQ(s.get_string("quickboot"), "resume");
    CHECK_EQ(settings_choice_index(s, qb), 3);
    // derived until set
    const SettingsRow &cv = *settings_row("crt_curvature");
    CHECK_EQ(settings_value(s, cv), "false");
    s.set_int("crt_style", 3);
    CHECK_EQ(settings_value(s, cv), "true");
    settings_set(s, cv, "false");
    CHECK(s.has("crt_curvature"));
    CHECK_EQ(settings_value(s, cv), "false");
    // FfnxOptions: strings; a choice's Default removes the key; a switch shows its default until set
    const SettingsRow &music = *settings_row("ffnx.external_music_volume");
    CHECK_EQ(settings_value(s, music), "-1");
    settings_set(s, music, "50");
    CHECK_EQ(s.get_string("ffnx.external_music_volume"), "50");
    CHECK_EQ(std::string(s.ffnx_chosen().at("external_music_volume")), "50");
    settings_set(s, music, "-1");
    CHECK(!s.has("ffnx.external_music_volume"));
    const SettingsRow &mdef = *settings_row("ffnx.mdef_fix");
    CHECK_EQ(mdef.kind, 't');
    CHECK_EQ(settings_value(s, mdef), "true");
    settings_set(s, mdef, "false");
    CHECK_EQ(s.get_string("ffnx.mdef_fix"), "false");
    // saved at once by the caller: a reload sees it (M4b-R20)
    std::string e;
    CHECK(s.save(&e));
    LauncherSettings back(p.config("launcher.json"));
    CHECK(back.load(&e));
    CHECK_EQ(back.get_int("fps"), 5);
    CHECK_EQ(back.get_string("ffnx.mdef_fix"), "false");
}

// U1 (Task 14 Minor 2): Settings shows the value Play uses. A stored aspect 3 (the Java's fourth row, M4b-R10) is played
// as 2, so the page shows 16:9; a speed10 that is not one of the four falls back to the older "speed" int or "turbo"
// switch (Play::speed10), so the page shows that speed, not the first choice
TEST(test_settings_shows_stored_aspect_and_legacy_speed) {
    TempDir td;
    Paths p{td.path()};
    LauncherSettings s(p.config("launcher.json"));
    const SettingsRow &aspect = *settings_row("aspect");
    s.set_int("aspect", 3);
    CHECK_EQ(settings_value(s, aspect), std::to_string(Play::aspect(s)));
    CHECK_EQ(settings_value(s, aspect), "2");
    CHECK_EQ(std::string(labels(aspect)[settings_choice_index(s, aspect)]), std::string("16:9 widescreen"));
    s.set_int("aspect", 1);
    CHECK_EQ(settings_value(s, aspect), "1");
    const SettingsRow &speed = *settings_row("speed10");
    s.set_int("speed10", 7);   // not one of the four
    s.set_bool("turbo", true);
    CHECK_EQ(settings_value(s, speed), std::to_string(Play::speed10(s)));
    CHECK_EQ(settings_value(s, speed), "20");
    CHECK_EQ(std::string(labels(speed)[settings_choice_index(s, speed)]), std::string("2\xC3\x97 speed"));
    s.set_int("speed", 3);   // the older int wins over the switch
    CHECK_EQ(settings_value(s, speed), "30");
    CHECK_EQ(settings_choice_index(s, speed), 3);
    s.set_int("speed10", 15);   // one of the four: as stored
    CHECK_EQ(settings_value(s, speed), "15");
}

// ---- Task S1b-2: the console's traits ----
TEST(fps_modes_per_console) {
    CHECK(Play::fps_modes(Console::Switch1) == (std::vector<int>{0, 1, 2, 5, 3}));
    CHECK(Play::fps_modes(Console::Switch2) == (std::vector<int>{0, 1, 2, 5, 3, 4}));
    CHECK_EQ(std::string(console_name(Console::Switch1)), "Switch 1");
    CHECK_EQ(std::string(console_name(Console::Switch2)), "Switch 2");
    CHECK_EQ(std::string(console_traits(Console::Switch1).renderer_backend), "1");
    CHECK_EQ(std::string(console_traits(Console::Switch2).renderer_backend), "5");
    CHECK(!console_traits(Console::Switch1).offers_120);
    CHECK(console_traits(Console::Switch2).offers_120);
    CHECK_EQ(console_traits(Console::Switch2).scale_cap, 2);
}

TEST(settings_rows_switch1_no_120) {
    auto find = [](const std::vector<SettingsRow> &rows, const char *key) -> const SettingsRow * {
        for (const SettingsRow &r : rows)
            if (!std::strcmp(r.key, key)) return &r;
        return nullptr;
    };
    const std::vector<SettingsRow> s1 = settings_rows_for(Console::Switch1);
    const std::vector<SettingsRow> s2 = settings_rows_for(Console::Switch2);
    CHECK(find(s1, "fps") != nullptr);
    CHECK_EQ(values(*find(s1, "fps")), (std::vector<std::string>{"0", "1", "2", "5", "3"}));
    CHECK_EQ(values(*find(s2, "fps")), (std::vector<std::string>{"0", "1", "2", "5", "3", "4"}));
    CHECK_EQ(s1.size(), s2.size());
    for (const std::vector<SettingsRow> *rows : {&s1, &s2})
        for (const SettingsRow &r : *rows) {
            CHECK(lower(r.key).find("renderer") == std::string::npos);
            CHECK(lower(r.title).find("renderer") == std::string::npos);
        }
}

// S1c Task 24: "Shadow detail" on Switch 1. The game's own default there is 1024 with the lean lit programs
// (FF7_LIGHT_LEAN), so the menu says Low, the lighting table keeps FFNx's 4096, and only a size the player chose reaches
// the game as one (FFNx.toml's ff7r_shadowmap_resolution): High too, which the table alone cannot tell from no choice.
TEST(shadow_detail_switch1) {
    auto shadow = [](Console c) {
        for (const SettingsRow &r : settings_rows_for(c))
            if (!std::strcmp(r.key, "ffnx.ff7r_shadowmap_resolution")) return r;
        return SettingsRow{};
    };
    const SettingsRow s1 = shadow(Console::Switch1), s2 = shadow(Console::Switch2);
    CHECK_EQ(values(s1), (std::vector<std::string>{"-1", "4096", "2048", "1024"}));
    CHECK_EQ(values(s2), values(s1));
    CHECK_EQ(s1.choices[0].second, "Default (Low)");
    CHECK_EQ(s2.choices[0].second, "Default (High)");
    std::string err;
    for (const char *chosen : {"", "4096", "2048", "1024"}) {
        for (Console c : {Console::Switch1, Console::Switch2}) {
            Fx f;
            put(f.p.game() + "/FFNx.lighting.toml", "shadowmap_resolution = 4096\n");
            if (*chosen) f.s.set_string("ffnx.ff7r_shadowmap_resolution", chosen);
            CHECK(Play::write_engine_files(f.p, f.s, f.lib, "", "v-test", &err, c));
            const std::string key = std::string("ff7r_shadowmap_resolution = ") + chosen + "\n";
            CHECK_EQ(has(f.toml(), "ff7r_shadowmap_resolution"), c == Console::Switch1 && *chosen);
            if (c == Console::Switch1 && *chosen) CHECK(has(f.toml(), key));
            CHECK_EQ(slurp(f.p.game() + "/lighting/config.toml"), std::string("shadowmap_resolution = ") + (*chosen ? chosen : "4096") + "\n");
        }
    }
}

TEST(fps_120_clamped_on_switch1) {
    static std::vector<std::string> lines;
    lines.clear();
    set_log_hook_for_tests([](const char *l) { lines.push_back(l); });
    Fx f;
    f.s.set_int("fps", 4);
    CHECK(Play::clamp_to_console(f.s, Console::Switch1));
    CHECK_EQ(f.s.get_int("fps"), 3);
    CHECK(!Play::clamp_to_console(f.s, Console::Switch1));
    set_log_hook_for_tests(nullptr);
    bool logged = false;
    for (const std::string &l : lines)
        if (has(l, "launcher: frame rate 120 FPS is not offered on Switch 1: set to 60 FPS")) logged = true;
    CHECK(logged);
    CHECK_EQ(lines.size(), (size_t)1);
    Fx g;
    g.s.set_int("fps", 4);
    CHECK(!Play::clamp_to_console(g.s, Console::Switch2));
    CHECK_EQ(g.s.get_int("fps"), 4);
    g.s.set_int("fps", 5);
    CHECK(!Play::clamp_to_console(g.s, Console::Switch1));   // 60/30 is offered on both
    CHECK_EQ(g.s.get_int("fps"), 5);
}

TEST(engine_files_switch1) {
    Fx f;
    f.s.set_int("fps", 4);
    f.s.set_int("resolution", 0);
    std::string err;
    CHECK(Play::write_engine_files(f.p, f.s, f.lib, "", "v-test", &err, Console::Switch1));
    CHECK(has(f.toml(), "renderer_backend = 1\n"));
    CHECK(!has(f.toml(), "renderer_backend = 5"));
    CHECK(has(f.toml(), "ff7_fps_limiter = 3\n"));
    CHECK(has(f.toml(), "internal_resolution_scale = 2\n"));
    CHECK_EQ(f.s.get_int("fps"), 3);   // the clamp is stored: the same value in launcher.json, FFNx.toml and env.txt
    // a mod that asks for renderer_backend = 5 (and a frame rate) is installed before the write: Switch 1's "1" still wins.
    // env.txt has no fps key (FF7_BATTLE30 only), so the clamp is asserted through FFNx.toml's ff7_fps_limiter (the mod's
    // own ff7_fps_limiter is ignored) and launcher.json's stored value.
    Fx g;
    put(g.p.mods() + "/m/mod.xml",
        "<ModInfo><FFNxConfig><renderer_backend>5</renderer_backend><ff7_fps_limiter>4</ff7_fps_limiter></FFNxConfig></ModInfo>");
    g.s.set_int("fps", 4);
    CHECK(Play::write_engine_files(g.p, g.s, g.lib, "", "v-test", &err, Console::Switch1));
    CHECK_EQ(g.lib.mods.size(), (size_t)1);
    CHECK_EQ(g.lib.mods[0].ffnx.size(), (size_t)2);   // the mod's two keys were read: the override below is live
    CHECK(has(g.toml(), "renderer_backend = 1\n"));
    CHECK(!has(g.toml(), "= 5"));
    CHECK(has(g.toml(), "ff7_fps_limiter = 3\n"));
    CHECK_EQ(g.s.get_int("fps"), 3);
    // Switch 2 keeps 120 and Vulkan
    Fx h;
    h.s.set_int("fps", 4);
    CHECK(Play::write_engine_files(h.p, h.s, h.lib, "", "v-test", &err, Console::Switch2));
    CHECK(has(h.toml(), "renderer_backend = 5\n"));
    CHECK(has(h.toml(), "ff7_fps_limiter = 4\n"));
}

// ---- S1c Task 7: Play prepares the enabled mods' files (ff7_mods_prepare), on by default on Switch 1 only ----
static std::string test_data() { const char *d = std::getenv("FF7L_TEST_DATA"); return d ? d : "build/launcher-test/data"; }

// A root whose one mod is an .iro from tests/mods/make_test_mods.py (prep_sizes.iro: six stored entries of 10..60 bytes
// under s/), installed as mods/sizes.iro and switched on
struct IroFx : Fx {
    std::string folder;   // its folder in the game's mod cache
    explicit IroFx(const char *iro = "prep_sizes.iro", bool enabled = true) {
        remove_tree(p.mods() + "/m");
        put(p.mods() + "/sizes.iro", slurp(test_data() + "/" + iro));
        put(p.mods() + "/profile.xml", std::string("<Profile Language=\"en\">\n  <Mod Path=\"sizes.iro\" Enabled=\"") +
                                           (enabled ? "true" : "false") + "\"/>\n</Profile>\n");
        folder = p.modcache() + "/sizes.iro";
    }
    bool play_on(Console c, const std::function<void(const ff7_mods_prepare_progress &)> &progress = nullptr,
                 const std::atomic<bool> *cancel = nullptr) {
        err.clear();
        const bool ok = Play::write_engine_files(p, s, lib, "", "v-test", &err, c, progress, cancel);
        if (!ok) std::fprintf(stderr, "write_engine_files: %s\n", err.c_str());
        return ok;
    }
    int extracted() {   // prep_sizes' files in the cache
        int n = 0;
        for (int k = 10; k <= 60; k += 10) n += is_file(folder + "/s/e" + std::to_string(k) + ".bin");
        return n;
    }
    bool prepared() { return is_file(folder + "/.ff7r-prepared"); }
};

static std::vector<std::string> g_lines;
static void keep_line(const char *l) { g_lines.push_back(l); }
static bool logged(const std::string &part) {
    for (const std::string &l : g_lines)
        if (has(l, part)) return true;
    return false;
}

TEST(engine_files_prepare_step) {
    IroFx f;
    g_steps.clear();
    Play::set_trace_for_tests(record);
    CHECK(f.play_on(Console::Switch1));   // the console's default: Switch 1 prepares
    Play::set_trace_for_tests(nullptr);
    CHECK_EQ(g_steps, (std::vector<std::string>{"load", "refresh", "profile", "ffnx_toml", "modcache", "prepare",
                                                "quickboot", "boosters", "env", "buttons"}));
    CHECK(f.prepared());
    CHECK_EQ(f.extracted(), 6);
    CHECK_EQ(slurp(f.folder + "/s/e30.bin"), std::string(30, '\x1e'));
    // the next Play: the plan's marker matches (the fast path), and nothing is extracted again
    g_lines.clear();
    set_log_hook_for_tests(keep_line);
    CHECK(f.play_on(Console::Switch1));
    set_log_hook_for_tests(nullptr);
    CHECK(logged("launcher: Play: mods prepared: 6 of 6 files there (0 extracted now, 0.0 MB), 0 over the budget, 0 "
                 "left to first use"));
}

TEST(engine_files_prepare_off_switch2) {
    IroFx f;
    g_lines.clear();
    set_log_hook_for_tests(keep_line);
    CHECK(f.play_on(Console::Switch2));   // the console's default: Switch 2 does not
    set_log_hook_for_tests(nullptr);
    CHECK(logged("launcher: Play: mods not prepared (setting off)"));
    CHECK_EQ(f.extracted(), 0);
    CHECK(!f.prepared());
    // Off chosen on Switch 1: the same
    IroFx g;
    g.s.set_int("modcache_prepare_mb", 0);
    g_lines.clear();
    set_log_hook_for_tests(keep_line);
    CHECK(g.play_on(Console::Switch1));
    set_log_hook_for_tests(nullptr);
    CHECK(logged("launcher: Play: mods not prepared (setting off)"));
    CHECK_EQ(g.extracted(), 0);
    // a size chosen on Switch 2: prepared there too
    IroFx h;
    h.s.set_int("modcache_prepare_mb", 512);
    CHECK(h.play_on(Console::Switch2));
    CHECK(h.prepared());
    CHECK_EQ(h.extracted(), 6);
}

TEST(engine_files_prepare_clear_on_close) {
    IroFx f;
    f.s.set_bool("modcache_clear_on_close", true);
    g_lines.clear();
    set_log_hook_for_tests(keep_line);
    CHECK(f.play_on(Console::Switch1));
    set_log_hook_for_tests(nullptr);
    CHECK(logged("launcher: Play: mods not prepared (the mod cache is cleared when the game closes)"));
    CHECK_EQ(f.extracted(), 0);
    CHECK(!f.prepared());
}

TEST(engine_files_prepare_no_mod_on) {
    IroFx f("prep_sizes.iro", false);
    g_lines.clear();
    set_log_hook_for_tests(keep_line);
    CHECK(f.play_on(Console::Switch1));
    set_log_hook_for_tests(nullptr);
    CHECK(logged("launcher: Play: mods not prepared (no mod is on)"));
    CHECK_EQ(f.extracted(), 0);
}

TEST(engine_files_prepare_cancel) {
    IroFx f;
    std::atomic<bool> cancel{false};
    int reports = 0;
    g_lines.clear();
    set_log_hook_for_tests(keep_line);
    CHECK(f.play_on(Console::Switch1, [&](const ff7_mods_prepare_progress &) {
        if (reports++ == 0) cancel = true;   // B at the first progress
    }, &cancel));
    set_log_hook_for_tests(nullptr);
    CHECK(reports >= 1);
    CHECK(logged("launcher: Play: mods prepare cancelled (Skip): the game unpacks the rest when it first needs them"));
    CHECK(!f.prepared());
    CHECK_EQ(f.extracted(), 0);
    // the rest of Play's files are written after it
    CHECK(is_file(f.p.at("boosters.txt")));
    CHECK(is_file(f.p.config("env.txt")));
    // the exit's request (shutdown_requested) stops it the same way
    IroFx g;
    request_shutdown();
    g_lines.clear();
    set_log_hook_for_tests(keep_line);
    const bool ok = g.play_on(Console::Switch1);
    set_log_hook_for_tests(nullptr);
    reset_shutdown_for_tests();
    CHECK(ok);
    CHECK(logged("launcher: Play: mods prepare cancelled (exit requested)"));
    CHECK(!g.prepared());
    // and the next Play prepares them all
    CHECK(f.play_on(Console::Switch1));
    CHECK(f.prepared());
    CHECK_EQ(f.extracted(), 6);
}

// B while the cache refresh removes a changed mod's files (before Prepare begins), and while the load prunes a folder no mod
// uses any more: both stop at the next file, Play goes on, and the next Play finishes them
TEST(engine_files_skip_stops_the_deletes) {
    IroFx f;
    CHECK(f.play_on(Console::Switch1));
    for (int i = 0; i < 300; i++) put(f.folder + "/!old" + std::to_string(i), "x");
    put(f.p.at("modcache.stamps"), "sizes.iro\tother/1\n");   // as if the archive had changed since
    std::atomic<bool> cancel{false};
    std::vector<std::string> lines;
    std::string err;
    g_lines.clear();
    set_log_hook_for_tests(keep_line);
    CHECK(Play::write_engine_files(f.p, f.s, f.lib, "", "v-test", &err, Console::Switch1, nullptr, &cancel,
                                   [&](const std::string &t) { lines.push_back(t); cancel = true; }));
    set_log_hook_for_tests(nullptr);
    CHECK_EQ(lines.size(), (size_t)1);
    CHECK(logged("launcher: Play: mods prepare cancelled (Skip)"));
    CHECK(CacheRefresh::has_set_aside(f.p) && !is_dir(f.folder));
    CHECK(is_file(f.p.config("env.txt")));
    CHECK(f.play_on(Console::Switch1));
    CHECK(!CacheRefresh::has_set_aside(f.p) && f.prepared());
    CHECK_EQ(f.extracted(), 6);
    const std::string gone = f.p.modcache() + "/gone.iro";
    for (int i = 0; i < 300; i++) put(gone + "/f" + std::to_string(i), "x");
    request_shutdown();
    CHECK_EQ(ff7l::mod_files(f.p.mods() + "/profile.xml", f.p.modcache(), {}).size(), (size_t)0);
    reset_shutdown_for_tests();
    CHECK_EQ(list_dir(gone).size(), (size_t)300);
    ff7l::mod_files(f.p.mods() + "/profile.xml", f.p.modcache(), {});
    CHECK(!is_dir(gone));
}

TEST(engine_files_prepare_progress) {
    IroFx f;
    std::vector<ff7_mods_prepare_progress> seen;
    CHECK(f.play_on(Console::Switch1, [&](const ff7_mods_prepare_progress &p) { seen.push_back(p); }));
    CHECK(seen.size() >= 2);
    if (seen.size() < 2) return;
    CHECK_EQ(seen.front().files_total, 0u);   // the run has begun (the load, before the plan): totals not known yet
    CHECK_EQ(seen.back().files_done, 6u);     // the end
    CHECK_EQ(seen.back().files_total, 6u);
    CHECK_EQ(seen.back().bytes_done, 210ull);
    CHECK_EQ(seen.back().bytes_total, 210ull);
    // S1c Task 15: Checking (the plan), then Unpacking with what is unpacked: all six, nothing there before
    CHECK(seen[1].phase == FF7_MODS_PREPARE_CHECKING && seen[1].mods_total == 1u && seen[1].mods_done == 0u);
    CHECK(seen.back().phase == FF7_MODS_PREPARE_UNPACKING);
    CHECK_EQ(seen.back().extract_done, 210ull);
    CHECK_EQ(seen.back().extract_total, 210ull);
    CHECK_EQ(seen.back().extract_files, 6u);
}

// S1c Task 15: the cache refresh's slow steps say so in the dialog (write_engine_files' status), before Prepare's own
// reports: a changed mod's folder removed
TEST(engine_files_status_lines) {
    IroFx f;
    CHECK(f.play_on(Console::Switch1));   // prepared, and modcache.stamps written
    put(f.p.at("modcache.stamps"), "sizes.iro\tother/1\n");   // as if the archive had changed since
    std::vector<std::string> lines;
    std::string err;
    CHECK(Play::write_engine_files(f.p, f.s, f.lib, "", "v-test", &err, Console::Switch1, nullptr, nullptr,
                                   [&](const std::string &t) { lines.push_back(t); }));
    CHECK_EQ(lines, (std::vector<std::string>{"Removing old files of sizes.iro\xE2\x80\xA6"}));
    CHECK(f.prepared());                  // removed, then prepared again
    CHECK_EQ(f.extracted(), 6);
}

TEST(prepare_text_format) {
    ff7_mods_prepare_progress p{};
    CHECK_EQ(Play::prepare_text(p), "Preparing mods\xE2\x80\xA6");          // begun: the load, before the plan's first report
    p.files_total = 1840;
    p.bytes_total = 2147483648ull;
    p.mods_total = 6;
    CHECK_EQ(Play::prepare_text(p), "Checking mods: 0 of 6");
    p.mods_done = 2;
    CHECK_EQ(Play::prepare_text(p), "Checking mods: 2 of 6");
    CHECK_EQ(Play::prepare_text(p, 120.0), "Checking mods: 2 of 6");    // no time left while checking
    p.phase = FF7_MODS_PREPARE_REMOVING;                                  // a stale folder emptied inside the plan
    p.mod = "[Group] Big mod.iro";
    CHECK_EQ(Play::prepare_text(p, 120.0), "Removing old files of [Group] Big mod.iro\xE2\x80\xA6");
    p.mod = nullptr;
    CHECK_EQ(Play::prepare_text(p), "Removing old files\xE2\x80\xA6");
    p.phase = FF7_MODS_PREPARE_CHECKING;
    p.phase = FF7_MODS_PREPARE_UNPACKING;
    p.extract_files = 1840;
    p.extract_done = 429496730ull;    // 0.4 GB
    p.extract_total = 2147483648ull;  // 2 GB
    p.bytes_done = 9000000000ull;     // what is there already does not show
    p.bytes_total = 10000000000ull;
    CHECK_EQ(Play::prepare_text(p), "Unpacking mods: 0.4 of 2.0 GB (1,840 files)");
    CHECK_EQ(Play::prepare_text(p, -1), "Unpacking mods: 0.4 of 2.0 GB (1,840 files)");
    CHECK_EQ(Play::prepare_text(p, 0.0), "Unpacking mods: 0.4 of 2.0 GB (1,840 files), less than a minute left");
    CHECK_EQ(Play::prepare_text(p, 59.9), "Unpacking mods: 0.4 of 2.0 GB (1,840 files), less than a minute left");
    CHECK_EQ(Play::prepare_text(p, 60.0), "Unpacking mods: 0.4 of 2.0 GB (1,840 files), about 1 min left");
    CHECK_EQ(Play::prepare_text(p, 90.0), "Unpacking mods: 0.4 of 2.0 GB (1,840 files), about 2 min left");   // 1.5 rounds up
    CHECK_EQ(Play::prepare_text(p, 6650.0), "Unpacking mods: 0.4 of 2.0 GB (1,840 files), about 111 min left");
    p.extract_files = 1234567;
    CHECK_EQ(Play::prepare_text(p), "Unpacking mods: 0.4 of 2.0 GB (1,234,567 files)");
    p.extract_files = 1;
    p.extract_done = p.extract_total = 0;
    CHECK_EQ(Play::prepare_text(p), "Unpacking mods: 0.0 of 0.0 GB (1 file)");
}

// S1c Task 15: the time left, from Unpacking's reports only, over the last 30 s. Reports every 0.25 s, as the dialog's.
namespace {
constexpr unsigned long long kMB = 1ull << 20;
ff7_mods_prepare_progress unpacking(unsigned long long done, unsigned long long total) {
    ff7_mods_prepare_progress p{};
    p.phase = FF7_MODS_PREPARE_UNPACKING;
    p.extract_done = done;
    p.extract_total = total;
    p.extract_files = 100;
    return p;
}
bool near(double a, double b, double tol = 0.5) { return a > b - tol && a < b + tol; }
}  // namespace

TEST(time_left_long_checking_phase_does_not_count) {
    Play::PrepareTimeLeft tl;
    CHECK(tl.seconds() < 0);
    for (int i = 0; i <= 2400; i++) {   // 10 minutes of the load and the plan (Checking), and a big part already there
        ff7_mods_prepare_progress c{};
        c.mods_total = 6;
        c.mods_done = (unsigned)(i / 400);
        c.files_total = 43013;
        c.files_done = 25908;
        c.bytes_total = 10000 * kMB;
        c.bytes_done = 9000 * kMB;
        tl.add(i * 0.25, c);
        CHECK(tl.seconds() < 0);
    }
    // then 1000 MB to unpack at 10 MB/s from t = 600
    double at10 = -1, before10 = 0;
    for (int i = 0; i <= 40; i++) {
        const double t = 600 + i * 0.25;
        tl.add(t, unpacking((unsigned long long)(i * 0.25 * 10) * kMB, 1000 * kMB));
        if (i == 39) before10 = tl.seconds();
        if (i == 40) at10 = tl.seconds();
    }
    CHECK(before10 < 0);              // under 10 s of unpacking: not shown
    CHECK(near(at10, 90));            // 900 MB left at 10 MB/s; the 600 s of checking are not in it (elapsed would say 5490)
}

TEST(time_left_files_already_there_do_not_count) {
    Play::PrepareTimeLeft tl;
    double left = -1;
    for (int i = 0; i <= 40; i++) {
        ff7_mods_prepare_progress p = unpacking((unsigned long long)(i * 0.25 * 10) * kMB, 1000 * kMB);
        p.bytes_total = 10000 * kMB;                       // the whole plan, 9000 MB of it there before the run
        p.bytes_done = 9000 * kMB + p.extract_done;
        p.files_total = 43013;
        p.files_done = 25908;
        tl.add(i * 0.25, p);
        left = tl.seconds();
    }
    CHECK(near(left, 90));            // the 1000 MB to unpack, not the 10000 MB planned (which would say about 1 s)
}

TEST(time_left_steady_rate_steady_estimate) {
    Play::PrepareTimeLeft tl;
    double prev = -1;
    int shown = 0;
    for (int i = 0; i <= 2360; i++) {   // 3000 MB at 5 MB/s: 600 s
        const double t = i * 0.25;
        tl.add(t, unpacking((unsigned long long)(t * 5 * kMB), 3000 * kMB));
        const double left = tl.seconds();
        if (t < 10) { CHECK(left < 0); continue; }
        shown++;
        CHECK(near(left, 600 - t));
        if (prev >= 0) CHECK(near(prev - left, 0.25, 0.1));   // falls as the clock does
        prev = left;
    }
    CHECK(shown > 2000);
}

TEST(time_left_one_percent) {
    Play::PrepareTimeLeft tl;
    for (int i = 0; i <= 400; i++) {   // 100 GB at 10 MB/s: 1% after 102.4 s
        const double t = i * 0.25;
        tl.add(t, unpacking((unsigned long long)(t * 10 * kMB), 100 * 1024 * kMB));
        if (t < 102.4) CHECK(tl.seconds() < 0);
        else CHECK(tl.seconds() > 0);
    }
}

TEST(time_left_window_is_30_seconds) {
    Play::PrepareTimeLeft tl;
    unsigned long long done = 0;
    double at75 = -1, at90 = -1, at120 = -1;
    for (int i = 0; i <= 480; i++) {   // 10 MB/s for 60 s, then 2 MB/s
        const double t = i * 0.25;
        if (i > 0) done += (unsigned long long)((t <= 60 ? 10 : 2) * 0.25 * kMB);
        tl.add(t, unpacking(done, 2000 * kMB));
        if (i == 300) at75 = tl.seconds();
        if (i == 360) at90 = tl.seconds();
        if (i == 480) at120 = tl.seconds();
    }
    // at 75 s the window holds 15 s at 10 and 15 s at 2: 6 MB/s; from 90 s on, 2 MB/s only
    CHECK(near(at75, (2000.0 - 630) / 6, 1.0));
    CHECK(near(at90, (2000.0 - 660) / 2, 1.0));
    CHECK(near(at120, (2000.0 - 720) / 2, 1.0));
}

TEST(time_left_stalled_and_done) {
    Play::PrepareTimeLeft tl;
    for (int i = 0; i <= 80; i++) tl.add(i * 0.25, unpacking((unsigned long long)(i * 0.25 * 10) * kMB, 1000 * kMB));
    CHECK(tl.seconds() > 0);
    for (int i = 81; i <= 205; i++) tl.add(i * 0.25, unpacking(200 * kMB, 1000 * kMB));   // nothing for 31 s
    CHECK(tl.seconds() < 0);
    Play::PrepareTimeLeft all;
    for (int i = 0; i <= 80; i++) all.add(i * 0.25, unpacking(std::min<unsigned long long>(1000, (unsigned long long)(i * 0.25 * 100)) * kMB, 1000 * kMB));
    CHECK(all.seconds() == 0);        // all of it done: "less than a minute"
    Play::PrepareTimeLeft none;       // nothing to unpack
    for (int i = 0; i <= 80; i++) none.add(i * 0.25, unpacking(0, 0));
    CHECK(none.seconds() < 0);
}

// GitHub #132: the game keeps FFNx's post shaders while the CRT filter or Sharpen is on (FFNx's renderer tells the mods),
// so Prepare plans as the game will serve: with either on, a mod's post shader is not prepared
TEST(engine_files_prepare_keeps_post_shaders) {
    for (int pass = 0; pass < 3; pass++) {
        IroFx f("prep_shaders.iro");
        if (pass == 1) f.s.set_bool("crt_filter", true);
        if (pass == 2) f.s.set_int("sharpen", 3);
        CHECK(f.play_on(Console::Switch1));
        CHECK(f.prepared());
        CHECK(is_file(f.folder + "/shaders/FFNx.lighting.frag"));
        CHECK(!is_file(f.folder + "/shaders/FFNx.field.shadow.frag"));   // never served (#96)
        CHECK_EQ(is_file(f.folder + "/shaders/FFNx.post.smooth.frag"), pass == 0);
    }
}

// Requirement: no thread of the mods' cache work (the prune of unused folders, the size limit's scan and eviction) is
// left running when Play returns: the launcher hands over to the game straight after
TEST(engine_files_prepare_no_detached_threads) {
    IroFx f;
    f.s.set_int("modcache_limit_mb", 1);
    f.s.set_string("cache_app_version", "v-test");   // not a kit update: the refresh leaves the cache as it is
    put(f.p.modcache() + "/gone.iro/old.bin", "a mod's file no longer in the profile");
    const std::string cap = f.td.at("stderr.txt");
    std::fflush(stderr);
    const int saved = dup(2);
    const int fd = open(cap.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
    CHECK(saved >= 0 && fd >= 0);
    dup2(fd, 2);
    const bool ok = f.play_on(Console::Switch1);
    std::fflush(stderr);
    dup2(saved, 2);
    close(fd);
    close(saved);
    CHECK(ok);
    const std::string err = slurp(cap);
    CHECK(has(err, "[mods] removing 1 unused cache folder(s)"));
    CHECK(has(err, "[mods] mod cache limit 1 MB"));
    CHECK(has(err, "[mods] mod cache: "));   // the scan's count, made before the load returned
    CHECK(!has(err, "(detached)"));
    CHECK(!is_dir(f.p.modcache() + "/gone.iro"));   // removed before Play returned
    CHECK(f.prepared());
    CHECK_EQ(ff7_mods_cache_sync(-1), -1);   // the launcher's setting is put back: the game's own load decides
}

// stderr (the overlay's "[mods]" lines) while fn runs
static std::string stderr_of(const std::string &cap, const std::function<void()> &fn) {
    std::fflush(stderr);
    const int saved = dup(2);
    const int fd = open(cap.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
    CHECK(saved >= 0 && fd >= 0);
    dup2(fd, 2);
    fn();
    std::fflush(stderr);
    dup2(saved, 2);
    close(fd);
    close(saved);
    return slurp(cap);
}

// The menu sounds' load (mod_files, on the pool) prunes its cache before it returns, as Play's prepare does
TEST(mod_files_prunes_before_return) {
    IroFx f;
    const std::string cache = f.td.at("modfiles");
    put(cache + "/gone.iro/old.bin", "a mod's file no longer in the profile");
    ff7_mods_cache_sync(0);   // a setting before the call (the game's: detached): put back afterwards
    const std::string err = stderr_of(f.td.at("stderr.txt"), [&] {
        ff7l::mod_files(f.p.mods() + "/profile.xml", cache, {"sfx/config.toml"});
    });
    CHECK(has(err, "[mods] removing 1 unused cache folder(s)"));
    CHECK(!has(err, "(detached)"));
    CHECK(!is_dir(cache + "/gone.iro"));   // removed before mod_files returned
    CHECK_EQ(ff7_mods_cache_sync(-1), 0);
}

// The scope puts the previous setting back however it ends, an exception included (Play's prepare holds one)
TEST(mods_cache_sync_scope_restores) {
    ff7_mods_cache_sync(0);
    try {
        ff7l::ModsCacheSyncScope sync;
        CHECK_EQ(ff7_mods_cache_sync(1), 1);   // on inside the scope
        throw std::runtime_error("a failure inside the prepare step");
    } catch (const std::runtime_error &) {
    }
    CHECK_EQ(ff7_mods_cache_sync(-1), 0);
    {
        ff7l::ModsCacheSyncScope sync;
    }
    CHECK_EQ(ff7_mods_cache_sync(-1), -1);
}

TEST(prepare_row) {
    const SettingsRow *r = settings_row("modcache_prepare_mb");
    CHECK(r != nullptr);
    if (!r) return;
    CHECK_EQ(r->kind, 'c');
    CHECK_EQ(std::string(r->section), "Mod cache");
    CHECK_EQ(std::string(r->title), "Prepare mods before playing");
    CHECK_EQ(std::string(r->detail), "Unpacks mod files before the game starts so it doesn't stop to unpack them while you "
                                     "play. The first time, and after you change mods, this can take a while for large mods. It always "
                                     "leaves 1 GB of the SD card free.");
    CHECK_EQ(values(*r), (std::vector<std::string>{"0", "512", "2048", "8192", std::to_string(Play::kPrepareEverythingMb)}));
    CHECK_EQ(labels(*r), (std::vector<std::string>{"Off", "512 MB", "2 GB", "8 GB", "Everything that fits"}));
    CHECK_EQ(console_traits(Console::Switch1).prepare_mb_default, Play::kPrepareEverythingMb);
    CHECK_EQ(console_traits(Console::Switch2).prepare_mb_default, 0);
    LauncherSettings s("/nonexistent/launcher.json");
    CHECK_EQ(s.get_int("modcache_prepare_mb"), -1);   // the console's
    CHECK_EQ(Play::prepare_mb(s, Console::Switch1), Play::kPrepareEverythingMb);
    CHECK_EQ(Play::prepare_mb(s, Console::Switch2), 0);
    CHECK_EQ(settings_value(s, *r), "0");   // the Mac's tests are Switch 2: the row shows what Play uses (Off)
    settings_set(s, *r, "8192");
    CHECK_EQ(Play::prepare_mb(s, Console::Switch2), 8192);
    CHECK_EQ(settings_value(s, *r), "8192");
    CHECK_EQ(Play::prepare_budget_bytes(0), 0ull);
    CHECK_EQ(Play::prepare_budget_bytes(512), 512ull << 20);
    CHECK_EQ(Play::prepare_budget_bytes(Play::kPrepareEverythingMb), ULLONG_MAX);
}
