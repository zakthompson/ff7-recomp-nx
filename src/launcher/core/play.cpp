// play.cpp: see play.hpp. The Java's line numbers are LauncherActivity.java's (upstream 5e7234a) unless named.
#include "play.hpp"

#include "cache_refresh.hpp"
#include "cancel.hpp"
#include "download_queue.hpp"
#include "env_file.hpp"
#include "game_install.hpp"
#include "log.hpp"

namespace ff7l::Play {

namespace {
void (*g_trace)(const char *) = nullptr;   // tests only (set_trace_for_tests); a plain pointer, no destructor
void step(const char *name) {
    if (g_trace) g_trace(name);
}
}  // namespace

void set_trace_for_tests(void (*trace)(const char *)) { g_trace = trace; }

std::vector<int> fps_modes(Console c) {
    std::vector<int> modes{0, 1, 2, 5, 3};   // :1794 (5: 60 FPS, battles at 30)
    if (console_traits(c).offers_120) modes.push_back(4);
    return modes;
}

bool clamp_to_console(LauncherSettings &s, Console c) {
    if (console_traits(c).offers_120 || s.get_int("fps") != 4) return false;
    s.set_int("fps", 3);
    log("launcher: frame rate 120 FPS is not offered on %s: set to 60 FPS", console_name(c));
    return true;
}

std::string fps_name(int mode) {   // :2470-2479
    switch (mode) {
    case 0: return "Original";
    case 1: return "Original, fixed";
    case 2: return "30 FPS battles";
    case 4: return "120 FPS (experimental)";   // offered on Switch 2 (M4b-R13)
    case 5: return "60 FPS, battles at 30";
    default: return "60 FPS";
    }
}

std::string fps_detail(int mode) {   // :2481-2490
    switch (mode) {
    case 0: return "As shipped";
    case 1: return "As shipped, smoother pacing";
    case 2: return "Battles at 30, the rest as shipped";
    case 4: return "Field at 120; world map and battles at 60";
    case 5: return "Everything at 60 but battles, for devices that slow down in battle";
    default: return "Everything at 60";
    }
}

// boosterSpeed10 (:3600) and boosterSpeed (:3594): speed10 when it is one of the four, else the older "speed" int or
// "turbo" switch times ten. NX has no first-run import (design 6.3a), so a launcher.json holds those only if written by hand.
int speed10(const LauncherSettings &s) {
    const int t = s.get_int("speed10");
    if (t == 10 || t == 15 || t == 20 || t == 30) return t;
    const int speed = s.has("speed") ? s.get_int("speed") : (s.get_bool("turbo") ? 2 : 1);
    return speed * 10;
}

std::string speed_text(int tenths) {   // speedText
    return tenths % 10 == 0 ? std::to_string(tenths / 10) : std::to_string(tenths / 10) + "." + std::to_string(tenths % 10);
}

bool turbo(const LauncherSettings &s) { return speed10(s) / 10 > 1; }   // boosterSpeed() > 1 (play(): :3455)

bool crt_curvature(const LauncherSettings &s) {   // :3505-3509
    if (s.has("crt_curvature")) return s.get_bool("crt_curvature");
    const int st = s.get_int("crt_style");
    return st == 1 || st == 3;
}

bool crt_vignette(const LauncherSettings &s) {   // :3512-3515
    if (s.has("crt_vignette")) return s.get_bool("crt_vignette");
    return s.get_int("crt_style") == 0;
}

int aspect(const LauncherSettings &s) {   // M4b-R10; play(): aspect == 3 ? 2 : aspect (:3455)
    const int a = s.get_int("aspect");
    return a == 3 ? 2 : a;
}

// play() (:3415-3466), the background part, in its order. Departures: (1) the cache refresh runs first, before every write
// (the plan's order for Task 14: the refresh reads only the mods' files and the settings, so no write depends on it); (2)
// what the Java leaves to GameActivity or to the per-device code is written here too, last: config/env.txt (M4b-R11) and
// config/buttons.txt (M4b-R12); (3) the frame rate is the setting itself: playFps's 120 FPS check is Android's screen
// question, and Switch 2 can show 120 (M4b-R13, FF7NX_120HZ=0 in env.txt is the engine's off switch); (4) four of the
// Java's steps are not here, each done elsewhere on NX (final review M6): install.installRuntime() (FFNx's runtime files
// into game/, 7thHeaven.var into mods/): the builder stages both onto the card (builder/ff7nx/stage.py);
// install.fixFontWidths() (window.bin's m/w widths rewritten): the engine fixes the width table in memory at boot
// (src/host/ff7_font_width.h, FF7_FONT_WIDTH_FIX), so window.bin is never written; prefs "modcache_used" (set so the cache
// is cleared after the game, :2457): NX clears it at the next launcher start instead (M4b-R21,
// CacheRefresh::clear_on_start_if_set), with no flag; install.writeCompanion("off") (companion.txt): Android's second
// screen, which the Switch has none of (design §3). The Steam, cloud-save, FrameGen, slang-preset and renderer steps are
// left out by design §3 and M6 (no row for them; FFNx.toml keeps Steam achievements off, M4b-R9).
bool quick_launch_now(const LauncherSettings &s, bool cold_start, bool last_run_unclean) {
    return s.get_bool("quick_launch") && cold_start && !last_run_unclean;
}

bool write_engine_files(const Paths &p, LauncherSettings &s, ModLibrary &lib, const std::string &quickboot_override,
                        const std::string &kit_version, std::string *err, Console c) {
    step("load");
    lib.load();
    GameInstall install(p);
    install.game_language = s.get_int("game_language");
    lib.language = "en";
    for (const Language &l : kLanguages)
        if (l.code == install.game_language && install.has_language(l.code)) lib.language = l.dir;
    step("refresh");
    CacheRefresh::refresh(p, s, lib, kit_version);   // #106
    step("profile");
    if (!lib.save(err)) return false;
    clamp_to_console(s, c);   // before fps is read: FFNx.toml and env.txt get the clamped value (ui::start is what saves it to launcher.json)
    const int fps = s.get_int("fps");
    install.renderer_backend = console_traits(c).renderer_backend;
    install.crt_filter = s.get_bool("crt_filter");
    install.crt_style = s.get_int("crt_style");
    install.sharpen = s.get_int("sharpen");   // :3668 (upstream c8202c6, #132)
    install.crt_curvature = crt_curvature(s);
    install.crt_vignette = crt_vignette(s);
    install.analog_controls = s.get_bool("analog_controls");
    install.resolution_scale = s.get_int("resolution");
    install.ffnx_options = s.ffnx_chosen();
    install.ffnx_extra = s.ffnx_extra();
    step("ffnx_toml");
    if (!install.write_ffnx_toml(fps == 5 ? 3 : fps, turbo(s), aspect(s), s.get_bool("show_fps"), lib.mods, console_traits(c).scale_cap, err))
        return false;
    step("modcache");
    if (!install.write_mod_cache_limit(s.get_int("modcache_limit_mb"), err)) return false;   // #75
    step("quickboot");
    if (!install.write_quickboot(!quickboot_override.empty() ? quickboot_override : s.get_string("quickboot"), err))
        return false;
    step("boosters");
    Boosters b;
    b.speed = speed_text(speed10(s));
    b.speed_steps = s.get_int("speed_steps");
    b.no_encounters = s.get_bool("no_encounters");
    b.battle_plus = s.get_bool("battle_plus");
    b.frameskip = s.get_bool("frameskip");   // NX (M4b-R8): the Java's perf != 2
    b.save_anywhere = s.get_bool("save_anywhere");
    b.gil = s.get_int("gil");
    b.exp = s.get_int("exp");
    b.ap = s.get_int("ap");
    b.autofire = s.get_bool("autofire");
    b.rumble = s.get_int("rumble");
    b.always_run = s.get_bool("always_run");
    b.catch_up = s.get_bool("catch_up");   // :3690 (upstream c8202c6, #124)
    if (!install.write_boosters(b, err)) return false;
    step("env");
    if (!write_launcher_env(p, fps, s.get_string("pad_layout") == "xbox", s.get_bool("debug_mode"), err)) return false;
    step("buttons");
    if (!write_button_map(p, s.get_string("button_map"), err)) return false;
    log("launcher: Play: engine files written (fps %d, speed %s, language %s, %d mod(s) on, quickboot '%s')", fps,
        b.speed.c_str(), lib.language.c_str(), lib.enabled_count(),
        (!quickboot_override.empty() ? quickboot_override : s.get_string("quickboot")).c_str());
    return true;
}

DownloadQueue &resume_after_refusal(const std::function<DownloadQueue &()> &make, bool online) {   // L7
    withdraw_shutdown();
    DownloadQueue &q = make();
    if (!online) q.hold_offline();
    q.restore();
    if (online)
        log("launcher: Play refused by the fail-safe: the downloads carry on (%zu restored%s)", q.snapshot().size(),
            q.paused() ? ", paused" : "");
    else
        log("launcher: Play refused by the fail-safe: the network stays closed; %zu download(s) wait for the next start",
            q.snapshot().size());
    return q;
}

}  // namespace ff7l::Play
