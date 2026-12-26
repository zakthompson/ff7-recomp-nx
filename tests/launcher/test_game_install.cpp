// test_game_install.cpp: Task 4 of M4b: the engine-file writers (GameInstall, FfnxOptions, env.txt). The expected texts are
// written by hand from the Java's rules (GameInstall.java:383-606), so they serve as golden files.
#include "check.hpp"

#include "env_file.hpp"
#include "ffnx_options.hpp"
#include "fsutil.hpp"
#include "game_install.hpp"
#include "log.hpp"
#include "paths.hpp"

#include <sys/stat.h>
#include <sys/time.h>

#include <toml++/toml.h>   // with exceptions, as FFNx has it: the program holds both, and this one's functions win at the link

using namespace ff7l;
using ff7l_test::TempDir;

extern "C" int ff7l_test_rename(const char *a, const char *b) { return rename(a, b); }

static std::string slurp(const std::string &p) { bool ok = false; return read_file(p, &ok); }
static void put(const std::string &p, const std::string &s) { std::string e; CHECK(write_atomic(p, s, &e)); }

static const char *kTemplate = "renderer_backend = 0\nff7_fps_limiter = 0\nshow_fps = false\naspect_ratio = 0\n"
                               "internal_resolution_scale = 0\nexternal_audio_sample_rate = 0\n";

struct Fx {
    TempDir td;
    Paths p;
    GameInstall gi;
    Fx(const char *tmpl = kTemplate) : p{td.path()}, gi(p) { put(p.game() + "/FFNx.template.toml", tmpl); }
    std::string toml() { return slurp(p.game() + "/FFNx.toml"); }
    bool write(int fps, bool turbo, int aspect, bool fpsshow, const std::vector<Mod> &m, int cap) {
        std::string e;
        bool ok = gi.write_ffnx_toml(fps, turbo, aspect, fpsshow, m, cap, &e);
        if (!ok) std::fprintf(stderr, "write_ffnx_toml: %s\n", e.c_str());
        return ok;
    }
};

static Mod mk(const char *file, std::vector<FfnxSetting> s, bool enabled = true) {
    Mod m;
    m.file = file;
    m.enabled = enabled;
    m.ffnx = std::move(s);
    return m;
}

TEST(toml_value_cases) {
    CHECK_EQ(GameInstall::toml_value(" 3 "), "3");
    CHECK_EQ(GameInstall::toml_value("1.50"), "1.50");
    CHECK_EQ(GameInstall::toml_value("TRUE"), "true");
    CHECK_EQ(GameInstall::toml_value("[1, 2]"), "[1, 2]");
    CHECK_EQ(GameInstall::toml_value("\"x\""), "\"x\"");
    CHECK_EQ(GameInstall::toml_value("a, 2"), "[\"a\", 2]");
    CHECK_EQ(GameInstall::toml_value("C:\\x\"y"), "\"C:\\\\x\\\"y\"");
    CHECK_EQ(GameInstall::toml_value("-4"), "-4");
    CHECK_EQ(GameInstall::toml_value("1."), "\"1.\"");
}

TEST(toml_value_quoted_lists) {   // upstream 2.0.46 (#138): GameInstall.java:661-693 (1ab16a5)
    CHECK_EQ(GameInstall::toml_value("\"dds\", \"png\", Some Name"), "[\"dds\", \"png\", \"Some Name\"]");
    CHECK_EQ(GameInstall::toml_value("dds,png"), "[\"dds\", \"png\"]");                 // as before
    CHECK_EQ(GameInstall::toml_value("\"a, b\", c"), "[\"a, b\", \"c\"]");              // a comma inside quotes does not split
    CHECK_EQ(GameInstall::toml_value("\"a, b\""), "\"a, b\"");                          // one whole string stays one
    CHECK_EQ(GameInstall::toml_value("\"x\\\"y\""), "\"x\\\"y\"");                      // its escapes too
    CHECK_EQ(GameInstall::toml_value("\"dds"), "\"\\\"dds\"");                          // a lone quote is text
    CHECK_EQ(GameInstall::toml_value("\""), "\"\\\"\"");
    CHECK_EQ(GameInstall::toml_value("\"a\" b"), "\"\\\"a\\\" b\"");
    CHECK_EQ(GameInstall::toml_value("dds, png,"), "[\"dds\", \"png\"]");               // a trailing comma is dropped
    CHECK_EQ(GameInstall::toml_value("dds,"), "[\"dds\"]");                              // a list of one, as before
    CHECK_EQ(GameInstall::toml_value("\"dds\","), "[\"dds\"]");
    CHECK_EQ(GameInstall::toml_value("dds,, png , "), "[\"dds\", \"png\"]");
    CHECK_EQ(GameInstall::toml_value("dds,\n  png"), "[\"dds\", \"png\"]");
    CHECK_EQ(GameInstall::toml_value("one \r\n\t two"), "\"one two\"");                // a line break becomes a space
    CHECK_EQ(GameInstall::toml_value("[1,\n2]"), "[1, 2]");
    CHECK_EQ(GameInstall::toml_value(""), "\"\"");
}

