/* src/host/ff7_pace.h: the phase lock of the frame limiter (FF7_PACE), in the console's ticks. First the rule alone, with a queue
 * call that follows the limiter at once; then in a model of the whole way to the screen (limiter, game, render thread, GPU, three
 * buffers, compositor), with both ways a compositor may treat a late frame. Last src/host/ff7_pace.c: the knob, the turns, the label. */
#include "ff7_pace.h"
#include "ff7_knob.h"
#include "ff7_perf.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

static int g_checks;
#define CHECK(c, ...) do { g_checks++; if (!(c)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); return 1; } } while (0)

#define FREQ 19200000.0
#define MS(n) ((n) * FREQ / 1000.0)
#define T (FREQ / 60.0)
#define STEP_MAX (MS(0.05) + 1)
static double rnd(void) { return rand() / (RAND_MAX + 1.0); }
static double gauss(void) { double s = 0; for (int i = 0; i < 12; i++) s += rnd(); return s - 6.0; }

/* FFNx's limiter while it banks (misc.cpp, ff7_limit_fps): it waits for last + period + shift; what a late frame owes, three periods
 * at most, stays owed; 8 periods late it begins anew */
typedef struct { double last, owed; } limiter;
static double limit(limiter *l, double now, double period, double shift)
{
    const double due = l->last + period + shift, t = now > due ? now : due, late = t - due;
    l->owed = late < 8 * period ? fmin(late, 3 * period) : 0;
    l->last = t - l->owed;
    return t;
}

/* ---- the rule alone ---- */
typedef struct {
    ff7_pace s;
    limiter l;
    ff7_rf_clock k;
    double now, queued, lag;            /* lag: from the limiter to the queue call */
    double big;                         /* the largest move, ticks */
    int per, bank, edge, jumps;
    double jump;                        /* the last jump */
} rig;
static void rig_start(rig *r, double hz, double phase_ms, double lag_ms, int per)
{
    memset(r, 0, sizeof *r);
    r->k.state = FF7_RF_GOOD;
    r->k.gen = 1;
    r->k.at = (uint64_t)(MS(4000) + MS(phase_ms));
    r->k.period = FREQ / hz;
    r->now = r->l.last = MS(5000);
    r->lag = MS(lag_ms);
    r->per = per;
    r->bank = 1;
}
/* a frame whose work takes `work_ms`; returns how it was moved */
static double frame(rig *r, double work_ms)
{
    r->now += MS(work_ms);
    const ff7_pace_frame f = { FREQ, r->per, r->bank, r->edge, (uint64_t)r->l.last, r->l.owed, (uint64_t)r->queued };
    const double shift = ff7_pace_next(&r->s, &r->k, &f);
    if (shift > STEP_MAX) { r->jumps++; r->jump = shift; }
    else if (fabs(shift) > r->big) r->big = fabs(shift);
    r->now = limit(&r->l, r->now, r->per * T, shift);
    r->queued = r->now + r->lag + MS(0.12) * gauss();
    return shift;
}
/* the queue calls' place after a refresh, off the one wanted, ms */
static double off(const rig *r)
{
    const double p = r->k.period, want = r->edge ? p - MS(FF7_PACE_EDGE_MS) : MS(FF7_PACE_LOCK_MS);
    double d = fmod(r->l.last + r->lag - (double)r->k.at - want, p);
    if (d < 0) d += p;
    return (d > p / 2 ? d - p : d) * 1000.0 / FREQ;
}

/* from every phase, without a jump: there within 3 s, never by more than 0.05 ms a frame, and it stays; at 60.05 and 59.94 Hz too */
static int test_settles(void)
{
    static const double hz[] = { 60.0, 59.94, 60.05 };
    for (int h = 0; h < 3; h++) for (int edge = 0; edge < 2; edge++) for (int q = 0; q < 67; q++) {
        rig r;
        rig_start(&r, hz[h], q * 0.25, 13, 1);
        r.edge = edge;
        frame(&r, 8);
        r.s.jump = 0;
        for (int i = 0; i < 180 + (h ? 90 : 0); i++) frame(&r, 8);   /* a refresh that runs away takes a third of the step */
        for (int i = 0; i < 3600; i++) {
            frame(&r, 8);
            CHECK(fabs(off(&r)) < 0.35, "%.2f Hz, phase %.2f, %s: %.2f ms off at frame %d", hz[h], q * 0.25, edge ? "edge" : "lock", off(&r), i);
        }
        CHECK(!r.jumps && r.big <= STEP_MAX, "a move of %.3f ms, %d jumps", r.big * 1000 / FREQ, r.jumps);
        CHECK(!r.s.later && !r.s.stuck, "the short way");
    }
    return 0;
}

