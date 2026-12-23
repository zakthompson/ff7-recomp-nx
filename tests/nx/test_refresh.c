/* src/host/ff7_refresh.h: when the display refreshes (from a few samples of its signal), and which refresh each frame's queue
 * call falls in (FF7_PERF's "refresh" part). The signal and the main thread's pump are made up here, in the console's ticks.
 * Then src/host/ff7_refresh.c: what the pump finds, read by other threads. */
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

/* ---- the counter ---- */
static ff7_rf_clock clock_at(double at_ms, uint32_t gen)
{
    const ff7_rf_clock k = { FF7_RF_GOOD, gen, (uint64_t)MS(at_ms), FREQ / 60.0 };
    return k;
}
typedef struct { int n[4]; double min, sum; } tally;
static void queue(ff7_rf_count *c, tally *t, const ff7_rf_clock *k, int per, double ms)
{
    uint64_t left = 0;
    const int r = ff7_rf_queued(c, k, per, (uint64_t)MS(ms), &left);
    t->n[r]++;
    const double m = left * 1000.0 / FREQ;
    if (r) { t->sum += m; if (!t->min || m < t->min) t->min = m; }
}
#define F (1000.0 / 60.0)

static int test_counter(void)
{
    /* 60: every queue call 4 ms after a refresh. The first two only start the count */
    ff7_rf_clock k = clock_at(1000, 1);
    ff7_rf_count c = { 0 };
    tally t = { { 0 }, 0, 0 };
    for (int i = 0; i < 100; i++) queue(&c, &t, &k, 1, 1000 + 4 + i * F);
    CHECK(t.n[FF7_RF_OK] == 98 && !t.n[FF7_RF_REPEAT] && !t.n[FF7_RF_DOUBLE], "%d %d %d", t.n[1], t.n[2], t.n[3]);
    CHECK(fabs(t.min - 12.667) < 0.01 && fabs(t.sum / 98 - 12.667) < 0.01, "margin %.3f", t.min);
    /* one late by 13 ms: it misses its refresh (a repeat), and the next comes in the same one (a double) */
    memset(&t, 0, sizeof t);
    for (int i = 100; i < 200; i++) queue(&c, &t, &k, 1, 1000 + 4 + i * F + (i == 150 ? 13 : 0));
    CHECK(t.n[FF7_RF_OK] == 98 && t.n[FF7_RF_REPEAT] == 1 && t.n[FF7_RF_DOUBLE] == 1, "%d %d %d", t.n[1], t.n[2], t.n[3]);
    CHECK(t.min > 12.6, "the late one had the next refresh ahead of it: %.2f", t.min);
    /* late by 12: just in time, and the margin says how near it was */
    memset(&t, 0, sizeof t);
    for (int i = 200; i < 300; i++) queue(&c, &t, &k, 1, 1000 + 4 + i * F + (i == 250 ? 12 : 0));
    CHECK(t.n[FF7_RF_OK] == 100 && fabs(t.min - 0.667) < 0.01, "%d, %.2f", t.n[1], t.min);
    /* a frame left out: a repeat, no double. Two left out: still one */
    memset(&t, 0, sizeof t);
    for (int i = 300; i < 400; i++) if (i != 320 && i != 350 && i != 351) queue(&c, &t, &k, 1, 1000 + 4 + i * F);
    CHECK(t.n[FF7_RF_OK] == 95 && t.n[FF7_RF_REPEAT] == 2 && !t.n[FF7_RF_DOUBLE], "%d %d %d", t.n[1], t.n[2], t.n[3]);
    /* a stop (8 refreshes or more, as the limiter has it) is no repeat, and the count goes on after it */
    memset(&t, 0, sizeof t);
    for (int i = 400; i < 500; i++) queue(&c, &t, &k, 1, 1000 + 4 + (i + (i >= 450 ? 7 : 0)) * F);
    CHECK(t.n[FF7_RF_NO] == 1 && t.n[FF7_RF_OK] == 99 && !t.n[FF7_RF_REPEAT], "%d %d %d", t.n[0], t.n[1], t.n[2]);
    /* a queue call right at the refreshes, 0.2 ms to either side: the skips a bad phase gives */
    memset(&t, 0, sizeof t);
    c = (ff7_rf_count){ 0 };
    for (int i = 0; i < 102; i++) queue(&c, &t, &k, 1, 2000 + i * F + (i & 1 ? 0.2 : -0.2));
    CHECK(t.n[FF7_RF_REPEAT] == 50 && t.n[FF7_RF_DOUBLE] == 50, "%d %d %d", t.n[1], t.n[2], t.n[3]);
    return 0;
}