// A value that is no TOML as it stands is written as text: FFNx drops its whole settings file at one bad line. FFNx's own
// parser (toml++) reads every result, and it must hold the text that went in.
static toml::table line_of(const std::string &value) {
    try {
        return toml::parse("before = 1\nkey = " + GameInstall::toml_value(value) + "\nafter = 2\n");
    } catch (const toml::parse_error &) { return {}; }
}
static std::string text_of(const std::string &value) {
    toml::table t = line_of(value);
    return t["after"].value_or(0) == 2 && t.size() == 3 ? t["key"].value_or(std::string("(not text)")) : "(not TOML)";
}
TEST(toml_value_never_invalid) {
    for (const char *v : {"[Team] Some Name", "[Team] [Some] Name", "[", "[1, 2", "[1, 2] or so", "[1], [2]", "[a] [b]", "[a, [b]", "[a]]", "[\"dds, png]", "[[1, 2]", "007", "-01.5", "99999999999999999999", "\"a\\", "\\", "a\x01" "b", "del\x7F",
                          "# text", "key = 1", "Pok\xC3\xA9mon"}) {
        CHECK_EQ(text_of(v), v);
        CHECK(GameInstall::toml_value(v).substr(0, 1) == "\"");
    }
    CHECK_EQ(GameInstall::toml_value("[Team] Some Name"), "\"[Team] Some Name\"");
    CHECK_EQ(GameInstall::toml_value("\"C:\\mods\""), "\"C:\\\\mods\"");   // a quoted text with a backslash that is no escape: that text
    CHECK_EQ(text_of("\"\\x\""), "\\x");
    CHECK_EQ(GameInstall::toml_value("a\x01" "b"), "\"a\\u0001b\"");
    CHECK_EQ(text_of("caf\xE9"), "caf\xC3\xA9");                       // no UTF-8: read as Latin-1
    // items: each valid one stays, a bad one is text
    CHECK_EQ(GameInstall::toml_value("a, [b"), "[\"a\", \"[b\"]");
    CHECK_EQ(GameInstall::toml_value("\"C:\\mods\", b"), "[\"C:\\\\mods\", \"b\"]");
    CHECK_EQ(GameInstall::toml_value("a, [1] # x"), "[\"a\", \"[1] # x\"]");
    CHECK_EQ(GameInstall::toml_value("007, 7"), "[\"007\", 7]");
    CHECK_EQ(GameInstall::toml_value("\"a\\\"b\", c"), "[\"a\\\"b\", \"c\"]");   // an escaped quote does not end the string
    CHECK_EQ(GameInstall::toml_value("\"a\\\\\", c"), "[\"a\\\\\", \"c\"]");
    CHECK_EQ(GameInstall::toml_value("C:\\, d"), "[\"C:\\\\\", \"d\"]");          // outside quotes a backslash is only text
    CHECK(line_of("a, [b")["key"].is_array());
}
TEST(toml_value_list_with_bad_items) {   // a list in brackets stays one: its bad items are texts
    const struct { const char *in, *out; } k[] = {
        {"[dds, png]", "[\"dds\", \"png\"]"},
        {"[\"dds\", png]", "[\"dds\", \"png\"]"},
        {"[ 'dds' ,png, ]", "['dds', \"png\"]"},                                // a trailing comma, a literal text
        {"[dds,\n png]", "[\"dds\", \"png\"]"},
        {"[Something]", "[\"Something\"]"},
        {"[\"C:\\mods\", 1.5e3, 007, True, {a = 1}, {b, c}]", "[\"C:\\\\mods\", 1.5e3, \"007\", true, {a = 1}, \"{b, c}\"]"},
        {"[\"a, b\", \"c]\", d]", "[\"a, b\", \"c]\", \"d\"]"},                  // commas and brackets inside quotes
        {"[\"a\\\"],\", 'e], [', f]", "[\"a\\\"],\", 'e], [', \"f\"]"},
        {"[Don't, png]", "[\"Don't\", \"png\"]"},                              // an apostrophe opens nothing
        {"[[dds, png], [1, 2], []]", "[[\"dds\", \"png\"], [1, 2], []]"},
        {"[a [b, c] d, e]", "[\"a [b, c] d\", \"e\"]"},
        {"[,]", "[]"},
    };
    for (const auto &c : k) {
        CHECK_EQ(GameInstall::toml_value(c.in), c.out);
        CHECK(line_of(c.in)["key"].is_array());
        CHECK_EQ(GameInstall::toml_value(c.out), c.out);                      // valid now: kept
    }
    const std::string deep = std::string(5000, '[') + "x" + std::string(5000, ']');   // no recursion without end
    CHECK_EQ(text_of(deep), deep);
}
TEST(toml_value_valid_kept) {   // byte for byte, whatever TOML has
    for (const char *v : {"[]", "[1, 2]", "[ 1,2 ,]", "[\"dds\",'png']", "[[1, 2], [\"a\"]]", "[1.5e3, 0x1F, 1_000, inf, true]", "[{a = 1}, \"x, ]\"]",
                          "[1979-05-27, 07:32:00]", "\"\"", "\"C:\\\\mods\"", "\"\\u00e9\"", "[1, 2] # two", "0", "-0", "3.25"})
        CHECK_EQ(GameInstall::toml_value(v), v);
}
// What FFNx reads: with a bad line, nothing of the file; now every other setting, and the text as this one's value
TEST(ffnx_toml_bad_mod_value) {
    Fx f;
    CHECK(f.write(3, false, 2, true, {mk("m", {{"mod_path", "[Team] Some Name", ""}, {"mod_ext", "dds, [png", ""}, {"steps", "007", ""},
                                                  {"external_sfx_ext", "[ogg, wav]", ""}, {"direct_mode_path", "[Something]", ""}})}, 2));
    toml::table r;
    try { r = toml::parse(f.toml()); } catch (const toml::parse_error &) {}
    CHECK(!r.empty());
    CHECK_EQ(r["mod_path"].value_or(std::string()), "[Team] Some Name");
    CHECK_EQ(r["mod_ext"][1].value_or(std::string()), "[png");
    CHECK_EQ(r["external_sfx_ext"][1].value_or(std::string()), "wav");
    CHECK_EQ(r["direct_mode_path"].value_or(std::string()), "");         // a list for a text's setting: FFNx's own default, not a folder "[Something]"
    CHECK_EQ(r["steps"].value_or(-1), -1);                               // a number's setting: FFNx takes its default
    CHECK_EQ(r["ff7_fps_limiter"].value_or(-1), 3);
}

