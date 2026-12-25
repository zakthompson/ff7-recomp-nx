// quickmenu.h - the in-game quick menu's state machine (M3 Task 11, spec 6.8: it replaces Android's touch deck).
// Header only and pure: no FFNx, no ImGui, no renderer. src/ffnx_port/quickmenu.cpp runs it once a frame on the game
// thread with the real targets and draws what it holds through FFNx's ImGui overlay (drawing only reads this state, so
// the menu works the same with the headless Noop renderer); tests/ffnx_port/test_quickmenu.cpp runs it with stubs.
//
// Rows, in this order: Save state, Load state (each opens a slot picker, slots 1-10), Speed 1x/2x/3x, Random battles
// on/off, Battle enhancement on/off, Auto battle on/off, Game menu, Quit to launcher, Quit to hbmenu (M4a-R2). Up/down move (wrapping), OK
// (A) chooses, B goes back (the picker) or closes the menu, Plus closes it. In the picker any direction steps the slot,
// OK saves or loads it and returns to the list. Speed, random battles, battle enhancement and auto battle toggle and leave
// the menu open; Game menu closes it when the game's menu can open; the two Quits do not come back.
//
// The pause (Pause below): while the menu is open the game is held, unless FF7_QUICKMENU_PAUSE=0 (pause_from).
#pragma once
#include <cstdarg>
#include <cstdio>

