// play.cpp: see play.hpp. The Java's line numbers are LauncherActivity.java's (upstream 5e7234a) unless named.
#include "play.hpp"

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdlib>
#include <mutex>

#include "cache_refresh.hpp"
#include "cancel.hpp"
#include "download_queue.hpp"
#include "env_file.hpp"
#include "fsutil.hpp"
#include "game_install.hpp"
#include "log.hpp"
#include "mod_info.hpp"

namespace ff7l::Play {

namespace {
void (*g_trace)(const char *) = nullptr;   // tests only (set_trace_for_tests); a plain pointer, no destructor
void step(const char *name) {
    if (g_trace) g_trace(name);
}
}  // namespace

void set_trace_for_tests(void (*trace)(const char *)) { g_trace = trace; }

int prepare_mb(const LauncherSettings &s, Console c) {
    const int v = s.get_int("modcache_prepare_mb");
    return v < 0 ? console_traits(c).prepare_mb_default : v;
}

unsigned long long prepare_budget_bytes(int mb) {
    if (mb <= 0) return 0;
    if (mb == kPrepareEverythingMb) return ULLONG_MAX;   // more than any set of archives: the cache limit's cap still applies
    return (unsigned long long)mb << 20;
}

namespace {
std::string thousands(unsigned long long n) {   // 1840 -> "1,840"
    const std::string d = std::to_string(n);
    std::string o;
    for (size_t i = 0; i < d.size(); i++) {
        if (i && (d.size() - i) % 3 == 0) o += ',';
        o += d[i];
    }
    return o;
}
}  // namespace

std::string prepare_text(const ff7_mods_prepare_progress &p, int left_min) {
    if (p.phase == FF7_MODS_PREPARE_REMOVING)   // a stale cache folder emptied inside Prepare (as the refresh's line)
        return p.mod && *p.mod ? "Removing old files of " + std::string(p.mod) + "\xE2\x80\xA6" : "Removing old files\xE2\x80\xA6";
    if (p.phase == FF7_MODS_PREPARE_OLD_COPIES)
        return p.files_total ? "Removing old mod files: " + thousands(p.files_done) + " of " + thousands(p.files_total)
                             : "Looking for old mod files\xE2\x80\xA6";
    if (p.phase != FF7_MODS_PREPARE_UNPACKING) {
        if (p.mods_total == 0) return "Preparing mods\xE2\x80\xA6";
        return "Checking mods: " + std::to_string(p.mods_done) + " of " + std::to_string(p.mods_total);
    }
    char gb[64];
    std::snprintf(gb, sizeof gb, " (%.1f of %.1f GB)", (double)p.extract_done / 1073741824.0, (double)p.extract_total / 1073741824.0);
    const std::string t = "Unpacking mods: " + thousands(p.extract_files_done) + " of " + thousands(p.extract_files) +
                          (p.extract_files == 1 ? " file" : " files") + gb;
    if (left_min < 0) return t;
    if (left_min == 0) return t + ", less than a minute left";
    return t + ", about " + std::to_string(left_min) + " min left";
}

const char *prepare_hint(int phase) {
    return phase == FF7_MODS_PREPARE_OLD_COPIES
               ? "This is needed only once after the update. Press B to skip: the rest goes the next time you play."
               : "This happens once, and again only when you change mods. Press B to skip: the game then unpacks the rest when it "
                 "first needs them.";
}

void PrepareTimeLeft::add(double now_s, const ff7_mods_prepare_progress &p) {
    if (p.phase != FF7_MODS_PREPARE_UNPACKING) return;   // the load and the plan: not unpacking
    total_ = p.extract_total + p.extract_files * kWorkPerFile;
    const double dt = window_.empty() ? 0 : now_s - window_.back().t;
    window_.push_back({now_s, p.extract_done + p.extract_files_done * kWorkPerFile});
    // the window's start: the last report at or before now - 60 s (the reports before it go)
    while (window_.size() >= 2 && window_[1].t <= now_s - kTimeLeftWindowS) window_.erase(window_.begin());
    if (window_.back().work >= total_) {
        left_ = total_ ? 0 : -1;
    } else if (window_.back().t - window_.front().t < kTimeLeftAfterS) {   // too short to measure: the clock only
        if (left_ >= 0) left_ = std::max(0.0, left_ - dt);
    } else if (window_.back().work <= window_.front().work) {   // no work in the window: no figure, and measured anew
        left_ = -1;
        window_.erase(window_.begin(), window_.end() - 1);
    } else if ((double)window_.back().work * 100.0 >= (double)total_) {   // from 1% on
        const Sample &first = window_.front(), &last = window_.back();
        const double now = (double)(total_ - last.work) / ((double)(last.work - first.work) / (last.t - first.t));
        const double was = left_ < 0 ? now : std::max(0.0, left_ - dt);   // the first figure as measured
        left_ = was + (now - was) * (1 - std::exp(-dt / kTimeLeftSmoothS));
    }
    show();
}

void PrepareTimeLeft::show() {
    const double min = left_ / 60;
    if (left_ < 0) { shown_ = -1; return; }
    const int n = min < 1 ? 0 : min < 20 ? (int)(min + 0.5) : 5 * (int)(min / 5 + 0.5);
    // up only from a whole step and 15% above the number shown ("less than a minute": from 1.5 minutes)
    const double up = shown_ <= 0 ? 1.5 : shown_ + std::max(shown_ < 20 ? 1.0 : 5.0, shown_ * 0.15);
    if (shown_ < 0 || n < shown_ || min >= up) shown_ = n;
}

namespace {
// FFNx's crt_filter and sharpen as its cfg.cpp reads them from game/FFNx.toml (value_or(false), value_or(0), a sharpen
// outside 0..10 read as 0): its renderer keeps the post shaders ours while either is on (renderer.cpp, #132), so Prepare
// plans as the game will serve (ff7_mods_keep_post_shaders). Top-level keys only (FFNx.toml is flat; a table ends it).
bool ffnx_keeps_post_shaders(const std::string &toml) {
    bool crt = false;
    long sharpen = 0;
    size_t at = 0;
    while (at < toml.size()) {
        size_t end = toml.find_first_of("\r\n", at);
        if (end == std::string::npos) end = toml.size();
        std::string line = toml.substr(at, end - at);
        at = end + 1;
        const size_t b = line.find_first_not_of(" \t");
        if (b == std::string::npos || line[b] == '#') continue;
        if (line[b] == '[') break;
        const size_t eq = line.find('=', b);
        if (eq == std::string::npos) continue;
        std::string key = line.substr(b, eq - b);
        key.erase(key.find_last_not_of(" \t") + 1);
        std::string val = line.substr(eq + 1);
        if (const size_t hash = val.find('#'); hash != std::string::npos) val.erase(hash);
        const size_t vb = val.find_first_not_of(" \t");
        val = vb == std::string::npos ? std::string() : val.substr(vb);
        val.erase(val.find_last_not_of(" \t") + 1);
        if (key == "crt_filter") {
            crt = val == "true";
        } else if (key == "sharpen") {
            int v = 0;
            sharpen = jparse_int(val, &v) ? v : 0;
        }
    }
    if (sharpen < 0 || sharpen > 10) sharpen = 0;
    return crt || sharpen > 0;
}

// ff7_mods_prepare's hooks (its ctx): called with the mods' lock held, one thread at a time (the job's thread or one of
// Prepare's workers, mods.h)
struct PrepareCtx {
    const std::function<void(const ff7_mods_prepare_progress &)> *progress;
    const std::atomic<bool> *cancel;
    bool exit = false;   // stopped for the exit's request (shutdown_requested), not for Skip
};
int prepare_cancelled(void *c) {
    auto *x = static_cast<PrepareCtx *>(c);
    if (x->cancel && x->cancel->load()) return 1;
    if (shutdown_requested()) {   // the exit path: the pool is joined at borealis' exit, so the run must end soon
        x->exit = true;
        return 1;
    }
    return 0;
}
int prepare_exiting(void *) { return shutdown_requested(); }   // what alone stops an emptying that must not be cut short
void prepare_progress_cb(const ff7_mods_prepare_progress *p, void *c) {
    auto *x = static_cast<PrepareCtx *>(c);
    if (*x->progress) (*x->progress)(*p);
}

// FF7_MODS_DIRECT as the game will have it. env.txt is read once at each start, the launcher's and the game's: a line changed
// while the launcher is open would hold for the game alone, and Prepare and the delete below would work against it.
void follow_mods_direct(const Paths &p) {
    static const char kKey[] = "FF7_MODS_DIRECT";
    std::string v;
    bool ok = false;
    const bool set = env_file_value(p.config("env.txt"), kKey, &v, &ok);
    const char *now = std::getenv(kKey);
    if (!ok || (set ? now && v == now : !now)) return;
    log("launcher: Play: %s is %s in env.txt now (was %s)", kKey, set ? v.c_str() : "not set", now ? now : "not set");
    if (set) ::setenv(kKey, v.c_str(), 1);
    else ::unsetenv(kKey);
}

// The copies no open uses any more (CacheRefresh::remove_unused_copies), reported as the phase OLD_COPIES. The mods are
// loaded and overlay_mutex is held.
void remove_old_copies(const Paths &p, const ModLibrary &lib, const std::function<void(const ff7_mods_prepare_progress &)> &progress,
                       const std::atomic<bool> *cancel) {
    CacheRefresh::remove_unused_copies(p, lib, [&](unsigned long long done, unsigned long long total) {
        ff7_mods_prepare_progress q{};
        q.phase = FF7_MODS_PREPARE_OLD_COPIES;
        q.files_done = (unsigned)done;
        q.files_total = (unsigned)total;
        if (progress) progress(q);
    }, [cancel] { return cancel && cancel->load(); });
}

// Play's step "prepare" (write_engine_files, play.hpp), and after it the old copies. Never fails Play: each way it ends is one line.
void prepare_mods(const Paths &p, const LauncherSettings &s, const ModLibrary &lib, Console c,
                  const std::function<void(const ff7_mods_prepare_progress &)> &progress, const std::atomic<bool> *cancel) {
    const int mb = prepare_mb(s, c);
    const std::string profile = p.mods() + "/profile.xml", cache = p.modcache();
    auto skipped = [cancel] { return (cancel && cancel->load()) || shutdown_requested(); };
    follow_mods_direct(p);
    if (mb <= 0) {
        log("launcher: Play: mods not prepared (setting off)");
        if (lib.enabled_count() == 0 || s.get_bool("modcache_clear_on_close") || skipped() || !ff7_mods_direct() ||
            !CacheRefresh::may_have_unused_copies(p, lib))
            return;
        if (progress) {   // before the load, which can take long: B works from here on
            ff7_mods_prepare_progress q{};
            q.phase = FF7_MODS_PREPARE_OLD_COPIES;
            progress(q);
        }
        if (skipped()) return;
        std::lock_guard<std::mutex> lk(overlay_mutex());   // as below; the mods are loaded for the old copies alone
        ModsCacheSyncScope sync(cancel);
        if (ff7_mods_load(profile.c_str(), cache.c_str()) == 0 && !skipped()) remove_old_copies(p, lib, progress, cancel);
        ff7_mods_load(nullptr, nullptr);
        return;
    }
    if (lib.enabled_count() == 0) {
        log("launcher: Play: mods not prepared (no mod is on)");
        return;
    }
    if (s.get_bool("modcache_clear_on_close")) {   // what it unpacked would be deleted at the launcher's next start
        log("launcher: Play: mods not prepared (the mod cache is cleared when the game closes)");
        return;
    }
    if (progress) progress(ff7_mods_prepare_progress{});   // begun: the load (and its cache work) comes first
    if (skipped()) {   // B during the refresh's deletes: the mods are not even read
        log("launcher: Play: mods prepare cancelled (%s): the game unpacks the rest when it first needs them (none looked at)",
            shutdown_requested() ? "exit requested" : "Skip");
        return;
    }
    bool have_toml = false;
    const std::string toml = read_file(p.game() + "/FFNx.toml", &have_toml);   // written by the ffnx_toml step
    const bool keep_post = have_toml && ffnx_keeps_post_shaders(toml);
    log("launcher: Play: preparing the mods' files (%d mod(s) on, budget %s%s, FFNx's post shaders %s)", lib.enabled_count(),
        mb == kPrepareEverythingMb ? "everything" : std::to_string(mb).c_str(), mb == kPrepareEverythingMb ? "" : " MB",
        keep_post ? "kept" : "from the mods");
    PrepareCtx ctx{&progress, cancel};
    ff7_mods_prepare_opts o{};
    o.budget_bytes = prepare_budget_bytes(mb);
    o.cancelled = prepare_cancelled;
    o.exiting = prepare_exiting;
    o.progress = prepare_progress_cb;
    o.ctx = &ctx;
    ff7_mods_prepare_result r{};
    int loaded, rc = -1;
    {
        // The overlay is one global set: the conflict check and the menu sounds' mod_files load it too, under this mutex
        // (on the pool, never on the UI thread). Held from the load to the unload, so no other load comes between
        // (ff7_mods_prepare would refuse another cache with -1).
        std::lock_guard<std::mutex> lk(overlay_mutex());
        // the load's prune and the size limit's scan and eviction on this thread: none outlives Play into the game
        ModsCacheSyncScope sync(cancel);
        loaded = ff7_mods_load(profile.c_str(), cache.c_str());
        if (loaded == 0) {
            ff7_mods_keep_post_shaders(keep_post ? 1 : 0);   // as FFNx's renderer will set it in the game
            rc = ff7_mods_prepare(&o, &r);
            ff7_mods_keep_post_shaders(0);   // the default, until the game's renderer says
            if (!skipped()) remove_old_copies(p, lib, progress, cancel);
        }
        ff7_mods_load(nullptr, nullptr);   // unloaded: the archives closed and the memory given back before the game
    }
    if (loaded != 0) {
        log("launcher: Play: mods not prepared (%s could not be read: see launcher.log's [mods] lines)", profile.c_str());
        return;
    }
    if (rc != 0) {
        log("launcher: Play: mods not prepared (ff7_mods_prepare refused: see launcher.log's [mods] prepare line)");
        return;
    }
    const unsigned there = r.present + r.extracted;
    const double mbx = (double)r.bytes_extracted / 1048576.0;
    if (r.cancelled) {
        log("launcher: Play: mods prepare cancelled (%s): the game unpacks the rest when it first needs them (%u of %u files "
            "there, %u extracted now, %.1f MB, %lld ms)", ctx.exit ? "exit requested" : "Skip", there, r.planned, r.extracted,
            mbx, r.ms);
    } else if (r.space_stop) {
        log("launcher: Play: mods prepare stopped: the SD card is nearly full (1 GB is kept free); the game unpacks the rest "
            "when it first needs them (%u of %u files there, %u extracted now, %.1f MB, %lld ms)", there, r.planned,
            r.extracted, mbx, r.ms);
    } else {
        const std::string in_place = r.in_place ? std::to_string(r.in_place) + " read from the mods' archives, " : "";
        log("launcher: Play: mods prepared: %u of %u files there (%u extracted now, %.1f MB), %u over the budget, %u left to "
            "first use, %s%lld ms%s", there, r.planned, r.extracted, mbx, r.over_budget, r.too_big, in_place.c_str(), r.ms,
            r.failed ? " (some could not be written: see launcher.log's [mods] lines; the game unpacks them at first use)" : "");
    }
}
}  // namespace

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
void hotkeys(const LauncherSettings &s, unsigned short button[FF7_HK_N], bool say) {
    std::string text[FF7_HK_N];
    const char *t[FF7_HK_N];
    unsigned char why[FF7_HK_N];
    for (int a = 0; a < FF7_HK_N; a++) {
        text[a] = s.get_text(ff7_hk_key(a));
        t[a] = text[a].c_str();
    }
    ff7_hk_resolve(t, button, why);
    for (int a = 0; say && a < FF7_HK_N; a++)
        if (why[a])
            log("launcher: setting %s = '%s' %s: off", ff7_hk_key(a), t[a],
                why[a] == FF7_HK_TAKEN ? "has the button of a hotkey before it in the list" : "not understood");
}

bool quick_launch_now(const LauncherSettings &s, bool cold_start, bool last_run_unclean) {
    return s.get_bool("quick_launch") && cold_start && !last_run_unclean;
}

bool write_engine_files(const Paths &p, LauncherSettings &s, ModLibrary &lib, const std::string &quickboot_override,
                        const std::string &kit_version, std::string *err, Console c,
                        const std::function<void(const ff7_mods_prepare_progress &)> &prepare_progress,
                        const std::atomic<bool> *cancel, const std::function<void(const std::string &)> &status) {
    step("load");
    lib.load();
    GameInstall install(p);
    install.game_language = s.get_int("game_language");
    lib.language = "en";
    for (const Language &l : kLanguages)
        if (l.code == install.game_language && install.has_language(l.code)) lib.language = l.dir;
    step("refresh");
    // #106 (S1c Task 15: its slow steps in the dialog); B (cancel) and the exit stop its deletes: the next Play goes on
    CacheRefresh::refresh(p, s, lib, kit_version, status, [cancel] { return cancel && cancel->load(); });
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
    install.shadow_choice_to_ffnx = console_traits(c).small_shadows;
    install.automatic_to_ffnx = console_traits(c).tells_automatic;
    install.ffnx_extra = s.ffnx_extra();
    step("ffnx_toml");
    if (!install.write_ffnx_toml(fps == 5 ? 3 : fps, turbo(s), aspect(s), s.get_bool("show_fps"), lib.mods, console_traits(c).scale_cap, err))
        return false;
    step("modcache");
    if (!install.write_mod_cache_limit(s.get_int("modcache_limit_mb"), err)) return false;   // #75
    step("prepare");   // S1c Task 7: after modcache.txt (the load reads the size limit) and FFNx.toml (the post shaders)
    prepare_mods(p, s, lib, c, prepare_progress, cancel);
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
    hotkeys(s, b.hotkeys, true);   // upstream 2.0.57 (#149)
    b.hotkey_notes = s.get_bool("hotkey_notes");
    if (const std::string v = s.get_json("hotkey_notes"); !v.empty() && v != "true" && v != "false")
        log("launcher: setting hotkey_notes = '%s' not understood (true or false): on", v.c_str());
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
