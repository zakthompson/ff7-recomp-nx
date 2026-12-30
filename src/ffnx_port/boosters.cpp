// boosters.cpp - game boosters (docs/ROADMAP.md M8), as in the console re-releases: speed
// 1x / 2x / 3x, random battles off, battle enhancement (party HP and MP kept full, Limit gauge
// full), auto battle (battle_menu.cpp). Set from the bottom screen's deck (companion.cpp commands 1, 4, 5, 7) or, without the
// companion (the Switch, the Mac), the in-game quick menu (quickmenu.cpp, the same commands),
// FFNx's L3 shortcut mode (R1/L1 speed, Circle battles, Cross battle enhancement) and the
// launcher's defaults (files/boosters.txt, read once at the first frame). The top-screen icons are
// an Android view (GameActivity) fed by the companion snapshot; without the companion,
// quickmenu.cpp draws them through FFNx's overlay from the accessors at the end of this file.
//
// Speed and random battles are FFNx's own speed hack and battle mode (gamehacks.cpp). They are not
// in the game's memory, so save states and the game's save files leave them as they are.
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unistd.h>
#include "common.h"
#include "globals.h"
#include "gamehacks.h"
#include "renderer.h"
#include "log.h"
#include "ff7_paths.h"
#include "cfg.h"
#include "ff7.h"
#include "ff7_savestate.h"
#include "patch.h"
#include "ff7_perf.h"
#include "ff7_pace.h"   // and ff7_refresh.h
#include "ff7_shown.h"

extern "C" {
int ff7_booster_battle = 0;     // battle enhancement on
int ff7r_always_run = 0;        // field: moving runs, holding run walks (boosters.txt alwaysrun=on, GitHub #72;
                                // read by FFNx ff7/field/model.cpp, tools/ffnx_edit_android.py)
void ff7_platform_pad_autofire(int on);   // src/android: confirm held repeats (GitHub #33)
void ff7_rumble_set_level(int level);     // rumble.cpp: 0 off, 1 light, 2 strong
void ff7_rumble_frame(int mode);
int ff7_code_entry(uint32_t va);          // src/host/ff7_overrides.c: a lifted function
int ff7_interp_marked(uint32_t va);       // src/interp/x86_interp.h: one with a patch in it that no lifted code has
int ff7_hotkeys_setting(const char *key, const char *value);   // quickmenu.cpp
}