namespace ff7qm {

enum Item : int { SAVE, LOAD, SPEED, BATTLES, ENHANCE, AUTO, GAME_MENU, QUIT_LAUNCHER, QUIT_HBMENU, N_ITEMS };

// The two Quits' targets: Targets::quit's argument. They equal ff7_boot.h's FF7_EXIT_TO_* (quickmenu.cpp asserts it;
// this header stays free of ff7_boot.h for the header-only test).
constexpr int EXIT_LAUNCHER = 1, EXIT_HBMENU = 2;
constexpr int N_SLOTS = 10;   // ff7_savestate.h FF7_SS_SLOTS

// The space between the lines, in ImGui's units (the screen is 360 or a little more of them high, whatever its size):
// ImGui's own 4 for the list, less while the slot picker stands in it, so that all of its lines are on the screen at once.
// ImGui gives the window at most the screen less 3 above and below; what is beyond that would have to be scrolled to.
constexpr int LINE = 13, LINE_GAP = 4, PICKER_GAP = 2;
constexpr int window_height(int lines, int gap) {   // title bar, padding, the lines, the separator, the buttons' line
    return (LINE + 6) + 2 * 8 + lines * (LINE + gap) + (1 + gap) + LINE;
}
static_assert(window_height(N_ITEMS, LINE_GAP) <= 354 && window_height(N_ITEMS + N_SLOTS, PICKER_GAP) <= 354,
              "the quick menu is higher than the screen");

// The menu's buttons: XInput bits in the game's default meaning (src/nx/nx_pad_map.c, Nintendo layout: A is 0x2000,
// the game's OK; B is 0x1000, its cancel).
constexpr unsigned short B_UP = 0x0001, B_DOWN = 0x0002, B_LEFT = 0x0004, B_RIGHT = 0x0008, B_PLUS = 0x0010,
                         B_OK = 0x2000, B_BACK = 0x1000;

// The name each item logs under ("[quickmenu] <name>: ...").
inline const char *item_name(int item) {
    static const char *const k[N_ITEMS] = { "save state", "load state", "speed", "random battles", "battle enhancement",
                                            "auto battle", "game menu", "quit to launcher", "quit to hbmenu" };
    return item >= 0 && item < N_ITEMS ? k[item] : "?";
}

// The two Quits' row labels (quickmenu.cpp's menu window); nullptr for the other rows.
inline const char *quit_label(int item) {
    return item == QUIT_LAUNCHER ? "Quit to launcher" : item == QUIT_HBMENU ? "Quit to hbmenu" : nullptr;
}

// What the items do (quickmenu.cpp: the save states, the boosters, the pad, exit). Each item's own log line is its
// target's ("[quickmenu] <item>: ..."); the menu logs opening, closing and the picker.
struct Targets {
    void (*save)(int slot);         // ask for a save into the slot (serviced at the next frame's safe point)
    void (*load)(int slot);         // ask for a load of it
    void (*speed)();                // the speed booster's next step
    void (*battles)();              // random battles on/off
    void (*enhance)();              // battle enhancement on/off
    void (*auto_battle)();          // auto battle on/off
    bool (*game_menu)();            // true: the game's menu will open once the pad is released; false: it cannot here
    void (*quit)(int target);       // EXIT_LAUNCHER or EXIT_HBMENU; does not return in the game (exit)
    void (*capture)(int on);        // ff7_pad_capture: 1 the menu has the pad, 0 give it back (after a full release)
    int (*current_slot)();          // the slot the picker starts on
    void (*refresh_slots)();        // the picker opens: read the slots' labels again (may be null)
    void (*note)(const char *line); // a log line
};

// The switches (quickmenu.cpp reads them once, at the first frame): FF7_QUICKMENU and FF7_QUICKMENU_OVERLAY, each on
// unless it is "0". combo: the open combo is set (ff7_pad_set_combo). overlay: FFNx's overlay gets this file's host, so
// the menu window, the booster icons and the achievement banner draw; off, the overlay is never started for them.
// FF7_QUICKMENU=0 turns both off; FF7_QUICKMENU_OVERLAY=0 only the overlay (the combo still opens the menu, undrawn).
struct Switches { bool combo, overlay; };
inline Switches switches_from(const char *quickmenu, const char *overlay) {
    const bool combo = !(quickmenu && quickmenu[0] == '0' && !quickmenu[1]);
    return { combo, combo && !(overlay && overlay[0] == '0' && !overlay[1]) };
}

// FF7_QUICKMENU_PAUSE (read once with the switches above): on unless it is "0". Off, the menu does not pause the game
// (the behaviour before the pause existed: the game runs on behind it, only the pad held from it).
inline bool pause_from(const char *v) { return !(v && v[0] == '0' && !v[1]); }

// The game's driver modes by name, for the pause's log lines (FFNx common.h's MODE_* order).
inline const char *mode_name(int mode) {
    static const char *const k[] = { "field", "battle", "world map", "menu", "highway", "chocobo race", "snowboard",
                                     "condor", "submarine", "coaster", "cd check", "exit", "swirl", "game over",
                                     "ending movie", "credits", "intro", "card game", "unknown", "after battle",
                                     "main menu" };
    return mode >= 0 && mode < (int)(sizeof k / sizeof k[0]) ? k[mode] : "?";
}

// The pause's state machine (quickmenu.cpp's ff7r_pause_hold runs it; tests/ffnx_port/test_quickmenu.cpp tests it).
// While the menu is open (and FF7_QUICKMENU_PAUSE is on) the game thread does not go back to the game at the end of a
// frame (FFNx's common_flip, patches/ffnx/nx-0013): it holds there in rounds, each one re-presenting the last picture
// with the menu over it, reading the pad and running the menu, with the save-state safe point between rounds. It is
// held only at the end of a frame that was drawn and presented: a sped-up frame the booster skipped left the picture
// of an earlier frame and queued work the next presented frame would run, so the hold waits for a drawn one. A state
// loaded in the hold lets one game frame run so the loaded state's picture is drawn, then holds again (the sound stays
// off across that frame). Sound and rumble are off from the hold to the resume.
class Pause {
public:
    enum Act {
        RUN,       // nothing changes: the game runs on (or still waits for a drawn frame to hold at)
        PAUSE,     // the game stops now: say so, sound and rumble off, then the first round
        REPAUSE,   // stops again after a loaded state's frame (the sound is still off), then a round
        HOLD,      // a round is done and the game stays stopped: present the held picture, another round
        STEP,      // a state was loaded in the round: one game frame runs to draw it (the sound stays off)
        RESUME,    // the game runs again: say so, sound on
    };
    // At the end of a game frame. wanted: the pause is on and the menu is open; shown: this frame was drawn and
    // presented (not skipped by the speed booster).
    Act frame_end(bool wanted, bool shown) {
        switch (state_) {
        case RUNNING:
            if (!wanted || !shown) return RUN;
            state_ = HELD;
            return PAUSE;
        case STEPPING:
            if (!wanted) { state_ = RUNNING; return RESUME; }
            if (!shown) return RUN;
            state_ = HELD;
            return REPAUSE;
        default:
            return HOLD;
        }
    }
    // After a round's menu frame. loaded: a state was applied at the safe point before this round.
    Act round(bool wanted, bool loaded) {
        if (state_ != HELD) return RUN;
        if (!wanted) { state_ = RUNNING; return RESUME; }
        if (loaded) { state_ = STEPPING; return STEP; }
        return HOLD;
    }
    bool held() const { return state_ == HELD; }            // the game thread is in the hold's rounds
    bool sound_off() const { return state_ != RUNNING; }    // from PAUSE to RESUME, a loaded state's frame included

private:
    enum State { RUNNING, HELD, STEPPING };
    State state_ = RUNNING;
};

class Menu {
public:
    explicit Menu(const Targets &t) : t_(t) {}

