// test_shortcuts.cpp - FFNx's gamepad shortcuts (src/ffnx_port/include/ff7r_shortcuts.h, used by gamehacks.cpp's XInput branch
// through patches/ffnx/nx-0015 and nx-0016): a press steps once whatever the frame rate, a held L1/R1 repeats on wall-clock
// time (first after 400 ms, then every 150 ms), toggles never repeat, and a held L3 toggles the shortcut mode once (Q-M4b-4
// F3, M4b-R42); leaving the mode clears only the shortcut's own popup (Task 10 E1), and while the mode is on its popup stays
// up at any flip rate unless another popup took the line (E3, patches/ffnx/nx-0018).
// Built and run by tools/test_ffnx_abi.sh.
#include "ff7r_shortcuts.h"
#include <cstdio>
#include <initializer_list>
#include <string>
#include <vector>

static int g_fail;
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); g_fail++; } } while (0)
#define CHECK_EQ(a, b) do { long long a_ = (a), b_ = (b); if (a_ != b_) { \
    std::fprintf(stderr, "FAIL %s:%d: %s == %s (%lld vs %lld)\n", __FILE__, __LINE__, #a, #b, a_, b_); g_fail++; } } while (0)

namespace {
using namespace ff7r_shortcuts;

// gamehacks.cpp's function-local static Shortcuts (with its PopupClaim) is constant-initialised: no guard, no constructor
[[maybe_unused]] constexpr Shortcuts k_constant_init{};

// FFNx's popup (common.cpp, once per drawn frame): POPUP_TTL_MAX, then down by 1 while it has fallen under 10, then by a tenth
// of what it has fallen. It lasts 88 frames, so its wall time shrinks with the flip rate. FFNx ended the shortcut mode with it.
constexpr uint32_t POPUP_TTL_MAX = 10000;
uint32_t popup_decay(uint32_t ttl) {
    if (ttl == 0) return 0;
    const uint32_t diff = (POPUP_TTL_MAX - ttl) / 10;
    return diff == 0 ? ttl - 1 : diff > ttl ? 0 : ttl - diff;
}

// What gamehacks.cpp does with each frame's answer: the mode it keeps, the popup it shows, every action it runs, and the
// speed hack (0.5 a step, 1x..8x), which multiplies the flip rate (ff7/misc.cpp: framerate *= speed).
struct Game {
    Shortcuts keys;
    bool mode = false;
    int toggles = 0, movies = 0, ends = 0;
    int fired[BOOST + 1] = {};
    int game_r1 = 0;               // frames the game reads a held R1 (canInputBeProcessed: the mode is off)
    uint32_t popup = 0;
    std::string popup_text;        // FFNx's one popup line (common.cpp popup_msg): the newest show_popup_msg wins
    double speed = 1.0;
    uint64_t now_us = 0;
    std::vector<uint64_t> times;   // when each SPEED_UP fired (us)
    void frame(uint16_t buttons, bool trigger = false, bool movie_start = false) {
        popup = popup_decay(popup);                    // common_flip draws the popup, then reads the pad
        const Shortcuts::Step s = keys.frame(buttons, trigger, movie_start, mode, now_us / 1000);
        if (s.end_mode) { mode = false; leave(); ends++; }
        if (keys.keep_popup(mode, popup_text.c_str(), popup > 0)) popup = POPUP_TTL_MAX;   // E3: the mode's popup stays up
        if (s.skip_movie) movies++;
        if (!movie_start) {
            if (s.toggle_mode) {
                mode = !mode; toggles++;
                if (mode) { show("Waiting for shortcut input.."); keys.popup.claim(popup_text.c_str(), popup == POPUP_TTL_MAX); }
                else leave();
            }
            if (mode && s.fire != NONE) {
                fired[s.fire]++;
                show(s.fire == SPEED_UP || s.fire == SPEED_DOWN ? "Current Speedhack" : "a shortcut's message");
                keys.popup.claim(popup_text.c_str(), popup == POPUP_TTL_MAX);
                if (s.fire == SPEED_UP) { times.push_back(now_us); if (speed + 0.5 <= 8.0) speed += 0.5; }
                if (s.fire == SPEED_DOWN && speed - 0.5 >= 1.0) speed -= 0.5;
            }
        }
        if (!mode && (buttons & R1)) game_r1++;
    }
    // show_popup_msg (log.cpp): a save state, the boosters, an error, or a shortcut's own message
    void show(const char *text) { popup_text = text; popup = POPUP_TTL_MAX; }
    // leaving the mode (end_mode, or L3 off): clear_popup_msg only while the popup is the shortcut's own
    void leave() { if (keys.popup.ours(popup_text.c_str(), popup > 0)) popup = 0; keys.popup.release(); }
    // hold `buttons` for `ms` milliseconds at `fps` x speed flips a second (one frame at least), then advance
    void hold(uint16_t buttons, int ms, int fps, bool trigger = false) {
        const uint64_t end = now_us + uint64_t(ms) * 1000;
        do { frame(buttons, trigger); now_us += uint64_t(1000000 / (fps * speed)); } while (now_us < end);
    }
    void release(int fps = 120) { hold(0, 50, fps); }
    void enter_mode() { hold(L3, 30, 120); release(); }   // click L3 and let go
};

// a tap: one step, at any frame rate (FFNx at 120 FPS x 4 speed ran ~480 frames a second)
void test_tap() {
    for (int fps : { 30, 60, 120, 240, 480, 960 }) {
        Game g; g.enter_mode();
        CHECK(g.mode);
        g.hold(R1, 120, fps); g.release(fps);
        CHECK_EQ(g.fired[SPEED_UP], 1);
        g.hold(L1, 90, fps); g.release(fps);
        CHECK_EQ(g.fired[SPEED_DOWN], 1);
        CHECK_EQ(g.toggles, 1);
    }
}

// a hold under 400 ms: one step; held longer, it repeats by elapsed time only: 400 ms after the press, then every 150 ms
// (each at most a frame late), at every frame rate
void test_hold_repeats_on_time() {
    for (int fps : { 30, 60, 120, 240, 480, 960 }) {
        const uint64_t frame_us = 1000000 / fps;
        Game g; g.enter_mode();
        g.hold(R1, 380, fps); g.release(fps);
        CHECK_EQ(g.fired[SPEED_UP], 1);
        g.times.clear();
        g.hold(R1, 1000, fps);
        const size_t n = g.times.size();
        CHECK(n >= 5 && n <= 6);   // 0, ~400, ~550, ~700, ~850 (and ~1000)
        for (size_t i = 1; i < n; i++) {
            const uint64_t gap = g.times[i] - g.times[i - 1], want = (i == 1 ? FIRST_REPEAT_MS : REPEAT_EVERY_MS) * 1000;
            CHECK(gap + 1000 >= want && gap <= want + frame_us + 1000);   // +1000: now_ms is whole milliseconds
        }
        g.release(fps);
        CHECK_EQ(g.times.size(), n);
    }
}

// toggles (L2/R2 speed hack, Circle, Triangle, Square, Cross, Back+Start) never repeat while held
void test_toggles_once() {
    Game g; g.enter_mode();
    g.hold(0, 0, 120, true); g.hold(0, 2000, 240, true); g.release();
    CHECK_EQ(g.fired[SPEEDHACK], 1);
    g.hold(B, 2000, 240); g.release();
    CHECK_EQ(g.fired[BATTLES], 1);
    g.hold(BACK, 30, 120); g.hold(BACK | START, 2000, 240); g.release();
    CHECK_EQ(g.fired[SOFT_RESET], 1);
    g.hold(A, 1000, 480); g.release();
    CHECK_EQ(g.fired[BOOST], 1);
}

// L3 held (a chord): the mode toggles once, R pressed under it steps once, and a held R repeats only on time
void test_l3_chord() {
    for (int fps : { 120, 480 }) {
        Game g;
        g.hold(L3, 2000, fps);
        CHECK_EQ(g.toggles, 1);
        CHECK(g.mode);
        g.hold(L3 | R1, 100, fps);
        CHECK_EQ(g.fired[SPEED_UP], 1);
        g.hold(L3, 100, fps); g.hold(L3 | R1, 100, fps); // R tapped again under the held L3
        CHECK_EQ(g.fired[SPEED_UP], 2);
        CHECK_EQ(g.toggles, 1);
        g.release(fps);
        g.hold(L3, 50, fps); g.release(fps);           // a second click leaves the mode
        CHECK_EQ(g.toggles, 2);
        CHECK(!g.mode);
    }
}

// a button already held when the mode comes on does not fire until it is pressed again; outside the mode nothing fires
void test_held_into_mode() {
    Game g;
    g.hold(R1, 500, 120);                              // playing: R1 is the game's
    CHECK_EQ(g.fired[SPEED_UP], 0);
    g.hold(R1 | L3, 30, 120); g.hold(R1, 1000, 120);    // L3 clicked with R1 still down
    CHECK(g.mode);
    CHECK_EQ(g.fired[SPEED_UP], 0);
    g.release();
    g.hold(R1, 30, 120); g.release();
    CHECK_EQ(g.fired[SPEED_UP], 1);
}

// one combo after another: each press counts once; a held R1 with L1 added stays R1 (FFNx's order), L1 alone is a new press
void test_combo_changes() {
    Game g; g.enter_mode();
    g.hold(R1, 100, 120); g.hold(R1 | L1, 100, 120);
    CHECK_EQ(g.fired[SPEED_UP], 1);
    CHECK_EQ(g.fired[SPEED_DOWN], 0);
    g.hold(L1, 100, 120);
    CHECK_EQ(g.fired[SPEED_DOWN], 1);
    g.release();
    g.hold(R1, 30, 120); g.release(); g.hold(R1, 30, 120); g.release();
    CHECK_EQ(g.fired[SPEED_UP], 3);
}

// fix round 1: R held from any speed at 30..960 FPS climbs to 8x by time (the mode never closes under it), L1 held climbs
// back down to 1x, and the game never reads the held R1 while the mode is on
void test_hold_climbs_to_max() {
    for (int fps : { 30, 60, 120, 240, 480, 960 }) {
        for (double start : { 1.0, 2.0, 4.0, 6.0 }) {
            Game g; g.speed = start;
            g.hold(L3, 30, fps); g.release(fps);
            CHECK(g.mode);
            g.hold(R1, 3000, fps);                     // 14 steps 1x..8x: the last at 400 + 12 x 150 = 2200 ms
            CHECK(g.mode);
            CHECK(g.speed == 8.0);
            CHECK_EQ(g.game_r1, 0);
            CHECK_EQ(g.ends, 0);
            g.release(fps);
            g.hold(L1, 3000, fps);
            CHECK(g.speed == 1.0);
            CHECK(g.mode);
            g.release(fps);
            CHECK_EQ(g.game_r1, 0);
        }
    }
}

// fix round 1: the mode lasts MODE_IDLE_MS of wall time after L3 is let go, at every flip rate: R tapped 1.4 s later steps,
// R tapped 1.6 s later goes to the game (and the popup is gone with the mode)
void test_mode_window_is_wall_time() {
    for (int fps : { 30, 60, 120, 240, 480, 960 }) {
        for (double speed : { 1.0, 2.0, 4.0, 8.0 }) {
            for (int wait : { 1400, 1600 }) {
                Game g; g.speed = speed;
                g.hold(L3, 30, fps);
                const uint64_t let_go = g.now_us;      // the first frame without L3
                while (g.now_us < let_go + uint64_t(wait) * 1000) { g.frame(0); g.now_us += uint64_t(1000000 / (fps * g.speed)); }
                g.hold(R1, 30, fps);
                if (wait < (int)MODE_IDLE_MS) {
                    CHECK_EQ(g.fired[SPEED_UP], 1);
                    CHECK(g.mode);
                    CHECK_EQ(g.game_r1, 0);
                } else {
                    CHECK_EQ(g.fired[SPEED_UP], 0);
                    CHECK(!g.mode && g.popup == 0);
                    CHECK(g.game_r1 > 0);
                }
            }
        }
    }
}

// E1: the end of the shortcut mode (MODE_IDLE_MS, or an L3 click) clears the popup only while it still shows the shortcut's
// own message: a save state's (or the boosters', or an error's) popup shown during the window stays up
void test_end_mode_keeps_other_popups() {
    for (int fps : { 30, 120, 480 }) {
        // the window ends by time with another popup up
        Game g; g.enter_mode();
        CHECK(g.mode);
        const uint64_t t0 = g.now_us;
        while (g.now_us < t0 + 1350 * 1000) { g.frame(0); g.now_us += uint64_t(1000000 / (fps * g.speed)); }
        g.show("State saved");
        while (g.ends == 0 && g.now_us < t0 + 3000 * 1000) { g.frame(0); g.now_us += uint64_t(1000000 / (fps * g.speed)); }
        CHECK_EQ(g.ends, 1);
        CHECK(!g.mode);
        CHECK(g.popup > 0);
        CHECK(g.popup_text == "State saved");

        // the same with an L3 click to leave
        Game h; h.enter_mode();
        h.hold(0, 300, fps);
        h.show("State saved");
        h.hold(L3, 30, fps); h.release(fps);
        CHECK_EQ(h.toggles, 2);
        CHECK(!h.mode);
        CHECK(h.popup > 0);
        CHECK(h.popup_text == "State saved");
    }
    // the shortcut's own message is still cleared: at 30 FPS its popup (88 frames, about 2 s at 1.5x) outlives the window
    Game g; g.enter_mode();
    g.hold(R1, 30, 30); g.release(30);
    CHECK_EQ(g.fired[SPEED_UP], 1);
    CHECK(g.popup_text == "Current Speedhack");
    while (g.ends == 0) { g.frame(0); g.now_us += uint64_t(1000000 / (30 * g.speed)); }
    CHECK(!g.mode);
    CHECK_EQ(g.popup, 0);
    Game h; h.enter_mode();                          // and an L3 click clears its "Waiting for shortcut input.."
    h.hold(L3, 30, 120); h.release();
    CHECK(!h.mode);
    CHECK_EQ(h.popup, 0);
}

// E3: at 120 FPS x 3 speed the popup's 88 frames last about 250 ms, but while the mode is on its message stays up (full
// life), through an idle window, a held R1 and a held L3; the mode's end still clears it. Another popup shown in the window
// keeps its own 88 frames (never extended) and the mode's message does not come back over it.
void test_mode_popup_lasts_the_mode() {
    for (int fps : { 60, 120 }) {
        for (double speed : { 1.0, 2.0, 3.0 }) {
            // idle after the L3 click: up for the whole window, gone with it
            Game g; g.speed = speed;
            g.hold(L3, 30, fps);
            int frames = 0, dark = 0;
            while (g.mode) {
                g.frame(0); g.now_us += uint64_t(1000000 / (fps * g.speed)); frames++;
                if (g.mode && (g.popup != POPUP_TTL_MAX || g.popup_text != "Waiting for shortcut input..")) dark++;
            }
            CHECK(frames > 88);                        // the window outlived FFNx's popup
            CHECK_EQ(dark, 0);
            CHECK_EQ(g.ends, 1);
            CHECK_EQ(g.popup, 0);

            // a held L3 (the mode never ends under it), then R1 held to 8x and let go: up throughout, gone at the end
            Game h; h.speed = speed;
            dark = 0;
            const uint64_t t0 = h.now_us;
            while (h.now_us < t0 + 2000 * 1000) {
                h.frame(L3); h.now_us += uint64_t(1000000 / (fps * h.speed));
                if (!h.mode || h.popup == 0) dark++;
            }
            const uint64_t t1 = h.now_us;
            while (h.now_us < t1 + 3000 * 1000) {
                h.frame(R1); h.now_us += uint64_t(1000000 / (fps * h.speed));
                if (!h.mode || h.popup == 0) dark++;
            }
            CHECK_EQ(dark, 0);
            CHECK(h.speed == 8.0);
            CHECK(h.popup_text == "Current Speedhack");
            while (h.mode) {
                h.frame(0); h.now_us += uint64_t(1000000 / (fps * h.speed));
                if (h.mode && h.popup == 0) dark++;
            }
            CHECK_EQ(dark, 0);
            CHECK_EQ(h.popup, 0);
        }
    }
    // another popup takes the line in the window: it keeps its own life (the frames it lasts with no shortcut mode at all,
    // never put back to POPUP_TTL_MAX), so where that life is shorter than the window it is gone while the mode is still
    // on; the mode's message never comes back
    for (int fps : { 60, 120 }) {
        for (double speed : { 1.0, 2.0, 3.0 }) {
            const uint64_t frame_us = uint64_t(1000000 / (fps * speed));
            Game c; c.speed = speed;                   // the same popup with no shortcut mode: its own life
            c.show("State saved");
            int own = 0;
            while (c.popup > 0 && own < 100000) { c.frame(0); c.now_us += frame_us; own++; }
            Game g; g.speed = speed;
            g.enter_mode();
            g.show("State saved");
            int frames = 0, life = -1, back = 0;
            bool gone_in_mode = false;
            while ((g.mode || g.popup > 0) && frames < 100000) {
                g.frame(0); g.now_us += uint64_t(1000000 / (fps * g.speed)); frames++;
                if (g.popup_text != "State saved" || g.popup == POPUP_TTL_MAX) back++;
                if (g.popup == 0 && life < 0) { life = frames; gone_in_mode = g.mode; }
            }
            CHECK_EQ(life, own);
            CHECK_EQ(back, 0);
            if (uint64_t(own) * frame_us < 1000 * 1000) CHECK(gone_in_mode);   // all but 60 x 1 (about 1.5 s)
            CHECK(!g.mode);
            CHECK_EQ(g.popup, 0);
        }
    }
}

// START during a movie: one skip per press; that frame runs no shortcut and no L3
void test_movie_start() {
    Game g;
    for (int i = 0; i < 240; i++) { g.frame(START, false, true); g.now_us += 4166; }
    CHECK_EQ(g.movies, 1);
    for (int i = 0; i < 10; i++) { g.frame(0); g.now_us += 4166; }
    g.frame(START | L3, false, true);
    CHECK_EQ(g.movies, 2);
    CHECK_EQ(g.toggles, 0);
}

void test_pick_order() {
    CHECK_EQ(pick(BACK | START | R1, false), SOFT_RESET);
    CHECK_EQ(pick(R1 | L1, true), SPEED_UP);
    CHECK_EQ(pick(L1 | B, true), SPEED_DOWN);
    CHECK_EQ(pick(B | Y, true), SPEEDHACK);
    CHECK_EQ(pick(B | Y | X | A, false), BATTLES);
    CHECK_EQ(pick(Y | X | A, false), AUTO_ATTACK);
    CHECK_EQ(pick(X | A, false), SKIP_MOVIES);
    CHECK_EQ(pick(A, false), BOOST);
    CHECK_EQ(pick(START | L3, false), NONE);
    CHECK_EQ(pick(BACK, false), NONE);
}

} // namespace

int main() {
    test_pick_order();
    test_tap();
    test_hold_repeats_on_time();
    test_toggles_once();
    test_l3_chord();
    test_held_into_mode();
    test_combo_changes();
    test_movie_start();
    test_hold_climbs_to_max();
    test_mode_window_is_wall_time();
    test_end_mode_keeps_other_popups();
    test_mode_popup_lasts_the_mode();
    if (g_fail) { std::fprintf(stderr, "test_shortcuts: %d failure(s)\n", g_fail); return 1; }
    std::printf("test_shortcuts: ok\n");
    return 0;
}