namespace {

bool g_inited;
bool g_frameskip = true;   // sped up: draw only the frames 1x would (boosters.txt frameskip=on|off)
bool g_catchup = true;     // normal speed: skip frames to keep it (boosters.txt catchup=on|off, #124)
int g_gil_mult = 1;        // gil won in battle times this (boosters.txt gil=N, Settings > Game boosters)
bool g_autofire;           // in battles, holding confirm repeats it (boosters.txt autofire=on, Settings > Controller)
double g_skip_acc;

// More gil, EXP and AP from battles (GitHub #32; boosters.txt gil=N, exp=N, ap=N). At the end
// of a won battle the game (0x4314C5-0x431663) adds up the defeated enemies' EXP, AP and gil
// (0x99E2C0, 0x99E2C4, 0x99E2C8) and applies the gil materia, then calls 0x6CC173 (clears a
// byte) and pays the EXP and AP out to the party and its materia; the results screen then
// counts the gil total into the party's gil (0x6C6DE0; confirm pays the rest at once). The
// call is hooked: the totals are multiplied just before they are paid out, so the results
// screen shows the boosted amounts and levels and materia growth happen as the game does them.
int g_exp_mult = 1, g_ap_mult = 1;

// The three hooks below stand at a call of the game when a setting asks for it and no mod changed the call. A save state names every
// host function its run made, and is refused where one of them was never made (shim_ids.cpp): so their guest addresses are made at
// every start, hooked or not. The game's memory holds none of them (the call sites are the host's), and a state loads the same.
// Not where a mod sends the call to code of its own: that lies in the exe's data section as a rule, which a state brings along.
// A state from before the mod would put its zeros over that code, and the next battle, or movie, would run them. There the function
// is not made, and such a state is refused. A call that a mod took out leads nowhere: nothing is lost.
uint32_t call_target(uint32_t site) {
    const uint8_t *p = gva_ptr<const uint8_t>(site);
    int32_t rel; std::memcpy(&rel, p + 1, 4);
    return p[0] == 0xE8 ? site + 5 + (uint32_t)rel : 0;
}
template <class F> void hook_for_states(uint32_t site, uint32_t callee, F *hook) {
    const uint32_t to = call_target(site);
    // taken out for certain: five nops. Not what only holds no E8 or E9: `mov eax, code; call eax` leads to the mod's code too
    const uint8_t *p = gva_ptr<const uint8_t>(site);
    static const uint8_t nops[5] = { 0x90, 0x90, 0x90, 0x90, 0x90 };
    if (!std::memcmp(p, nops, sizeof nops) || to == callee || (ff7_code_entry(to) && !ff7_interp_marked(to))) { ffnx_recomp::guest_va_of(hook); return; }
    if (p[0] == 0xE8 || p[0] == 0xE9)
        std::fprintf(stderr, "[savestate] a mod sends the call at 0x%08X to code of its own: a state from before the mod is refused, as it would take that code away\n", site);
    else
        std::fprintf(stderr, "[savestate] a mod changed the call at 0x%08X (0x%02X there now): a state from before the mod is refused, as it could take code of the mod away\n", site, p[0]);
}
constexpr uint32_t k_spoils_call = 0x431688, k_spoils_callee = 0x6CC173;
constexpr uint32_t k_total_exp = 0x99E2C0, k_total_ap = 0x99E2C4, k_total_gil = 0x99E2C8;

uint32_t scaled(uint32_t v, int mult, uint32_t cap) {
    const uint64_t r = (uint64_t)v * (uint64_t)mult;
    return r > cap ? cap : (uint32_t)r;
}

void spoils_hook() {
    uint32_t &exp = *gva_ptr<uint32_t>(k_total_exp);
    uint32_t &ap = *gva_ptr<uint32_t>(k_total_ap);
    uint32_t &gil = *gva_ptr<uint32_t>(k_total_gil);
    const uint32_t e0 = exp, a0 = ap, g0 = gil;
    // caps: a character's EXP stops at 9,999,999 and a materia's AP at 16,777,215 anyway; the
    // results screen adds the gil without a cap, so the party's stops at the game's 999,999,999
    exp = scaled(exp, g_exp_mult, 9999999u);
    ap = scaled(ap, g_ap_mult, 16777215u);
    const uint32_t have = ff7_externals.savemap ? ff7_externals.savemap->gil : 0;
    gil = scaled(gil, g_gil_mult, have < 999999999u ? 999999999u - have : 0);
    std::fprintf(stderr, "[boosters] battle EXP %u x%d = %u, AP %u x%d = %u, gil %u x%d = %u\n",
                 e0, g_exp_mult, exp, a0, g_ap_mult, ap, g0, g_gil_mult, gil);
    const gfn<void()> callee(k_spoils_callee);
    callee();   // what the call did
}

// A battle's clock held for good (GitHub #108). Scripts hold the ATB while something plays: animation
// opcode 0xBF and camera opcode 0xD7 write a byte (0xBFCDF0), and 0x4254E8 turns it into bit 0 of
// 0xBF2E08, which stops the battle's clock (0x4372B0). The script clears it when it is done: the
// long flight at the start of the final battle (camera script 88) sets 0x58 and clears it some 15 seconds
// later. A soft reset or Quit to title in between leaves the byte and the bit set, the battle's
// set-up never clears them, and in every later battle nobody's ATB moves until the app is closed.
// The set-up's call to 0x42A72D (which zeroes the battle's other state) is hooked to clear them too.
// Where a mod changed that call, the mod's stays, and the clock is let go outside battles instead: once
// a frame in the field, on the world map and at the title, through one of which every new battle comes.
constexpr uint32_t k_setup_call = 0x429B90, k_setup_callee = 0x42A72D;
constexpr uint32_t k_hold_byte = 0xBFCDF0, k_hold_flags = 0xBF2E08;
bool g_setup_hooked;

void release_held_clock() {
    volatile uint8_t &hold = *gva_ptr<volatile uint8_t>(k_hold_byte);
    volatile uint16_t &flags = *gva_ptr<volatile uint16_t>(k_hold_flags);
    if (!hold && !(flags & 1)) return;
    std::fprintf(stderr, "[battle] the last battle was left while a script held the clock (0x%02X): released\n", hold);
    hold = 0;
    flags = static_cast<uint16_t>(flags & ~1u);
}

void battle_setup_hook() {
    release_held_clock();
    const gfn<void()> callee(k_setup_callee);
    callee();   // what the call did
}

void install_battle_setup_hook() {
    g_setup_hooked = call_target(k_setup_call) == k_setup_callee;
    if (g_setup_hooked) replace_call(k_setup_call, &battle_setup_hook);
    else std::fprintf(stderr, "[battle] set-up code changed (a mod?): a held clock is released outside battles instead\n");
    if (!g_setup_hooked) hook_for_states(k_setup_call, k_setup_callee, &battle_setup_hook);
}

// Movies the field scripts ask for by number (GitHub #163): 0-0x13 are the same on every disc, 0x14 and up are
// looked up in the current disc's own list (savemap +0xEA4; 34, 41 and 10 movies), with no check. A save whose
// disc is ahead of its story (seen: disc 3 at the rocket's launch in Cid's flashback, story moment 538; the PC
// game crashes on it too) reads past the end of disc 3's list, or plays another disc's movie. The call that
// opens a field movie (0x40B308 -> 0x40ADB0(0, movie)) puts the disc right first, from the story moment
// (savemap +0xBA4). The discs change at about 674-677 and 1620; near the changes the disc is only touched
// when the movie isn't on it at all. The save written next has the right disc.
constexpr uint32_t k_movie_call = 0x40B308, k_movie_callee = 0x40ADB0;
constexpr uint32_t k_disc = 0xDC0BDC, k_moment = 0xDC08DC, k_field = 0xCC15D0;

int movie_disc(int disc, int moment, int movie) {
    static const int last[4] = { 0, 0x35, 0x3C, 0x1D };
    if (movie < 0x14 || movie > 0x3C) return disc;   // on every disc, or on none
    const auto has = [movie](int d) { return d >= 1 && d <= 3 && movie <= last[d]; };
    const int story = moment < 664 ? 1 : moment >= 700 && moment < 1600 ? 2 : moment >= 1999 ? 3 : 0;
    if (story && has(story)) return story;
    if (has(disc)) return disc;
    const int near_ = moment < 700 ? 1 : 2;          // beside a change of discs
    return has(near_) ? near_ : 2;                   // disc 2's list is the longest
}

int field_movie_hook(int a, int movie) {
    volatile uint8_t &disc = *gva_ptr<volatile uint8_t>(k_disc);
    const int moment = *gva_ptr<const uint16_t>(k_moment);
    const int field = *gva_ptr<const uint16_t>(k_field);
    const int right = movie_disc(disc, moment, movie);
    // blackbg3 and blackbg7 are the developers' rooms: they choose a disc themselves, whatever the story
    if (right != disc && field != 95 && field != 99) {
        std::fprintf(stderr, "[movies] movie 0x%02X at story moment %d: the save says disc %d, set to disc %d\n", movie, moment, disc, right);
        disc = static_cast<uint8_t>(right);
    }
    const gfn<int(int, int)> callee(k_movie_callee);
    return callee(a, movie);
}

void install_field_movie_hook() {
    if (call_target(k_movie_call) == k_movie_callee) { replace_call(k_movie_call, &field_movie_hook); return; }
    std::fprintf(stderr, "[movies] movie code changed (a mod?): the save's disc is not checked\n");
    hook_for_states(k_movie_call, k_movie_callee, &field_movie_hook);
}

// The battle's party records (1.02 US): the 0x44-byte ones beside the ATB gauge, and the
// 0x440-byte character records (HP +0x10, Limit gauge +0x1B).
constexpr uint32_t k_atb = 0x9A8B14, k_atb_stride = 0x44;
constexpr uint32_t k_party_rec = 0xDBA498 + 0x10, k_party_rec_stride = 0x440;
// The battle's Limit values (0x34-byte records; +0 the value, +2 what the gauge rises to) and the
// party's Limit ready bits.
constexpr uint32_t k_limit = 0x9A8DC0, k_limit_stride = 0x34, k_limit_ready = 0x9A889E;

// What the speed button (bottom screen, L3+R1) steps through (FF8Recomp #18, all ports):
// 0 = 1x 2x 3x, 1 = 1x 1.5x 2x 3x, 2 = 1.5x on/off, 3 = 2x on/off, 4 = 3x on/off (#149).
// boosters.txt "speedsteps=N".
int g_speed_steps = 0;

// The notes of what a command did (FFNx's popup line); off while a hotkey runs one with "Hotkey notes" off (quickmenu.cpp).
bool g_notes = true;

// files/boosters.txt beside the game folder (as quickboot.txt): "speed=3" (or 1.5),
// "encounters=off", "battle=on", one per line. Written by the launcher at Play.
void read_defaults() {
    char path[600];
    if (ff7_paths_parent(path, sizeof path, "boosters.txt") != 0) return;
    FILE *f = fopen(path, "rb");   // the prelude maps fopen (a host path passes through)
    if (!f) return;
    char line[64];
    while (std::fgets(line, sizeof line, f)) {
        char key[32] = "", val[32] = "";
        const int n = std::sscanf(line, " %31[^= ] = %31s", key, val);
        if (n < 1 || ff7_hotkeys_setting(key, n == 2 ? val : "(nothing)")) continue;
        if (n != 2) continue;
        if (!std::strcmp(key, "speed")) {
            const double s = std::atof(val);
            if (s >= 1.0 && s <= 3.0) gamehacks.companionSetSpeed(s);
        } else if (!std::strcmp(key, "speedsteps")) {
            const int n = std::atoi(val);
            if (n >= 0 && n <= 4) g_speed_steps = n;
        } else if (!std::strcmp(key, "encounters")) {
            gamehacks.companionSetBattles(std::strcmp(val, "off") != 0);
        } else if (!std::strcmp(key, "battle")) {
            ff7_booster_battle = !std::strcmp(val, "on");
        } else if (!std::strcmp(key, "frameskip")) {
            g_frameskip = std::strcmp(val, "off") != 0;
        } else if (!std::strcmp(key, "catchup")) {
            g_catchup = std::strcmp(val, "off") != 0;   // Settings > Performance > Skip frames to keep normal speed
        } else if (!std::strcmp(key, "gil")) {
            const int g = std::atoi(val);
            if (g >= 1 && g <= 100) g_gil_mult = g;
        } else if (!std::strcmp(key, "exp")) {
            const int g = std::atoi(val);
            if (g >= 1 && g <= 100) g_exp_mult = g;
        } else if (!std::strcmp(key, "ap")) {
            const int g = std::atoi(val);
            if (g >= 1 && g <= 100) g_ap_mult = g;
        } else if (!std::strcmp(key, "autofire")) {
            g_autofire = !std::strcmp(val, "on");
        } else if (!std::strcmp(key, "alwaysrun")) {
            ff7r_always_run = !std::strcmp(val, "on");   // Settings > Controller > Always run (#72)
        } else if (!std::strcmp(key, "rumble")) {
            ff7_rumble_set_level(std::atoi(val));   // Settings > Controller > Rumble
        }
    }
    std::fclose(f);
    if (g_exp_mult > 1 || g_ap_mult > 1 || g_gil_mult > 1) {
        if (call_target(k_spoils_call) == k_spoils_callee) replace_call(k_spoils_call, &spoils_hook);
        else std::fprintf(stderr, "[boosters] battle spoils code changed (a mod?): gil/EXP/AP boosters off\n");
    }
    std::fprintf(stderr, "[boosters] defaults: speed %gx (button steps %d), random battles %s, battle enhancement %s, frame skipping %s, catch-up %s\n",
                 gamehacks.companionSpeedSet(), g_speed_steps, gamehacks.companionBattlesWanted() ? "on" : "off",
                 ff7_booster_battle ? "on" : "off", g_frameskip ? "on" : "off", g_catchup ? "on" : "off");
}

// The rate the game asks for at 1x in the current mode (FFNx's ff7_limit_fps).
double base_rate(int mode) {
    if (ff7_fps_limiter < FPS_LIMITER_60FPS) return mode == MODE_BATTLE ? 15.0 : 30.0;
    if (mode == MODE_BATTLE) return 15.0 * battle_frame_multiplier;
    return 30.0 * common_frame_multiplier;
}

}  // namespace

