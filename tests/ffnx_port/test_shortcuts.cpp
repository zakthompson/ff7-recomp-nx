// test_shortcuts.cpp - FFNx's gamepad shortcuts (src/ffnx_port/include/ff7r_shortcuts.h, used by gamehacks.cpp's XInput branch
// through patches/ffnx/nx-0015): a press steps once whatever the frame rate, a held L1/R1 repeats on wall-clock time (first
// after 400 ms, then every 150 ms), toggles never repeat, and a held L3 toggles the shortcut mode once (Q-M4b-4 F3, M4b-R42).
// Built and run by tools/test_ffnx_abi.sh.
#include "ff7r_shortcuts.h"
#include <cstdio>
#include <initializer_list>
#include <vector>

static int g_fail;
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); g_fail++; } } while (0)
#define CHECK_EQ(a, b) do { long long a_ = (a), b_ = (b); if (a_ != b_) { \
    std::fprintf(stderr, "FAIL %s:%d: %s == %s (%lld vs %lld)\n", __FILE__, __LINE__, #a, #b, a_, b_); g_fail++; } } while (0)

namespace {
using namespace ff7r_shortcuts;

// What gamehacks.cpp does with each frame's answer: the mode it keeps, and every action it runs.
struct Game {
    Shortcuts keys;
    bool mode = false;
    int toggles = 0, movies = 0;
    int fired[BOOST + 1] = {};
    uint64_t now_us = 0;
    std::vector<uint64_t> times;   // when each SPEED_UP fired (us)
    void frame(uint16_t buttons, bool trigger = false, bool movie_start = false) {
        const Shortcuts::Step s = keys.frame(buttons, trigger, movie_start, mode, now_us / 1000);
        if (s.skip_movie) movies++;
        if (s.toggle_mode) { mode = !mode; toggles++; }
        if (s.fire != NONE) fired[s.fire]++;
        if (s.fire == SPEED_UP) times.push_back(now_us);
    }
    // hold `buttons` for `ms` milliseconds at `fps` frames per second (one frame at least), then advance
    void hold(uint16_t buttons, int ms, int fps, bool trigger = false) {
        const uint64_t dt = 1000000 / fps, end = now_us + uint64_t(ms) * 1000;
        do { frame(buttons, trigger); now_us += dt; } while (now_us < end);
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
    if (g_fail) { std::fprintf(stderr, "test_shortcuts: %d failure(s)\n", g_fail); return 1; }
    std::printf("test_shortcuts: ok\n");
    return 0;
}