TEST(toml_set_cases) {
    CHECK_EQ(GameInstall::toml_set("a = 1\nshow_fps = false # c\nb = 2\n", "show_fps", "true"), "a = 1\nshow_fps = true\nb = 2\n");
    CHECK_EQ(GameInstall::toml_set("show_fps_x = 1\n", "show_fps", "true"), "show_fps_x = 1\n\nshow_fps = true\n");
    CHECK_EQ(GameInstall::toml_set("#show_fps = false\n", "show_fps", "true"), "#show_fps = false\n\nshow_fps = true\n");
    CHECK_EQ(GameInstall::toml_set("show_fps\t=false", "show_fps", "true"), "show_fps = true");
    CHECK_EQ(GameInstall::toml_set("", "k", "v"), "\nk = v\n");
}

TEST(toml_set_crlf_kept) {
    CHECK_EQ(GameInstall::toml_set("a = 1\r\nshow_fps = false\r\nb = 2\r\n", "show_fps", "true"), "a = 1\r\nshow_fps = true\r\nb = 2\r\n");
    CHECK_EQ(GameInstall::toml_set("x=1\rshow_fps = false\rb\r", "show_fps", "true"), "x=1\rshow_fps = true\rb\r");
}

TEST(ffnx_toml_golden) {
    Fx f;
    f.gi.game_language = 3;   // no data/lang-de: falls back to 1
    CHECK(f.write(3, false, 2, true, {}, 2));
    CHECK_EQ(f.toml(),
             "renderer_backend = 5\nff7_fps_limiter = 3\nshow_fps = true\naspect_ratio = 2\n"
             "internal_resolution_scale = 2\nexternal_audio_sample_rate = 48000\n"
             "\nfullscreen = true\n\nspeedhack_min = 1.0\n\ncrt_filter = false\n"
             "\ncrt_style = 0\n\nsharpen = 0\n\ncrt_curvature = false\n\ncrt_vignette = false\n"   // GameInstall.java:551-554 (c8202c6)
             "\nshow_version = false\n"
             "\nshow_renderer_backend = false\n\nenable_steam_achievements = false\n\ntrace_achievement = false\n"
             "\ngame_language = 1\n\nenable_uncrop = true\n");
}

