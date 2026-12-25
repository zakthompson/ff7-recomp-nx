// test_quickmenu.cpp - the in-game quick menu's state machine (src/ffnx_port/quickmenu.h; M3 Task 11), with every target
// stubbed: opening and closing, the rows in order, the slot picker, each item calling its target exactly once, and the
// pause's state machine (Pause: when the game is held, stepped after a load and resumed).
// No FFNx, no ImGui, no renderer: the drawing (quickmenu.cpp's overlay window) only reads this state.
// Built and run by tools/test_ffnx_abi.sh.
#include "quickmenu.h"
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

static int g_fail;
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); g_fail++; } } while (0)

namespace {

struct Calls {
    int save, load, speed, battles, enhance, auto_battle, game_menu, quit, refresh;
    int save_slot, load_slot;
    std::vector<int> quit_targets;     // every quit(target) in order
    std::vector<int> capture;          // every ff7_pad_capture(on) in order
    std::vector<std::string> notes;    // the log lines
} g;
bool g_menu_ok = true;                 // what the game-menu target answers (false: not here, e.g. in a battle)
int g_cur_slot = 3;

void t_save(int s) { g.save++; g.save_slot = s; }
void t_load(int s) { g.load++; g.load_slot = s; }
void t_speed() { g.speed++; }
void t_battles() { g.battles++; }
void t_enhance() { g.enhance++; }
void t_auto() { g.auto_battle++; }
bool t_game_menu() { g.game_menu++; return g_menu_ok; }
void t_quit(int target) { g.quit++; g.quit_targets.push_back(target); }
void t_capture(int on) { g.capture.push_back(on); }
int t_current_slot() { return g_cur_slot; }
void t_refresh() { g.refresh++; }
void t_note(const char *l) { g.notes.push_back(l); }

const ff7qm::Targets k_targets = { t_save, t_load, t_speed, t_battles, t_enhance, t_auto, t_game_menu, t_quit,
                                   t_capture, t_current_slot, t_refresh, t_note };

using namespace ff7qm;
constexpr unsigned short MINUS = 0x0020, PLUS = 0x0010;

// one press: a frame with the button down, a frame with it up
void tap(Menu &m, unsigned short b) { m.frame(b, false); m.frame(0, false); }
// the open combo as ff7_pad_common reports it: Minus held, then Plus (the frame the combo fired), then both let go
void open(Menu &m) { m.frame(MINUS, false); m.frame(MINUS | PLUS, true); m.frame(0, false); }
void reset() { g = Calls(); }
bool only(int Calls::*which) {   // which target was called once and every other one never
    int Calls::*all[] = { &Calls::save, &Calls::load, &Calls::speed, &Calls::battles, &Calls::enhance,
                           &Calls::auto_battle, &Calls::game_menu, &Calls::quit };
    for (int Calls::*p : all) if (g.*p != (p == which ? 1 : 0)) return false;
    return true;
}
int last_capture() { return g.capture.empty() ? -1 : g.capture.back(); }
bool noted(const char *s) {
    for (const std::string &l : g.notes) if (l.find(s) != std::string::npos) return true;
    return false;
}

// quickmenu_combo (the menu's side): only the combo opens it; the combo's own held Plus does not close it again
void test_open_close() {
    reset();
    Menu m(k_targets);
    CHECK(!m.is_open());
    m.frame(PLUS, false); m.frame(0, false);          // Plus alone (ff7_pad_common reports no combo)
    CHECK(!m.is_open());
    m.frame(MINUS, false);
    m.frame(MINUS | PLUS, true);
    CHECK(m.is_open() && m.row() == SAVE && !m.picking());
    m.frame(MINUS | PLUS, false);                      // still held: nothing happens
    CHECK(m.is_open());
    m.frame(0, false);
    CHECK(m.is_open() && noted("[quickmenu] open"));
    CHECK(last_capture() == 1);   // the pad stays the menu's
    tap(m, B_BACK);                                    // B closes it
    CHECK(!m.is_open() && last_capture() == 0 && noted("[quickmenu] close"));
    open(m);
    CHECK(m.is_open());
    tap(m, PLUS);                                      // so does Plus
    CHECK(!m.is_open() && last_capture() == 0);
    CHECK(only(nullptr));                              // opening and closing call no item
}

// the rows, in the spec's order, wrap at both ends
void test_rows() {
    reset();
    Menu m(k_targets);
    open(m);
    const Item order[] = { SAVE, LOAD, SPEED, BATTLES, ENHANCE, AUTO, GAME_MENU, QUIT_LAUNCHER, QUIT_HBMENU };
    CHECK(N_ITEMS == 9);
    for (int i = 0; i < N_ITEMS; i++) { CHECK(m.row() == order[i]); tap(m, B_DOWN); }
    CHECK(m.row() == SAVE);
    tap(m, B_UP);
    CHECK(m.row() == QUIT_HBMENU);
    CHECK(std::strcmp(item_name(SAVE), "save state") == 0);
    CHECK(std::strcmp(item_name(AUTO), "auto battle") == 0);
    CHECK(std::strcmp(item_name(QUIT_LAUNCHER), "quit to launcher") == 0);
    CHECK(std::strcmp(item_name(QUIT_HBMENU), "quit to hbmenu") == 0);
    CHECK(only(nullptr));
}

// quickmenu_actions: each item calls its target exactly once
void test_actions() {
    // Save state: OK opens the slot picker on the current slot; left/right pick; OK saves that slot (once)
    reset();
    Menu m(k_targets);
    open(m);
    tap(m, B_OK);
    CHECK(m.picking() && m.slot() == 3 && g.refresh == 1 && g.save == 0);
    tap(m, B_LEFT); tap(m, B_LEFT);
    CHECK(m.slot() == 1);
    tap(m, B_LEFT);                                    // wraps: 1 -> 10
    CHECK(m.slot() == N_SLOTS);
    tap(m, B_RIGHT);
    CHECK(m.slot() == 1);
    tap(m, B_OK);
    CHECK(only(&Calls::save) && g.save_slot == 1 && !m.picking() && m.is_open());   // back on the list, still open
    tap(m, B_OK);                                      // the picker again; B leaves it without saving
    CHECK(m.picking());
    tap(m, B_BACK);
    CHECK(!m.picking() && m.is_open() && only(&Calls::save));

    // Load state
    reset();
    tap(m, B_DOWN);
    CHECK(m.row() == LOAD);
    tap(m, B_OK);
    CHECK(m.picking() && m.slot() == 3);
    tap(m, B_DOWN);                                    // up/down pick too
    CHECK(m.slot() == 4);
    tap(m, B_OK);
    CHECK(only(&Calls::load) && g.load_slot == 4 && m.is_open());

    // Speed, random battles, battle enhancement, auto battle: one call per OK, the menu stays open
    reset();
    tap(m, B_DOWN); tap(m, B_OK);
    CHECK(m.row() == SPEED && only(&Calls::speed) && m.is_open());
    reset();
    tap(m, B_DOWN); tap(m, B_OK);
    CHECK(m.row() == BATTLES && only(&Calls::battles) && m.is_open());
    reset();
    tap(m, B_DOWN); tap(m, B_OK);
    CHECK(m.row() == ENHANCE && only(&Calls::enhance) && m.is_open());
    reset();
    tap(m, B_DOWN); tap(m, B_OK);
    CHECK(m.row() == AUTO && only(&Calls::auto_battle) && m.is_open());

    // Game menu where the game's menu cannot open (the target says no): called once, the quick menu stays
    reset();
    g_menu_ok = false;
    tap(m, B_DOWN); tap(m, B_OK);
    CHECK(m.row() == GAME_MENU && only(&Calls::game_menu) && m.is_open());
    // where it can: called once, the quick menu closes and gives the pad back (the press waits for the release)
    reset();
    g_menu_ok = true;
    tap(m, B_OK);
    CHECK(only(&Calls::game_menu) && !m.is_open() && last_capture() == 0);

    // Quit to hbmenu (the last row): once, with its target
    reset();
    open(m);
    tap(m, B_UP);
    CHECK(m.row() == QUIT_HBMENU);
    tap(m, B_OK);
    CHECK(only(&Calls::quit) && g.quit_targets.size() == 1 && g.quit_targets[0] == EXIT_HBMENU);

    // a held OK is one press: no repeat
    reset();
    Menu m2(k_targets);
    open(m2);
    tap(m2, B_DOWN); tap(m2, B_DOWN);
    for (int i = 0; i < 10; i++) m2.frame(B_OK, false);
    m2.frame(0, false);
    CHECK(only(&Calls::speed));
    // closed: buttons do nothing
    reset();
    tap(m2, B_BACK);
    tap(m2, B_OK); tap(m2, B_DOWN); tap(m2, B_OK);
    CHECK(only(nullptr) && !m2.is_open());
}

// quickmenu_quit_targets: rows 7 and 8 are Quit to launcher and Quit to hbmenu (M4a-R2), each calling quit once with
// its own target
void test_quit_targets() {
    CHECK(QUIT_LAUNCHER == 7 && QUIT_HBMENU == 8);
    CHECK(std::strcmp(quit_label(QUIT_LAUNCHER), "Quit to launcher") == 0);
    CHECK(std::strcmp(quit_label(QUIT_HBMENU), "Quit to hbmenu") == 0);
    CHECK(EXIT_LAUNCHER == 1 && EXIT_HBMENU == 2);
    reset();
    Menu m(k_targets);
    open(m);
    for (int i = 0; i < QUIT_LAUNCHER; i++) tap(m, B_DOWN);
    CHECK(m.row() == QUIT_LAUNCHER);
    tap(m, B_OK);
    CHECK(only(&Calls::quit) && g.quit_targets.size() == 1 && g.quit_targets[0] == EXIT_LAUNCHER);
    reset();
    Menu m2(k_targets);
    open(m2);
    tap(m2, B_UP);                                     // wraps from the first row to the last
    CHECK(m2.row() == QUIT_HBMENU);
    tap(m2, B_OK);
    CHECK(only(&Calls::quit) && g.quit_targets.size() == 1 && g.quit_targets[0] == EXIT_HBMENU);
}

// the switches (quickmenu.cpp's init): FF7_QUICKMENU=0 turns off the combo and the overlay host (no menu, icons or
// banner); FF7_QUICKMENU_OVERLAY=0 turns off the overlay host alone (no icons, no banner, no menu window)
void test_switches() {
    Switches w = switches_from(nullptr, nullptr);
    CHECK(w.combo && w.overlay);                       // the default: both on
    w = switches_from("1", "1");
    CHECK(w.combo && w.overlay);
    w = switches_from("", "");
    CHECK(w.combo && w.overlay);
    w = switches_from("0", nullptr);
    CHECK(!w.combo && !w.overlay);                     // the quick menu off: no host either
    w = switches_from("0", "1");
    CHECK(!w.combo && !w.overlay);
    w = switches_from(nullptr, "0");
    CHECK(w.combo && !w.overlay);                      // the overlay off: the combo still opens the (undrawn) menu
    w = switches_from("1", "0");
    CHECK(w.combo && !w.overlay);
}

// the pause (quickmenu.cpp's ff7r_pause_hold): held only at the end of a drawn frame while the menu is open, released
// when it closes; a state loaded in the hold runs one frame (sound still off) and holds again
void test_pause() {
    CHECK(pause_from(nullptr) && pause_from("") && pause_from("1") && pause_from("00"));
    CHECK(!pause_from("0"));                           // FF7_QUICKMENU_PAUSE=0: the old, non-pausing behaviour
    CHECK(std::strcmp(mode_name(0), "field") == 0 && std::strcmp(mode_name(1), "battle") == 0 &&
          std::strcmp(mode_name(2), "world map") == 0 && std::strcmp(mode_name(20), "main menu") == 0);
    CHECK(std::strcmp(mode_name(-1), "?") == 0 && std::strcmp(mode_name(99), "?") == 0);

    Pause p;
    CHECK(!p.held() && !p.sound_off());
    CHECK(p.frame_end(false, true) == Pause::RUN);     // the menu closed: frames run on
    CHECK(p.round(true, false) == Pause::RUN);         // a round outside the hold does nothing
    CHECK(p.frame_end(true, false) == Pause::RUN);     // open, but a sped-up frame that was not shown: wait
    CHECK(!p.held() && !p.sound_off());
    CHECK(p.frame_end(true, true) == Pause::PAUSE);    // the next drawn frame: held
    CHECK(p.held() && p.sound_off());
    for (int i = 0; i < 5; i++) CHECK(p.round(true, false) == Pause::HOLD);   // rounds while the menu stays open
    CHECK(p.round(false, false) == Pause::RESUME);     // closed: the game runs again
    CHECK(!p.held() && !p.sound_off());
    CHECK(p.frame_end(false, true) == Pause::RUN);

    // a load in the hold: one frame runs (sound off), then held again at the end of a drawn frame
    CHECK(p.frame_end(true, true) == Pause::PAUSE);
    CHECK(p.round(true, true) == Pause::STEP);
    CHECK(!p.held() && p.sound_off());
    CHECK(p.frame_end(true, false) == Pause::RUN);     // that frame was skipped (sped up): one more
    CHECK(!p.held() && p.sound_off());
    CHECK(p.frame_end(true, true) == Pause::REPAUSE);
    CHECK(p.held() && p.sound_off());
    CHECK(p.round(true, false) == Pause::HOLD);
    // a load and the close in one round: the close wins (no frame is held back for the picture)
    CHECK(p.round(false, true) == Pause::RESUME);
    CHECK(!p.held() && !p.sound_off());
    // the menu closed during the loaded state's frame: resumed at that frame's end
    CHECK(p.frame_end(true, true) == Pause::PAUSE);
    CHECK(p.round(true, true) == Pause::STEP);
    CHECK(p.frame_end(false, true) == Pause::RESUME);
    CHECK(!p.held() && !p.sound_off());
    // the pause switched off (wanted is never true): never held
    Pause off;
    for (int i = 0; i < 3; i++) CHECK(off.frame_end(false, true) == Pause::RUN);
    CHECK(!off.held() && !off.sound_off());
}

}  // namespace

int main() {
    test_open_close();
    test_rows();
    test_actions();
    test_quit_targets();
    test_switches();
    test_pause();
    if (g_fail) { std::fprintf(stderr, "test_quickmenu: %d FAILED\n", g_fail); return 1; }
    std::printf("test_quickmenu: ok\n");
    return 0;
}
