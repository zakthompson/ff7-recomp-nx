// quickmenu.cpp - the in-game quick menu, the booster icons and the achievement banner (M3 Task 11, spec 6.8). They
// replace Android's touch deck and its view-layer icons and banner (companion.cpp, GameActivity), which this build has
// not got (FF7_COMPANION OFF): built with companion_off.cpp, on the Switch and the Mac.
//
// The menu (quickmenu.h's state machine) runs in ff7_quickmenu_frame, once a frame on the game thread
// (companion_off.cpp's ff7_companion_frame, after the boosters and achievements). It reads pad 0 through
// ff7_pad_common's hold on the pad (src/host/ff7_pad_capture.h): the open combo (default hold Minus, then press Plus)
// is seen there, on every read of the pad, and from that read the game reads nothing until the menu has closed and
// every button is up. Each item logs "[quickmenu] <item>: ...". Save and load are only asked for here
// (ff7_savestate_request): the state is taken or applied at the next frame's safe point (common_flip), never inside
// this function or the overlay's drawing.
//
// Drawing is separate and only reads that state: FFNx's ImGui overlay (overlay.cpp, through bgfx; patches/ffnx/
// nx-0010-overlay-gamepad.patch) calls this file's host functions in the frames it wants -- the menu open, a booster
// on, or a banner showing -- with or without enable_devtools, and feeds ImGui's gamepad navigation from the same pad
// state. With the headless Noop renderer the same calls run and draw nothing visible; the menu works the same.
//
// Settings (env.txt on the Switch, the environment on the Mac), each logged once: FF7_QUICKMENU=0 turns the quick menu
// off (the combo does nothing, the buttons reach the game as before) and its overlay with it; FF7_QUICKMENU_OVERLAY=0
// keeps FFNx's overlay out of it (no menu window, booster icons or banner: the fallback if the overlay misbehaves on a
// console); FF7_QUICKMENU_COMBO=<names> changes the combo ("minus+plus", the default; every name but the last is held,
// the last pressed; names in ff7_pad_capture.h); FF7_QUICKMENU_PAUSE=0 keeps the game running behind the open menu
// (the behaviour before the pause; by default the menu pauses it: ff7r_pause_hold at the end of this file).
// The hotkeys (one click of a stick for one of the menu's lines, upstream 2.0.57, #149) are here too: they call the same functions.
// Horizon behaviour (the combo on the console's pads, the legibility at 1080p and 4K, Quit to hbmenu) is PROVISIONAL
// until console check Q-M3-9; the pause on the console until Q-M3-15.
#include <atomic>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>
#include <thread>
#include "common.h"
#include "globals.h"
#include "log.h"
#include "ff7.h"
#include "overlay.h"
#include "renderer.h"
#include "ff7_boot.h"
#include "ff7_field_native.h"
#include "ff7_pace.h"
#include "ff7_savestate.h"
#include "ff7_pad_common.h"
#include "ff7_pad_capture.h"
#include "ff7r_shortcuts.h"
#include "quickmenu.h"
#include "hotkeys.h"

extern "C" {
void ff7_boosters_command(int cmd);                                       // boosters.cpp: 1 speed, 4 battles, 5 enhancement, 6 slow motion, 7 auto battle
void ff7_boosters_notes(int on);                                          // ... its notes on the screen
double ff7_booster_speed_x();
int ff7_booster_slow();
int ff7_booster_no_encounters();
int ff7_booster_battle_on();
extern int ff7_booster_auto;                                              // battle_menu.cpp
unsigned ff7_achievements_last(char *title, unsigned size, unsigned *points);   // achievements.cpp
void ff7_platform_pad_inject(unsigned short buttons);                     // the platform layer
// The game's sound, paused while the menu holds the game, as the focus park pauses it (src/nx/nx_platform.c): the
// output's sources (src/hle/ff7_dsound.c) and FFNx's SoLoud volume (audio.cpp). Weak: absent, that sound plays on.
void ff7_dsound_suspend(int on) __attribute__((weak));
void ff7r_ffnx_audio_suspend(int on) __attribute__((weak));
void ff7_hotkeys_apply(void);                                             // below
}
static_assert(ff7qm::EXIT_LAUNCHER == FF7_EXIT_TO_LAUNCHER && ff7qm::EXIT_HBMENU == FF7_EXIT_TO_HBMENU,
              "quickmenu.h's exit targets are ff7_boot.h's");
namespace ffnx_recomp { void test_m3_frame(); }   // test_m3.cpp: the M3 fixture's script runs in the hold's rounds too