TEST(ffnx_toml_sharpen) {   // upstream 2.0.37 (#132): GameInstall.java:456, :552 (c8202c6)
    Fx f;
    f.gi.sharpen = 7;
    CHECK(f.write(3, false, 2, true, {}, 2));
    CHECK(f.toml().find("\ncrt_style = 0\n\nsharpen = 7\n\ncrt_curvature = false\n") != std::string::npos);
}

TEST(ffnx_toml_language_present) {
    Fx f;
    f.gi.game_language = 3;
    make_dirs(f.p.game() + "/data/lang-de");
    CHECK(f.gi.has_language(3) && !f.gi.has_language(2) && !f.gi.has_language(9));
    CHECK(f.write(0, false, 0, false, {}, 0));
    CHECK(f.toml().find("\ngame_language = 3\n") != std::string::npos);
}

TEST(ffnx_toml_turbo_caps_120) {
    Fx f;
    CHECK(f.write(4, true, 0, false, {}, 0));
    CHECK(f.toml().find("ff7_fps_limiter = 3\n") != std::string::npos);
    CHECK(f.toml().find("\nspeedhack_min = 2.0\n") != std::string::npos);
    Fx g;
    CHECK(g.write(4, false, 0, false, {}, 0));
    CHECK(g.toml().find("ff7_fps_limiter = 4\n") != std::string::npos);
}

TEST(ffnx_toml_mods_reverse_first_wins) {
    Fx f;
    std::vector<Mod> mods = {mk("a", {{"enable_lighting", "true", ""}, {"only_a", "1", ""}}),
                             mk("b", {{"enable_lighting", "false", ""}, {"mod_b", "x", ""}}),
                             mk("off", {{"from_disabled", "1", ""}}, false),
                             mk("bad", {{"from_error", "1", ""}})};
    mods[3].error = "broken";
    CHECK(f.write(0, false, 0, false, mods, 0));
    std::string t = f.toml();
    CHECK(t.find("enable_lighting = true\n") != std::string::npos);
    CHECK(t.find("enable_lighting = false") == std::string::npos);
    CHECK(t.find("mod_b = \"x\"") != std::string::npos);
    CHECK(t.find("from_disabled") == std::string::npos);
    CHECK(t.find("from_error") == std::string::npos);
}

TEST(ffnx_toml_mod_fps_limiter_skipped) {
    Fx f;
    CHECK(f.write(2, false, 0, false, {mk("m", {{"FF7_FPS_LIMITER", "1", ""}, {"ff7_fps_limiter", "1", ""}})}, 0));
    CHECK(f.toml().find("ff7_fps_limiter = 2\n") != std::string::npos);
    CHECK(f.toml().find("FF7_FPS_LIMITER") == std::string::npos);
}