void GameHacks::companionSetSpeed(double speed) {
    speedhack_current_speed = speed;
    speedhack_enabled = speed != 1.0;
    if (g_notes) show_popup_msg(TEXTCOLOR_LIGHT_BLUE, "Speed: %gx", speed);
}

void GameHacks::companionSetBattles(bool on) {
    battle_wanted = on;
    if (g_notes) show_popup_msg(TEXTCOLOR_LIGHT_BLUE, "Random battles: %s", on ? "ON" : "OFF");
}

void ff7_boosters_toggle_battle() {
    ff7_booster_battle = !ff7_booster_battle;
    if (g_notes) show_popup_msg(TEXTCOLOR_LIGHT_BLUE, "Battle enhancement: %s", ff7_booster_battle ? "ON" : "OFF");
}

extern "C" int ff7_booster_auto;   // battle_menu.cpp: the party attacks by itself (GitHub #161)
extern "C" int ff7_bm_known();     // ... which it cannot where a mod moved the menu's variables (it logs that)

extern "C" void ff7_boosters_notes(int on) { g_notes = on != 0; }

extern "C" void ff7_boosters_command(int cmd) {
    switch (cmd) {
    case 1: {   // speed, by Settings > Game boosters > Speed button (g_speed_steps)
        const double now = gamehacks.companionSpeedSet();
        double next;
        switch (g_speed_steps) {
        case 1:  next = now < 0.9 ? 1.0 : now < 1.25 ? 1.5 : now < 1.75 ? 2.0 : now < 2.5 ? 3.0 : 1.0; break;   // 1 1.5 2 3
        case 2:  next = now > 1.01 ? 1.0 : 1.5; break;                                                     // 1.5 on/off
        case 3:  next = now > 1.01 ? 1.0 : 2.0; break;                                                     // 2 on/off
        case 4:  next = now > 1.01 ? 1.0 : 3.0; break;                                                     // 3 on/off (#149)
        default: next = now < 0.9 ? 1.0 : now < 1.5 ? 2.0 : now < 2.5 ? 3.0 : 1.0; break;                 // 1 2 3
        }
        gamehacks.companionSetSpeed(next);
        break;
    }
    case 4: gamehacks.companionSetBattles(!gamehacks.companionBattlesWanted()); break;
    case 5: ff7_boosters_toggle_battle(); break;
    case 6: {   // slow motion (#79): off -> 0.5x -> 0.25x -> off, for the minigames
        const double now = gamehacks.companionSpeedSet();
        const double next = now > 0.9 ? 0.5 : now > 0.4 ? 0.25 : 1.0;
        gamehacks.companionSetSpeed(next);
        if (g_notes) show_popup_msg(TEXTCOLOR_LIGHT_BLUE, next < 1.0 ? "Slow motion: %g%%" : "Slow motion: OFF", next * 100);
        break;
    }
    case 7:   // not stored: off at every start
        if (!ff7_booster_auto && !ff7_bm_known()) { show_popup_msg(TEXTCOLOR_LIGHT_BLUE, "Auto battle does not work with this battle menu"); break; }
        ff7_booster_auto = !ff7_booster_auto;
        if (g_notes) show_popup_msg(TEXTCOLOR_LIGHT_BLUE, "Auto battle: %s", ff7_booster_auto ? "ON" : "OFF");
        break;
    default: break;
    }
}