/* the start, a long stop, a turn: at once, always later, by less than a refresh, and once */
static int test_jumps(void)
{
    for (int q = 0; q < 34; q++) {
        rig r;
        rig_start(&r, 60, q * 0.5, 13, 1);
        for (int i = 0; i < 20; i++) frame(&r, 8);
        CHECK(fabs(off(&r)) < 0.9 && r.jumps <= 1, "phase %.1f: %.2f ms off, %d jumps", q * 0.5, off(&r), r.jumps);
        for (int i = 0; i < 100; i++) frame(&r, 8);
        const int had = r.jumps;
        /* a load of 200 ms plus anything: the grid begins where it ends */
        for (int stop = 0; stop < 5; stop++) {
            frame(&r, 200 + stop * 3.7);
            const double was = off(&r);
            frame(&r, 8);
            CHECK(fabs(off(&r)) < 0.6, "%.2f ms off after a stop (%.2f)", off(&r), was);
            CHECK(r.jump < T, "a jump of %.2f ms", r.jump * 1000 / FREQ);
            for (int i = 0; i < 60; i++) frame(&r, 8);
        }
        CHECK(r.jumps <= had + 5, "one jump a stop: %d", r.jumps - had);
        r.edge = 1;
        ff7_pace_again(&r.s);
        frame(&r, 8);
        CHECK(fabs(off(&r)) < 0.5, "%.2f ms off after the turn", off(&r));
        CHECK(r.big <= STEP_MAX, "a move of %.3f ms", r.big * 1000 / FREQ);
    }
    return 0;
}

/* slow frames do not move the grid, and the lock holds through them */
static int test_slow_frames(void)
{
    rig r;
    rig_start(&r, 60, 7, 13, 1);
    for (int i = 0; i < 300; i++) frame(&r, 8);
    for (int n = 0; n < 40; n++) {
        const double before = r.l.last;
        const double a = frame(&r, 25);
        CHECK(fabs(r.l.last - before - T - a) < 1, "the grid moved by %.3f ms", (r.l.last - before - T) * 1000 / FREQ);
        CHECK(r.l.owed > MS(8), "it owes");
        const double b = frame(&r, 8);
        CHECK(fabs(b) < 1 || r.s.on_time, "moved while it owed");
        for (int i = 0; i < 30; i++) { frame(&r, 8); CHECK(fabs(off(&r)) < 0.5, "%.2f ms off", off(&r)); }
    }
    CHECK(!r.jumps || r.jumps == 1, "%d jumps", r.jumps);
    /* a slow stretch, catching up all the time (skipped frames): nothing moves at all */
    for (int i = 0; i < 5; i++) frame(&r, 20);
    for (int i = 0; i < 200; i++) CHECK(frame(&r, 17.2) == 0, "moved in a slow stretch");
    return 0;
}

static double quiet_frames(rig *r, int n) { double m = 0; for (int i = 0; i < n; i++) m = fmax(m, fabs(frame(r, 8))); return m; }

/* off: another rate, no clock, a limiter that does not bank (movies, other speeds, catch-up off), a pace that is no whole number of
 * refreshes; and on again after it */
static int test_off(void)
{
    static const double bad[] = { 40, 50, 59, 59.8, 60.2, 72 };
    for (int h = 0; h < 6; h++) {
        rig r;
        rig_start(&r, bad[h], 7, 13, 1);
        CHECK(quiet_frames(&r, 600) == 0, "%.1f Hz moved it", bad[h]);
    }
    for (int what = 0; what < 4; what++) {
        rig r;
        rig_start(&r, 60, 7, 13, 1);
        quiet_frames(&r, 200);
        const double grid = r.l.last;
        if (what == 0) r.k.state = FF7_RF_SEARCH;
        if (what == 1) r.k.state = FF7_RF_FAILED;
        if (what == 2) r.bank = 0;
        if (what == 3) r.per = 0;
        const ff7_pace_frame f = { FREQ, r.per, r.bank, 0, (uint64_t)grid, 0, (uint64_t)r.queued };
        for (int i = 0; i < 100; i++) CHECK(ff7_pace_next(&r.s, &r.k, &f) == 0, "case %d", what);
        r.k.state = FF7_RF_GOOD;
        r.bank = r.per = 1;
        r.k.at += (uint64_t)MS(3);      /* it was 3 ms off when it came back: slowly, as the picture did not stand still */
        const int had = r.jumps;
        for (int i = 0; i < 100; i++) frame(&r, 8);
        CHECK(fabs(off(&r)) < 0.4 && r.jumps == had, "case %d: %.2f ms off, %d jumps", what, off(&r), r.jumps - had);
    }
    return 0;
}

