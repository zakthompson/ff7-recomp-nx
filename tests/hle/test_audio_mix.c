/* Host test for the audio output's mixing (tools/test_audio_mix.sh): src/hle/ff7_audio_out_null.c
 * with src/hle/ff7_audio_out_mix.c, the source table and f32->s16 conversion the console's audren
 * output shares. The null output's thread runs for real (10 ms ticks); the test waits on it.
 *   f32_to_s16_clamps      1.5 -> 32767, -1.5 -> -32767, 0.5 -> 16383 (clamp, then truncate: M2-R7)
 *   two_sources_sum        source A writes 0.25, source B writes 0.25: the last mixed block is 0.5
 *   third_source_rejected  a third source returns -1
 *   pause_stops_both       ff7_audio_out_pause(1) stops both sources; (0) runs both again
 *   limiter_soft_curve    below 0.8 the curve is the identity, above it tanh-shaped: monotonic, never reaches 1.0, odd
 *   limiter_two_sources    two 0.7 sources sum to 1.4: out below 1.0 and above 0.9, no sample clips, one log line
 *   limiter_log_rate       the engage log is at most once a second (injected clock); FF7_AUDIO_LIMITER=0 turns it off
 *   audio_wait_*           the audren feeder's sliced frame wait (ff7_audio_wait.h): a frame ends it, a timed-out slice
 *                          re-checks quit (shutdown is seen within one 100 ms slice), a failed wait is reported
 *   audio_gap_*            the feeder's count of gaps by time (ff7_audio_gap.h) against a model of the voice: a mix that
 *                          takes 1.4 s is one gap although the 4 buffers are never all done in one look; none without a
 *                          gap, however uneven the mixes; a pause and its resume are none
 *   close_stops_sources    ff7_audio_out_close joins the thread: no source is called afterwards, the last
 *                          block is gone, and a second close (the atexit one) is harmless
 */
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <math.h>
#include <time.h>
#include "ff7_audio_out.h"
#include "ff7_audio_out_mix.h"
#include "ff7_audio_gap.h"
#include "ff7_audio_wait.h"

static int fails;
#define CHECK(name, cond, ...) do { \
    if (cond) printf("ok    %s\n", name); \
    else { printf("FAIL  %s: ", name); printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)

static atomic_int calls_a, calls_b;
static void src_a(float *out, int frames) { for (int i = 0; i < 2 * frames; i++) out[i] = 0.25f; atomic_fetch_add(&calls_a, 1); }
static void src_b(float *out, int frames) { for (int i = 0; i < 2 * frames; i++) out[i] = 0.25f; atomic_fetch_add(&calls_b, 1); }
static void src_c(float *out, int frames) { for (int i = 0; i < 2 * frames; i++) out[i] = 0.5f; }

static void sleep_ms(int ms) { struct timespec d = { ms / 1000, (long)(ms % 1000) * 1000000L }; nanosleep(&d, NULL); }

static void f32_to_s16_clamps(void) {
    const float in[] = { 1.5f, -1.5f, 0.5f, 1.0f, -1.0f, 0.0f, -0.5f };
    const int16_t want[] = { 32767, -32767, 16383, 32767, -32767, 0, -16383 };
    int16_t out[7] = { 0 };
    ff7_audio_f32_to_s16(in, out, 7);
    int ok = 1;
    for (int i = 0; i < 7; i++) if (out[i] != want[i]) ok = 0;
    CHECK("f32_to_s16_clamps", ok, "got %d %d %d %d %d %d %d, wanted 32767 -32767 16383 32767 -32767 0 -16383",
          out[0], out[1], out[2], out[3], out[4], out[5], out[6]);
}