// After each frame (FFNx Renderer::show, ffnx_edit_android.py): is the next one skipped? Sped
// up, only the share 1 / speed of the frames is drawn and presented -- 2x shows every 2nd, 3x
// every 3rd -- so the GPU draws as many frames as at 1x. Never during a story movie: the speed is 1x there (nx-0049).
// `movie` below never says so: FFNx sets that flag only while it draws the movie's picture, and it is clear again at show.
namespace ffnx_recomp { void step_code(); }   // patch_recomp.cpp

// The rate FFNx's limiter (ff7_limit_fps) actually paces the current mode at, at 1x. Menus and the
// swirl run at 60 and the world map at 60 even in the 120 FPS mode, so base_rate() is not it there.
static double limiter_rate(int mode) {
    if (ff7_fps_limiter < FPS_LIMITER_60FPS) {
        switch (mode) {
        case MODE_BATTLE: return ff7_fps_limiter < FPS_LIMITER_30FPS ? 15.0 : 30.0;
        case MODE_SNOWBOARD: case MODE_COASTER: case MODE_CONDOR: case MODE_MENU: case MODE_MAIN_MENU: return 60.0;
        case MODE_CREDITS: return 39.0;
        default: return 30.0;
        }
    }
    extern int ff7r_world_frame_multiplier;   // FFNx common.cpp
    switch (mode) {
    case MODE_FIELD: return 30.0 * common_frame_multiplier;
    case MODE_WORLDMAP: return 30.0 * ff7r_world_frame_multiplier;
    case MODE_BATTLE: return 15.0 * battle_frame_multiplier;
    case MODE_SWIRL: case MODE_SNOWBOARD: case MODE_SUBMARINE: case MODE_COASTER: case MODE_CONDOR:
    case MODE_MENU: case MODE_MAIN_MENU: return 60.0;
    case MODE_CREDITS: return 39.0;
    default: return 30.0;
    }
}

