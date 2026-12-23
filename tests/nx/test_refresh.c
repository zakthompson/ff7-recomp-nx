/* src/host/ff7_refresh.h: when the display refreshes (from a few samples of its signal), when the GPU was done with a picture (its own
 * stamps on the CPU's counter, results that come late or never), and at which refresh the picture is seen (FF7_PERF's "shown" part). The
 * signal and the main thread's pump are made up here, in the console's ticks. Then src/host/ff7_refresh.c: what the threads share. */
#include "ff7_refresh.h"
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_checks;
#define CHECK(c, ...) do { g_checks++; if (!(c)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); return 1; } } while (0)

#define FREQ 19200000.0
#define MS(n) ((n) * FREQ / 1000.0)
static uint64_t g_fake;                                     /* ff7_refresh.c's clock, in the last test */
uint64_t ff7r_perf_ticks(void) { return g_fake; }

/* a display: refreshes at phase + k * period; the waiting thread sees each one up to `late` ms after it */
typedef struct { double period, phase, late; int silent; } panel;
static panel panel_hz(double hz, double phase_ms, double late_ms)
{
    const panel p = { FREQ / hz, MS(phase_ms), MS(late_ms), 0 };
    return p;
}
static double next_refresh(const panel *p, double t) { return p->phase + ceil((t - p->phase) / p->period) * p->period; }
static double rnd(void) { return rand() / (RAND_MAX + 1.0); }

/* the pump: a step every 10 ms, and a wait when one is due. Until `until`, or the first result other than MORE. */
typedef struct { ff7_rf rf; double t; double waits[4096][2]; int nwaits; int rounds; int stall; } pump;
static int run(pump *u, const panel *p, double until, ff7_rf_clock *k)
{
    while (u->t < until) {
        int r = FF7_RF_MORE;
        if (ff7_rf_due(&u->rf, (uint64_t)u->t)) {
            const double t0 = u->t, at = next_refresh(p, t0) + rnd() * p->late, end = t0 + MS(FF7_RF_WAIT_MS);
            const int seen = !p->silent && at <= end;
            u->t = seen ? at : end;
            u->waits[u->nwaits % 4096][0] = t0;
            u->waits[u->nwaits++ % 4096][1] = u->t;
            r = ff7_rf_sample(&u->rf, (uint64_t)t0, (uint64_t)u->t, seen, k);
        }
        u->t += MS(10.0 + 0.3 * rnd());
        if (u->stall && rnd() < 0.02) u->t += MS(40 * rnd());
        if (r != FF7_RF_MORE) { u->rounds++; return r; }
    }
    return FF7_RF_MORE;
}
static void start(pump *u, double t)
{
    memset(u, 0, sizeof *u);
    u->t = t;
    ff7_rf_start(&u->rf, FREQ, (uint64_t)t);
}

/* how far the clock's refreshes are from the display's at t, in ms (never over half a refresh) */
static double off_ms(const ff7_rf_clock *k, const panel *p, double t)
{
    const double since = fmod(t - p->phase, p->period);
    double d = ff7_rf_since(k, (uint64_t)t) - since;
    if (d > p->period / 2) d -= p->period;
    if (d < -p->period / 2) d += p->period;
    return d * 1000.0 / FREQ;
}

