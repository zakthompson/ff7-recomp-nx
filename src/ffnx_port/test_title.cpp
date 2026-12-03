// test_title.cpp - the automatic title-screen check (FF7_TEST_TITLE=1; M2 Task 9, and Task 16 on
// the console before the manual check). Ticked once per frame from ffnx_recomp::step_code, next to
// quickboot_frame. Off unless FF7_TEST_TITLE=1.
//
// The boot runs the logo movies (skipped without FFmpeg) and then the credits (MODE_CREDITS, which
// the logos are part of: the staff names over the Prelude, about 400 frames a name at FFNx's 39 FPS,
// ~5 minutes before the title). Once a piece of music has started (FFNx's music channels, sampled
// every frame from the first one on and remembered, so a track that played only briefly still
// counts) and the game is in the credits, the test presses Start, as a player (and quickboot.cpp)
// would, once a second until the credits end. If no music has started 40 s into the credits it says
// so and presses anyway (tools/run_headless_mac.sh then fails the run on the missing music trace).
// 40 s, not less: on a loaded Mac the logos alone have taken over 20 s; the presses then began in
// the logos, the Prelude started only as they skipped the credits, and those runs ended with the
// title cursor unmoved (exit 3).
//
// Once the game has been on the title menu (driver mode MODE_MAIN_MENU) for 1500 ms it logs
//   [nx-test] title reached after <ms> ms, cursor <c>        (ms since the start, ff7_boot_t0)
// presses Down for 100 ms (an injected press, as the launcher's), waits 500 ms and reads the title
// cursor again. If it has not moved, the press is tried again (logged), up to 5 presses in all: a
// press the title menu was not yet taking does not fail the run. Then it logs
//   [nx-test] cursor <c0> -> <c1>
// and exits: 0 if the cursor moved, 3 if not. The title opens on Continue (1) and the menu wraps,
// so the expected line is "cursor 1 -> 0", after the first press when all goes well. If the title
// has not been reached 120 s after the start it logs the last mode and exits 4.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <time.h>
#include "common.h"
#include "globals.h"
#include "log.h"
#include "audio.h"

extern "C" void ff7_platform_pad_inject(unsigned short buttons);   // the platform layer (src/host, src/android, src/nx)
extern "C" long long ff7_boot_t0;                                 // src/host/ff7_boot.c (CLOCK_MONOTONIC ms)
extern "C" void ff7_teardown(const char *why);
extern "C" [[noreturn]] void ffnx_guest_static_test_fatal(void);   // src/ffnx_port/ffnx_guest_static.cpp                    // src/host/ff7_boot.c

namespace {

constexpr unsigned short PAD_DOWN = 0x0002, PAD_START = 0x0010;   // XInput
// title menu: 0 New Game, 1 Continue (quickboot.cpp's TITLE_CURSOR, found with FF7_MEMDIFF)
constexpr uint32_t TITLE_CURSOR = 0x00DD6F24u;
// PRESS_MS: one step of the cursor. The title menu repeats a held direction after ~150 ms (9
// frames at 60 FPS) and wraps, so the planned 250 ms hold moved it twice, back where it started
// (1 -> 0 -> 1); 100 ms is one move at any frame rate down to 10 FPS.
constexpr long long HOLD_MS = 1500, PRESS_MS = 100, SETTLE_MS = 500, GIVE_UP_MS = 120000;
constexpr long long SKIP_EVERY_MS = 1000, SKIP_HOLD_MS = 100, SKIP_NO_MUSIC_MS = 40000;
constexpr int PRESSES_MAX = 5;  // Down presses at the title before the cursor counts as stuck

enum class Phase { off, wait_title, pressing, settling, done };
Phase g_phase;                  // off until the first frame reads FF7_TEST_TITLE
bool g_checked;
uint32_t g_mode = ~0u;
long long g_mode_since, g_phase_since;
int g_cursor0;
int g_presses;                  // Down presses made at the title
int g_seen;                     // the cursor as last sampled while pressing or settling
int g_changes;                  // how many times a sample differed from the one before (M2-R37)
long long g_skip_last = -1;     // the last Start press in the credits (-1: none yet)
bool g_music;                   // a piece of music has been playing on some frame since the start
uint32_t g_music_id;
long long g_music_at;           // ms since the start when it was first seen

bool g_fatal_checked;
long long g_fatal_at;           // FF7_TEST_FATAL=1: when to force the fatal (ms, now_ms clock); 0: none
constexpr long long FATAL_AFTER_MS = 5000;   // after the first frame (a few seconds: the game is plainly running)

long long now_ms() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

int title_cursor() { return *gva_ptr<volatile uint8_t>(TITLE_CURSOR); }

[[noreturn]] void finish(int code) {
    std::fflush(stderr);
    // the game's own shutdown never runs on this exit: the host's teardown stops the engine's threads (the audio
    // output, FFNx's timers and renderer) here, on the game thread, before exit (M2-R34)
    ff7_teardown("test_title");
    std::exit(code);
}

}  // namespace

