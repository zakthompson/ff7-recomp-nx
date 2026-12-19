// test_play.cpp: Task 14 of M4b: Play (LauncherActivity.play, :3415-3466): every engine file written from launcher.json, and
// the Settings page's table (design §2.5). The templates are synthetic (no game bytes).
#include "check.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>

#include "console.hpp"
#include "ffnx_options.hpp"
#include "log.hpp"
#include "fsutil.hpp"
#include "mod_library.hpp"
#include "paths.hpp"
#include "b_trace.hpp"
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
    CHECK_EQ(g_steps, (std::vector<std::string>{"load", "refresh", "profile", "ffnx_toml", "modcache", "quickboot",
                                                "boosters", "env", "buttons"}));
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

// #118 (S1b Task 4): Play at once only for a cold start from hbmenu with B not held, and only with the setting on
TEST(quick_launch_rules) {
    LauncherSettings on("/nonexistent/launcher.json");
    on.set_bool("quick_launch", true);
    CHECK(Play::quick_launch_now(on, true, false));
    CHECK(!Play::quick_launch_now(on, true, true));
    CHECK(!Play::quick_launch_now(on, false, false));
    CHECK(!Play::quick_launch_now(on, false, true));
    LauncherSettings off("/nonexistent/launcher.json");
    CHECK(!Play::quick_launch_now(off, true, false));
}

TEST(quick_launch_b_samples) {
    Play::BSamples none;
    CHECK(!none.b_held() && none.samples == 0 && none.held == 0);
    for (int i = 0; i < 120; i++) none.add(false);
    CHECK(!none.b_held() && none.samples == 120 && none.held == 0);
    Play::BSamples early;   // held through the black screen, let go before the decision: still held
    for (int i = 0; i < 37; i++) early.add(true);
    for (int i = 0; i < 83; i++) early.add(false);
    CHECK(early.b_held() && early.samples == 120 && early.held == 37);
    Play::BSamples one;   // a single sample is enough
    one.add(false); one.add(true); one.add(false);
    CHECK(one.b_held() && one.held == 1);
}

static std::vector<std::string> trace_lines(const Play::BTrace &t) {
    std::vector<std::string> v;
    Play::summarize_b_trace(t, [&](const char *l) { v.push_back(l); });
    return v;
}

TEST(b_trace_summary) {
    static Play::BTrace empty;
    auto e = trace_lines(empty);
    CHECK(e.size() == 1 && has(e[0], "quick-b: no samples"));

    // B never seen anywhere, sampling_number moving: first, last, the OR line
    static Play::BTrace quiet;
    for (unsigned i = 0; i < 50; i++) {
        Play::BTraceSample x; x.ms = i * 16; x.pad_connected = true; x.pad_style = 2; x.pad_attributes = 3;
        x.hh.have = true; x.hh.style = 2; x.hh.sampling = 100 + i; x.hh.attributes = 3;
        quiet.add(x);
    }
    auto q = trace_lines(quiet);
    CHECK(q.size() == 4);   // first, last, other ids, OR
    CHECK(has(q[0], "quick-b: first #0 t=0ms") && has(q[1], "quick-b: last #49 t=784ms"));
    CHECK(has(q[2], "other ids") && has(q[2], "none reported"));
    CHECK(has(q[3], "50 samples, 0 changes; B seen: pad=0 hh=0 p1=0") && has(q[3], "advanced: hh=1 p1=0"));

    // B down in the handheld source only, from sample 10 to 19: one change line each way, the ORs say where
    static Play::BTrace held;
    for (unsigned i = 0; i < 30; i++) {
        Play::BTraceSample x; x.ms = i; x.hh.have = true; x.hh.sampling = 7;   // not advancing
        if (i >= 10 && i < 20) x.hh.buttons = 0x2;
        held.add(x);
    }
    auto h = trace_lines(held);
    CHECK(h.size() == 6);   // first, change #10, change #20, last, other ids, OR
    CHECK(has(h[1], "change #10") && has(h[1], "hh style=0x0 via=- have=1 n=7 b=0x2"));
    CHECK(has(h[2], "change #20") && has(h[3], "last #29"));
    CHECK(has(h[5], "2 changes; B seen: pad=0 hh=1 p1=0") && has(h[5], "hh=0x2") && has(h[5], "advanced: hh=0 p1=0"));

    // more than 24 changes: the list is capped and says how many were left out; past kCap samples the totals go on
    static Play::BTrace busy;
    for (unsigned i = 0; i < 400; i++) {
        Play::BTraceSample x; x.ms = i; x.p1.have = true; x.p1.sampling = i; x.p1.buttons = (i & 1) ? 0x2 : 0;
        busy.add(x);
    }
    CHECK(busy.n == Play::BTrace::kCap && busy.total == 400 && busy.changes == 399);
    auto b = trace_lines(busy);
    unsigned change_lines = 0;
    for (auto &l : b) if (has(l, "quick-b: change #")) ++change_lines;
    CHECK(change_lines == 24);
    CHECK(has(b[b.size() - 4], "375 more change(s) not listed") && has(b[b.size() - 3], "last #399"));
    CHECK(has(b.back(), "400 samples, 399 changes; B seen: pad=0 hh=0 p1=1") && has(b.back(), "advanced: hh=0 p1=1"));

    // the environment line and the other ids: B on No3 (a single Joy-Con, read via the right lifo) shows in the ids line
    static Play::BTrace env;
    env.set_env(true, 0, 1);
    Play::BTraceSample x; x.p1.have = true; x.p1.via = 'D';
    env.add(x); env.add(x);
    Play::BSrcReading r; r.style = 0x10; r.via = 'R'; r.have = true; r.buttons = 0x2;
    env.add_other(1, r); env.add_other(1, r);
    env.add_other(99, r);   // out of range: ignored
    auto v = trace_lines(env);
    CHECK(v.size() == 5);   // first, environment, last, other ids, OR
    CHECK(has(v[0], "p1 style=0x0 via=D have=1"));
    CHECK(has(v[1], "environment at the first sample: hid shared memory mapped; applet operation mode 0") && has(v[1], "focus state 1"));
    CHECK(has(v[3], "No3(style=0x10 via=R states=2 buttons OR=0x2 B=1)") && !has(v[3], "No2("));
}

TEST(quick_launch_row) {
    const SettingsRow *r = settings_row("quick_launch");
    CHECK(r != nullptr);
    CHECK_EQ(r->kind, 't');
    CHECK_EQ(std::string(r->section), "Start");
    CHECK_EQ(std::string(r->title), "Quick Launch");
    CHECK_EQ(std::string(r->detail),
             "Opening ff7-recomp-nx from the homebrew menu starts the game straight away. Quit to launcher brings you "
             "back here without starting it again. Hold B while it opens to stay in the launcher.");
    CHECK_EQ(r - &settings_rows()[0], settings_row("quickboot") - &settings_rows()[0] + 1);
}

TEST(settings_rows_cover_design) {
    std::vector<std::string> want = {
        "menu_sounds", "game_language", "fps", "speed10", "speed_steps", "no_encounters", "battle_plus", "save_anywhere",
        "gil", "exp", "ap", "frameskip", "autofire", "always_run", "rumble", "aspect", "show_fps", "resolution",
        "crt_filter", "crt_style", "crt_curvature", "crt_vignette", "pad_layout", "button_map", "analog_controls",
        "quickboot", "modcache_limit_mb", "cache_refresh", "modcache_clear_on_close", "subscriptions", "modcache_size",
        "modcache_clear", "catch_up", "sharpen", "quick_launch"};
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