/* the rates a console's display has: found within half a second, right to 0.3 ms from the second step on, for ten minutes */
static int test_found(void)
{
    static const double hz[] = { 60.0, 59.94, 60.05, 60.15, 59.85 };
    for (int h = 0; h < 5; h++) for (int ph = 0; ph < 17; ph++) {
        const panel p = panel_hz(hz[h], ph, 0.15);
        pump u;
        ff7_rf_clock k = { 0 };
        start(&u, MS(5000));
        CHECK(run(&u, &p, MS(6000), &k) == FF7_RF_CLOCK, "%.2f Hz phase %d: nothing found", hz[h], ph);
        CHECK(u.t - MS(5000) < MS(500), "%.2f Hz: found after %.0f ms", hz[h], (u.t - MS(5000)) * 1000 / FREQ);
        CHECK(fabs(off_ms(&k, &p, u.t)) < 0.35, "%.2f Hz: %.2f ms off at first", hz[h], off_ms(&k, &p, u.t));
        for (int r = 1; r < 120; r++) {
            CHECK(run(&u, &p, u.t + MS(9000), &k) == FF7_RF_CLOCK, "%.2f Hz phase %d: lost in round %d", hz[h], ph, r);
            if (r == 1) continue;
            /* as far as the next round */
            CHECK(fabs(off_ms(&k, &p, u.t + MS(5000))) < 0.7, "%.2f Hz round %d: %.2f ms off", hz[h], r, off_ms(&k, &p, u.t + MS(5000)));
        }
        CHECK(fabs(FREQ / k.period - hz[h]) < 0.0005, "%.2f Hz measured as %.4f", hz[h], FREQ / k.period);
        /* never 0.1 s of waiting in any 5 s */
        for (int i = 0; i < u.nwaits; i++) {
            double w = 0;
            for (int j = i; j < u.nwaits && u.waits[j][0] < u.waits[i][0] + MS(5000); j++) w += u.waits[j][1] - u.waits[j][0];
            CHECK(w < MS(100), "%.0f ms of waiting in 5 s", w * 1000 / FREQ);
        }
    }
    return 0;
}

/* other rates: refused, and the rate said is about the display's */
static int test_not_60(void)
{
    static const double hz[] = { 40.0, 50.0, 59.0, 59.7, 60.3, 61.0, 30.0, 72.0 };
    for (int h = 0; h < 8; h++) for (int ph = 0; ph < 25; ph++) {
        const panel p = panel_hz(hz[h], ph, 0.1);
        pump u;
        ff7_rf_clock k = { 0 };
        start(&u, MS(5000));
        for (int again = 0; again < 3; again++) {
            const int r = run(&u, &p, u.t + MS(9000), &k);
            /* at 30 Hz a wait of 20 ms may miss it four times in a row: no clock either way */
            CHECK(r == FF7_RF_NOT_60 || (hz[h] == 30.0 && r == FF7_RF_SILENT), "%.1f Hz phase %d: %d", hz[h], ph, r);
            CHECK(k.state == 0, "a clock from %.1f Hz", hz[h]);
        }
        if (hz[h] < 60.5 && hz[h] > 59.5) CHECK(fabs(u.rf.hz - hz[h]) < 0.15, "%.1f Hz measured as %.2f", hz[h], u.rf.hz);
    }
    return 0;
}

/* a refresh signal that never comes; one that jumps; one sample far too late */
static int test_lost(void)
{
    panel p = panel_hz(60.0, 3, 0.1);
    pump u;
    ff7_rf_clock k = { 0 };
    p.silent = 1;
    start(&u, MS(5000));
    CHECK(run(&u, &p, MS(9000), &k) == FF7_RF_SILENT, "silent");
    CHECK(u.nwaits == FF7_RF_MISSES, "%d waits", u.nwaits);
    const double t = u.t;
    CHECK(run(&u, &p, t + MS(9000), &k) == FF7_RF_SILENT && u.t > t + MS(4500), "asked again too soon");
    p.silent = 0;
    CHECK(run(&u, &p, u.t + MS(9000), &k) == FF7_RF_CLOCK, "it came back");
    /* the display starts anew with another phase (nobody said so) */
    for (int ms = 2; ms < 16; ms++) {
        start(&u, MS(5000));
        for (int r = 0; r < 6; r++) CHECK(run(&u, &p, u.t + MS(9000), &k) == FF7_RF_CLOCK, "round %d", r);
        panel q = p;
        q.phase += MS(ms);
        int r = FF7_RF_CLOCK, n = 0;
        while (r == FF7_RF_CLOCK && n++ < 3) r = run(&u, &q, u.t + MS(9000), &k);
        CHECK(r == FF7_RF_APART, "a jump of %d ms: %d", ms, r);
        CHECK(run(&u, &q, u.t + MS(9000), &k) == FF7_RF_CLOCK && fabs(off_ms(&k, &q, u.t)) < 0.35, "and found again");
    }
    /* the earliest of a round's three counts: two late by 4 ms change nothing */
    start(&u, MS(5000));
    for (int r = 0; r < 3; r++) run(&u, &p, u.t + MS(9000), &k);
    const double due = (double)u.rf.due;
    double at = next_refresh(&p, due);
    CHECK(ff7_rf_sample(&u.rf, (uint64_t)due, (uint64_t)(at + MS(4)), 1, &k) == FF7_RF_MORE, "one");
    at += p.period;
    CHECK(ff7_rf_sample(&u.rf, (uint64_t)(at - MS(1)), (uint64_t)at, 1, &k) == FF7_RF_MORE, "two");
    at += p.period;
    CHECK(ff7_rf_sample(&u.rf, (uint64_t)(at - MS(1)), (uint64_t)(at + MS(4)), 1, &k) == FF7_RF_CLOCK, "three");
    CHECK(fabs(off_ms(&k, &p, at + MS(1000))) < 0.2, "%.2f ms off", off_ms(&k, &p, at + MS(1000)));
    CHECK(u.rf.spread > MS(3.9) && u.rf.spread < MS(4.3), "the spread is said");
    return 0;
}