// Catch-up at normal speed (GitHub #123, reworked for #124). The game advances one step per frame,
// so a device that cannot draw a heavy moment at the chosen rate plays it slowly -- spells, limits
// and summons at 60 FPS on an Adreno 610 at 2x resolution ran in slow motion while their sounds kept
// real time. FFNx's limiter waits a full frame period after every frame (it does not bank lost
// time), so a frame left undrawn still takes one period and lost time is never won back: the only
// gain is that an undrawn frame costs one period where a slow drawn one costs more. 2.0.22 summed
// "time behind" over all frames; with that limiter the sum could only grow, so after one hitch (or
// a mode paced slower than it assumed: menus and the world map in the 120 FPS mode) it skipped 3
// frames of 4 for good (#124: drops everywhere, under 30 after battles). Now only DRAWN frames are
// judged: when two in a row take over 1.25 periods, the next 1-3 frames (more the slower the last
// drawn one was) run undrawn, and the next drawn frame is judged again. A device that keeps up
// never skips; a lone hitch never skips.
// 2.0.26 (#124 follow-up): skipping then took pictures away without winning the speed back under
// a sustained load (full mods + Advanced lighting at 60: ~40 FPS, still slow, and choppier). Now
// the limiter banks lost time while catch-up is on (ffnx_catch_up_bank, FFNx ff7_limit_fps via
// ffnx_edit_android.py): the next deadline is one period after the last one, not after the end of
// the frame, so an undrawn frame runs straight through and the game really catches up. And the
// skipping follows what the limiter still owes (ffnx_catch_up_owed): while it owes more than one
// period two frames in a row, the next frame is not drawn (at most 3 in a row). A device that keeps
// up owes nothing and never skips. Host simulation (2 ms game step, 60 FPS): a 23 ms draw used to
// give 50 steps/s at 20 FPS, now 60 steps/s (full speed) at 38 FPS. Skipping only wins when
// drawing is what is slow: if over 2 s the undrawn frames themselves took 90% of a period or more
// (the game's own code is slow: a mod's code that runs interpreted, as in the opening credits with
// Finishing Touch -- on the Thor that skipped 157 of 214 frames), or the game still ran under half
// its speed, nothing is skipped for 30 s (host simulation: a CPU-bound 16 ms step keeps 50 of
// the 52.6 FPS it has without skipping; 10 s pauses kept 45). Banking needs the screen to show the limiter's rate (120 FPS on a 60 Hz
// screen is paced by vsync, so it would always "owe"): otherwise catch-up stays off.
static bool g_catch_up_active;   // catch-up on for the next frame (set per frame below)
static bool g_catch_up_bank_ok;  // ... and the screen can show the limiter's rate
static double g_owed;            // periods the limiter still owed after the last frame

static bool catch_up_skip() {
    using clk = std::chrono::steady_clock;
    static clk::time_point last;
    static int over = 0, consec = 0, skipped = 0, window_frames = 0;
    static clk::time_point window, eval_start, backoff_until;
    static double eval_ideal = 0;   // game time the frames in the 2 s window should have taken
    static int eval_skipped = 0, eval_undrawn_n = 0;
    static double eval_undrawn_dt = 0;   // time the undrawn frames in the window took
    static double window_ideal = 0;      // the same as eval_ideal, for the 10 s log line
    const clk::time_point now = clk::now();
    struct game_mode *m = getmode_cached();
    double hz = 60.0;
    {
        extern float ff7r_display_hz;   // src/android/ff7_android_main.cpp: Display.getRefreshRate, 0 = unknown
        if (ff7r_display_hz > 20.0f) hz = ff7r_display_hz;
    }
    const double rate = limiter_rate(m ? (int)m->driver_mode : -1);
    g_catch_up_bank_ok = rate <= hz + 0.5;
    const double period = 1.0 / rate;
    if (last.time_since_epoch().count() == 0) { last = window = eval_start = now; return false; }
    const double dt = std::chrono::duration<double>(now - last).count();
    last = now;
    if (dt > 0.25 || !g_catch_up_bank_ok) {   // a stall (loading), or no banking: start over
        over = consec = 0;
        eval_start = now; eval_ideal = 0; eval_skipped = 0; eval_undrawn_n = 0; eval_undrawn_dt = 0;
        return false;
    }
    eval_ideal += period;
    if (consec > 0) { eval_undrawn_n++; eval_undrawn_dt += dt; }   // the frame that just ended was not drawn
    const double eval_len = std::chrono::duration<double>(now - eval_start).count();
    if (eval_len >= 2.0) {
        const bool undrawn_slow = eval_undrawn_n >= 4 && eval_undrawn_dt / eval_undrawn_n >= 0.9 * period;
        if (eval_skipped > 0 && (undrawn_slow || eval_ideal / eval_len < 0.5) && now >= backoff_until) {
            backoff_until = now + std::chrono::seconds(30);
            std::fprintf(stderr, "[boosters] keeping speed: skipping did not win (%.0f%% speed, undrawn frames %.1f ms, period %.1f ms), paused 30 s\n",
                         100.0 * eval_ideal / eval_len, eval_undrawn_n ? 1000.0 * eval_undrawn_dt / eval_undrawn_n : 0.0, 1000.0 * period);
        }
        eval_start = now; eval_ideal = 0; eval_skipped = 0; eval_undrawn_n = 0; eval_undrawn_dt = 0;
    }
    const double owed = g_owed;
    g_owed = 0;   // read once: a frame the limiter returns early on (game over) owes nothing
    over = owed > 1.0 ? over + 1 : 0;
    const bool skip = over >= 2 && consec < 3 && now >= backoff_until;
    consec = skip ? consec + 1 : 0;
    if (skip) eval_skipped++;
    window_frames++;
    window_ideal += period;
    if (skip) skipped++;
    const double window_len = std::chrono::duration<double>(now - window).count();
    if (window_len >= 10.0) {
        if (skipped) std::fprintf(stderr, "[boosters] keeping speed: %d of %d frames not drawn in the last 10 s, game at %.0f%% speed\n",
                                  skipped, window_frames, 100.0 * window_ideal / window_len);
        skipped = window_frames = 0;
        window_ideal = 0;
        window = now;
    }
    return skip;
}