namespace {

using Clock = std::chrono::steady_clock;

void note(const char *line) { std::fprintf(stderr, "%s\n", line); }
__attribute__((format(printf, 1, 2))) void say(const char *fmt, ...) {
    char line[256];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    note(line);
}

long long steady_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count();
}

int driver_mode() { struct game_mode *m = getmode_cached(); return m ? (int)m->driver_mode : -1; }

// ---- the targets ----

bool g_quiet;   // a hotkey's, with "Hotkey notes" off: the save states show only what went wrong

void request_state(int load, int slot) {
    char name[8];
    std::snprintf(name, sizeof name, "%d", slot);
    if (g_quiet) ff7_savestate_request_quiet(load, name);
    else ff7_savestate_request(load, name);
}

void do_save(int slot) {
    say("[quickmenu] save state: slot %d (asked for; taken at the next frame's safe point)", slot);
    ff7_savestate_set_slot(slot);   // Minus+L / Minus+R use the slot chosen here from now on
    request_state(0, slot);
}

void do_load(int slot) {
    say("[quickmenu] load state: slot %d (asked for; applied at a later frame's safe point)", slot);
    ff7_savestate_set_slot(slot);
    request_state(1, slot);
}

std::string speed_text() {
    char b[32];
    if (const int slow = ff7_booster_slow()) std::snprintf(b, sizeof b, "%d%%", slow);
    else std::snprintf(b, sizeof b, "%gx", ff7_booster_speed_x());
    return b;
}

void do_speed() {
    ff7_boosters_command(1);
    say("[quickmenu] speed: %s", speed_text().c_str());
}

void do_battles() {
    ff7_boosters_command(4);
    say("[quickmenu] random battles: %s", ff7_booster_no_encounters() ? "off" : "on");
}

void do_enhance() {
    ff7_boosters_command(5);
    say("[quickmenu] battle enhancement: %s", ff7_booster_battle_on() ? "on" : "off");
}

void do_auto() {
    ff7_boosters_command(7);
    say("[quickmenu] auto battle: %s", ff7_booster_auto ? "on" : "off");
}

// Game menu: the game's own menu opens on its menu button, Triangle (XInput Y, 0x8000, in the game's default mapping:
// ff7_pad_finish moves it to whatever button Config > Customize gave the menu). It is pressed through the same inject
// path as the launcher's and quickboot's presses, for GM_FRAMES frames, once the quick menu has given the pad back (every
// button let go: otherwise the press would be masked, or land on top of the button that chose the item). Only in the
// field and on the world map, where that button opens the menu (in a battle it would act on the battle instead).
constexpr unsigned short GM_TRIANGLE = 0x8000;
constexpr int GM_FRAMES = 6;
int g_gm_state;      // 0 idle, 1 waiting for the pad to be given back, 2 pressing
int g_gm_frames;

bool do_game_menu() {
    const int mode = driver_mode();
    if (mode != MODE_FIELD && mode != MODE_WORLDMAP) {
        say("[quickmenu] game menu: not here (mode %d): the game's menu opens from the field and the world map", mode);
        return false;
    }
    say("[quickmenu] game menu: Triangle (0x%04X) pressed for %d frames once every button is let go", GM_TRIANGLE, GM_FRAMES);
    g_gm_state = 1;
    return true;
}

void game_menu_tick() {
    if (g_gm_state == 1 && !ff7_pad_captured()) {
        ff7_platform_pad_inject(GM_TRIANGLE);
        g_gm_state = 2;
        g_gm_frames = 0;
        say("[quickmenu] game menu: the pad is the game's again; Triangle down");
    } else if (g_gm_state == 2 && ++g_gm_frames >= GM_FRAMES) {
        ff7_platform_pad_inject(0);
        g_gm_state = 0;
        say("[quickmenu] game menu: Triangle up");
    }
}

// Quit to launcher / Quit to hbmenu (M4a-R2): the target goes to the platform (ff7_platform_exit_to), then exit(0) from
// the game thread. On the Switch that exit goes through the teardown (nx_exit.c: the game thread's exit is handed to
// the main thread, which owns the process's end: ruling M3-R3, no dialog); at its way out the main thread sets the next
// load (the NRO again, in its launcher) or none (back to hbmenu). Console-checked by Q-M4a-1 (2026-12-03: both quits
// and the relaunch on the Switch 2). On the Mac nothing hooks exit, so the teardown is called first, as the M3
// fixture's own exit does.
void do_quit(int target) {
    say("[quickmenu] %s: exit(0) from the game thread (mode %d)",
        ff7qm::item_name(target == ff7qm::EXIT_HBMENU ? ff7qm::QUIT_HBMENU : ff7qm::QUIT_LAUNCHER), driver_mode());
    std::fflush(stderr);
    ff7_platform_exit_to(target);
#ifndef __SWITCH__
    ff7_teardown("quickmenu quit");
#endif
    std::exit(0);
}

