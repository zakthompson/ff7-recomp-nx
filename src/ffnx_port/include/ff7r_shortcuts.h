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
// The shortcut mode (L3) ends MODE_IDLE_MS after its last activity (the L3 click, a shortcut firing, a combo or L3 held),
// never while a combo or L3 is held. FFNx ended it with its popup, whose life is counted in drawn frames (common.cpp: about 88), so at
// 120 FPS x 2 speed it closed before the first repeat and the held R1 fell through to the game (fix round 1).
// The mode's end (MODE_IDLE_MS, or an L3 click) clears the popup only while it still shows the shortcut's own message
// (PopupClaim; patches/ffnx/nx-0016, Task 10 E1): FFNx has one popup line, and a save state's, the boosters' or an
// error's popup shown during the window is not the mode's to hide.
// While the mode is on, its popup stays up: each frame the caller puts the popup's life back to POPUP_TTL_MAX while
// keep_popup() (the mode is on and the popup line is still the shortcut's own), so at 120 FPS x 3 speed (88 frames:
// about 250 ms) the cue no longer fades while the pad is held from the game, and it goes when the mode's end clears it
// (patches/ffnx/nx-0018, E3). A popup that took the line during the window keeps its own life, and the mode's message
// does not come back over it.
#pragma once
#include <cstdint>
#include <cstring>
#include <type_traits>

namespace ff7r_shortcuts {

constexpr uint64_t FIRST_REPEAT_MS = 400, REPEAT_EVERY_MS = 150;
constexpr uint64_t MODE_IDLE_MS = 1500;   // the old mode's life at 60 FPS x 1 (the popup's ~88 frames)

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
    bool live() const { return held_ >= 0 && !stale_; }   // a combo is held that can fire (pressed while armed)
private:
    int held_ = -1;
    bool stale_ = false;
    uint64_t next_ms_ = 0;
};

// E1: the popup line a shortcut put up. FFNx has one (common.cpp popup_msg, 1024 bytes; the newest show_popup_msg wins),
// so the mode's end asks this before it clears: still the text the shortcut showed, and still on screen. claim() right
// after a shortcut's own show_popup_msg (shown: popup_msg; live: it was just put up, get_popup_time() == POPUP_TTL_MAX,
// else nothing is claimed); ours() when leaving the mode (live: get_popup_time() > 0).
class PopupClaim {
public:
    static constexpr size_t SIZE = 1024;   // common.cpp's popup_msg
    void claim(const char *shown, bool live)
    {
        held_ = live && shown;
        if (!held_) return;
        size_t k = 0;
        for (; k < SIZE - 1 && shown[k]; k++) text_[k] = shown[k];
        text_[k] = 0;
    }
    bool ours(const char *shown, bool live) const { return held_ && live && shown && std::strncmp(shown, text_, SIZE) == 0; }
    void release() { held_ = false; }
private:
    char text_[SIZE] = {};
    bool held_ = false;
};

// The XInput branch's decision for one frame. buttons/trigger: the pad now (trigger: L2 or R2 past FFNx's 0.85);
// movie_start: Start held while an FF7 movie plays (FFNx then skips the movie and runs nothing else that frame);
// in_mode: FFNx's isGamepadShortcutMode before this frame. The caller ends its mode on end_mode (first, on every frame),
// then flips it on toggle_mode, and runs the shortcut its chain picks only when fire is not NONE (pick() follows the
// same order). Leaving the mode (end_mode, or toggle_mode off) clears the popup only if popup.ours(); every shortcut
// popup it shows (the mode's "Waiting for shortcut input..", the chain's) is popup.claim()ed. After end_mode, on every
// frame, it puts the popup's life back to POPUP_TTL_MAX while keep_popup().
struct Shortcuts {
    Repeat mode, combo, movie;
    PopupClaim popup;
    uint64_t mode_until_ms = 0;
    struct Step { bool skip_movie; bool end_mode; bool toggle_mode; Combo fire; };
    Step frame(uint16_t buttons, bool trigger, bool movie_start, bool in_mode, uint64_t now_ms)
    {
        Step s = { movie.step(movie_start ? 0 : -1, now_ms), false, false, NONE };
        bool on = in_mode;
        if (on && now_ms >= mode_until_ms && !combo.live() && !(buttons & L3)) { s.end_mode = true; on = false; }
        // a frame FFNx gives to the movie still tracks L3 and the combo (unarmed), so a press made then fires only if
        // it is pressed again
        s.toggle_mode = mode.step((buttons & L3) ? 0 : -1, now_ms, false, !movie_start);
        if (s.toggle_mode) on = !on;
        const Combo c = pick(buttons, trigger);
        if (combo.step(c, now_ms, c == SPEED_UP || c == SPEED_DOWN, on && !movie_start)) s.fire = c;
        if (on && (s.toggle_mode || combo.live() || (buttons & L3))) mode_until_ms = now_ms + MODE_IDLE_MS;
        return s;
    }
    // E3: the popup's life is counted in drawn frames, the mode's in wall time, so the caller keeps the popup up while the
    // mode is on (in_mode: after end_mode) and the line is still the shortcut's own (shown: popup_msg; live:
    // get_popup_time() > 0). Another popup on the line is never extended or overwritten.
    bool keep_popup(bool in_mode, const char *shown, bool live) const { return in_mode && popup.ours(shown, live); }
};
// gamehacks.cpp keeps one in a function-local static: zero-initialised at compile time, nothing to run at exit
static_assert(std::is_trivially_destructible<Shortcuts>::value, "Shortcuts: a function-local static in gamehacks.cpp");

} // namespace ff7r_shortcuts