// #124 (2.0.27): a frame that is not drawn now also skips FFNx's CPU side of drawing (normals,
// vertex copies, uniforms: renderer.cpp / gl.cpp via ffnx_edit_android.py). FF7_UNDRAWN_FULL=1
// in files/env.txt turns that off again (A/B timing).
extern "C" bool ffnx_undrawn_lite() {
    static const bool lite = [] { const char *v = std::getenv("FF7_UNDRAWN_FULL"); return !(v && v[0] == '1'); }();
    return lite;
}

// How long frames take without the limiter's wait: from the end of the wait (ffnx_catch_up_owed)
// to the next show (below), drawn and undrawn apart. Logged every 10 s when frames were skipped, so
// a report shows whether undrawn frames are cheap enough for skipping to win time back.
static std::chrono::steady_clock::time_point g_wait_end;
static bool g_this_skipped;   // the frame now being shown was not drawn
static void frame_work_sample() {
    using clk = std::chrono::steady_clock;
    static double sum[2];
    static int n[2];
    static clk::time_point window;
    const clk::time_point now = clk::now();
    if (window.time_since_epoch().count() == 0) window = now;
    if (g_wait_end.time_since_epoch().count() != 0) {
        const double w = std::chrono::duration<double>(now - g_wait_end).count();
        if (w >= 0 && w < 0.25) { sum[g_this_skipped] += w; n[g_this_skipped]++; }
        g_wait_end = {};
    }
    if (std::chrono::duration<double>(now - window).count() >= 10.0) {
        if (n[1]) std::fprintf(stderr, "[boosters] frame work (no waits): drawn %.1f ms x%d, not drawn %.1f ms x%d%s\n",
                               n[0] ? 1000.0 * sum[0] / n[0] : 0.0, n[0], 1000.0 * sum[1] / n[1], n[1],
                               ffnx_undrawn_lite() ? "" : " (FF7_UNDRAWN_FULL)");
        sum[0] = sum[1] = 0; n[0] = n[1] = 0;
        window = now;
    }
}

static bool frame_skip_next(bool movie);
extern "C" bool ffnx_frame_skip_next(bool movie) {
    frame_work_sample();
    g_this_skipped = frame_skip_next(movie);
    return g_this_skipped;
}

static bool g_movie_plays;   // as FFNx's Renderer::show said it last
static bool frame_skip_next(bool movie) {
    g_movie_plays = movie;
    // Frame rate "Original": FFNx installs none of its frame-limiter hooks (ff7_limit_fps), so the
    // per-frame work hung there -- quickboot (the Start setting), the bottom screen's buttons and
    // boosters, achievements -- never ran. It runs here instead, once per presented frame. And
    // the speed hack cannot work there (it scales FFNx's clock, which Original does not use):
    // skipping frames for it only made the game look slower (GitHub issue #11).
    if (ff7_fps_limiter < FPS_LIMITER_DEFAULT) {
        ff7r_pace_off(FF7_PACE_OFF_ORIGINAL);   // ffnx_pace_shift below is the limiter's: never asked here
        ffnx_recomp::step_code();
        g_skip_acc = 0;
        return false;
    }
    const double speed = gamehacks.getCurrentSpeedhack();
    g_catch_up_active = g_catchup && !movie && speed > 0.99 && speed <= 1.01;
    if (g_catch_up_active) return catch_up_skip();
    if (!g_frameskip || movie || speed <= 1.01) { g_skip_acc = 0; return false; }
    g_skip_acc += 1.0 / speed;
    if (g_skip_acc >= 0.999) { g_skip_acc -= 1.0; return false; }
    return true;
}

// ff7-recomp-nx (S1c Task 14): the frame limiter's wait, stamped every frame on the game thread (the system tick:
// cntpct, as armGetSystemTick reads it; 0 until the first): it begins in ffnx_recomp::step_code and ends in
// ffnx_catch_up_owed below. Switch 1's battle clock policy (src/nx/nx_perf_sys.c) reads them at each drawn frame: a
// frame the limiter had time to wait in was not late, and the game's work is what follows the wait's end. FFNx's
// Renderer::ff7rFrame reads them too (patches/ffnx/nx-0032): a frame that is long because of this wait is no load.
extern "C" { uint64_t ff7r_limit_wait_begin, ff7r_limit_wait_end; }

