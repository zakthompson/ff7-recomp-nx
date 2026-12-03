// test_movies_stub.cpp - the no-FFmpeg movie frame clock (src/ffnx_port/movie_stub_clock.h, used by
// movies_no_ffmpeg.cpp): the frame number advances at the movie's nominal 15 fps from simulated time,
// and a looping movie wraps (restarts at 0) instead of sitting at a constant frame (platform map A.6).
#include "movie_stub_clock.h"
#include <cstdint>
#include <cstdio>

static int g_fail;
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); g_fail++; } } while (0)

static uint64_t g_now_ms;
static uint64_t sim_now() { return g_now_ms; }

int main() {
    movie_stub_clock c;
    c.now = sim_now;
    // movies_stub_frame_clock: 1 s at 15 fps
    g_now_ms = 5000;
    c.start();
    CHECK(c.frame() == 0);
    g_now_ms += 1000;
    CHECK(c.frame() >= 14 && c.frame() <= 16);
    g_now_ms += 1000;
    CHECK(c.frame() >= 29 && c.frame() <= 31);
    // a looping movie wraps: the loop restarts the clock, so the frame goes back to 0 and counts on
    c.loop();
    CHECK(c.frame() == 0);
    g_now_ms += 1000;
    CHECK(c.frame() >= 14 && c.frame() <= 16);
    // stopped: the frame is 0 again
    c.stop();
    CHECK(c.frame() == 0);
    // a clock that was never started never advances
    g_now_ms += 5000;
    CHECK(c.frame() == 0);
    if (g_fail) { std::fprintf(stderr, "test_movies_stub: %d FAILED\n", g_fail); return 1; }
    std::printf("test_movies_stub: ok\n");
    return 0;
}