TEST(ffnx_toml_options_match) {
    Mod m = mk("m", {{"k_match", "1", "speed=1"}, {"k_no", "1", "speed=2"}, {"k_unknown", "1", "nope=1"},
                     {"k_nan", "1", "speed=x"}, {"k_skip", "1", "=1"}, {"k_both", "1", "speed=1; SPEED = 1"}});
    ModOption o;
    o.id = "Speed";
    o.default_value = 0;
    m.options.push_back(o);
    m.chosen["speed"] = 1;
    CHECK(m.options_match("") && m.options_match("speed=1") && !m.options_match("speed=2"));
    CHECK(!m.options_match("nope=1") && !m.options_match("speed=x") && m.options_match("=1") && m.options_match(";;"));
    Fx f;
    CHECK(f.write(0, false, 0, false, {m}, 0));
    std::string t = f.toml();
    CHECK(t.find("k_match = 1\n") != std::string::npos);
    CHECK(t.find("k_skip = 1\n") != std::string::npos);
    CHECK(t.find("k_both = 1\n") != std::string::npos);
    CHECK(t.find("k_no") == std::string::npos && t.find("k_unknown") == std::string::npos && t.find("k_nan") == std::string::npos);
    m.chosen.clear();   // the option's default 0
    CHECK(!m.options_match("speed=1") && m.options_match("speed=0"));
}

TEST(mod_basics) {
    Mod m;
    m.file = "f.iro";
    CHECK_EQ(m.title(), "f.iro");
    m.name = "N";
    CHECK_EQ(m.title(), "N");
    m.category = " user INTERFACE ";
    CHECK(m.is_ui());
    m.error = "x";
    CHECK(!m.is_ui());
    m.lock(OptionValues{{"a", 1}});
    CHECK(m.locked && m.locked->at("a") == 1);
    m.lock(std::nullopt);
    CHECK(!m.locked);
}

TEST(ffnx_toml_options_then_platform_then_extra) {
    Fx f;
    f.gi.ffnx_options["external_music_volume"] = "50";
    f.gi.ffnx_extra["trace_music"] = "true";
    f.gi.ffnx_extra["renderer_backend"] = "1";   // an extra is applied last, whatever it is
    CHECK(f.write(0, false, 0, false, {mk("m", {{"renderer_backend", "1", ""}, {"external_audio_sample_rate", "44100", ""}})}, 0));
    std::string t = f.toml();
    CHECK(t.find("external_music_volume = 50\n") != std::string::npos);
    CHECK(t.find("external_audio_sample_rate = 48000\n") != std::string::npos);
    CHECK(t.find("renderer_backend = 1\n") == 0);   // the extra won
    const std::string tail = "\ntrace_music = true\n";
    CHECK_EQ(t.substr(t.size() - tail.size()), tail);   // the extra came last
}

TEST(ffnx_toml_platform_wins_over_mod) {
    Fx f;
    CHECK(f.write(0, false, 0, false, {mk("m", {{"renderer_backend", "1", ""}, {"fullscreen", "false", ""}})}, 0));
    CHECK(f.toml().find("renderer_backend = 5\n") == 0);
    CHECK(f.toml().find("fullscreen = true\n") != std::string::npos);
    CHECK(f.toml().find("fullscreen = false") == std::string::npos);
}

TEST(ffnx_toml_shadow_key_not_in_toml) {
    Fx f;
    f.gi.ffnx_options[FfnxOptions::SHADOW_KEY] = "2048";
    CHECK(f.write(0, false, 0, false, {}, 0));
    CHECK(f.toml().find("ff7r_shadowmap_resolution") == std::string::npos);
}

TEST(ffnx_toml_resolution) {
    Fx a;
    a.gi.resolution_scale = 3;
    CHECK(a.write(0, false, 0, false, {mk("m", {{"internal_resolution_scale", "4", ""}})}, 2));
    CHECK(a.toml().find("internal_resolution_scale = 3\n") != std::string::npos);
    Fx b("internal_resolution_scale = 4\n");
    CHECK(b.write(0, false, 0, false, {}, 2));
    CHECK(b.toml().find("internal_resolution_scale = 2\n") != std::string::npos);
    Fx c("internal_resolution_scale = 1\n");
    CHECK(c.write(0, false, 0, false, {}, 2));
    CHECK(c.toml().find("internal_resolution_scale = 1\n") != std::string::npos);
    Fx d("internal_resolution_scale = 4\n");
    CHECK(d.write(0, false, 0, false, {}, 0));   // cap 0: as the mods set it
    CHECK(d.toml().find("internal_resolution_scale = 4\n") != std::string::npos);
}

TEST(ffnx_toml_missing_template) {
    TempDir td;
    Paths p{td.path()};
    GameInstall gi(p);
    std::string e;
    CHECK(!gi.write_ffnx_toml(0, false, 0, false, {}, 0, &e) && !e.empty());
}