    // Once a frame. buttons: the menu's view of pad 0 (ff7_pad_menu_buttons: never masked); combo: the open combo fired
    // since the last frame (ff7_pad_take_combo).
    void frame(unsigned short buttons, bool combo) {
        const unsigned short pressed = static_cast<unsigned short>(buttons & ~prev_);
        prev_ = buttons;   // the combo's own buttons are already down when it opens: they are not presses in the menu
        if (!open_) {
            if (combo) open_menu();
            return;
        }
        if (picking_) { pick(pressed); return; }
        if (pressed & B_UP) row_ = (row_ + N_ITEMS - 1) % N_ITEMS;
        else if (pressed & B_DOWN) row_ = (row_ + 1) % N_ITEMS;
        else if (pressed & B_OK) choose();
        else if (pressed & B_BACK) close("B");
        else if (pressed & B_PLUS) close("Plus");
    }

    // The menu closes (a caller's reason: the logs say why) and gives the pad back.
    void close(const char *why) {
        if (!open_) return;
        open_ = picking_ = false;
        t_.capture(0);
        say("[quickmenu] close (%s)", why);
    }

    bool is_open() const { return open_; }
    int row() const { return row_; }
    bool picking() const { return picking_; }
    int slot() const { return slot_; }

private:
    void open_menu() {
        open_ = true;
        picking_ = false;
        row_ = SAVE;
        t_.capture(1);
        say("[quickmenu] open");
    }

    void choose() {
        switch (row_) {
        case SAVE: case LOAD: {
            int s = t_.current_slot ? t_.current_slot() : 1;
            slot_ = s >= 1 && s <= N_SLOTS ? s : 1;
            picking_ = true;
            if (t_.refresh_slots) t_.refresh_slots();
            say("[quickmenu] %s: pick a slot (starting on slot %d)", item_name(row_), slot_);
            break;
        }
        case SPEED: t_.speed(); break;
        case BATTLES: t_.battles(); break;
        case ENHANCE: t_.enhance(); break;
        case AUTO: t_.auto_battle(); break;
        case GAME_MENU: if (t_.game_menu()) close("game menu"); break;
        case QUIT_LAUNCHER: t_.quit(EXIT_LAUNCHER); break;
        case QUIT_HBMENU: t_.quit(EXIT_HBMENU); break;
        default: break;
        }
    }

    void pick(unsigned short pressed) {
        if (pressed & (B_LEFT | B_UP)) slot_ = slot_ == 1 ? N_SLOTS : slot_ - 1;
        else if (pressed & (B_RIGHT | B_DOWN)) slot_ = slot_ == N_SLOTS ? 1 : slot_ + 1;
        else if (pressed & B_OK) {
            picking_ = false;
            if (row_ == SAVE) t_.save(slot_);
            else t_.load(slot_);
        } else if (pressed & B_BACK) {
            picking_ = false;
            say("[quickmenu] %s: no slot chosen (B)", item_name(row_));
        } else if (pressed & B_PLUS) close("Plus");
    }

    __attribute__((format(printf, 2, 3))) void say(const char *fmt, ...) {
        if (!t_.note) return;
        char line[160];
        va_list ap;
        va_start(ap, fmt);
        std::vsnprintf(line, sizeof line, fmt, ap);
        va_end(ap);
        t_.note(line);
    }

    Targets t_;
    unsigned short prev_ = 0;
    bool open_ = false, picking_ = false;
    int row_ = SAVE, slot_ = 1;
};

}  // namespace ff7qm
