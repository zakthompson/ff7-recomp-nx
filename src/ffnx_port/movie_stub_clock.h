// movie_stub_clock.h - the frame clock of the no-FFmpeg movie stub (movies_no_ffmpeg.cpp).
//
// Without FFmpeg a movie has no frames, but the game's field scripts read the movie frame
// (FFNx's ff7_get_movie_frame -> ffmpeg_get_movie_frame) and wait for it to pass a threshold; a
// constant 0 stalls a script on a looping movie for good (platform map A.6). So the frame number is a
// clock: elapsed milliseconds at the game's nominal 15 fps from ffmpeg_prepare_movie, restarted by
// ffmpeg_loop (a looping movie wraps back to frame 0 and counts on), 0 once stopped. `now` is the
// time source in milliseconds (the host's steady clock by default; a test sets its own).
#pragma once
#include <chrono>
#include <cstdint>

struct movie_stub_clock {
    static constexpr uint32_t kFps = 15;     // FF7's movie rate (ffmpeg_get_fps_ratio is 1: nothing scaled)
    uint64_t (*now)() = &default_now;
    bool running = false;
    uint64_t t0 = 0;

    static uint64_t default_now() {
        return (uint64_t)std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
    }
    void start() { t0 = now(); running = true; }
    void loop() { start(); }                 // the movie restarts: its frame count wraps to 0
    void stop() { running = false; }
    uint32_t frame() const { return running ? (uint32_t)((now() - t0) * kFps / 1000) : 0; }
};
