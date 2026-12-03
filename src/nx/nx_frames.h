/* nx_frames - per-game-mode frame-time histogram, the evidence for the 60 FPS criterion (M3-R2: p99 <= 20 ms and
 * under 1% of frames above 25 ms over a field walk, a battle and a menu). The pure part (add, line) is tested on the
 * Mac; nx_frames_tick is the Horizon side (system tick, nx.log, OunceVK profile). */
#ifndef NX_FRAMES_H
#define NX_FRAMES_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

#define NX_FRAMES_MODES   8      /* distinct game modes tracked per window; further ones are dropped */
#define NX_FRAMES_SAMPLES 1024   /* stored frame times per mode per window (percentiles); counts stay exact beyond it */
#define NX_FRAMES_BUCKETS 6      /* edges 8.4, 16.8, 25, 33.4, 50 ms, then everything above */

typedef struct nx_frames {
    int      nmodes;
    int      mode[NX_FRAMES_MODES];
    uint32_t n[NX_FRAMES_MODES];
    uint32_t nsamples[NX_FRAMES_MODES];
    uint32_t over25[NX_FRAMES_MODES];
    uint32_t bucket[NX_FRAMES_MODES][NX_FRAMES_BUCKETS];
    uint64_t max_us[NX_FRAMES_MODES];
    uint32_t sample_us[NX_FRAMES_MODES][NX_FRAMES_SAMPLES];
    uint32_t dropped;            /* frames whose mode did not fit */
} nx_frames;

void nx_frames_reset(nx_frames *f);
void nx_frames_add(nx_frames *f, uint64_t dt_us, int mode);
/* The line for the i-th mode seen (0 <= i < f->nmodes):
 *   nx: frames: mode M n N p50 X.Xms p99 Y.Yms max Z.Zms >25ms K (b0/b1/b2/b3/b4/b5 buckets)
 * Returns the length, or 0 when i is out of range or the buffer is too small. */
int nx_frames_line(const nx_frames *f, int i, char *buf, size_t n);

/* The frame clock, pure so the window boundary is testable: nx_frames_clock_step returns the frame time since the last
 * step; after the window's logging (which stalls the game thread: fsync per line) the caller rebases from a fresh tick
 * so the stall is not counted as the next frame (ruling M3-R15). The stall itself is reported, not hidden. */
typedef struct nx_frames_clock { uint64_t last, win_start; } nx_frames_clock;
uint64_t nx_frames_clock_step(nx_frames_clock *c, uint64_t now, uint64_t freq);
int nx_frames_window_due(const nx_frames_clock *c, uint64_t now, uint64_t freq, unsigned seconds);
void nx_frames_clock_rebase(nx_frames_clock *c, uint64_t after_log);
/* All modes' lines in one buffer (newline-separated, for one nx_logf), then "nx: frames: log took X.Xms" when
 * last_log_us > 0. Returns the length. */
int nx_frames_window_text(const nx_frames *f, uint64_t last_log_us, char *buf, size_t n);

/* Once per frame on the game thread (ff7_platform_frame_window): logs the display read-backs at the first call, then
 * every 5 s one line per mode and the OunceVK present/acquire/submit stats, and resets. mode: the game's driver
 * mode, -1 when unknown. */
void nx_frames_tick(int mode);

#ifdef __cplusplus
}
#endif
#endif