/* 30 and 15 FPS: the same place after a refresh, two and four refreshes apart */
static int test_other_paces(void)
{
    for (int per = 2; per <= 4; per += 2) for (int q = 0; q < 34; q++) {
        rig r;
        rig_start(&r, 60, q * 0.5, 13, per);
        frame(&r, 8);
        r.s.jump = 0;
        for (int i = 0; i < 180; i++) frame(&r, 8);
        for (int i = 0; i < 300; i++) { frame(&r, 8); CHECK(fabs(off(&r)) < 0.35, "%d refreshes, phase %.1f: %.2f ms off", per, q * 0.5, off(&r)); }
        CHECK(r.big <= STEP_MAX, "a move of %.3f ms", r.big * 1000 / FREQ);
        /* from 60 into this pace and back: no jump */
        r.per = 1;
        const int had = r.jumps;
        for (int i = 0; i < 200; i++) frame(&r, 8);
        CHECK(r.jumps == had && fabs(off(&r)) < 0.35, "back at 60");
    }
    return 0;
}

/* the queue call comes sooner or later in another scene: it follows, slowly */
static int test_lag_changes(void)
{
    rig r;
    rig_start(&r, 60, 2, 13, 1);
    for (int i = 0; i < 200; i++) frame(&r, 8);
    static const double lag[] = { 5, 14, 9, 17, 2, 13 };
    for (int n = 0; n < 6; n++) {
        r.lag = MS(lag[n]);
        const int had = r.jumps;
        for (int i = 0; i < 400; i++) frame(&r, 8);
        CHECK(fabs(off(&r)) < 0.35 && r.jumps == had, "lag %.0f: %.2f ms off", lag[n], off(&r));
    }
    return 0;
}

/* a queue call that does not follow the limiter (the display's queue is full: the display lets it go): not earlier and earlier for
 * ever. Never let go: it gives up, until something new happens */
static int test_does_not_follow(void)
{
    for (int q = 0; q < 17; q++) {
        rig r;
        rig_start(&r, 60, 0, 13, 1);
        const double begin = r.l.last;
        double least = 0;
        int moving = 0;
        for (int i = 0; i < 20000; i++) {
            r.now += MS(8);
            const ff7_pace_frame f = { FREQ, 1, 1, 0, (uint64_t)r.l.last, r.l.owed, (uint64_t)r.queued };
            const double shift = ff7_pace_next(&r.s, &r.k, &f);
            r.now = limit(&r.l, r.now, T, shift);
            r.queued = (double)r.k.at + ceil((r.now - (double)r.k.at) / T) * T + MS(q);   /* the display's own time */
            least = fmin(least, r.l.last - begin - (i + 1) * T);
            if (i > 10000 && shift != 0) moving = 1;
        }
        CHECK(least > -MS(10), "phase %d: %.1f ms earlier", q, -least * 1000 / FREQ);
        CHECK(!moving, "phase %d: still moving after minutes", q);
        CHECK(q == 4 || q == 3 || q == 5 || r.s.stuck, "phase %d: it says that it gave up", q);
    }
    return 0;
}

/* ---- the whole way to the screen ---- */
typedef struct {
    int repeats, late_repeats, swaps_late;
    double latency, extra;
    int tagged[4], there[4];             /* DRIVER: the counted frames by the window's tag, and those within 1.5 ms of its place */
    int not_held;                        /* ... frames whose label said NOT HELD */
} seen;
enum { FIFO, COLLAPSE };
/* who moves the limiter: nobody, the rule, or ff7_pace.c with FF7_PACE=alt (below) */
enum { NOBODY, RULE, DRIVER };
static double driver_shift(double last, double owed, double queued, int *tag, int *not_held);
/* `secs` at 60 FPS, refreshes at phase + n * period. turning: the camera turns, the work swings, and a frame now and then takes 4 to
 * 9 ms longer. rule: a frame whose GPU work misses its refresh delays the ones after it (FIFO), or is replaced by the next (COLLAPSE) */