static void two_sources_sum(void) {
    int rc_open = ff7_audio_out_open(48000, src_a);
    int rc_add = ff7_audio_out_add_source(src_b);
    /* wait for a block mixed after both sources were in (each tick is 10 ms) */
    float last[480 * 2];
    int n = 0, base = atomic_load(&calls_b);
    for (int t = 0; t < 200 && (n == 0 || atomic_load(&calls_b) < base + 2); t++) {
        sleep_ms(10);
        n = ff7_audio_out_null_last(last, 480);
    }
    int ok = rc_open == 0 && rc_add == 0 && n == 480;
    int bad = -1;
    for (int i = 0; ok && i < 2 * n; i++) if (last[i] != 0.5f) { ok = 0; bad = i; }
    CHECK("two_sources_sum", ok, "open %d, add_source %d, last block %d frames, sample[%d] = %g (wanted 0.5)",
          rc_open, rc_add, n, bad, bad >= 0 ? last[bad] : 0.0);
}

static void third_source_rejected(void) {
    int rc = ff7_audio_out_add_source(src_c);
    CHECK("third_source_rejected", rc == -1, "add_source returned %d, wanted -1", rc);
}

static void pause_stops_both(void) {
    ff7_audio_out_pause(1);
    sleep_ms(30);   /* a tick already under way finishes */
    int a0 = atomic_load(&calls_a), b0 = atomic_load(&calls_b);
    sleep_ms(100);
    int a1 = atomic_load(&calls_a), b1 = atomic_load(&calls_b);
    ff7_audio_out_pause(0);
    sleep_ms(100);
    int a2 = atomic_load(&calls_a), b2 = atomic_load(&calls_b);
    CHECK("pause_stops_both", a1 == a0 && b1 == b0 && a2 > a1 && b2 > b1,
          "paused: A %d->%d, B %d->%d (wanted no calls); resumed: A ->%d, B ->%d (wanted more)", a0, a1, b0, b1, a2, b2);
}

static void close_stops_sources(void) {
    ff7_audio_out_close();                /* returns only once the thread has exited */
    int a0 = atomic_load(&calls_a), b0 = atomic_load(&calls_b);
    sleep_ms(100);
    int a1 = atomic_load(&calls_a), b1 = atomic_load(&calls_b);
    float last[480 * 2];
    int n = ff7_audio_out_null_last(last, 480);
    ff7_audio_out_close();
    ff7_audio_out_pause(0);
    sleep_ms(30);
    int a2 = atomic_load(&calls_a), b2 = atomic_load(&calls_b);
    CHECK("close_stops_sources", a1 == a0 && b1 == b0 && a2 == a0 && b2 == b0 && n == 0,
          "after close: A %d->%d->%d, B %d->%d->%d (wanted no calls), last block %d frames (wanted 0)",
          a0, a1, a2, b0, b1, b2, n);
}

static float src_amp;
static void src_amp_fn(float *out, int frames) { for (int i = 0; i < 2 * frames; i++) out[i] = src_amp; }
static uint64_t fake_ms;
static uint64_t fake_clock(void) { return fake_ms; }

static void limiter_soft_curve(void) {
    int ok = 1;
    for (float x = -0.8f; x <= 0.8f; x += 0.01f) if (limiter_soft(x) != x) ok = 0;
    CHECK("limiter_identity_below_0_8", ok, "limiter_soft changed a sample inside +-0.8");
    ok = 1;
    float prev = limiter_soft(0.8f);
    for (float x = 0.81f; x < 20.0f; x += 0.01f) {
        float y = limiter_soft(x);
        if (!(y >= prev) || y > 1.0f || limiter_soft(-x) != -y) ok = 0;
        prev = y;
    }
    CHECK("limiter_monotonic_bounded_odd", ok, "limiter_soft not monotonic, above 1.0, or not odd");
    CHECK("limiter_1_4", limiter_soft(1.4f) > 0.9f && limiter_soft(1.4f) < 1.0f, "limiter_soft(1.4) = %g", limiter_soft(1.4f));
}