/* The display starts anew (HOME, a dock change) 1 to 9 s after the start, when the budget may be spent: a steady display is never
 * taken for another rate or an unsteady one. The pump may stall for up to 40 ms now and then (the log's writes). The budget holds, and
 * the clock is back as soon as it allows: within 0.6 s of the time the first rounds' waits are 5 s old (a stall makes a wait longer,
 * so with them one run in a hundred may have to wait for the next room) */
static int test_starts_anew(void)
{
    static const double hz[] = { 60.0, 59.94, 60.05 };
    for (int stalls = 0; stalls < 2; stalls++) for (int h = 0; h < 3; h++) for (int n = 0, slow = 0; n < 5000; n++) {
        panel p = panel_hz(hz[h], 17 * rnd(), 0.1);
        pump u;
        ff7_rf_clock k = { 0 };
        const double t0 = MS(5000 + 50 * rnd()), anew = t0 + MS(1000 + 8000 * rnd());
        double found = 0;
        int again = 0;
        start(&u, t0);
        u.stall = stalls;
        while (u.t < t0 + MS(17000)) {
            const int r = run(&u, &p, again ? t0 + MS(17000) : anew, &k);
            CHECK(r == FF7_RF_MORE || r == FF7_RF_CLOCK, "%.2f Hz, stalls %d, run %d: anew after %.0f ms, %s at %.2f Hz after %.0f", hz[h], stalls, n,
                  (anew - t0) * 1000 / FREQ, r == FF7_RF_NOT_60 ? "another rate" : r == FF7_RF_APART ? "unsteady" : "silent", u.rf.hz, (u.t - t0) * 1000 / FREQ);
            if (r == FF7_RF_CLOCK && again && !found) found = u.t;
            if (r == FF7_RF_CLOCK) CHECK(fabs(off_ms(&k, &p, u.t)) < 0.5, "%.2f ms off", off_ms(&k, &p, u.t));
            if (!again && u.t >= anew) {
                again = 1;
                p.phase = MS(17 * rnd());
                ff7_rf_start(&u.rf, FREQ, (uint64_t)u.t);
            }
        }
        slow += !found || found > fmax(anew, t0 + MS(6500)) + MS(600);
        CHECK(found && slow <= stalls * 50, "%.2f Hz, stalls %d: anew after %.0f ms, found after %.0f, %d such runs", hz[h], stalls, (anew - t0) * 1000 / FREQ,
              (found - t0) * 1000 / FREQ, slow);
        for (int i = 0; i < u.nwaits; i++) {
            double w = 0;
            for (int j = i; j < u.nwaits && u.waits[j][0] < u.waits[i][0] + MS(5000); j++) w += u.waits[j][1] - u.waits[j][0];
            CHECK(w < MS(100), "%.0f ms of waiting in 5 s", w * 1000 / FREQ);
        }
    }
    return 0;
}

/* ---- what is seen ---- */
static ff7_rf_clock clock_at(double at_ms, uint32_t gen)
{
    const ff7_rf_clock k = { FF7_RF_GOOD, gen, (uint64_t)MS(at_ms), FREQ / 60.0 };
    return k;
}
#define F (1000.0 / 60.0)
typedef struct { ff7_rf_count c; int n[4]; double room, shown; } eye;   /* the last picture's: its end to its refresh, and that refresh, ms */
/* a picture: its queue call and the GPU's end, ms */
static int see(eye *e, const ff7_rf_clock *k, int per, double at, double end, int two)
{
    const ff7_rf_picture p = { .per = per, .two = two, .at = (uint64_t)MS(at), .begin = (uint64_t)MS(end - 8), .end = (uint64_t)MS(end) };
    uint64_t shown = 0;
    const int what = ff7_rf_seen(&e->c, k, &p, &shown);
    e->n[what]++;
    e->shown = shown * 1000.0 / FREQ;
    e->room = e->shown - end;
    return what;
}