static seen model(double hz, double phase_ms, int secs, int rule, int lock, unsigned seed)
{
    enum { N = 60 * 240 };
    static double q[N], flip[N];
    static char lost[N];
    srand(seed);
    seen out;
    memset(&out, 0, sizeof out);
    const double p = FREQ / hz, phase = MS(5000) + MS(phase_ms);
    limiter l = { MS(5000), 0 };
    ff7_pace s;
    memset(&s, 0, sizeof s);
    s.jump = 0;                          /* the worst case: it has to walk there */
    const ff7_rf_clock k = { FF7_RF_GOOD, 1, (uint64_t)phase, p };
    double game = MS(5000), rt = 0, gpu = 0, last_flip = -1e9;
    int seen_q = -1;
    const int n = secs * 60;
    for (int i = 0; i < n; i++) {
        const double a = 0.5 + 0.5 * sin(2 * M_PI * i / (60 * 8.0));
        double work = 7.6 + 0.9 * a + 0.12 * gauss();
        if (rnd() < 0.15 / 60) work += 4 + 5 * rnd();
        const double submit = 4.3 + 0.9 * a + 0.12 * gauss();
        const double gpu_ms = 10.5 + 5.0 * a * a * 0.7 + fabs(0.8 * gauss());
        while (seen_q + 1 < i && q[seen_q + 1] <= game) seen_q++;
        const ff7_pace_frame f = { FREQ, 1, 1, 0, (uint64_t)l.last, l.owed, (uint64_t)(seen_q >= 0 ? q[seen_q] : 0) };
        int tag = 0, not_held = 0;
        const double t = limit(&l, game, T, lock == DRIVER ? driver_shift(l.last, l.owed, seen_q >= 0 ? q[seen_q] : 0, &tag, &not_held)
                                            : lock ? ff7_pace_next(&s, &k, &f) : 0);
        const double start = fmax(t + MS(work), rt);      /* bgfx::frame hands over when the render thread is done */
        game = start;
        double deq = start + MS(submit) * 0.95;
        if (i >= 2) {                                     /* a free buffer: the one two frames back is on the screen */
            int j = i - 2;
            while (j >= 0 && lost[j]) j--;
            if (j >= 0) deq = fmax(deq, phase + flip[j] * p + MS(0.1));
        }
        q[i] = rt = deq + MS(submit) * 0.05;
        if (lock == DRIVER) {
            const double want = tag == 2 ? p - MS(FF7_PACE_EDGE_MS) : MS(FF7_PACE_LOCK_MS);
            out.tagged[tag]++;
            out.there[tag] += fabs(ff7_pace_round(q[i] - phase - want, p)) <= MS(1.5);
            out.not_held += not_held;
        }
        gpu = fmax(fmax(gpu, start + MS(1)) + MS(gpu_ms), q[i]);
        const double latch = ceil((q[i] - phase) / p), ready = ceil((gpu + MS(1) - phase) / p);
        double fl = fmax(latch + 1, ready);
        lost[i] = 0;
        if (rule == COLLAPSE && fl <= last_flip && i && !lost[i - 1]) {
            lost[i - 1] = 1;                              /* two for one refresh: the older one is never seen */
            fl = last_flip;
        } else {
            fl = fmax(fl, last_flip + 1);
        }
        flip[i] = last_flip = fl;
        out.latency += (phase + fl * p - t) / n;
    }
    double before = -1;
    for (int i = 0; i < n; i++) {
        if (lost[i]) continue;
        if (before >= 0 && flip[i] - before > 1) { out.repeats++; if (i > 60 * 5) out.late_repeats++; }
        before = flip[i];
    }
    out.extra = l.last - MS(5000) - n * T;
    return out;
}