namespace ffnx_recomp {

void test_title_frame() {
    if (!g_fatal_checked) {
        g_fatal_checked = true;
        const char *f = std::getenv("FF7_TEST_FATAL");
        if (f && !std::strcmp(f, "1")) {
            g_fatal_at = now_ms() + FATAL_AFTER_MS;
            std::fprintf(stderr, "[nx-test] FF7_TEST_FATAL=1: a runtime static_fatal in %lld ms, on the game thread\n", FATAL_AFTER_MS);
        }
    }
    if (g_fatal_at && now_ms() >= g_fatal_at) {
        g_fatal_at = 0;
        std::fprintf(stderr, "[nx-test] FF7_TEST_FATAL=1: forcing the guest static block's fatal now\n");
        ffnx_guest_static_test_fatal();   // does not return
    }
    if (!g_checked) {
        g_checked = true;
        const char *e = std::getenv("FF7_TEST_TITLE");
        if (e && !std::strcmp(e, "1")) {
            g_phase = Phase::wait_title;
            std::fprintf(stderr, "[nx-test] FF7_TEST_TITLE=1: waiting for the title screen (up to %lld s)\n", GIVE_UP_MS / 1000);
        }
    }
    if (g_phase == Phase::off || g_phase == Phase::done) return;

    const long long t = now_ms();
    struct game_mode *m = getmode_cached();
    const uint32_t mode = m ? m->driver_mode : ~0u;
    if (mode != g_mode) {
        std::fprintf(stderr, "[nx-test] mode %d after %lld ms\n", (int)mode, t - ff7_boot_t0);
        if (g_phase == Phase::wait_title) ff7_platform_pad_inject(0);   // a credits press ends with the credits
        g_mode = mode;
        g_mode_since = t;
    }

    if (g_phase == Phase::pressing || g_phase == Phase::settling) {
        // every tick of the two phases: which press moved the cursor, and how many times it moved
        if (const int c = title_cursor(); c != g_seen) {
            g_changes++;
            std::fprintf(stderr, "[nx-test] the cursor moved %d -> %d, %lld ms into Down press %d (change %d)\n", g_seen, c,
                         t - g_phase_since, g_presses, g_changes);
            g_seen = c;
        }
    }
    switch (g_phase) {
    case Phase::wait_title:
        for (int ch = 0; ch < 2 && !g_music; ch++)
            if (nxAudioEngine.isMusicPlaying(ch)) {
                g_music = true;
                g_music_id = nxAudioEngine.currentMusicId(ch);
                g_music_at = t - ff7_boot_t0;
            }
        if (mode == MODE_CREDITS) {
            const bool music = g_music;
            if (g_skip_last < 0 && (music || t - g_mode_since >= SKIP_NO_MUSIC_MS)) {
                if (music)
                    std::fprintf(stderr, "[nx-test] credits: music %u playing after %lld ms; pressing Start to go to the title\n",
                                 g_music_id, g_music_at);
                else
                    std::fprintf(stderr, "[nx-test] credits: no music %lld ms into the credits; pressing Start to go to the title\n",
                                 t - g_mode_since);
                g_skip_last = t - SKIP_EVERY_MS;
            }
            if (g_skip_last >= 0) {
                if (t - g_skip_last >= SKIP_EVERY_MS) { ff7_platform_pad_inject(PAD_START); g_skip_last = t; }
                else if (t - g_skip_last >= SKIP_HOLD_MS) ff7_platform_pad_inject(0);
            }
        }
        if (mode == MODE_MAIN_MENU && t - g_mode_since >= HOLD_MS) {
            g_cursor0 = title_cursor();
            std::fprintf(stderr, "[nx-test] title reached after %lld ms, cursor %d\n", t - ff7_boot_t0, g_cursor0);
            ff7_platform_pad_inject(PAD_DOWN);
            g_presses = 1;
            g_seen = g_cursor0;
            g_changes = 0;
            g_phase = Phase::pressing;
            g_phase_since = t;
        } else if (t - ff7_boot_t0 > GIVE_UP_MS) {
            std::fprintf(stderr, "[nx-test] title not reached after %lld s; last mode %d (for %lld ms)\n",
                         GIVE_UP_MS / 1000, (int)mode, t - g_mode_since);
            g_phase = Phase::done;
            finish(4);
        }
        break;
    case Phase::pressing:
        if (t - g_phase_since >= PRESS_MS) {
            ff7_platform_pad_inject(0);
            g_phase = Phase::settling;
            g_phase_since = t;
        }
        break;
    case Phase::settling:
        if (t - g_phase_since >= SETTLE_MS) {
            const int c1 = title_cursor();
            if (g_changes > 1 || (c1 == g_cursor0 && g_changes > 0)) {
                // moved more than once, or moved and came back (1 -> 0 -> 1, 0 -> 1 -> 0 -> 1): a double move. The
                // retry below would have counted a cursor back where it started as no move at all (M2-R37)
                std::fprintf(stderr, "[nx-test] the cursor moved %d time(s) over %d press(es) and is at %d (started at %d): a double move\n",
                             g_changes, g_presses, c1, g_cursor0);
                g_phase = Phase::done;
                finish(3);
            }
            if (c1 == g_cursor0 && g_presses < PRESSES_MAX) {
                std::fprintf(stderr, "[nx-test] the cursor is still %d %lld ms after Down press %d of %d: pressing Down again\n",
                             c1, SETTLE_MS, g_presses, PRESSES_MAX);
                ff7_platform_pad_inject(PAD_DOWN);
                g_presses++;
                g_phase = Phase::pressing;
                g_phase_since = t;
                break;
            }
            std::fprintf(stderr, "[nx-test] cursor %d -> %d\n", g_cursor0, c1);
            g_phase = Phase::done;
            finish(c1 != g_cursor0 ? 0 : 3);
        }
        break;
    default:
        break;
    }
}

}  // namespace ffnx_recomp

// The game's current driver mode for the platform layer's frame-time log (src/nx/nx_frames.c, one histogram per mode);
// -1 before the first mode. A plain C hook so src/nx includes nothing from FFNx.
extern "C" int ff7_current_mode(void)
{
    struct game_mode *m = getmode_cached();
    return m ? (int)m->driver_mode : -1;
}