void do_capture(int on) { ff7_pad_capture(on); }
int current_slot() { return ff7_savestate_current_slot(); }

// The picker's rows: each slot's place and time, read when the picker opens (a file header each: not every frame).
std::string g_slot_text[ff7qm::N_SLOTS];
bool slot_text(int slot, std::string &out) {   // false: "empty"
    ff7_slot_info si;
    std::memset(&si, 0, sizeof si);
    if (ff7_savestate_slot_info(slot, &si) != 0 || !si.exists) {
        out = "empty";
        return false;
    }
    char b[96], when[32] = "";
    const time_t t = (time_t)si.mtime;
    struct tm tm;
    if (localtime_r(&t, &tm)) std::strftime(when, sizeof when, "%d %b %H:%M", &tm);
    std::snprintf(b, sizeof b, "%s  %s", si.label[0] ? si.label : "?", when);
    out = b;
    return true;
}
void refresh_slots() {
    for (int k = 1; k <= ff7qm::N_SLOTS; k++) slot_text(k, g_slot_text[k - 1]);
}

const ff7qm::Targets k_targets = { do_save, do_load, do_speed, do_battles, do_enhance, do_auto, do_game_menu, do_quit,
                                   do_capture, current_slot, refresh_slots, note };
ff7qm::Menu g_menu(k_targets);
unsigned short g_combo;   // the buttons that open the menu, 0: it is off

// ---- hotkeys (the settings and the clicks: src/host/ff7_hotkeys.h; what a click does: hotkeys.h) ----
void do_slow() {   // off, 50%, 25% (upstream's panels have a button for it, the menu has no line)
    ff7_boosters_command(6);
    say("[quickmenu] slow motion: %s", ff7_booster_slow() ? speed_text().c_str() : "off");
}

char g_hk_text[FF7_HK_N][32];   // boosters.txt's values; "": not in it
bool g_hk_notes = true;         // Settings > Hotkeys > Hotkey notes
bool g_hk_on;                   // there is a hotkey
ff7r_shortcuts::PopupClaim g_hk_question;   // the question before a load, as it stands on FFNx's popup line
bool question_stands() { return g_hk_question.ours(popup_msg, get_popup_time() > 0); }

const char *hk_button(unsigned short b) { return b == FF7_HK_L3 ? "L3" : "R3"; }

void hk_run(int action, int slot) {
    static void (*const k_booster[])() = { do_speed, do_slow, do_battles, do_enhance, do_auto };
    g_quiet = !g_hk_notes;
    ff7_boosters_notes(g_hk_notes);
    if (action == FF7_HK_SAVE) do_save(slot);
    else if (action == FF7_HK_LOAD) do_load(slot);
    else k_booster[action]();
    ff7_boosters_notes(1);
    g_quiet = false;
}
void hk_ask(int slot) {   // shown whatever "Hotkey notes" says: without it the second click would come as a surprise
    std::string at;
    slot_text(slot, at);
    char msg[160];
    std::snprintf(msg, sizeof msg, "Load slot %d? Press again to load (%s)", slot, at.c_str());
    ff7_ss_notify(msg);
    g_hk_question.claim(popup_msg, get_popup_time() == POPUP_TTL_MAX);
    say("[hotkeys] load state: slot %d: asked, a second click within %lld s loads it", slot, ff7hk::ASK_MS / 1000);
}
void hk_ask_end() {
    if (question_stands()) clear_popup_msg();
    g_hk_question.release();
}
bool hk_filled(int slot) { std::string at; return slot_text(slot, at); }
ff7hk::Hotkeys g_hotkeys({ hk_run, current_slot, hk_filled, hk_ask, hk_ask_end });

void hotkeys_frame() {
    static unsigned loads_seen;
    const unsigned loads = ff7_savestate_loads_applied();
    if (loads != loads_seen) { loads_seen = loads; ff7_pad_hotkeys_rest(); }   // a click from before the load is over
    if (g_hotkeys.asking()) {
        if (question_stands()) popup_ttl = POPUP_TTL_MAX;   // it stands as long as it counts (its life is counted in frames)
        else g_hotkeys.drop();                              // another note took its line: what cannot be read cannot be answered
    }
    const unsigned short clicked = ff7_pad_take_hotkeys();
    if (clicked) say("[hotkeys] clicked: %s", clicked == (FF7_HK_L3 | FF7_HK_R3) ? "L3 and R3" : hk_button(clicked));
    g_hotkeys.frame(clicked, g_menu.is_open(), loads, steady_ms());
}