static int test_model(void)
{
    int bad_phases = 0, worst = 0;
    for (int rule = FIFO; rule <= COLLAPSE; rule++) for (int ph = 0; ph < 17; ph++) for (unsigned seed = 1; seed <= 3; seed++) {
        const seen free_run = model(60.0, ph, 120, rule, 0, seed), locked = model(60.0, ph, 120, rule, 1, seed);
        CHECK(locked.late_repeats == 0, "%s phase %d seed %u: %d repeats after 5 s with the lock", rule ? "collapse" : "fifo", ph, seed, locked.late_repeats);
        CHECK(locked.repeats <= 3, "%s phase %d seed %u: %d repeats while it settles", rule ? "collapse" : "fifo", ph, seed, locked.repeats);
        CHECK(fabs(locked.extra) < MS(35), "the lock moved the game by %.1f ms", locked.extra * 1000 / FREQ);
        if (rule == COLLAPSE && free_run.late_repeats > 10) bad_phases++;
        if (rule == COLLAPSE && free_run.late_repeats > worst) worst = free_run.late_repeats;
        if (rule == FIFO) CHECK(free_run.late_repeats <= 2, "strict order, phase %d: %d", ph, free_run.late_repeats);
    }
    /* the model shows what the lock is for: some phases, late frames replaced, repeats all along */
    CHECK(bad_phases >= 6, "%d bad phases", bad_phases);
    printf("  model: without the lock %d of 51 runs with late frames replaced have repeats, up to %d in 2 minutes; with it none after 5 s\n", bad_phases, worst);
    for (int rule = FIFO; rule <= COLLAPSE; rule++) for (int ph = 0; ph < 17; ph++) {
        const seen tv = model(59.94, ph, 120, rule, 1, 7);
        CHECK(tv.late_repeats <= 1, "59.94 Hz, %s, phase %d: %d", rule ? "collapse" : "fifo", ph, tv.late_repeats);
    }
    return 0;
}

/* ---- ff7_pace.c: ticks are ns here ---- */
int g_ff7_perf_on = 1;
static uint64_t g_ns = 5000000000ull;
static int g_tag;
uint64_t ff7r_perf_ticks(void) { return g_ns; }
void ff7r_perf_pace(int turn) { g_tag = turn; }

#define P 16666667.0
static double d_last, d_phase;
static uint64_t d_queued;
/* a frame of the game with 8 ms of work and a queue call 13 ms after the limiter; returns the shift, ms */
static double d_frame(int per, int bank, double work_ms)
{
    const double shift = ff7r_pace_shift(per, bank) * 1e9;
    const double due = d_last + (per ? per : 1) * P + shift, now = fmax(d_last + work_ms * 1e6, due);
    d_last = now;
    g_ns = d_queued = (uint64_t)(now + 13e6 - (now + 13e6 >= now + P ? P : 0));
    ff7r_queue_stamp();
    ff7r_pace_waited((uint64_t)now, 0);
    return shift / 1e6;
}
static double d_place(void) { return fmod((double)d_queued - d_phase, P) / 1e6; }
static void d_clock(double phase)
{
    d_phase = phase;
    const ff7_rf_clock k = { FF7_RF_GOOD, 0, (uint64_t)phase, P };
    ff7r_refresh_put(&k);
}