static int test_seen(void)
{
    const ff7_rf_clock k = clock_at(1000, 1);
    /* 60: queue call 4 ms after a refresh, the GPU done 8 later: all good, 4.7 ms of room. The first two only start the count */
    eye e = { 0 };
    for (int i = 0; i < 100; i++) see(&e, &k, 1, 1004 + i * F, 1012 + i * F, 0);
    CHECK(e.n[FF7_RF_NO] == 2 && e.n[FF7_RF_OK] == 98 && fabs(e.room - 4.667) < 0.001, "%d %d %d %d, room %.2f", e.n[0], e.n[1], e.n[2], e.n[3], e.room);
    /* one GPU frame 5 ms longer: it is seen a refresh late (a repeat), and the next one takes its place at that refresh (lost) */
    for (int i = 100; i < 200; i++) {
        const int what = see(&e, &k, 1, 1004 + i * F, 1012 + i * F + (i == 150 ? 5 : 0), 0);
        CHECK(what == (i == 150 ? FF7_RF_REPEAT : i == 151 ? FF7_RF_LOST : FF7_RF_OK), "picture %d: %d", i, what);
    }
    /* 4 ms longer: just in time. The queue calls come alike in both: they say nothing */
    CHECK(see(&e, &k, 1, 1004 + 200 * F, 1016 + 200 * F, 0) == FF7_RF_OK && fabs(e.room - 0.667) < 0.001, "in time, room %.2f", e.room);
    /* the GPU is done, but the queue call comes late: that counts then */
    for (int i = 201; i < 210; i++) see(&e, &k, 1, 1004 + i * F, 1003 + i * F, 0);
    CHECK(see(&e, &k, 1, 1004 + 210 * F + 13, 1003 + 210 * F, 0) == FF7_RF_REPEAT, "a late queue call");
    CHECK(see(&e, &k, 1, 1004 + 211 * F, 1003 + 211 * F, 0) == FF7_RF_LOST, "the next one replaces it");
    /* 15 long ones in a row, each at 18 ms after its refresh: one repeat at the first, one lost at the end */
    memset(e.n, 0, sizeof e.n);
    for (int i = 212; i < 260; i++) see(&e, &k, 1, 1004 + i * F, 1012 + i * F + (i >= 220 && i < 235 ? 6 : 0), 0);
    CHECK(e.n[FF7_RF_REPEAT] == 1 && e.n[FF7_RF_LOST] == 1 && e.n[FF7_RF_OK] == 46, "%d %d %d", e.n[1], e.n[2], e.n[3]);
    return 0;
}

/* two waiting: a picture comes at the refresh after the last one's at the earliest, and a long GPU frame has a refresh more */
static int test_seen_two_waiting(void)
{
    const ff7_rf_clock k = clock_at(1000, 1);
    eye e = { 0 };
    for (int i = 0; i < 10; i++) see(&e, &k, 1, 1004 + i * F, 1012 + i * F, 0);
    /* a stop of the display let one more pile up: seen a refresh later from here on */
    CHECK(see(&e, &k, 1, 1004 + 11 * F, 1012 + 11 * F, 0) == FF7_RF_REPEAT, "a refresh without one");
    CHECK(see(&e, &k, 1, 1004 + 11 * F + 1, 1013 + 11 * F, 1) == FF7_RF_OK && fabs(e.shown - (1000 + 13 * F)) < 0.01, "behind the one that waits: %.2f", e.shown);
    for (int i = 12; i < 100; i++) {
        const int what = see(&e, &k, 1, 1004 + i * F, 1012 + i * F + (i % 3 ? 0 : 7), 1);
        CHECK(what == FF7_RF_OK && fabs(e.shown - (1000 + (i + 2) * F)) < 0.01, "picture %d: %d", i, what);
    }
    /* never before the last one's: without the flag, a quick one after a late one */
    see(&e, &k, 1, 1004 + 100 * F, 1000 + 102.5 * F, 0);
    CHECK(see(&e, &k, 1, 1004 + 101 * F, 1012 + 101 * F, 0) == FF7_RF_LOST && fabs(e.shown - (1000 + 103 * F)) < 0.01, "in order: %.2f", e.shown);
    return 0;
}