static void limiter_two_sources(void) {
    float out[480 * 2], scratch[480 * 2];
    ff7_audio_mix_reset_for_test();
    ff7_audio_mix_limiter_enable(1);
    ff7_audio_mix_set_clock(fake_clock);
    src_amp = 0.7f;
    ff7_audio_mix_set_primary(src_amp_fn);
    ff7_audio_out_add_source(src_amp_fn);
    fake_ms = 5000;
    ff7_audio_mix_all(out, scratch, 480);
    /* the mix itself says nothing (audren calls it under its lock; a line is an fsynced write on the console) */
    CHECK("limiter_mix_does_not_log", ff7_audio_mix_limiter_log_count() == 0, "mix_all logged (%u lines) before the report", ff7_audio_mix_limiter_log_count());
    ff7_audio_mix_limiter_report();
    int ok = 1;
    float lo = 9, hi = -9;
    for (int i = 0; i < 960; i++) { if (out[i] < lo) lo = out[i]; if (out[i] > hi) hi = out[i]; if (!(out[i] < 1.0f) || !(out[i] > 0.9f)) ok = 0; }
    CHECK("limiter_two_sources", ok, "two 0.7 sources: out in [%g, %g], wanted (0.9, 1.0)", lo, hi);
    CHECK("limiter_two_sources_logged", ff7_audio_mix_limiter_log_count() == 1, "log lines %u, wanted 1", ff7_audio_mix_limiter_log_count());
}

static void limiter_log_rate(void) {
    float out[480 * 2], scratch[480 * 2];
    /* continuing from limiter_two_sources: one line was said at t = 5000 ms */
    for (int i = 0; i < 50; i++) { fake_ms += 10; ff7_audio_mix_all(out, scratch, 480); ff7_audio_mix_limiter_report(); }   /* 500 ms of engaged blocks */
    CHECK("limiter_log_rate_within_second", ff7_audio_mix_limiter_log_count() == 1, "log lines %u after 500 ms, wanted 1", ff7_audio_mix_limiter_log_count());
    fake_ms += 600;
    ff7_audio_mix_all(out, scratch, 480);
    ff7_audio_mix_limiter_report();
    CHECK("limiter_log_rate_next_second", ff7_audio_mix_limiter_log_count() == 2, "log lines %u after 1.1 s, wanted 2", ff7_audio_mix_limiter_log_count());
    src_amp = 0.1f;                       /* quiet: no engage, no line, samples untouched */
    ff7_audio_mix_all(out, scratch, 480);
    ff7_audio_mix_limiter_report();
    fake_ms += 5000;
    ff7_audio_mix_all(out, scratch, 480);
    ff7_audio_mix_limiter_report();
    CHECK("limiter_quiet_silent", ff7_audio_mix_limiter_log_count() == 2 && fabsf(out[0] - 0.2f) < 1e-6f, "quiet sum %g, log lines %u", out[0], ff7_audio_mix_limiter_log_count());
    ff7_audio_mix_limiter_enable(0);      /* FF7_AUDIO_LIMITER=0: the plain sum, and the (s16) conversion clamps */
    src_amp = 0.7f;
    fake_ms += 5000;
    ff7_audio_mix_all(out, scratch, 480);
    ff7_audio_mix_limiter_report();
    CHECK("limiter_off_plain_sum", fabsf(out[0] - 1.4f) < 1e-6f && ff7_audio_mix_limiter_log_count() == 2, "off: sum %g, log lines %u", out[0], ff7_audio_mix_limiter_log_count());
    ff7_audio_mix_reset_for_test();
}

struct wait_fake { int quit_after_slices, frame_after_slices, fail_at, slices, quit_checks; uint64_t last_ns; };
static int wf_slice(void *c, uint64_t ns, uint32_t *rc) {
    struct wait_fake *f = c;
    f->slices++; f->last_ns = ns;
    if (f->fail_at && f->slices == f->fail_at) { *rc = 0xBEEF; return -1; }
    return (f->frame_after_slices && f->slices >= f->frame_after_slices) ? 0 : 1;
}
static int stall_calls, stall_slices_at_call;
static void wf_stall(void *c) { struct wait_fake *f = c; stall_calls++; stall_slices_at_call = f->slices; }
static int wf_quit(void *c) { struct wait_fake *f = c; f->quit_checks++; return f->quit_after_slices && f->slices >= f->quit_after_slices; }