static int test_driver(void)
{
    d_last = 5e9;
    d_clock(4e9 + 1e6);
    /* 0: nothing, whatever the display does */
    for (int i = 0; i < 500; i++) CHECK(d_frame(1, 1, 8) == 0, "the knob at 0 moved it");
    CHECK(!ff7r_pace_label() && ff7r_pace_counts() && !g_tag, "no label, no tag, all counted");
    /* 1: the lock, once by a jump, no label */
    ff7r_pace_set(FF7_KNOB_ON);
    int jumps = 0;
    for (int i = 0; i < 300; i++) jumps += d_frame(1, 1, 8) > 0.051;
    CHECK(jumps <= 1 && fabs(d_place() - 4) < 0.3, "%d jumps, %.2f ms after a refresh", jumps, d_place());
    CHECK(!ff7r_pace_label() && ff7r_pace_counts() && g_tag == 1, "no label; tagged");
    /* alt: 10 s each, named; its first second not counted; the other turn at once */
    ff7r_pace_set(FF7_KNOB_ALT);
    for (int i = 0; i < 570; i++) {
        d_frame(1, 1, 8);
        CHECK(!strcmp(ff7r_pace_label(), "Frame timing: LOCK") && g_tag == 1, "frame %d: %s", i, ff7r_pace_label());
    }
    int n = 0;
    while (!strcmp(ff7r_pace_label(), "Frame timing: LOCK") && n++ < 40) d_frame(1, 1, 8);
    CHECK(!strcmp(ff7r_pace_label(), "Frame timing: EDGE") && !ff7r_pace_counts(), "the turn: %s", ff7r_pace_label());
    g_tag = 0;
    d_frame(1, 1, 8);
    CHECK(fabs(d_place() - (P / 1e6 - 1)) < 0.4, "EDGE: %.2f ms after a refresh", d_place());
    for (int i = 0; i < 57; i++) d_frame(1, 1, 8);
    CHECK(!ff7r_pace_counts() && !g_tag, "still its first second: neither counted nor tagged");
    for (int i = 0; i < 4; i++) d_frame(1, 1, 8);
    CHECK(ff7r_pace_counts() && g_tag == 2, "counted and tagged from here");
    for (int i = 0; i < 560; i++) d_frame(1, 1, 8);
    CHECK(!strcmp(ff7r_pace_label(), "Frame timing: LOCK") && fabs(d_place() - 4) < 0.4, "and back: %.2f", d_place());
    /* HOME: the clock goes, the game stands still for 20 s, another clock comes 0.3 s after it. The turn's time stands still too */
    ff7r_refresh_drop(FF7_RF_SEARCH);
    d_last += 20e9;
    for (int i = 0; i < 18; i++) CHECK(d_frame(1, 1, 8) == 0, "moved without a clock");
    CHECK(!strcmp(ff7r_pace_label(), "Frame timing: LOCK") || !strcmp(ff7r_pace_label(), "Frame timing: OFF"), "label");
    d_clock(d_last + 2e6);
    jumps = 0;
    for (int i = 0; i < 60; i++) jumps += d_frame(1, 1, 8) > 0.051;
    CHECK(jumps == 1 && fabs(d_place() - 4) < 0.4 && !strcmp(ff7r_pace_label(), "Frame timing: LOCK"), "after HOME: %d jumps, %.2f", jumps, d_place());
    /* no signal any more, or a limiter that does not bank: OFF, after 3 s of it */
    ff7r_refresh_drop(FF7_RF_FAILED);
    for (int i = 0; i < 150; i++) d_frame(1, 1, 8);
    CHECK(!strcmp(ff7r_pace_label(), "Frame timing: LOCK"), "not yet");
    for (int i = 0; i < 50; i++) d_frame(1, 1, 8);
    CHECK(!strcmp(ff7r_pace_label(), "Frame timing: OFF"), "%s", ff7r_pace_label());
    d_clock(d_last);
    d_frame(1, 1, 8);
    d_frame(1, 1, 8);
    CHECK(!strcmp(ff7r_pace_label(), "Frame timing: LOCK"), "on again");
    for (int i = 0; i < 200; i++) CHECK(d_frame(1, 0, 8) == 0, "moved without the bank");
    CHECK(!strcmp(ff7r_pace_label(), "Frame timing: OFF"), "%s", ff7r_pace_label());
    ff7r_pace_set(FF7_KNOB_OFF);
    return 0;
}

/* what a child's ff7_pace.c wrote to stderr so far */
static char g_err[1 << 16];
static const char *err_text(void)
{
    fflush(stderr);
    const off_t end = lseek(2, 0, SEEK_END);
    const ssize_t n = pread(2, g_err, sizeof g_err - 1 < (size_t)end ? sizeof g_err - 1 : (size_t)end, 0);
    g_err[n > 0 ? n : 0] = 0;
    return g_err;
}
static int said(const char *what) { int n = 0; for (const char *p = err_text(); (p = strstr(p, what)); p++) n++; return n; }

/* a frame whose queue call comes `after_ms` after a refresh whatever the limiter does (the display lets it go) */
static void d_fixed(double after_ms)
{
    const double shift = ff7r_pace_shift(1, 1) * 1e9;
    d_last = fmax(d_last + 8e6, d_last + P + shift);
    g_ns = d_queued = (uint64_t)(d_phase + (floor((d_last - d_phase) / P) + 1) * P + after_ms * 1e6);
    ff7r_queue_stamp();
    ff7r_pace_waited((uint64_t)d_last, 0);
}