/* 30 and 15 pictures a second: 2 and 4 refreshes each. A changed pace, a changed clock, no clock: not counted */
static int test_counter_pace(void)
{
    for (int per = 2; per <= 4; per += 2) {
        ff7_rf_clock k = clock_at(1000, 1);
        ff7_rf_count c = { 0 };
        tally t = { { 0 }, 0, 0 };
        for (int i = 0; i < 102; i++) queue(&c, &t, &k, per, 1000 + 4 + i * per * F + (i == 50 ? 13 : 0));
        CHECK(t.n[FF7_RF_OK] == 98 && t.n[FF7_RF_REPEAT] == 1 && t.n[FF7_RF_DOUBLE] == 1, "%d: %d %d %d", per, t.n[1], t.n[2], t.n[3]);
        memset(&t, 0, sizeof t);
        c = (ff7_rf_count){ 0 };
        for (int i = 0; i < 12; i++) queue(&c, &t, &k, per, 1000 + 4 + (i + (i >= 6 ? 6 : 0)) * per * F);
        CHECK(t.n[FF7_RF_REPEAT] == 1, "%d: 7 periods are no stop yet", per);
    }
    ff7_rf_clock k = clock_at(1000, 1);
    ff7_rf_count c = { 0 };
    tally t = { { 0 }, 0, 0 };
    double at = 1004;
    for (int i = 0; i < 10; i++) queue(&c, &t, &k, 1, at += F);
    for (int i = 0; i < 10; i++) queue(&c, &t, &k, 2, at += 2 * F);        /* into a 30 FPS mode: the intervals around it left out */
    for (int i = 0; i < 10; i++) queue(&c, &t, &k, 0, at += 1000 / 39.0);  /* the credits: no whole number of refreshes */
    for (int i = 0; i < 10; i++) queue(&c, &t, &k, 1, at += F);
    CHECK(t.n[FF7_RF_OK] == 24 && !t.n[FF7_RF_REPEAT] && !t.n[FF7_RF_DOUBLE], "%d %d %d", t.n[1], t.n[2], t.n[3]);
    /* another phase from here on (after HOME, a dock change): the interval across it says nothing */
    memset(&t, 0, sizeof t);
    k = clock_at(5000, 2);
    for (int i = 0; i < 10; i++) queue(&c, &t, &k, 1, 5004 + i * F);
    CHECK(t.n[FF7_RF_NO] == 2 && t.n[FF7_RF_OK] == 8, "%d %d", t.n[0], t.n[1]);
    k.state = FF7_RF_SEARCH;
    for (int i = 10; i < 20; i++) queue(&c, &t, &k, 1, 5004 + i * F);
    CHECK(t.n[FF7_RF_NO] == 12, "counted without a clock");
    /* the same clock with a later anchor (each round moves it): nothing changes */
    memset(&t, 0, sizeof t);
    c = (ff7_rf_count){ 0 };
    for (int i = 0; i < 102; i++) {
        k = clock_at(5000 + (i / 30) * 300 * F, 3);
        queue(&c, &t, &k, 1, 5004 + i * F);
    }
    CHECK(t.n[FF7_RF_OK] == 100, "%d %d %d", t.n[1], t.n[2], t.n[3]);
    return 0;
}

/* ---- ff7_refresh.c ---- */
static volatile int g_stop, g_torn;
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
static int test_shared(void)
{
    ff7_rf_clock k;
    ff7r_refresh_get(&k);
    CHECK(k.state == FF7_RF_SEARCH && ff7r_queued_at() == 0 && ff7r_refresh_per() == 0, "empty at first");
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
    g_fake = 4711;
    ff7r_queue_stamp();
    CHECK(ff7r_queued_at() == 4711, "the queue call's stamp");
    /* the pace: said by the limiter, for the drawn frame that follows. No limiter (a held frame, some movies): none */
    ff7r_refresh_pace(2);
    ff7r_refresh_frame();
    CHECK(ff7r_refresh_per() == 2, "paced");
    ff7r_refresh_frame();
    CHECK(ff7r_refresh_per() == 0, "not paced");
    CHECK(ff7_rf_per(60.0) == 1 && ff7_rf_per(30.0) == 2 && ff7_rf_per(15.0) == 4, "60, 30, 15");
    CHECK(!ff7_rf_per(39.0) && !ff7_rf_per(120.0) && !ff7_rf_per(20.0) && !ff7_rf_per(0.0) && !ff7_rf_per(7.5), "no others");
    pthread_t th;
    pthread_create(&th, NULL, reader, NULL);
    for (uint64_t i = 1; i < 2000000; i++) { k = (ff7_rf_clock){ FF7_RF_GOOD, 0, i, (double)i * 2 }; ff7r_refresh_put(&k); }
    g_stop = 1;
    pthread_join(th, NULL);
    CHECK(!g_torn, "a clock of two halves was read");
    return 0;
}

int main(void)
{
    srand(1);
    if (test_found() || test_not_60() || test_lost() || test_starts_anew() || test_counter() || test_counter_pace() || test_shared()) return 1;
    printf("test_refresh: %d checks passed\n", g_checks);
    return 0;
}