// FFNx ff7_limit_fps (ffnx_edit_android.py), after its wait: how many frame periods of lost time
// the limiter may keep owing, so the next frames run without waiting until the game is back on
// time (deadline pacing). 0 = pace from now, as FFNx does (catch-up off, sped up, slow motion,
// movies). Capped, so a long slow stretch never turns into a burst of fast frames.
extern "C" int ffnx_catch_up_bank() { return g_catch_up_active && g_catch_up_bank_ok ? 3 : 0; }
// ff7-recomp-nx (S1c Task 37): the display's refreshes a picture is shown for at the limiter's pace (src/host/ff7_refresh.h):
// 1, 2 or 4 at 60, 30 and 15 FPS; 0 at any other rate, at another speed than normal, and in a movie.
static int refreshes_per_frame() {
    const double speed = gamehacks.getCurrentSpeedhack();
    if (g_movie_plays || speed <= 0.99 || speed > 1.01) return 0;
    struct game_mode *m = getmode_cached();
    return ff7_rf_per(limiter_rate(m ? (int)m->driver_mode : -1));
}
// FF7_PACE (src/host/ff7_pace.h, Switch 1; patches/ffnx/nx-0036): asked before the limiter's wait, the seconds this frame's
// deadline is moved by, so that the frames keep their distance from the display's refreshes. 0 with the knob at 0.
extern "C" double ffnx_pace_shift(bool submarine) {
    if (FF7R_PERF_ON() || ff7r_pace_on()) ff7r_shown_pictures();   // S1c Task 38: when the GPU was done with the last frames
    if (!ff7r_pace_on()) return 0.0;
    const double speed = gamehacks.getCurrentSpeedhack();
    const int per = refreshes_per_frame();
    if (!g_catchup) ff7r_pace_off(FF7_PACE_OFF_CATCHUP);
    else if (g_movie_plays) ff7r_pace_off(FF7_PACE_OFF_MOVIE);
    else if (speed <= 0.99 || speed > 1.01) ff7r_pace_off(FF7_PACE_OFF_SPEED);
    else if (!per || submarine) ff7r_pace_off(FF7_PACE_OFF_RATE);
    return ff7r_pace_shift(per, !submarine && ffnx_catch_up_bank() > 0);
}
// ... and, right after, how many periods it still owes (0 when not banking).
extern "C" void ffnx_catch_up_owed(double periods) {
    FF7R_PERF(ff7r_perf_limit_end());   // FF7_PERF: the limiter's wait ends (it began in ffnx_recomp::step_code)
    ff7r_limit_wait_end = ff7r_perf_ticks();   // ff7-recomp-nx (S1c Tasks 14 and 33): see above
    FF7R_PERF(ff7r_refresh_pace(ff7r_pace_counts() ? refreshes_per_frame() : 0, ff7r_pace_turn()));
    if (ff7r_pace_on()) {   // it banks at normal speed only: the period is the mode's
        struct game_mode *m = getmode_cached();
        ff7r_pace_waited(ff7r_limit_wait_end, periods / limiter_rate(m ? (int)m->driver_mode : -1));
    }
    g_owed = periods;
    g_wait_end = std::chrono::steady_clock::now();
}

// What is set, for the menu, the icons and the buttons: in a story movie the game itself runs at 1x (GameHacks::
// getCurrentSpeedhack, patches/ffnx/nx-0049).
// Slow motion in percent of normal speed (50, 25), 0 when off.
extern "C" int ff7_booster_slow() { const double s = gamehacks.companionSpeedSet(); return s < 0.99 ? (int)(s * 100 + 0.5) : 0; }
// Whole multiple, rounded up, so a fraction such as 1.5x still reads as "on" (> 1);
// ff7_booster_speed_x() is the exact one for labels.
extern "C" int ff7_booster_speed() { const double s = gamehacks.companionSpeedSet(); return s > 1.01 ? (int)(s + 0.999) : 1; }
extern "C" double ff7_booster_speed_x() { const double s = gamehacks.companionSpeedSet(); return s > 1.01 ? s : 1.0; }
extern "C" int ff7_booster_no_encounters() { return gamehacks.companionBattlesWanted() ? 0 : 1; }
// Battle enhancement on (1) or off: the quick menu's row and its booster icon (quickmenu.cpp).
extern "C" int ff7_booster_battle_on() { return ff7_booster_battle ? 1 : 0; }

// Enhanced Stock UI (2.967+) with "No Help/Action Boxes" (its default) loses the battle help
// text after Tifa's or Cait Sith's reels, for the rest of the session (#93). Its reels code
// (0x913FC0, called from the reel windows) sets the high byte of three Y positions to 2, i.e. off
// screen: the main boxes (0x91C343), the party status text (0x6E1864, code) and the help box
// (0x91D0EB). With stock help boxes (flag byte 0x914B3D = 1) a per-frame hook decides the help
// box; the "no box" folders leave the flag at 0 and their per-frame hook (0x914B3F) only puts
// back the status text. Nothing puts the help box back. With those folders
// the reels code is the only writer of 2 there, so: in battle, with that code loaded and the flag
// clear, the help box is put back each frame (while the reels show, their code hides it again
// every frame, as the per-frame hook does with the status text).
static void esui_help_box_frame() {
    static const uint8_t k_reels_hide[] = {   // ESUI BattleView\BattleViewOptimised: 913FC0
        0xC6, 0x05, 0x43, 0xC3, 0x91, 0x00, 0x02, 0xC6, 0x05, 0x64, 0x18, 0x6E, 0x00, 0x02,
        0xC6, 0x05, 0xEB, 0xD0, 0x91, 0x00, 0x02, 0x83, 0x3D, 0x3D, 0x4B, 0x91, 0x00, 0x01 };
    static int present = -1;
    if (present < 0) {
        present = !std::memcmp(gva_ptr<const void>(0x913FC0), k_reels_hide, sizeof k_reels_hide);
        if (present) std::fprintf(stderr, "[mods] Enhanced Stock UI reels code found: help box put back after the reels\n");
    }
    // the flag is a byte: ESUI's per-frame code starts right after it, at 0x914B3F (as a dword,
    // which is how the reels code compares it with 1, it is never 1)
    if (!present || *gva_ptr<const uint8_t>(0x914B3D) != 0) return;
    volatile uint8_t *help_box = gva_ptr<volatile uint8_t>(0x91D0EB);
    if (*help_box == 2) *help_box = 1;
}