/* 30 and 15 pictures a second, stops, other rates, missing pictures, another clock */
static int test_seen_paces(void)
{
    for (int per = 2; per <= 4; per += 2) {
        const ff7_rf_clock k = clock_at(1000, 1);
        eye e = { 0 };
        for (int i = 0; i < 102; i++) see(&e, &k, per, 1004 + i * per * F, 1012 + i * per * F + (i == 50 ? 5 : 0), 0);
        CHECK(e.n[FF7_RF_REPEAT] == 1 && !e.n[FF7_RF_LOST] && e.n[FF7_RF_OK] == 99, "%d: %d %d %d", per, e.n[1], e.n[2], e.n[3]);   /* the next one has time */
        /* 7 periods are no stop yet, 8 are */
        eye s = { 0 };
        for (int i = 0; i < 12; i++) see(&s, &k, per, 1004 + (i + (i >= 6 ? 6 : 0)) * per * F, 1012 + (i + (i >= 6 ? 6 : 0)) * per * F, 0);
        CHECK(s.n[FF7_RF_REPEAT] == 1, "%d: %d", per, s.n[FF7_RF_REPEAT]);
        memset(&s, 0, sizeof s);
        for (int i = 0; i < 12; i++) see(&s, &k, per, 1004 + (i + (i >= 6 ? 7 : 0)) * per * F, 1012 + (i + (i >= 6 ? 7 : 0)) * per * F, 0);
        CHECK(!s.n[FF7_RF_REPEAT] && s.n[FF7_RF_NO] == 3 && s.n[FF7_RF_OK] == 9, "%d: a stop: %d %d", per, s.n[0], s.n[1]);
    }
    ff7_rf_clock k = clock_at(1000, 1);
    eye e = { 0 };
    double at = 1004;
    for (int i = 0; i < 10; i++) at += F, see(&e, &k, 1, at, at + 8, 0);
    for (int i = 0; i < 10; i++) at += 2 * F, see(&e, &k, 2, at, at + 8, 0);        /* into a 30 FPS mode */
    for (int i = 0; i < 10; i++) at += 1000 / 39.0, see(&e, &k, 0, at, at + 8, 0);  /* the credits: no whole number of refreshes */
    at = 1004 + 100 * F;
    for (int i = 0; i < 10; i++) at += F, see(&e, &k, 1, at, at + 8, 0);
    CHECK(e.n[FF7_RF_OK] == 24 && !e.n[FF7_RF_REPEAT] && !e.n[FF7_RF_LOST], "%d %d %d", e.n[1], e.n[2], e.n[3]);
    /* another clock (HOME, a dock change): what was before it says nothing. No clock: nothing counts */
    memset(e.n, 0, sizeof e.n);
    k = clock_at(5000, 2);
    for (int i = 0; i < 10; i++) see(&e, &k, 1, 5004 + i * F, 5012 + i * F, 0);
    CHECK(e.n[FF7_RF_NO] == 2 && e.n[FF7_RF_OK] == 8, "%d %d", e.n[0], e.n[1]);
    k.state = FF7_RF_SEARCH;
    for (int i = 10; i < 20; i++) see(&e, &k, 1, 5004 + i * F, 5012 + i * F, 0);
    CHECK(e.n[FF7_RF_NO] == 12, "counted without a clock");
    /* a picture is missing (its GPU time never came): the time across it says nothing */
    k.state = FF7_RF_GOOD;
    memset(&e, 0, sizeof e);
    for (int i = 0; i < 20; i++) {
        const ff7_rf_picture p = { .per = 1, .gap = i == 10, .at = (uint64_t)MS(5004 + (i + (i >= 10)) * F), .end = (uint64_t)MS(5012 + (i + (i >= 10)) * F) };
        uint64_t shown;
        e.n[ff7_rf_seen(&e.c, &k, &p, &shown)]++;
    }
    CHECK(e.n[FF7_RF_NO] == 4 && e.n[FF7_RF_OK] == 16, "a missing one: %d %d %d", e.n[0], e.n[1], e.n[2]);
    /* the same clock with a later anchor (each round moves it): nothing changes */
    memset(&e, 0, sizeof e);
    for (int i = 0; i < 102; i++) {
        k = clock_at(5000 + (i / 30) * 300 * F, 3);
        see(&e, &k, 1, 5004 + i * F, 5012 + i * F, 0);
    }
    CHECK(e.n[FF7_RF_OK] == 100, "%d %d %d", e.n[1], e.n[2], e.n[3]);
    return 0;
}