static void audio_wait(void) {
    unsigned to = 99; uint32_t rc = 0;
    struct wait_fake f = { .frame_after_slices = 1 };
    int r = ff7_audio_wait_frame(wf_slice, wf_quit, wf_stall, &f, &to, &rc);
    CHECK("audio_wait_frame_at_rest", r == FF7_AUDIO_WAIT_FRAME && to == 0 && f.slices == 1 && f.last_ns == 100000000ull,
          "r %d, timeouts %u, slices %d, slice %llu ns", r, to, f.slices, (unsigned long long)f.last_ns);
    struct wait_fake g = { .quit_after_slices = 3 };   /* no frame ever: a shutdown flag set during the wait ends it */
    r = ff7_audio_wait_frame(wf_slice, wf_quit, wf_stall, &g, &to, &rc);
    CHECK("audio_wait_quit_within_slices", r == FF7_AUDIO_WAIT_QUIT && to == 3 && g.slices == 3, "r %d, timeouts %u, slices %d", r, to, g.slices);
    struct wait_fake h = { .frame_after_slices = 4 };
    r = ff7_audio_wait_frame(wf_slice, wf_quit, wf_stall, &h, &to, &rc);
    CHECK("audio_wait_late_frame", r == FF7_AUDIO_WAIT_FRAME && to == 3, "r %d, timeouts %u", r, to);
    /* a first 1 s stall (10 slices, then a frame): the stall hook fired once, at the first timed-out slice */
    stall_calls = 0;
    struct wait_fake m = { .frame_after_slices = 11 };
    r = ff7_audio_wait_frame(wf_slice, wf_quit, wf_stall, &m, &to, &rc);
    CHECK("audio_wait_stall_logged_at_first_slice", r == FF7_AUDIO_WAIT_FRAME && to == 10 && stall_calls == 1 && stall_slices_at_call == 1,
          "r %d, timeouts %u, hook calls %d (wanted 1), at slice %d (wanted 1)", r, to, stall_calls, stall_slices_at_call);
    stall_calls = 0;
    struct wait_fake q2 = { .frame_after_slices = 1 };
    ff7_audio_wait_frame(wf_slice, wf_quit, wf_stall, &q2, &to, &rc);
    CHECK("audio_wait_no_stall_hook_at_rest", stall_calls == 0, "hook called %d times with a frame at once", stall_calls);
    struct wait_fake k = { .fail_at = 2 };
    r = ff7_audio_wait_frame(wf_slice, wf_quit, wf_stall, &k, &to, &rc);
    CHECK("audio_wait_failure_reported", r == FF7_AUDIO_WAIT_FAILED && rc == 0xBEEF && to == 1, "r %d, rc 0x%x, timeouts %u", r, (unsigned)rc, to);
}