bool g_inited;
bool g_overlay;   // the overlay host is set (FF7_QUICKMENU / FF7_QUICKMENU_OVERLAY)
bool g_pause_on;  // the menu pauses the game (FF7_QUICKMENU_PAUSE)

// ---- the achievement banner: the latest unlock, for BANNER_S seconds ----
constexpr int BANNER_S = 6;
unsigned g_ach_seq;
std::string g_banner_title;
unsigned g_banner_points;
Clock::time_point g_banner_until;

void banner_tick() {
    char title[128] = "";
    unsigned points = 0;
    const unsigned seq = ff7_achievements_last(title, sizeof title, &points);
    if (seq == g_ach_seq) return;
    g_ach_seq = seq;
    g_banner_title = title;
    g_banner_points = points;
    g_banner_until = Clock::now() + std::chrono::seconds(BANNER_S);
    if (g_overlay) say("[quickmenu] achievement banner: \"%s\" (%u points), %d s", title, points, BANNER_S);
    else say("[quickmenu] achievement banner: \"%s\" (%u points): not drawn (the overlay is off)", title, points);
}
bool banner_on() { return !g_banner_title.empty() && Clock::now() < g_banner_until; }

bool boosters_on() {
    return ff7_booster_speed_x() > 1.01 || ff7_booster_slow() || ff7_booster_no_encounters() || ff7_booster_battle_on() ||
           ff7_booster_auto;
}

// ---- the overlay host (FFNx overlay.h) ----

bool host_want() { return g_menu.is_open() || boosters_on() || banner_on() || newRenderer.ff7rLiteLabel() || newRenderer.ff7rSceneLabel(); }

// Legibility: ImGui's font is 13 px. It is scaled by a whole number from the framebuffer's height, 1 per 360 lines
// (720p 2, handheld 1080p 3, docked 4K 6), with the style's sizes to match; said once per size.
int g_scale;
void host_feed() {
    ImGuiIO &io = ImGui::GetIO();
    int scale = (int)(io.DisplaySize.y / 360.0f);
    if (scale < 1) scale = 1;
    if (scale > 8) scale = 8;
    if (scale != g_scale) {
        g_scale = scale;
        ImGuiStyle st;
        ImGui::StyleColorsDark(&st);
        st.ScaleAllSizes((float)scale);
        st.FontScaleMain = (float)scale;
        ImGui::GetStyle() = st;
        say("[quickmenu] overlay: framebuffer %.0fx%.0f, font scale %d (13 px font, 1 per 360 lines)", io.DisplaySize.x,
            io.DisplaySize.y, scale);
    }
    // ImGui's gamepad navigation, from the menu's view of pad 0 (nothing while the menu is closed). The menu's own state
    // machine is what acts on the presses; the navigation keeps ImGui's cursor and scrolling on its row (host_draw).
    const unsigned short b = g_menu.is_open() ? ff7_pad_menu_buttons() : 0;
    io.AddKeyEvent(ImGuiKey_GamepadDpadUp, (b & ff7qm::B_UP) != 0);
    io.AddKeyEvent(ImGuiKey_GamepadDpadDown, (b & ff7qm::B_DOWN) != 0);
    io.AddKeyEvent(ImGuiKey_GamepadDpadLeft, (b & ff7qm::B_LEFT) != 0);
    io.AddKeyEvent(ImGuiKey_GamepadDpadRight, (b & ff7qm::B_RIGHT) != 0);
    io.AddKeyEvent(ImGuiKey_GamepadFaceDown, (b & ff7qm::B_OK) != 0);     // ImGui's "activate"
    io.AddKeyEvent(ImGuiKey_GamepadFaceRight, (b & ff7qm::B_BACK) != 0);  // ImGui's "cancel"
    io.AddKeyEvent(ImGuiKey_GamepadStart, (b & ff7qm::B_PLUS) != 0);
}

std::string row_text(int i) {
    switch (i) {
    case ff7qm::SAVE: return "Save state";
    case ff7qm::LOAD: return "Load state";
    case ff7qm::SPEED: return "Speed: " + speed_text();
    case ff7qm::BATTLES: return std::string("Random battles: ") + (ff7_booster_no_encounters() ? "off" : "on");
    case ff7qm::ENHANCE: return std::string("Battle enhancement: ") + (ff7_booster_battle_on() ? "on" : "off");
    case ff7qm::AUTO: return std::string("Auto battle: ") + (ff7_booster_auto ? "on" : "off");
    case ff7qm::GAME_MENU: return "Game menu";
    case ff7qm::QUIT_LAUNCHER: case ff7qm::QUIT_HBMENU: return ff7qm::quit_label(i);
    default: return "?";
    }
}