/* FF7_PACE=alt, 6 minutes, the queue calls at 9 ms whatever the lock does: no turn is held, and screen, tag and log say so */
static int test_alt_not_held(void)
{
    d_last = 5e9;
    d_clock(4e9 + 1e6);
    ff7r_pace_set(FF7_KNOB_ALT);
    int named = 0, tagged = 0, frames = 6 * 60 * 60;
    for (int i = 0; i < frames; i++) {
        g_tag = 0;
        d_fixed(9);
        named += strcmp(ff7r_pace_label(), "Frame timing: NOT HELD") != 0;
        CHECK(!g_tag || ff7r_pace_counts(), "tagged, but not counted");
        tagged += g_tag == 1 || g_tag == 2;
        if (i == 59) CHECK(!strcmp(ff7r_pace_label(), "Frame timing: NOT HELD"), "after a second: %s", ff7r_pace_label());
    }
    const int turns = said("from here LOCK") + said("from here EDGE") + 1;
    CHECK(turns >= 35 && named <= turns * 45, "named in %d of %d frames, %d turns", named, frames, turns);
    CHECK(tagged <= 45, "tagged as held: %d frames", tagged);
    CHECK(said("not held") >= turns - 1 && said("not held") <= turns, "%d lines for %d turns", said("not held"), turns);
    CHECK(said("LOCK is not held: the last 60 queue calls came 9.0 ms after a refresh (9.0 to 9.0), not 4.0") > 10, "%s", err_text());
    CHECK(said("EDGE is not held: the last 60 queue calls came 9.0 ms after a refresh (9.0 to 9.0), not 15.7") > 10, "%s", err_text());
    CHECK(!said("in place"), "in place?");
    return 0;
}

/* FF7_PACE=1, the same: the line comes after about 3 s, and later the one that it gave up */
static int test_on_not_held(void)
{
    d_last = 5e9;
    d_clock(4e9 + 1e6);
    ff7r_pace_set(FF7_KNOB_ON);
    for (int i = 0; i < 150; i++) d_fixed(9);
    CHECK(!said("not held") && g_tag == 3, "too soon, or tagged %d", g_tag);
    for (int i = 0; i < 90; i++) d_fixed(9);
    CHECK(said("LOCK is not held: ") == 1, "after 4 s: %s", err_text());
    for (int i = 0; i < 6000; i++) d_fixed(9);
    CHECK(said("LOCK is not held: ") == 1 && said("the frames do not follow the limiter") == 1 && !said("in place"), "%s", err_text());
    /* and they follow again after a stop: in place, said */
    d_last += 1e9;
    for (int i = 0; i < 200; i++) d_frame(1, 1, 8);
    CHECK(said("in place") == 1 && g_tag == 1, "%s", err_text());
    return 0;
}

/* long runs do not use up the lines of the failures; every kind's last line says that it is the last */
static int test_lines_end(void)
{
    d_last = 5e9;
    d_clock(4e9 + 1e6);
    ff7r_pace_set(FF7_KNOB_ALT);
    for (int i = 0; i < 100 * 600; i++) d_frame(1, 1, 8);
    CHECK(said("in place") > 20 && said("(the last line of this kind)") == 1 && !said("not held"), "%d in place", said("in place"));
    for (int i = 0; i < 1200; i++) d_fixed(9);
    CHECK(said("not held") >= 1, "a failure after all of them is said");
    return 0;
}

/* a slow frame now and then: no flicker. One in ten: still held. Most of them: not held, within a second */
static int test_misses(void)
{
    d_last = 5e9;
    d_clock(4e9 + 1e6);
    ff7r_pace_set(FF7_KNOB_ALT);
    for (int i = 0; i < 120; i++) d_frame(1, 1, 8);
    for (int i = 0; i < 400; i++) {
        d_frame(1, 1, 8);
        if (i % 60 < 3 || i % 10 == 9) { g_ns += 4000000; ff7r_queue_stamp(); }
        CHECK(!strcmp(ff7r_pace_label(), "Frame timing: LOCK") && g_tag == 1, "frame %d: %s", i, ff7r_pace_label());
    }
    for (int i = 0; i < 60; i++) { d_frame(1, 1, 8); if (i % 8) { g_ns += 4000000; ff7r_queue_stamp(); } }
    CHECK(!strcmp(ff7r_pace_label(), "Frame timing: NOT HELD") && g_tag == 3, "%s", ff7r_pace_label());
    return 0;
}

/* the line that it is in place says what was measured, not what was asked for */
static int test_measured(void)
{
    d_last = 5e9;
    d_clock(4e9 + 1e6);
    ff7r_pace_set(FF7_KNOB_ON);
    for (int i = 0; i < 200; i++) { d_frame(1, 1, 8); if (i & 1) { g_ns += 800000; ff7r_queue_stamp(); } }
    CHECK(said("in place: LOCK: the last 60 queue calls came 4.0 ms after a refresh (3.6 to 4.4), 12.7 before the next") == 1, "%s", err_text());
    return 0;
}