// Once per frame on the game thread (companion.cpp).
extern "C" void ff7_boosters_frame() {
    if (!g_inited) { g_inited = true; install_battle_setup_hook(); install_field_movie_hook(); hook_for_states(k_spoils_call, k_spoils_callee, &spoils_hook); read_defaults(); }
    struct game_mode *m = getmode_cached();
    const int mode = m ? (int)m->driver_mode : -1;
    if (!g_setup_hooked && (mode == MODE_FIELD || mode == MODE_WORLDMAP || mode == MODE_MAIN_MENU)) release_held_clock();

    // above the display's 120 Hz the speed hack needs vsync off to get there (unless the extra
    // frames are skipped: then only the 1x rate is presented)
    const bool fast = !g_frameskip && base_rate(mode) * gamehacks.getCurrentSpeedhack() > 121.0;
    static int vsync_state = -1;
    const int want = (fast || !enable_vsync) ? 0 : 1;
    if (want != vsync_state) {
        newRenderer.setVsync(want != 0);
        vsync_state = want;
    }

    ff7_rumble_frame(mode);

    const bool battle = mode == MODE_BATTLE && ff7_externals.battle_context;
    static int fire_state = -1;
    const int fire = g_autofire && battle ? 1 : 0;
    if (fire != fire_state) {
        ff7_platform_pad_autofire(fire);
        if (g_autofire) std::fprintf(stderr, "[boosters] hold-confirm repeat %s\n", fire ? "on (battle)" : "off");
        fire_state = fire;
    }
    if (battle) esui_help_box_frame();

    // battle enhancement: the party's HP and MP full in battle, the Limit gauge full
    if (!ff7_booster_battle || !ff7_externals.savemap) return;
    savemap *sm = ff7_externals.savemap;
    // Battles start with it full. Only outside battle: in battle the gauge is the battle's own
    // (below), and the savemap byte is free for mods. Enhanced Stock UI's mini avatars put the
    // avatar glyph there for the battle (the byte before the name, drawn as the name's first
    // letter) and put the byte back at the end; 0xFF there ends the name before it starts, so
    // writing it in battle hid the party's names and avatars (#93).
    if (mode != MODE_BATTLE && mode != MODE_SWIRL) {
        for (int slot = 0; slot < 3; slot++) {
            const unsigned id = (unsigned char)sm->party_members[slot];
            if (id >= 9) continue;
            sm->chars[id].current_limit_bar = 0xFF;
        }
    }
    if (!battle) return;
    for (int slot = 0; slot < 3; slot++) {
        battle_actor_vars &a = ff7_externals.battle_context->actor_vars[slot];
        if (a.maxHP <= 0) continue;
        // a member already knocked out (Death, status bit 0) gets up again: full HP alone left
        // them lying down with the HP drawn (Battle+ pressed after a KO)
        if (a.statusMask & 1u) {
            std::fprintf(stderr, "[boosters] battle enhancement: reviving slot %d (status %08X, active %04X)\n", slot,
                         a.statusMask, ff7_externals.battle_context->activeAlliesMask);
            a.statusMask &= ~1u;
        }
        a.currentHP = a.maxHP;
        a.currentMP = a.maxMP;
        // the battle's two other copies (1.02 US): the 0x44-byte party records beside the ATB
        // gauge (HP +0x38, MP +0x3A) and the 0x440-byte character records at 0xDBA498 (HP +0x10,
        // max +0x12, MP +0x14, max +0x16), which the HP/MP numbers are drawn from
        uint16_t *rec = gva_ptr<uint16_t>(k_party_rec + k_party_rec_stride * slot);
        if (rec[1] > 0) { rec[0] = rec[1]; rec[2] = rec[3]; }
        uint16_t *atb_rec = gva_ptr<uint16_t>(k_atb + k_atb_stride * slot + 0x38);
        if (rec[1] > 0) { atb_rec[0] = rec[1]; atb_rec[1] = rec[3]; }
        // the Limit gauge in battle. +0x1B of the character record is only the gauge as drawn: the
        // game raises it towards the value at 0x9A8DC2 + 0x34 * slot (copied from 0x9A8DC0) and,
        // when it reaches 255 on the way up, makes the Limit ready (0x432426: calls 0x4375CE and
        // 0x435139). Writing the drawn byte showed a full gauge that never became ready again
        // after the first Limit (#44). Set the value itself, as Cait Sith's Fury Brand does
        // (0x5DD148), and let the game fill the gauge and make the Limit ready.
        if (rec[1] > 0) {
            uint16_t *limit = gva_ptr<uint16_t>(k_limit + k_limit_stride * slot);
            limit[0] = 0xFF;   // 0x9A8DC0: the value
            limit[1] = 0xFF;   // 0x9A8DC2: what the gauge rises to
        }
    }
    // the party's "Limit ready" bits (0x4375CE sets 1 << slot), logged when they change
    static uint16_t ready_seen = 0xFFFF;
    const uint16_t ready = *gva_ptr<const uint16_t>(k_limit_ready);
    if (ready != ready_seen) {
        std::fprintf(stderr, "[boosters] Limit ready bits %#x\n", ready);
        ready_seen = ready;
    }
}