TEST(ffnx_toml_analog_and_crt) {
    Fx f;
    f.gi.analog_controls = true;
    f.gi.crt_filter = true;
    CHECK(f.write(0, false, 0, false, {}, 0));
    CHECK(f.toml().find("crt_filter = true\n") != std::string::npos);
    CHECK(f.toml().find("enable_analogue_controls = true") != std::string::npos);
    CHECK(f.toml().find("enable_auto_run = true") != std::string::npos);
    CHECK(!is_file(f.p.game() + "/FFNx.toml.part"));
}

TEST(lighting_config) {
    Fx f;
    std::string out = f.p.game() + "/lighting/config.toml", e;
    CHECK(f.gi.write_lighting_config(&e));
    CHECK(!is_file(out));   // no FFNx.lighting.toml: nothing written
    put(f.p.game() + "/FFNx.lighting.toml", "shadowmap_resolution = 4096\nx = 1\n");
    f.gi.ffnx_options[FfnxOptions::SHADOW_KEY] = "2048";
    CHECK(f.gi.write_lighting_config(&e));
    CHECK_EQ(slurp(out), "shadowmap_resolution = 2048\nx = 1\n");
    struct timeval tv[2] = {{1000000000, 0}, {1000000000, 0}};
    CHECK(utimes(out.c_str(), tv) == 0);
    CHECK(f.gi.write_lighting_config(&e));
    CHECK_EQ(mtime_ms(out), 1000000000LL * 1000);   // an identical second call does not rewrite it
    f.gi.ffnx_options[FfnxOptions::SHADOW_KEY] = "x";   // not a number (the Java's NUMBER; "-1" is one): the template's own value
    CHECK(f.gi.write_lighting_config(&e));
    CHECK_EQ(slurp(out), "shadowmap_resolution = 4096\nx = 1\n");
}

TEST(boosters_exact) {
    TempDir td;
    Paths p{td.path()};
    GameInstall gi(p);
    std::string e;
    CHECK(gi.write_boosters(Boosters{}, &e));
    CHECK_EQ(slurp(p.at("boosters.txt")),
             "speed=1\nspeedsteps=0\nencounters=on\nbattle=off\nframeskip=on\nsaveanywhere=off\ngil=1\nexp=1\nap=1\nautofire=off\nrumble=0\nalwaysrun=off\n"
             "catchup=on\n");   // GameInstall.java:642 (c8202c6, #124): catchUp defaults to true (LauncherActivity.java:3690)
    Boosters b;
    b.speed = "2.5"; b.speed_steps = 3; b.no_encounters = true; b.battle_plus = true; b.frameskip = false;
    b.save_anywhere = true; b.gil = 4; b.exp = 8; b.ap = 2; b.autofire = true; b.rumble = 2; b.always_run = true;
    b.catch_up = false;
    CHECK(gi.write_boosters(b, &e));
    CHECK_EQ(slurp(p.at("boosters.txt")),
             "speed=2.5\nspeedsteps=3\nencounters=off\nbattle=on\nframeskip=off\nsaveanywhere=on\ngil=4\nexp=8\nap=2\nautofire=on\nrumble=2\nalwaysrun=on\n"
             "catchup=off\n");
}

TEST(modcache_limit_exact) {
    TempDir td;
    Paths p{td.path()};
    GameInstall gi(p);
    std::string e;
    CHECK(gi.write_mod_cache_limit(-5, &e));
    CHECK_EQ(slurp(p.at("modcache.txt")), "limit_mb=0\n");
    CHECK(gi.write_mod_cache_limit(500, &e));
    CHECK_EQ(slurp(p.at("modcache.txt")), "limit_mb=500\n");
}

TEST(quickboot_cases) {
    TempDir td;
    Paths p{td.path()};
    GameInstall gi(p);
    std::string e;
    CHECK(gi.write_quickboot("resume 3", &e));
    CHECK_EQ(slurp(p.at("quickboot.txt")), "resume 3");
    CHECK(gi.write_quickboot("", &e));
    CHECK(!is_file(p.at("quickboot.txt")));
    CHECK(gi.write_quickboot("", &e));   // already gone: fine
}

