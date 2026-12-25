// hotkeys.h - what a hotkey's click does (upstream 2.0.57, #149; the clicks and the settings: src/host/ff7_hotkeys.h). Header only and
// pure, as quickmenu.h: quickmenu.cpp runs it once a frame on the game thread, tests/nx/test_hotkeys.py with stubs.
//
// A click does what the quick menu's line does, at once, but for one: "Load state" would throw away what was played since the last
// save, and in the quick menu it takes a slot and an OK. Here the first click asks, and only a second one within ASK_MS loads the
// slot that was asked about. A click before READ_MS is no answer (nobody has read the question yet): it changes nothing. Anything else
// that happens meanwhile ends the question: another hotkey, the quick menu, a loaded state.
#pragma once
#include "ff7_hotkeys.h"

namespace ff7hk {

constexpr long long ASK_MS = 3000, READ_MS = 400;   // wall clock, from the frame after the click, when the question is on the screen

struct Targets {
    void (*run)(int action, int slot);   // the action; slot: the one to save or load, else 0
    int (*current_slot)();               // the slot the quick menu starts on
    bool (*slot_filled)(int slot);       // (an empty one is not asked about: the load says that it is empty)
    void (*ask)(int slot);               // "load it?" on the screen
    void (*ask_end)();                   // the question is over
};

class Hotkeys {
public:
    explicit Hotkeys(const Targets &t) : t_(t) {}
    unsigned short button[FF7_HK_N] = {};   // each action's, 0: none

    // Once a frame. pressed: the clicks since the last one (ff7_pad_take_hotkeys); loads: ff7_savestate_loads_applied.
    void frame(unsigned short pressed, bool menu_open, unsigned loads, long long now_ms) {
        const bool other = menu_open || loads != loads_;
        loads_ = loads;
        if (asked_ && new_) { new_ = false; asked_ms_ = now_ms; }
        if (asked_ && (other || now_ms - asked_ms_ > ASK_MS)) end();
        if (other) return;
        for (int a = 0; a < FF7_HK_N; a++) if (pressed & button[a]) act(a, now_ms);
    }
    bool asking() const { return asked_ != 0; }
    void drop() { if (asked_) end(); }   // the question can no longer be read

private:
    void act(int a, long long now_ms) {
        const int slot = a == FF7_HK_SAVE || a == FF7_HK_LOAD ? t_.current_slot() : 0;
        const bool yes = a == FF7_HK_LOAD && asked_ == slot;
        if (yes && now_ms - asked_ms_ < READ_MS) return;
        if (asked_) end();
        if (a == FF7_HK_LOAD && !yes && t_.slot_filled(slot)) {
            asked_ = slot;
            asked_ms_ = now_ms;
            new_ = true;
            t_.ask(slot);
            return;
        }
        t_.run(a, slot);
    }
    void end() { asked_ = 0; t_.ask_end(); }

    Targets t_;
    unsigned loads_ = 0;
    int asked_ = 0;              // the slot of the question, 0: none
    bool new_ = false;           // asked in the last frame
    long long asked_ms_ = 0;
};

}  // namespace ff7hk
