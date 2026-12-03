/*
 * ff7_audio_wait.h - the audren feeder's frame wait as testable logic (ff7_audio_out_audren.c uses it with
 * eventWait on audren's frame event; tests/hle/test_audio_mix.c drives it with fakes).
 *
 * audrenWaitFrame waits with no timeout: if the renderer stops signalling frames (sleep, a service reset, a
 * stopped renderer) the feeder would never see its shutdown flag and the teardown (the 15 s watchdog) would be
 * held up. So the wait is sliced: FF7_AUDIO_WAIT_SLICE_NS (100 ms) at a time, and the quit flag is checked
 * after every slice that timed out.
 */
#ifndef FF7_AUDIO_WAIT_H
#define FF7_AUDIO_WAIT_H
#include <stdint.h>

#define FF7_AUDIO_WAIT_SLICE_NS (100ull * 1000 * 1000)

/* One wait slice: 0 = a frame arrived, 1 = timed out, -1 = the wait failed (`*rc` = the platform's code). */
typedef int (*ff7_audio_wait_slice_fn)(void *ctx, uint64_t timeout_ns, uint32_t *rc);
typedef int (*ff7_audio_quit_fn)(void *ctx);
/* Called once per wait, when its first slice times out (the stall's start), so a stall that never ends is visible. May be NULL. */
typedef void (*ff7_audio_stall_fn)(void *ctx);

enum { FF7_AUDIO_WAIT_FRAME = 1, FF7_AUDIO_WAIT_QUIT = 0, FF7_AUDIO_WAIT_FAILED = -1 };

/* Waits for a frame: FF7_AUDIO_WAIT_FRAME when one arrived, FF7_AUDIO_WAIT_QUIT when quit() was seen after a
 * timed-out slice (or before the first), FF7_AUDIO_WAIT_FAILED when a slice failed (the caller logs *rc, backs off
 * and calls again). *timeouts counts the slices that timed out in this call (0 at rest: frames arrive every 5 ms). */
static inline int ff7_audio_wait_frame(ff7_audio_wait_slice_fn slice, ff7_audio_quit_fn quit, ff7_audio_stall_fn on_stall, void *ctx,
                                       unsigned *timeouts, uint32_t *rc) {
    *timeouts = 0;
    for (;;) {
        if (quit(ctx)) return FF7_AUDIO_WAIT_QUIT;
        const int r = slice(ctx, FF7_AUDIO_WAIT_SLICE_NS, rc);
        if (r == 0) return FF7_AUDIO_WAIT_FRAME;
        if (r < 0) return FF7_AUDIO_WAIT_FAILED;
        if (++*timeouts == 1 && on_stall) on_stall(ctx);
    }
}
#endif