/* a jump of the lock is no repeat: 10 long stops, then turns, as the render thread counts them (ff7_refresh.h) */
static int test_jump_not_counted(void)
{
    for (int late = 0; late < 2; late++) {      /* the swap comes before, or after, the next frame's boundary */
        ff7_rf_count c = { 0 };
        int n[4] = { 0 }, jumps = 0;
        uint64_t before = 0;
        d_last = 5e9 + late * 1000e9;
        d_clock(d_last - 1e9 + 1e6);
        ff7r_pace_set(FF7_KNOB_ON);
        for (int i = 0; i < 1300; i++) {
            if (i % 120 == 119) d_last += 300e6 + (i / 120) * 3.1e6;    /* a load; it leaves the grid anywhere */
            jumps += d_frame(1, 1, 8) > 0.051;
            ff7r_refresh_pace(ff7r_pace_counts() ? 1 : 0);
            ff7r_refresh_frame();
            ff7_rf_clock k;
            uint64_t left;
            ff7r_refresh_get(&k);
            const uint64_t at = late ? before : ff7r_queued_at();
            before = ff7r_queued_at();
            if (at) n[ff7_rf_queued(&c, &k, ff7r_refresh_per(), at, &left)]++;
        }
        CHECK(jumps >= 8, "%d jumps", jumps);
        CHECK(!n[FF7_RF_REPEAT] && !n[FF7_RF_DOUBLE], "late %d: %d repeats, %d doubles from %d jumps", late, n[FF7_RF_REPEAT], n[FF7_RF_DOUBLE], jumps);
        CHECK(n[FF7_RF_OK] > 1300 - 11 * 7, "only %d counted", n[FF7_RF_OK]);
    }
    return 0;
}

/* the model with the real driver in alt: what a window is tagged with is where its frames were */
static double driver_shift(double last, double owed, double queued, int *tag, int *not_held)
{
    const double ns = 1e9 / FREQ;
    if (queued) { g_ns = (uint64_t)(queued * ns); ff7r_queue_stamp(); }
    g_tag = 0;
    ff7r_pace_waited((uint64_t)((last + owed) * ns), owed / FREQ);
    *tag = g_tag;
    const double shift = ff7r_pace_shift(1, 1) * FREQ;
    *not_held = !strcmp(ff7r_pace_label(), "Frame timing: NOT HELD");
    return shift;
}
static int g_rule, g_phase;
static int test_model_driver(void)
{
    const ff7_rf_clock k = { FF7_RF_GOOD, 0, (uint64_t)((MS(5000) + MS(g_phase)) * 1e9 / FREQ), 1e9 / 60.0 };
    ff7r_refresh_put(&k);
    ff7r_pace_set(FF7_KNOB_ALT);
    const seen s = model(60.0, g_phase, 120, g_rule, DRIVER, 5);
    CHECK(s.tagged[1] > 2500 && s.there[1] > 0.97 * s.tagged[1], "LOCK: %d of %d in place", s.there[1], s.tagged[1]);
    CHECK(s.tagged[2] < 100 || s.there[2] > 0.8 * s.tagged[2], "EDGE: %d of %d in place", s.there[2], s.tagged[2]);
    fprintf(stdout, "  model, FF7_PACE=alt, %s, phase %2d: LOCK %4d of %4d in place, EDGE %4d of %4d, not held %d\n", g_rule ? "replaced" : "in order",
            g_phase, s.there[1], s.tagged[1], s.there[2], s.tagged[2], s.not_held);
    return 0;
}

/* ff7_pace.c keeps its state for the run: each of these gets a run of its own, its stderr in a file */
static int alone(int (*test)(void))
{
    fflush(stdout);
    const pid_t pid = fork();
    if (!pid) {
        FILE *f = tmpfile();
        if (!f || dup2(fileno(f), 2) < 0) _exit(2);
        const int bad = test();
        fflush(stdout);
        _exit(bad != 0);
    }
    int st = 1;
    g_checks++;
    return waitpid(pid, &st, 0) != pid || st;
}

int main(void)
{
    srand(1);
    if (alone(test_driver) || alone(test_alt_not_held) || alone(test_on_not_held) || alone(test_lines_end) || alone(test_misses) || alone(test_measured) ||
        alone(test_jump_not_counted)) return 1;
    for (g_rule = FIFO; g_rule <= COLLAPSE; g_rule++) for (g_phase = 0; g_phase < 17; g_phase += 4) if (alone(test_model_driver)) return 1;
    if (test_settles() || test_jumps() || test_slow_frames() || test_off() || test_other_paces() || test_lag_changes() || test_does_not_follow() || test_model())
        return 1;
    printf("test_pace: %d checks passed\n", g_checks);
    return 0;
}