TEST(button_map_file) {
    TempDir td;
    Paths p{td.path()};
    std::string e;
    CHECK(write_button_map(p, "1,0,2,3,4,5,6,7,8,9", &e));
    CHECK_EQ(slurp(p.config("buttons.txt")), "map=1,0,2,3,4,5,6,7,8,9\n");
    CHECK(write_button_map(p, "0,1,2,3,4,5,6,7,8,9", &e));
    CHECK(!is_file(p.config("buttons.txt")));
    CHECK(write_button_map(p, "1,0,2,3,4,5,6,7,8,9", &e));
    CHECK(write_button_map(p, "", &e));
    CHECK(!is_file(p.config("buttons.txt")));
    CHECK(write_button_map(p, "", &e));   // already gone: fine
}

TEST(button_map_choose_swaps) {
    CHECK_EQ(button_map_choose("", 0, 1), "1,0,2,3,4,5,6,7,8,9");   // ButtonMap.choose :31-38
    CHECK_EQ(button_map_choose("1,0,2,3,4,5,6,7,8,9", 0, 0), "0,1,2,3,4,5,6,7,8,9");
    CHECK_EQ(button_map_choose("bad", 9, 8), "0,1,2,3,4,5,6,7,9,8");
    CHECK_EQ(std::string(kButtonNames[0]), "A");
    CHECK_EQ(std::string(kButtonNames[6]), "ZL");
    CHECK_EQ(std::string(kButtonNames[9]), "Plus");
}

TEST(env_keeps_other_lines_crlf) {
    TempDir td;
    Paths p{td.path()};
    put(p.config("env.txt"), "# c\r\nFOO=1\r\nFF7_BATTLE30=1\r\n");
    std::string e;
    CHECK(write_launcher_env(p, 3, true, false, &e));
    CHECK_EQ(slurp(p.config("env.txt")), "# c\r\nFOO=1\r\nFF7_BATTLE30=0\r\nFF7NX_PAD_LAYOUT=xbox\nFF7_DEBUG=0\n");
    CHECK(write_launcher_env(p, 5, false, true, &e));   // debug mode on: FF7_DEBUG=1 (src/host/ff7_crash.c)
    CHECK_EQ(slurp(p.config("env.txt")), "# c\r\nFOO=1\r\nFF7_BATTLE30=1\r\nFF7NX_PAD_LAYOUT=nintendo\nFF7_DEBUG=1\n");
}

TEST(env_created) {
    TempDir td;
    Paths p{td.path()};
    std::string e;
    CHECK(write_launcher_env(p, 5, false, false, &e));
    CHECK_EQ(slurp(p.config("env.txt")), "FF7_BATTLE30=1\nFF7NX_PAD_LAYOUT=nintendo\nFF7_DEBUG=0\n");
}

TEST(env_no_final_newline_and_prefix_keys) {
    TempDir td;
    Paths p{td.path()};
    put(p.config("env.txt"), "#FF7_BATTLE30=9\nFF7_BATTLE30X=2\nA=b");
    std::string e;
    CHECK(write_launcher_env(p, 0, false, false, &e));
    CHECK_EQ(slurp(p.config("env.txt")), "#FF7_BATTLE30=9\nFF7_BATTLE30X=2\nA=b\nFF7_BATTLE30=0\nFF7NX_PAD_LAYOUT=nintendo\nFF7_DEBUG=0\n");
    CHECK(!is_file(p.config("env.txt.part")));
}

// final review M2 (Task 4 Minor 2): an env.txt that is there but cannot be read is not replaced by the launcher's two
// keys (the player's other lines would be lost for good): Play fails with the reason, and the file is kept as it was
TEST(env_unreadable_is_kept) {
    TempDir td;
    Paths p{td.path()};
    const std::string env = p.config("env.txt");
    put(env, "FF7NX_120HZ=0\nFF7NX_L_DRAIN=0\n");
    CHECK(::chmod(env.c_str(), 0) == 0);
    bool readable = false;
    read_file(env, &readable);
    if (!readable) {   // (as root every file reads: nothing to test then)
        std::string e;
        CHECK(!write_launcher_env(p, 3, false, false, &e));
        CHECK(e.find("cannot read") != std::string::npos);
        CHECK(e.find("env.txt") != std::string::npos);
        CHECK(!is_file(env + ".part"));
    }
    CHECK(::chmod(env.c_str(), 0644) == 0);
    CHECK_EQ(slurp(env), "FF7NX_120HZ=0\nFF7NX_L_DRAIN=0\n");
}