/* ---- when the GPU was done ---- */
/* the GPU's counter starts anywhere, and may be behind or ahead of the CPU's */
static int test_gpu_times(void)
{
    static const uint64_t starts[] = { 0, 1ull << 40, ~0ull - 5000 };
    for (int s = 0; s < 3; s++) {
        const uint64_t t0 = (uint64_t)MS(100000), begin = (uint64_t)MS(100123), end = (uint64_t)MS(100131.5);
        const ff7_rf_gpu g = { FF7_RF_GPU_READ, t0, starts[s] };
        for (int late = 0; late < 2; late++) {   /* the reading is older, or newer (a round came in between), than the picture */
            ff7_rf_gpu r = g;
            if (late) { r.tick = end + 1000; r.stamp = starts[s] + (r.tick - t0) * 32; }
            ff7_rf_picture p = { .at = (uint64_t)MS(100123.3), .begin = starts[s] + (begin - t0) * 32 + 7, .end = starts[s] + (end - t0) * 32 };
            CHECK(ff7_rf_times(&r, FREQ, &p, 0, end + 5000), "good times refused");
            CHECK(llabs((long long)(p.begin - begin)) <= 1 && llabs((long long)(p.end - end)) <= 1, "%lld %lld", (long long)(p.begin - begin), (long long)(p.end - end));
        }
    }
    /* no reading yet: nothing. The reading failed: from the queue call, or after the picture before */
    const ff7_rf_picture q = { .at = (uint64_t)MS(5000), .begin = 1000, .end = 1000 + 32 * (uint64_t)MS(10) };
    ff7_rf_picture p = q;
    CHECK(!ff7_rf_times(&(ff7_rf_gpu){ FF7_RF_GPU_NONE, 0, 0 }, FREQ, &p, 0, (uint64_t)MS(5020)), "no reading yet");
    const ff7_rf_gpu guess = { FF7_RF_GPU_GUESS, 0, 0 };
    CHECK(ff7_rf_times(&guess, FREQ, &p, (uint64_t)MS(4990), (uint64_t)MS(5020)) && fabs((double)p.end - MS(5009.7)) < 2, "from the queue call: %.3f", p.end / MS(1));
    p = q;
    CHECK(ff7_rf_times(&guess, FREQ, &p, (uint64_t)MS(5004), (uint64_t)MS(5020)) && fabs((double)p.end - MS(5014)) < 2, "after the one before: %.3f", p.end / MS(1));
    /* no times at all: from a counter that began anew, in another unit, ends before begins */
    const ff7_rf_gpu g = { FF7_RF_GPU_READ, (uint64_t)MS(5000), 1ull << 40 };
    static const int64_t odd[][2] = { { -130000000, -120000000 }, { 700000000, 800000000 }, { 300000, 100000 } };
    for (int i = 0; i < 3; i++) {
        p = q;
        p.begin = g.stamp + (uint64_t)odd[i][0];
        p.end = g.stamp + (uint64_t)odd[i][1];
        CHECK(!ff7_rf_times(&g, FREQ, &p, 0, (uint64_t)MS(5020)), "case %d taken for a time: %.1f ms", i, ((double)p.end - q.at) / MS(1));
    }
    return 0;
}