int g_focus = -1;   // the selection ImGui's navigation cursor was last put on (row * 100 + slot)
void selectable(const std::string &label, bool selected, int key) {
    if (selected && g_focus != key) { ImGui::SetKeyboardFocusHere(); g_focus = key; }
    ImGui::Selectable(label.c_str(), selected);   // its answer is ignored: the state machine acts on the presses
}

void draw_menu() {
    const ImGuiViewport *vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowBgAlpha(0.92f);
    const int gap = g_menu.picking() ? ff7qm::PICKER_GAP : ff7qm::LINE_GAP;   // the picker's lines all fit (quickmenu.h)
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemSpacing.x, (float)(gap * g_scale)));
    ImGui::Begin("Quick menu", nullptr, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
                 ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings);
    for (int i = 0; i < ff7qm::N_ITEMS; i++) {
        const bool here = i == g_menu.row();
        selectable(row_text(i) + "##row" + std::to_string(i), here && !g_menu.picking(), i * 100);
        if (!here || !g_menu.picking()) continue;
        ImGui::Indent();
        for (int k = 1; k <= ff7qm::N_SLOTS; k++) {
            char b[160];
            std::snprintf(b, sizeof b, "Slot %2d   %s##slot%d", k, g_slot_text[k - 1].c_str(), k);
            selectable(b, k == g_menu.slot(), i * 100 + k);
        }
        ImGui::Unindent();
    }
    ImGui::Separator();
    ImGui::TextDisabled("%s", g_menu.picking() ? "A: this slot   B: back   +: close" : "A: choose   B / +: close");
    ImGui::End();
    ImGui::PopStyleVar();
}

void draw_icons() {
    std::string badges[4];
    int n = 0;
    if (ff7_booster_speed_x() > 1.01 || ff7_booster_slow()) badges[n++] = "Speed " + speed_text();
    if (ff7_booster_no_encounters()) badges[n++] = "No random battles";
    if (ff7_booster_battle_on()) badges[n++] = "Battle+";
    if (ff7_booster_auto) badges[n++] = "Auto";
    if (!n) return;
    const ImGuiViewport *vp = ImGui::GetMainViewport();
    const float pad = 8.0f * (float)g_scale;
    ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + vp->WorkSize.x - pad, vp->WorkPos.y + pad), ImGuiCond_Always, ImVec2(1.0f, 0.0f));
    ImGui::SetNextWindowBgAlpha(0.45f);
    ImGui::Begin("##boosters", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings |
                 ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoInputs);
    for (int i = 0; i < n; i++) {
        if (i) ImGui::SameLine();
        ImGui::TextColored(ImVec4(0.55f, 0.85f, 1.0f, 1.0f), "%s", badges[i].c_str());
    }
    ImGui::End();
}

void draw_banner() {
    if (!banner_on()) return;
    const ImGuiViewport *vp = ImGui::GetMainViewport();
    const float pad = 16.0f * (float)g_scale;
    ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + vp->WorkSize.x * 0.5f, vp->WorkPos.y + pad), ImGuiCond_Always, ImVec2(0.5f, 0.0f));
    ImGui::SetNextWindowBgAlpha(0.8f);
    ImGui::Begin("##achievement", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings |
                 ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoInputs);
    ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.3f, 1.0f), "Achievement unlocked");
    if (g_banner_points) ImGui::Text("%s  (%u points)", g_banner_title.c_str(), g_banner_points);
    else ImGui::Text("%s", g_banner_title.c_str());
    ImGui::End();
}

// FF7_LIGHT_LEAN=alt, FF7_SCENE_FORMAT=alt, FF7_BATTLE_RES=alt, FF7_FIELD_NATIVE=alt and FF7_PACE=alt (test builds): whose turn it is, top left: which of
// the two lit sets draws the picture, which format or size the scene's target has, whether the game's code runs in its native versions, and
// where in a refresh the frames are held. Both turns draw this window, so it is no difference between them.
void draw_turn_labels() {
    const char *const labels[] = { newRenderer.ff7rLiteLabel(), newRenderer.ff7rSceneLabel(), ff7_field_native_label(), ff7r_pace_label() };
    if (!labels[0] && !labels[1] && !labels[2] && !labels[3]) return;
    const ImGuiViewport *vp = ImGui::GetMainViewport();
    const float pad = 8.0f * (float)g_scale;
    ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + pad, vp->WorkPos.y + pad), ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(0.7f);
    ImGui::Begin("##turns", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings |
                 ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoInputs);
    ImGui::SetWindowFontScale(1.5f);   // read at a glance on the handheld's screen
    for (const char *label : labels)
        if (label) ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.3f, 1.0f), "%s", label);
    ImGui::End();
}