/* The voice as the feeder sees it: 4 blocks of 10 ms, played one after the other; us */
#define GAP_BLOCK 10000ull
struct gap_voice { uint64_t now, left[4]; int n; uint64_t dry, dry_run, longest; };
static void gv_run(struct gap_voice *v, uint64_t us) {
    v->now += us;
    while (us) {
        if (!v->n) { v->dry += us; v->dry_run += us; if (v->dry_run > v->longest) v->longest = v->dry_run; return; }
        const uint64_t t = v->left[0] < us ? v->left[0] : us;
        v->left[0] -= t; us -= t;
        if (!v->left[0]) { for (int i = 1; i < v->n; i++) v->left[i - 1] = v->left[i]; v->n--; }
    }
}
/* one pass of the feeder: the first mix takes first_us, the others mix_us; what the rule counted, and *all_done the old one */
static uint64_t gv_pass(struct gap_voice *v, ff7_audio_gap *g, uint64_t first_us, uint64_t mix_us, int *all_done) {
    const int kept = v->n, refill = 4 - kept;
    ff7_audio_gap_look(g, v->now, kept, GAP_BLOCK);
    for (int i = 0; i < refill; i++) gv_run(v, i ? mix_us : first_us);
    *all_done = refill == 4;
    const uint64_t dry = ff7_audio_gap_queued(g, v->now, refill, GAP_BLOCK);
    for (int i = 0; i < refill; i++) v->left[v->n++] = GAP_BLOCK;
    if (refill) v->dry_run = 0;
    return dry;
}
static void audio_gap(void) {
    struct gap_voice v = { .now = 1000000 };
    ff7_audio_gap g = { 0 };
    int all, old = 0, gaps = 0;
    uint64_t dry = 0;
    CHECK("audio_gap_start", gv_pass(&v, &g, 0, 0, &all) == 0 && all, "the first fill counted as a gap");
    /* an hour of play, 1 to 28 ms a mix, never dry */
    unsigned r = 1;
    for (int i = 0; i < 720000; i++) {
        gv_run(&v, 5000);
        r = r * 1103515245u + 12345u;
        const uint64_t slow = v.n == 3 && r >> 28 == 0 ? 1000 + (r >> 8) % 19000 : 300 + (r >> 8) % 700;
        if (gv_pass(&v, &g, slow, 300, &all)) gaps++;
        old += all;
    }
    CHECK("audio_gap_none", !v.dry && !gaps && !old, "dry %llu us, %d counted, %d all done", (unsigned long long)v.dry, gaps, old);
    /* one mix of 1.4 s, with 3 buffers still queued: the old rule sees 1 done, then 3 */
    while (v.n != 3) gv_run(&v, 1000);
    dry = gv_pass(&v, &g, 1400000, 300, &all);
    gaps = dry > 0; old = all;
    const uint64_t truth = v.longest;
    for (int i = 0; i < 100; i++) { gv_run(&v, 5000); gaps += gv_pass(&v, &g, 300, 300, &all) > 0; old += all; }
    CHECK("audio_gap_one_long_mix", gaps == 1 && !old && truth > 1360000 && dry <= truth && dry + GAP_BLOCK >= truth,
          "%d gap(s) counted (%llu of %llu us), the old rule %d", gaps, (unsigned long long)dry, (unsigned long long)truth, old);
    /* stops of every length: counted when longer than what was queued by a block, never when shorter than it */
    int missed = 0, wrong = 0;
    for (uint64_t us = 0; us < 80000; us += 137) {
        for (int i = 0; i < 20; i++) { gv_run(&v, 5000); gv_pass(&v, &g, 300, 300, &all); }
        v.longest = v.dry_run = 0;
        gv_run(&v, 1000 + us / 7);
        const uint64_t d = gv_pass(&v, &g, us, 300, &all);
        if (d > v.longest) wrong++;
        if (!d && v.longest > GAP_BLOCK) missed++;
    }
    CHECK("audio_gap_every_length", !missed && !wrong, "%d missed, %d too long", missed, wrong);
    /* a pause: the queue is thrown away, and the resume's fill is not a gap */
    v.n = 0;
    gv_run(&v, 3000000);
    ff7_audio_gap_reset(&g);
    CHECK("audio_gap_resume", gv_pass(&v, &g, 5000, 300, &all) == 0 && all, "the resume counted as a gap");
    gv_run(&v, 5000);
    CHECK("audio_gap_after_resume", gv_pass(&v, &g, 300, 300, &all) == 0, "the pass after the resume counted as a gap");
    /* the console slept: the clock went on, the voice did not */
    for (int i = 0; i < 20; i++) { gv_run(&v, 5000); gv_pass(&v, &g, 300, 300, &all); }
    v.now += 60000000;
    gaps = 0;
    for (int i = 0; i < 20; i++) { gaps += gv_pass(&v, &g, 300, 300, &all) > 0; gv_run(&v, 5000); }
    CHECK("audio_gap_sleep", !gaps, "a sleep counted as a gap");
}

int main(void) {
    audio_wait();
    audio_gap();
    limiter_soft_curve();
    limiter_two_sources();
    limiter_log_rate();
    f32_to_s16_clamps();
    two_sources_sum();
    third_source_rejected();
    pause_stops_both();
    close_stops_sources();
    if (fails) { printf("test_audio_mix: %d FAILED\n", fails); return 1; }
    printf("test_audio_mix: all passed\n");
    return 0;
}