/* the results come some frames later, in order. One that never comes, a frame that was never queued, a full ring */
static int test_gpu_ring(void)
{
    ff7_rf_ring r = { 0 };
    ff7_rf_picture out;
    uint32_t f = 0xFFFFFFF0u;                    /* the numbers wrap */
    for (int i = 0; i < 100; i++, f++) {
        ff7_rf_called(&r, &(ff7_rf_picture){ .frame = f, .at = f + 1ull });
        if (i < 3) { CHECK(!ff7_rf_done(&r, f - 3, 1, 2, &out), "never queued"); continue; }
        CHECK(ff7_rf_done(&r, f - 3, 10, 20, &out) && out.frame == f - 3 && out.at == (uint64_t)(f - 3) + 1 && out.begin == 10 && out.end == 20 && !out.gap, "frame %d", i);
    }
    /* f-3 .. f-1 are out. One result is lost: the next one says so, once */
    CHECK(ff7_rf_done(&r, f - 2, 1, 2, &out) && out.gap, "one is missing");
    CHECK(ff7_rf_done(&r, f - 1, 1, 2, &out) && !out.gap, "said once");
    CHECK(!ff7_rf_done(&r, f - 1, 1, 2, &out), "twice");
    /* a result of a frame that was not queued (nothing to show), then the queued ones go on */
    ff7_rf_called(&r, &(ff7_rf_picture){ .frame = f });
    ff7_rf_called(&r, &(ff7_rf_picture){ .frame = f + 2 });
    CHECK(ff7_rf_done(&r, f, 1, 2, &out) && !out.gap && !ff7_rf_done(&r, f + 1, 1, 2, &out) && ff7_rf_done(&r, f + 2, 1, 2, &out) && !out.gap, "between two");
    /* the results stop for a while (a load), and come back */
    for (uint32_t i = 0; i < 20; i++) ff7_rf_called(&r, &(ff7_rf_picture){ .frame = f + 3 + i });
    CHECK(!ff7_rf_done(&r, f + 5, 1, 2, &out), "given up");
    CHECK(ff7_rf_done(&r, f + 3 + 12, 1, 2, &out) && out.gap, "the oldest still kept");
    CHECK(ff7_rf_done(&r, f + 3 + 13, 1, 2, &out) && !out.gap, "and on");
    return 0;
}

