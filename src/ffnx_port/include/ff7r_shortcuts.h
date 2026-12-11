// ff7r_shortcuts.h - FF7Recomp nx (nx-0015, M4b-R42): FFNx's gamepad shortcuts (gamehacks.cpp, XInput branch) fire on a
// press, not on every frame a button is held. Header only, no FFNx or Windows headers (tests/ffnx_port/test_shortcuts.cpp).
//
// FFNx tested held buttons once per game frame and its only guard was a 30-frame lockout (holdInput) that re-armed only
// when the pad went idle. A press held past 30 frames fired on every frame, and the frames shrink as the frame rate and
// the speed hack itself rise (120 FPS x 2 speed: 30 frames = 125 ms), so one tap of R1 stepped the speed several times,
// and L3 held as a chord flipped the shortcut mode on every frame (Q-M4b-4 F3).
// Here each shortcut fires on the frame its combo becomes held; a held L1/R1 (the speed steps) repeats on wall-clock time,
// first after FIRST_REPEAT_MS, then every REPEAT_EVERY_MS; toggles (L3, L2/R2, Circle, Triangle, Square, Cross,
// Back+Start, Start in a movie) never repeat. No toggle for this: it is a bug fix back to one step per press.
#pragma once
#include <cstdint>

namespace ff7r_shortcuts {

constexpr uint64_t FIRST_REPEAT_MS = 400, REPEAT_EVERY_MS = 150;

// XInput button bits (the values of src/ffnx_port/include/Xinput.h, spelled here so the test needs no Windows headers)
constexpr uint16_t START = 0x0010, BACK = 0x0020, L3 = 0x0040, L1 = 0x0100, R1 = 0x0200,
                   A = 0x1000, B = 0x2000, X = 0x4000, Y = 0x8000;

// The shortcut a held state selects, in the order of gamehacks.cpp's XInput chain (the first that matches wins).
enum Combo : int { NONE = -1, SOFT_RESET, SPEED_UP, SPEED_DOWN, SPEEDHACK, BATTLES, AUTO_ATTACK, SKIP_MOVIES, BOOST };

inline Combo pick(uint16_t buttons, bool trigger)
{
    if ((buttons & BACK) && (buttons & START)) return SOFT_RESET;
    if (buttons & R1) return SPEED_UP;
    if (buttons & L1) return SPEED_DOWN;
    if (trigger) return SPEEDHACK;
    if (buttons & B) return BATTLES;
    if (buttons & Y) return AUTO_ATTACK;
    if (buttons & X) return SKIP_MOVIES;
    if (buttons & A) return BOOST;
    return NONE;
}

// One shortcut slot, fed once per game frame. step(key, now_ms, repeats, armed): key is what is held this frame (-1: none).
// True on the frame key becomes held; while it stays held and repeats, again FIRST_REPEAT_MS after the press and every
// REPEAT_EVERY_MS after that (measured from the frame that fired, so a long frame never bursts). Not armed (FFNx's
// shortcut mode is off): tracked but never true, and a key held into an armed frame needs a new press.
class Repeat {
public:
    bool step(int key, uint64_t now_ms, bool repeats = false, bool armed = true)
    {
        if (key != held_) {
            held_ = key;
            stale_ = !armed;
            next_ms_ = now_ms + FIRST_REPEAT_MS;
            return armed && key >= 0;
        }
        if (key < 0) return false;
        if (!armed) { stale_ = true; return false; }
        if (stale_ || !repeats || now_ms < next_ms_) return false;
        next_ms_ = now_ms + REPEAT_EVERY_MS;
        return true;
    }
private:
    int held_ = -1;
    bool stale_ = false;
    uint64_t next_ms_ = 0;
};

// The XInput branch's decision for one frame. buttons/trigger: the pad now (trigger: L2 or R2 past FFNx's 0.85);
// movie_start: Start held while an FF7 movie plays (FFNx then skips the movie and runs nothing else that frame);
// in_mode: FFNx's isGamepadShortcutMode before this frame. The caller flips its mode on toggle_mode and runs the
// shortcut its chain picks only when fire is not NONE (pick() follows the same order).
struct Shortcuts {
    Repeat mode, combo, movie;
    struct Step { bool skip_movie; bool toggle_mode; Combo fire; };
    Step frame(uint16_t buttons, bool trigger, bool movie_start, bool in_mode, uint64_t now_ms)
    {
        Step s = { movie.step(movie_start ? 0 : -1, now_ms), false, NONE };
        // a frame FFNx gives to the movie still tracks L3 and the combo (unarmed), so a press made then fires only if
        // it is pressed again
        s.toggle_mode = mode.step((buttons & L3) ? 0 : -1, now_ms, false, !movie_start);
        const Combo c = pick(buttons, trigger);
        const bool armed = !movie_start && (in_mode != s.toggle_mode);
        if (combo.step(c, now_ms, c == SPEED_UP || c == SPEED_DOWN, armed)) s.fire = c;
        return s;
    }
};

} // namespace ff7r_shortcuts
