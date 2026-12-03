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
// the last pressed; names in ff7_pad_capture.h).
// Horizon behaviour (the combo on the console's pads, the legibility at 1080p and 4K, Quit to hbmenu) is PROVISIONAL
// until console check Q-M3-9.
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>
#include "common.h"
#include "globals.h"
#include "log.h"
#include "ff7.h"
#include "overlay.h"
#include "ff7_savestate.h"
#include "ff7_pad_common.h"
#include "ff7_pad_capture.h"
#include "quickmenu.h"

extern "C" {
void ff7_boosters_command(int cmd);                                       // boosters.cpp: 1 speed, 4 battles, 5 enhancement
double ff7_booster_speed_x();
int ff7_booster_slow();
int ff7_booster_no_encounters();
int ff7_booster_battle_on();
unsigned ff7_achievements_last(char *title, unsigned size, unsigned *points);   // achievements.cpp
void ff7_platform_pad_inject(unsigned short buttons);                     // the platform layer
void ff7_teardown(const char *why);                                       // src/host/ff7_boot.c
}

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

int driver_mode() { struct game_mode *m = getmode_cached(); return m ? (int)m->driver_mode : -1; }

// ---- the targets ----

void do_save(int slot) {
    say("[quickmenu] save state: slot %d (asked for; taken at the next frame's safe point)", slot);
    ff7_savestate_set_slot(slot);   // Minus+L / Minus+R use the slot chosen here from now on
    char name[8];
    std::snprintf(name, sizeof name, "%d", slot);
    ff7_savestate_request(0, name);
}

void do_load(int slot) {
    say("[quickmenu] load state: slot %d (asked for; applied at a later frame's safe point)", slot);
    ff7_savestate_set_slot(slot);
    char name[8];
    std::snprintf(name, sizeof name, "%d", slot);
    ff7_savestate_request(1, name);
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

// Quit: exit(0) from the game thread. On the Switch that exit goes through the teardown and back to hbmenu (nx_exit.c:
// the game thread's exit is handed to the main thread, which owns the process's end: ruling M3-R3, no dialog). On the
// Mac nothing hooks exit, so the teardown is called first, as the M3 fixture's own exit does.
void do_quit() {
    say("[quickmenu] quit: exit(0) from the game thread (mode %d)", driver_mode());
    std::fflush(stderr);
#ifndef __SWITCH__
    ff7_teardown("quickmenu quit");
#endif
    std::exit(0);
}

void do_capture(int on) { ff7_pad_capture(on); }
int current_slot() { return ff7_savestate_current_slot(); }

// The picker's rows: each slot's place and time, read when the picker opens (a file header each: not every frame).
std::string g_slot_text[ff7qm::N_SLOTS];
void refresh_slots() {
    for (int k = 1; k <= ff7qm::N_SLOTS; k++) {
        ff7_slot_info si;
        std::memset(&si, 0, sizeof si);
        char b[96];
        if (ff7_savestate_slot_info(k, &si) != 0 || !si.exists) {
            std::snprintf(b, sizeof b, "empty");
        } else {
            char when[32] = "";
            const time_t t = (time_t)si.mtime;
            struct tm tm;
            if (localtime_r(&t, &tm)) std::strftime(when, sizeof when, "%d %b %H:%M", &tm);
            std::snprintf(b, sizeof b, "%s  %s", si.label[0] ? si.label : "?", when);
        }
        g_slot_text[k - 1] = b;
    }
}

const ff7qm::Targets k_targets = { do_save, do_load, do_speed, do_battles, do_enhance, do_game_menu, do_quit, do_capture,
                                   current_slot, refresh_slots, note };
ff7qm::Menu g_menu(k_targets);
bool g_inited;
bool g_overlay;   // the overlay host is set (FF7_QUICKMENU / FF7_QUICKMENU_OVERLAY)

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
    return ff7_booster_speed_x() > 1.01 || ff7_booster_slow() || ff7_booster_no_encounters() || ff7_booster_battle_on();
}

// ---- the overlay host (FFNx overlay.h) ----

bool host_want() { return g_menu.is_open() || boosters_on() || banner_on(); }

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
    case ff7qm::GAME_MENU: return "Game menu";
#ifdef __SWITCH__
    case ff7qm::QUIT: return "Quit to hbmenu";
#else
    case ff7qm::QUIT: return "Quit";
#endif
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
}

void draw_icons() {
    std::string badges[4];
    int n = 0;
    if (ff7_booster_speed_x() > 1.01 || ff7_booster_slow()) badges[n++] = "Speed " + speed_text();
    if (ff7_booster_no_encounters()) badges[n++] = "No random battles";
    if (ff7_booster_battle_on()) badges[n++] = "Battle+";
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

void host_draw() {
    if (g_menu.is_open()) draw_menu();
    else g_focus = -1;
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
        say("[quickmenu] on: open with %s (buttons 0x%04X held, then 0x%04X pressed; FF7_QUICKMENU_COMBO; FF7_QUICKMENU=0 "
            "turns it off)", used, hold, press);
    }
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

// Once a frame on the game thread (companion_off.cpp's ff7_companion_frame, after the boosters and achievements).
extern "C" void ff7_quickmenu_frame(void) {
    if (!g_inited) init();
    const bool combo = ff7_pad_take_combo() != 0;
    g_menu.frame(ff7_pad_menu_buttons(), combo);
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