/* ---- ff7_refresh.c ---- */
static _Atomic int g_stop, g_torn;
static void *reader(void *arg)
{
    (void)arg;
    while (!g_stop) {
        ff7_rf_clock k;
        ff7r_refresh_get(&k);
        if (k.state == FF7_RF_GOOD && k.period != (double)k.at * 2) g_torn = 1;
    }
    return NULL;
}
/* bgfx's render thread: pictures and their results, two frames later */
static void *renderer(void *arg)
{
    (void)arg;
    for (uint32_t i = 1000; i < 400000; i++) { ff7r_queue_stamp(i, i & 1); ff7r_gpu_done(i - 2, i - 2, i - 1); }
    g_stop = 1;
    return NULL;
}
static int test_shared(void)
{
    ff7_rf_clock k;
    ff7r_refresh_get(&k);
    ff7_rf_picture p;
    CHECK(k.state == FF7_RF_SEARCH && ff7r_queued_at() == 0 && !ff7r_picture_take(&p), "empty at first");
    k = (ff7_rf_clock){ FF7_RF_GOOD, 0, 100, 200 };
    ff7r_refresh_put(&k);
    ff7r_refresh_get(&k);
    const uint32_t gen = k.gen;
    CHECK(k.state == FF7_RF_GOOD && k.at == 100 && k.period == 200, "read back");
    k = (ff7_rf_clock){ FF7_RF_GOOD, 0, 300, 600 };
    ff7r_refresh_put(&k);
    ff7r_refresh_get(&k);
    CHECK(k.at == 300 && k.gen == gen, "a later anchor is the same clock");
    ff7r_refresh_drop(FF7_RF_FAILED);
    ff7r_refresh_get(&k);
    CHECK(k.state == FF7_RF_FAILED, "dropped");
    k = (ff7_rf_clock){ FF7_RF_GOOD, 0, 300, 600 };
    ff7r_refresh_put(&k);
    ff7r_refresh_get(&k);
    CHECK(k.gen != gen, "after a loss it is another one");
    ff7_rf_gpu g = { FF7_RF_GPU_READ, 5, 6 };
    ff7r_gpu_clock_get(&g);
    CHECK(g.how == FF7_RF_GPU_NONE, "the GPU's counter: not known at first");
    ff7r_gpu_clock_put(&(ff7_rf_gpu){ FF7_RF_GPU_READ, 5, 6 });
    ff7r_gpu_clock_get(&g);
    CHECK(g.how == FF7_RF_GPU_READ && g.tick == 5 && g.stamp == 6, "read back");
    /* a picture: the queue call's stamp, then the GPU's. What the limiter said is for the drawn frame that follows; no limiter (a held
     * frame, some movies): none */
    ff7r_refresh_pace(2, 7);
    ff7r_refresh_frame(3);
    g_fake = 4711;
    ff7r_queue_stamp(1, 1);
    CHECK(ff7r_queued_at() == 4711 && !ff7r_picture_take(&p), "queued, the GPU not done");
    ff7r_refresh_frame(-1);
    ff7r_queue_stamp(2, 0);
    ff7r_gpu_done(1, 100, 200);
    ff7r_gpu_done(2, 200, 300);
    CHECK(ff7r_picture_take(&p) && p.frame == 1 && p.per == 2 && p.turn == 7 && p.mode == 3 && p.two == 1 && p.at == 4711 && p.begin == 100 && p.end == 200, "the first");
    CHECK(ff7r_picture_take(&p) && p.frame == 2 && p.per == 0 && p.mode == -1 && !p.two && !p.gap && !ff7r_picture_take(&p), "the second: not paced");
    /* a jump: that frame and the next one are left out */
    ff7r_refresh_leave_out();
    for (uint32_t i = 3; i < 7; i++) {
        ff7r_refresh_pace(1, 0);
        ff7r_refresh_frame(0);
        ff7r_queue_stamp(i, 0);
        ff7r_gpu_done(i, 1, 2);
        CHECK(ff7r_picture_take(&p) && p.per == (i > 4), "frame %u: %d", i, p.per);
    }
    /* the game does not come for them for a while (a load): the ones that found no room are missing */
    for (uint32_t i = 7; i < 107; i++) { ff7r_queue_stamp(i, 0); ff7r_gpu_done(i, 1, 2); }
    int n = 0;
    while (ff7r_picture_take(&p)) { CHECK(!p.gap && p.frame == 7u + (unsigned)n, "in order"); n++; }
    ff7r_queue_stamp(107, 0);
    ff7r_gpu_done(107, 1, 2);
    CHECK(n == FF7_RF_READY && ff7r_picture_take(&p) && p.gap && p.frame == 107, "%d kept, then a gap", n);
    CHECK(ff7_rf_per(60.0) == 1 && ff7_rf_per(30.0) == 2 && ff7_rf_per(15.0) == 4, "60, 30, 15");
    CHECK(!ff7_rf_per(39.0) && !ff7_rf_per(120.0) && !ff7_rf_per(20.0) && !ff7_rf_per(0.0) && !ff7_rf_per(7.5), "no others");
    pthread_t th;
    pthread_create(&th, NULL, reader, NULL);
    for (uint64_t i = 1; i < 2000000; i++) { k = (ff7_rf_clock){ FF7_RF_GOOD, 0, i, (double)i * 2 }; ff7r_refresh_put(&k); }
    g_stop = 1;
    pthread_join(th, NULL);
    CHECK(!g_torn, "a clock of two halves was read");
    g_stop = 0;
    pthread_create(&th, NULL, renderer, NULL);
    uint32_t last = 999;
    unsigned taken = 0;
    for (int over = 0; !over;) {
        over = g_stop;
        while (ff7r_picture_take(&p)) {
            CHECK(p.begin == p.frame && p.end == p.frame + 1ull && p.two == (int)(p.frame & 1), "a picture of two halves");
            CHECK(p.frame > last && (p.frame == last + 1 || p.gap), "%u after %u, gap %d", p.frame, last, p.gap);
            last = p.frame;
            taken++;
        }
    }
    pthread_join(th, NULL);
    CHECK(taken > 1000, "%u taken", taken);
    return 0;
}

int main(void)
{
    srand(1);
    if (test_found() || test_not_60() || test_lost() || test_starts_anew() || test_seen() || test_seen_two_waiting() || test_seen_paces() || test_gpu_times() ||
        test_gpu_ring() || test_shared()) return 1;
    printf("test_refresh: %d checks passed\n", g_checks);
    return 0;
}