void host_draw() {
    if (g_menu.is_open()) draw_menu();
    else g_focus = -1;
    draw_turn_labels();
    draw_icons();
    draw_banner();
}

const ff7r_overlay_host k_host = { host_want, host_feed, host_draw };

void init() {
    g_inited = true;
    const char *qm = std::getenv("FF7_QUICKMENU");
    const char *ov = std::getenv("FF7_QUICKMENU_OVERLAY");
    const ff7qm::Switches sw = ff7qm::switches_from(qm, ov);
    if (!sw.combo) {
        say("[quickmenu] FF7_QUICKMENU=0: the quick menu is off (its combo does nothing; those buttons reach the game), "
            "and so is its overlay (no booster icons, no achievement banner)");
    } else {
        unsigned short hold = 0x0020, press = 0x0010;   // Minus, Plus (src/nx/nx_pad_map.c)
        const char *combo = std::getenv("FF7_QUICKMENU_COMBO");
        const char *used = "minus+plus";
        if (combo && *combo) {
            unsigned short h, p;
            if (ff7_pad_combo_parse(combo, &h, &p) == 0) { hold = h; press = p; used = combo; }
            else say("[quickmenu] FF7_QUICKMENU_COMBO=%s not understood (names: minus plus l r a b x y up down left right "
                     "lstick rstick, joined by '+', the last one pressed): the default minus+plus", combo);
        }
        ff7_pad_set_combo(hold, press);
        g_combo = hold | press;
        say("[quickmenu] on: open with %s (buttons 0x%04X held, then 0x%04X pressed; FF7_QUICKMENU_COMBO; FF7_QUICKMENU=0 "
            "turns it off)", used, hold, press);
    }
    ff7_hotkeys_apply();
    g_pause_on = sw.combo && ff7qm::pause_from(std::getenv("FF7_QUICKMENU_PAUSE"));
    if (g_pause_on)
        say("[quickmenu] pause: on (while the menu is open the game is held at the end of a presented frame: no game "
            "frame runs, so battle ATB, field and world-map movement, scripts, minigames and the game's timers stop; the "
            "picture stays with the menu over it, sound and rumble off; FF7_QUICKMENU_PAUSE=0 turns it off)");
    else if (sw.combo)
        say("[quickmenu] FF7_QUICKMENU_PAUSE=0: the menu does not pause the game (it runs on behind the menu; only the "
            "pad is held from it)");
    if (!sw.overlay && newRenderer.ff7rLiteLabel())
        say("[quickmenu] FF7_LIGHT_LEAN=alt: the overlay is off, so the screen does not name the lit set in use (the log does)");
    if (!sw.overlay && ff7_field_native_label())
        say("[quickmenu] FF7_FIELD_NATIVE=alt: the overlay is off, so the screen does not name the code in use (the log does)");
    if (!sw.overlay && ff7r_pace_label())
        say("[quickmenu] FF7_PACE=alt: the overlay is off, so the screen does not name the frame timing in use (the log does)");
    char title[8];
    g_ach_seq = ff7_achievements_last(title, sizeof title, nullptr);   // an unlock from before this point shows no banner
    g_overlay = sw.overlay;
    if (sw.overlay) {
        ff7r_overlay_set_host(&k_host);
        say("[quickmenu] overlay: on (menu window, booster icons, achievement banner through FFNx's overlay; "
            "FF7_QUICKMENU_OVERLAY=0 turns it off)");
    } else if (sw.combo) {
        say("[quickmenu] FF7_QUICKMENU_OVERLAY=0: FFNx's overlay is not used: no menu window (the menu still opens and "
            "acts, undrawn), no booster icons, no achievement banner");
    }
}

}  // namespace

// A line of boosters.txt (boosters.cpp reads it at the first frame, before init above): 1 when it is about the hotkeys.
extern "C" int ff7_hotkeys_setting(const char *key, const char *value) {
    if (!std::strcmp(key, "hotkey_notes")) {
        g_hk_notes = std::strcmp(value, "off") != 0;
        if (g_hk_notes && std::strcmp(value, "on")) say("[hotkeys] hotkey_notes=%s not understood (on or off): on", value);
        return 1;
    }
    const int a = ff7_hk_action(key);
    if (a < 0) return 0;
    std::snprintf(g_hk_text[a], sizeof g_hk_text[a], "%s", value);
    return 1;
}