// L1 (Task 4 Minor 2): env.txt is there but load() fails: write_launcher_env doesn't write, says so in the log, and
// returns false; the player's lines are kept
TEST(test_write_env_keeps_unreadable_file) {
    TempDir td;
    Paths p{td.path()};
    const std::string env = p.config("env.txt");
    put(env, "# mine\nFF7NX_120HZ=0\n");
    CHECK(::chmod(env.c_str(), 0) == 0);
    bool readable = false;
    read_file(env, &readable);
    if (!readable) {   // (as root every file reads: nothing to test then)
        std::vector<std::string> lines;
        static std::vector<std::string> *sink;
        sink = &lines;
        set_log_hook_for_tests([](const char *l) { sink->push_back(l); });
        std::string e;
        CHECK(!write_launcher_env(p, 5, true, false, &e));
        set_log_hook_for_tests(nullptr);
        size_t n = 0;
        for (auto &l : lines) if (l.find("launcher: env.txt could not be read: kept as it is") != std::string::npos) n++;
        CHECK_EQ(n, (size_t)1);
        CHECK(!is_file(env + ".part"));
    }
    CHECK(::chmod(env.c_str(), 0644) == 0);
    CHECK_EQ(slurp(env), "# mine\nFF7NX_120HZ=0\n");
}

TEST(ffnx_options_tables) {
    namespace F = FfnxOptions;
    const auto &s = F::sound();
    const auto &g = F::game();
    CHECK_EQ(s.size(), (size_t)8);
    CHECK_EQ(g.size(), (size_t)7);
    const char *skeys[] = {"external_music_volume", "external_sfx_volume", "ffmpeg_video_volume", "external_voice_volume",
                           "external_ambient_volume", "ff7_footsteps", "enable_voice_music_fade", "enable_voice_auto_text"};
    const char *sdef[] = {"-1", "-1", "-1", "-1", "-1", "false", "false", "true"};
    for (size_t i = 0; i < 8; i++) { CHECK_EQ(std::string(s[i].key), skeys[i]); CHECK_EQ(std::string(s[i].def), sdef[i]); }
    const char *gkeys[] = {"external_music_resume", "mdef_fix", "ff7_field_autosize_text_box", F::SHADOW_KEY, "enable_bilinear",
                           "enable_lighting", "ff7r_lighting_off_in_battle"};
    const char *gdef[] = {"true", "true", "false", "-1", "false", "false", "false"};
    for (size_t i = 0; i < 7; i++) { CHECK_EQ(std::string(g[i].key), gkeys[i]); CHECK_EQ(std::string(g[i].def), gdef[i]); }
    auto vals = [](const F::Row &r) { std::string o; for (auto &c : r.choices) o += c.first + ","; return o; };
    CHECK_EQ(vals(s[0]), "-1,100,90,80,70,60,50,40,30,20,10,0,");
    CHECK_EQ(s[0].choices.back().second, "Off");
    CHECK_EQ(vals(s[1]), "-1,400,300,250,200,175,150,125,100,90,80,70,60,50,40,30,20,10,0,");
    CHECK_EQ(vals(s[2]), vals(s[1]));
    CHECK_EQ(vals(s[3]), vals(s[0]));
    CHECK_EQ(vals(g[3]), "-1,4096,2048,1024,");
    CHECK(s[5].choices.empty() && g[0].choices.empty());
    CHECK_EQ(std::string(F::PREFIX), "ffnx.");
}

TEST(languages) {
    CHECK_EQ(kLanguages[1].code, 2);
    CHECK_EQ(std::string(kLanguages[1].name), "Fran\xC3\xA7" "ais");
    CHECK_EQ(std::string(kLanguages[3].dir), "es");
}

TEST(renderer_backend_member) {
    // Switch 1 stages OpenGL ES: "1" is written first and again after the mods' and options' keys, so no mod picks another
    Fx f;
    f.gi.renderer_backend = "1";
    CHECK(f.write(0, false, 0, false, {mk("m", {{"renderer_backend", "5", ""}})}, 0));
    const std::string t = f.toml();
    CHECK(t.find("renderer_backend = 1\n") == 0);
    CHECK(t.find("renderer_backend = 5") == std::string::npos);
    Fx g;   // the default stays Vulkan
    CHECK(g.write(0, false, 0, false, {mk("m", {{"renderer_backend", "1", ""}})}, 0));
    CHECK(g.toml().find("renderer_backend = 5\n") == 0);
}