// The settings in force. The quick menu's own buttons stay its own.
extern "C" void ff7_hotkeys_apply(void) {
    const char *text[FF7_HK_N];
    unsigned char why[FF7_HK_N];
    unsigned short all = 0;
    for (int a = 0; a < FF7_HK_N; a++) text[a] = g_hk_text[a][0] ? g_hk_text[a] : nullptr;
    ff7_hk_resolve(text, g_hotkeys.button, why);
    for (int a = 0; a < FF7_HK_N; a++) {
        unsigned short &b = g_hotkeys.button[a];
        if (why[a] == FF7_HK_UNKNOWN) say("[hotkeys] %s=%s not understood (off, l3 or r3): off", ff7_hk_key(a), text[a]);
        if (why[a] == FF7_HK_TAKEN) say("[hotkeys] %s=%s: that button has a hotkey before it in the list: off", ff7_hk_key(a), text[a]);
        if (b & g_combo) {
            say("[hotkeys] %s=%s: %s opens the quick menu (FF7_QUICKMENU_COMBO), which keeps it: off", ff7_hk_key(a), text[a], hk_button(b));
            b = 0;
        }
        if (b) say("[hotkeys] %s: %s (notes %s); the game does not get this button", hk_button(b), ff7_hk_key(a) + 7, g_hk_notes ? "on" : "off");
        all |= b;
    }
    if (all || g_hk_on) ff7_pad_set_hotkeys(all);
    g_hk_on = all != 0;
}

// Once a frame on the game thread (companion_off.cpp's ff7_companion_frame, after the boosters and achievements).
extern "C" void ff7_quickmenu_frame(void) {
    if (!g_inited) init();
    const bool combo = ff7_pad_take_combo() != 0;
    g_menu.frame(ff7_pad_menu_buttons(), combo);
    if (g_hk_on) hotkeys_frame();
    game_menu_tick();
    banner_tick();
}

// 1 while the menu is open (the M3 fixture's quickmenu script, tests).
extern "C" int ff7_quickmenu_open(void) { return g_menu.is_open() ? 1 : 0; }

// Where the menu is: its row and, while the slot picker is open, the slot (else 0).
extern "C" void ff7_quickmenu_where(int *row, int *slot) {
    if (row) *row = g_menu.row();
    if (slot) *slot = g_menu.picking() ? g_menu.slot() : 0;
}

// ---- the pause (FF7_QUICKMENU_PAUSE; quickmenu.h's Pause is the state machine) ----
// FFNx's common_flip (patches/ffnx/nx-0013) calls ff7r_pause_hold at the end of every game frame, once the frame is
// presented. While the menu is open the call does not let the flip return to the game: it returns 1 after each round,
// and the flip then runs the save-state safe point (ff7_savestate_frame, the same call as every frame's) and calls it
// again. Nothing of the game runs in the hold: the game's frame (battle ATB, field and world-map movement, scripts,
// animation, minigames) advances only when the mode's loop runs, and its clocks -- the play time and the countdowns,
// which a multimedia timer callback advances (0x40AB81, set with timeSetEvent at 0x40AB37) -- run only
// when the game polls timeGetTime or Sleep (src/hle/ff7_winmm.c: the callbacks run on the game thread at those polls).
// After the hold the timer has fallen behind by more than 4 periods and resyncs to now, without a burst, and FFNx's
// limiter (ff7_limit_fps) runs the next frame at once and paces from it, so nothing catches up. The movie clocks,
// which are wall time, leave the held time out (ff7_game_paused_ms: FFNx's movies.cpp through nx-0013, and
// movies_no_ffmpeg.cpp). FFNx's SoLoud (music, movie audio) is mixed only when the platform output pulls it, so it
// stands still while the output is paused.
//
// A round: wait for the next 1/60 s, read pad 0 (the platform's ff7_platform_pad_state: its capture step is what the
// menu reads), run the M3 fixture's script (it drives the menu on the Mac) and the menu, then either present the held
// picture again (Renderer::ff7rPresentHeld: the last frame's picture, still in the frame buffer, with the overlay) or
// let the game go: the menu closed (resume), or a state was loaded at the safe point (one frame runs to draw it, then
// the game is held again). Quit's exit(0) and the fixture's own exit run from a round as they did from a frame.
namespace {

ff7qm::Pause g_pause;
bool g_rounds;                                 // the last call returned 1: this call is a round, not a frame's end
unsigned g_loads_seen;                         // ff7_savestate_loads_applied at the last look
Clock::time_point g_round_due, g_held_since;
unsigned long g_held_rounds;
unsigned g_holds;                              // holds started (paused, paused again)
std::atomic<long long> g_paused_ms_done{0};    // held time of the finished pauses
std::atomic<long long> g_held_since_ms{-1};    // the current pause's start (steady ms), -1 when none
constexpr auto ROUND = std::chrono::microseconds(16667);

void sound_off(bool off) {
    if (ff7_dsound_suspend) ff7_dsound_suspend(off ? 1 : 0);
    if (ff7r_ffnx_audio_suspend) ff7r_ffnx_audio_suspend(off ? 1 : 0);
}

void on_pause(const char *how) {
    const int mode = driver_mode();
    g_held_since = Clock::now();
    g_held_rounds = 0;
    g_holds++;
    g_held_since_ms.store(steady_ms());
    if (!std::strcmp(how, "paused")) {
        sound_off(true);
        ff7_platform_pad_rumble(0, 0, 0);   // a rumble the game started stops (it sets it again when it wants it)
        say("[quickmenu] paused (mode %d %s): the game is held at the end of its frame; sound and rumble off", mode,
            ff7qm::mode_name(mode));
    } else {
        say("[quickmenu] paused again (mode %d %s) after the loaded state's frame", mode, ff7qm::mode_name(mode));
    }
    g_round_due = Clock::now();
}

void end_hold_time() {
    const long long since = g_held_since_ms.exchange(-1);
    if (since >= 0) g_paused_ms_done.fetch_add(steady_ms() - since);
}

void on_resume() {
    end_hold_time();
    const double s = std::chrono::duration<double>(Clock::now() - g_held_since).count();
    sound_off(false);
    const int mode = driver_mode();
    say("[quickmenu] resumed (mode %d %s) after %.1f s held (%lu rounds); sound on", mode, ff7qm::mode_name(mode), s,
        g_held_rounds);
}

// One round of the hold; true: present and hold on.
bool round() {
    const Clock::time_point now = Clock::now();
    g_round_due += std::chrono::duration_cast<Clock::duration>(ROUND);
    if (g_round_due > now) std::this_thread::sleep_until(g_round_due);
    else if (now - g_round_due > std::chrono::duration_cast<Clock::duration>(ROUND)) g_round_due = now;   // behind: resync
    g_held_rounds++;
    const unsigned loads = ff7_savestate_loads_applied();
    const bool loaded = loads != g_loads_seen;
    g_loads_seen = loads;
    ff7_pad_state st;
    std::memset(&st, 0, sizeof st);
    ff7_platform_pad_state(0, &st);   // the read the capture step (and so the menu) sees; the game reads nothing here
    ffnx_recomp::test_m3_frame();
    ff7_quickmenu_frame();
    switch (g_pause.round(g_pause_on && g_menu.is_open(), loaded)) {
    case ff7qm::Pause::HOLD:
        newRenderer.ff7rPresentHeld();
        return true;
    case ff7qm::Pause::STEP:
        end_hold_time();
        say("[quickmenu] pause: a state was loaded: one game frame runs to draw it, then the game is held again "
            "(sound stays off)");
        return false;
    case ff7qm::Pause::RESUME:
        on_resume();
        return false;
    default:
        return false;
    }
}

}  // namespace

// FFNx common_flip (nx-0013), game thread: at the end of each presented frame, then once per round while held.
// 1: the game is held (call again after the safe point); 0: the flip returns to the game.
extern "C" int ff7r_pause_hold(void) {
    if (!g_rounds) {   // the end of a game frame
        if (!g_pause.sound_off() && !(g_pause_on && g_menu.is_open())) return 0;   // the usual case: nothing to do
        g_loads_seen = ff7_savestate_loads_applied();
        switch (g_pause.frame_end(g_pause_on && g_menu.is_open(), newRenderer.ff7rFrameShown())) {
        case ff7qm::Pause::PAUSE: on_pause("paused"); break;
        case ff7qm::Pause::REPAUSE: on_pause("again"); break;
        case ff7qm::Pause::RESUME: on_resume(); return 0;
        default: return 0;   // not yet: a sped-up frame that was not shown (the next drawn one is held)
        }
    }
    g_rounds = round();
    return g_rounds ? 1 : 0;
}

// 1 while the menu holds the game (or runs the one frame of a state loaded in the hold): its sound is paused. The
// Switch's focus park (nx_platform.c) leaves the sound paused at its resume then; the M3 fixture checks it.
extern "C" int ff7_quickmenu_paused(void) { return g_pause.sound_off() ? 1 : 0; }

// How many times the menu has started holding the game (the M3 fixture: held again after a load's frame).
extern "C" unsigned ff7_quickmenu_holds(void) { return g_holds; }

// Milliseconds the menu has held the game since the start (the movie clocks leave them out: FFNx movies.cpp and
// movies_no_ffmpeg.cpp).
extern "C" long long ff7_game_paused_ms(void) {
    const long long since = g_held_since_ms.load();
    return g_paused_ms_done.load() + (since >= 0 ? steady_ms() - since : 0);
}
