/* src/host/ff7_pace.h: the phase lock of the frame limiter (FF7_PACE), in the console's ticks. First the rule alone, with a queue
 * call that follows the limiter at once; then in a model of the way to the screen (screen_model.h): the rule as it was in the session the
 * tester judged gives the repeats where the tester saw them, and today's gives none in the scenes it is for. Last the game thread's side,
 * src/host/ff7_pace.c and ff7_shown.c: the knob, the turns, the label, the lines, and the count against what the model showed. */
#include "ff7_pace.h"
#include "ff7_knob.h"
#include "ff7_perf.h"
#include "ff7_shown.h"
#include "screen_model.h"
#include "../../src/nx/nx_perf.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

static int g_checks;
#define CHECK(c, ...) do { g_checks++; if (!(c)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); return 1; } } while (0)

#define FREQ SM_FREQ
#define MS(n) SM_MS(n)
#define T SM_T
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
    double scatter;                     /* of the queue calls, ms */
    int light;                          /* the wanted place is 0.4 ms after a refresh */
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
    r->scatter = 0.12;
}
/* where the rule is to bring the queue call: two places, as good as any */
static double wanted(const rig *r) { return r->light ? MS(0.4) : r->edge ? r->k.period - MS(1) : MS(4); }
/* a frame whose work takes `work_ms`; returns how it was moved */
static double frame(rig *r, double work_ms)
{
    r->now += MS(work_ms);
    const ff7_pace_frame f = { FREQ, r->per, r->bank, wanted(r), (uint64_t)r->l.last, r->l.owed, (uint64_t)r->queued };
    const double shift = ff7_pace_next(&r->s, &r->k, &f);
    if (shift > STEP_MAX * r->per) { r->jumps++; r->jump = shift; }
    else if (fabs(shift) > r->big) r->big = fabs(shift);
    r->now = limit(&r->l, r->now, r->per * T, shift);
    r->queued = r->now + r->lag + MS(r->scatter) * gauss();
    return shift;
}
/* the queue calls' place after a refresh, off the one wanted, ms */
static double off(const rig *r)
{
    const double p = r->k.period;
    double d = fmod(r->l.last + r->lag - (double)r->k.at - wanted(r), p);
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
        CHECK(!r.s.full, "a queue that follows is not full");
    }
    return 0;
}

/* a long stop, a turn (and the start, when the place is far): at once, always later, by less than a refresh, and once */
static int test_jumps(void)
{
    for (int q = 0; q < 34; q++) {
        rig r;
        rig_start(&r, 60, q * 0.5, 13, 1);
        for (int i = 0; i < 20; i++) frame(&r, 8);          /* found after 11 frames: near, it walks (test_late_jump) */
        CHECK(fabs(off(&r)) < (r.jumps ? 0.9 : 5) && r.jumps <= 1, "phase %.1f: %.2f ms off, %d jumps", q * 0.5, off(&r), r.jumps);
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
        const ff7_pace_frame f = { FREQ, r.per, r.bank, MS(4), (uint64_t)grid, 0, (uint64_t)r.queued };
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
    double most[5] = { 0 };
    for (int per = 2; per <= 4; per += 2) for (int q = 0; q < 34; q++) {
        rig r;
        rig_start(&r, 60, q * 0.5, 13, per);
        frame(&r, 8);
        r.s.jump = 0;
        for (int i = 0; i < 180; i++) frame(&r, 8);
        for (int i = 0; i < 300; i++) { frame(&r, 8); CHECK(fabs(off(&r)) < 0.35, "%d refreshes, phase %.1f: %.2f ms off", per, q * 0.5, off(&r)); }
        CHECK(r.big <= STEP_MAX * per, "a move of %.3f ms at %d refreshes", r.big * 1000 / FREQ, per);
        most[per] = fmax(most[per], r.big);
        /* from 60 into this pace and back: no jump */
        r.per = 1;
        const int had = r.jumps;
        for (int i = 0; i < 200; i++) frame(&r, 8);
        CHECK(r.jumps == had && fabs(off(&r)) < 0.35, "back at 60");
    }
    CHECK(fabs(most[2] - MS(0.1)) < 2 && fabs(most[4] - MS(0.2)) < 2, "0.05 ms for each refresh: %.3f, %.3f", most[2] / MS(1), most[4] / MS(1));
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

/* a queue call that does not follow the limiter (the display's queue is full: the display lets it go): not earlier and earlier for ever, and
 * the queue is not emptied: only the search for it is taken back. When the calls follow again, the lock is back */
static int test_does_not_follow(void)
{
    for (int q = 0; q < 17; q++) {
        rig r;
        rig_start(&r, 60, 0, 13, 1);
        const double begin = r.l.last;
        double least = 0, most = 0, after = 0;
        for (int i = 0; i < 2000; i++) {
            r.now += MS(8);
            const ff7_pace_frame f = { FREQ, 1, 1, MS(4), (uint64_t)r.l.last, r.l.owed, (uint64_t)r.queued };
            const double shift = ff7_pace_next(&r.s, &r.k, &f);
            r.now = limit(&r.l, r.now, T, shift);
            r.queued = (double)r.k.at + ceil((r.now - (double)r.k.at) / T) * T + MS(q + 0.4);   /* the display's own time */
            const double moved = r.l.last - begin - (i + 1) * T;
            least = fmin(least, moved);
            if (i > 20) most = fmax(most, fabs(shift));                /* the start's jump may be one */
            if (i > 400) after = fmax(after, fabs(shift));
        }
        CHECK(least > -MS(10) && most <= STEP_MAX, "phase %d: %.1f ms earlier, a move of %.2f", q, -least * 1000 / FREQ, most / MS(1));
        const int there = q == 3 || q == 4;                             /* it is where the lock wants it anyway */
        CHECK(there || (after == 0 && r.s.full), "phase %d: still moving after 7 s, or not said to be full", q);
        /* right after a refresh: known by the calls' place alone, before anything was moved, a jump least of all */
        if (!q) CHECK(least > -MS(0.1) && r.l.last - begin - 2000 * T < MS(0.1), "moved a full queue by %.2f ms", (r.l.last - begin) / MS(1) - 2000 * T / MS(1));
        /* the display takes up its pictures: the calls follow the limiter, from another place */
        r.scatter = 0.3;
        for (int i = 0; i < 500; i++) frame(&r, 8);
        CHECK(!r.s.full && fabs(off(&r)) < 0.6, "phase %d: %.2f ms off after the queue ran empty", q, off(&r));
    }
    /* the full queue's place is the one the lock wants anyway (a light scene): that it ran empty shows in the calls not standing still any more.
     * Then the scene changes, and the lock goes along */
    for (int q = 0; q < 34; q++) {
        rig r;
        rig_start(&r, 60, 0, 13, 1);
        for (int i = 0; i < 60; i++) {
            r.now += MS(8);
            const ff7_pace_frame f = { FREQ, 1, 1, MS(0.4), (uint64_t)r.l.last, r.l.owed, (uint64_t)r.queued };
            r.now = limit(&r.l, r.now, T, ff7_pace_next(&r.s, &r.k, &f));
            r.queued = (double)r.k.at + ceil((r.now - (double)r.k.at) / T) * T + MS(0.4);
        }
        CHECK(r.s.full, "a full queue");
        r.l.last += MS(0.4) - fmod(r.l.last + r.lag - (double)r.k.at, T);    /* from here on the calls follow, and come there too */
        r.scatter = 0.25 + q * 0.01;
        r.light = 1;
        for (int i = 0; i < 400; i++) frame(&r, 8);
        CHECK(!r.s.full, "taken for full for 7 s");
        r.light = 0;
        for (int i = 0; i < 300; i++) frame(&r, 8);
        CHECK(fabs(off(&r)) < 0.6, "%.2f ms off in the next scene", off(&r));
    }
    return 0;
}

/* the rule fed with queue calls that come where this says, whatever it does; per frame the place after a refresh, ms. How far the deadline is
 * moved in all, ms; *full: the frame from which the queue is taken for full, -1 never */
typedef struct { ff7_pace s; limiter l; ff7_rf_clock k; double queued, moved, want; int per; } told;   /* want: the place the lock wants, ms */
static void tell_start(told *t, int per)
{
    memset(t, 0, sizeof *t);
    t->k = (ff7_rf_clock){ FF7_RF_GOOD, 1, (uint64_t)MS(4000), T };
    t->l.last = MS(5000);
    t->per = per;
    t->want = 9;
}
static double tell(told *t, double place)
{
    const ff7_pace_frame f = { FREQ, t->per, 1, MS(t->want), (uint64_t)t->l.last, 0, (uint64_t)t->queued };
    const double shift = ff7_pace_next(&t->s, &t->k, &f);
    limit(&t->l, 0, t->per * T, shift);
    t->queued = MS(4000) + (ceil((t->l.last - MS(4000)) / T) + 1) * T + MS(place);
    t->moved += shift / MS(1);
    return shift / MS(1);
}

/* the numbers of a full queue, each on both sides: FF7_PACE_FULL_MS, _STILL_MS, _LEFT_MS */
static int test_full_numbers(void)
{
    static const struct { double place, spread; int full; } look[] = {
        { 0.5, 0, 1 }, { 0.9, 0, 1 }, { 1.5, 0, 0 }, { 2.5, 0, 0 }, { 16.4, 0, 0 },     /* right after a refresh, up to 1 ms */
        { 0.4, 0.15, 1 }, { 0.4, 0.25, 0 }, { 0.4, 0.35, 0 } };                         /* within 0.2 ms */
    for (int i = 0; i < 8; i++) {
        told t;
        tell_start(&t, 1);
        for (int j = 0; j < 40; j++) tell(&t, look[i].place + (j & 1 ? look[i].spread : 0));
        CHECK(t.s.full == look[i].full && (t.moved == 0) == look[i].full, "calls %.1f ms after a refresh, %.2f apart: full %d, moved %.2f", look[i].place,
              look[i].spread, t.s.full, t.moved);
    }
    static const struct { double to; int full; } leave[] = { { 0.5, 1 }, { 1.3, 1 }, { 1.7, 0 }, { 3, 0 }, { 16.5, 1 }, { 15.9, 0 } };   /* over 1 ms from there */
    for (int i = 0; i < 6; i++) {
        told t;
        tell_start(&t, 1);
        for (int j = 0; j < 40; j++) tell(&t, 0.5);
        for (int j = 0; j < 29; j++) tell(&t, leave[i].to);
        CHECK(t.s.full, "left before 30 calls");
        for (int j = 0; j < 4; j++) tell(&t, leave[i].to);
        CHECK(t.s.full == leave[i].full, "from 0.5 to %.1f: full %d", leave[i].to, t.s.full);
    }
    /* at 30 and 15 pictures a second no queue stays full */
    for (int per = 2; per <= 4; per += 2) {
        told t;
        tell_start(&t, per);
        for (int j = 0; j < 400; j++) { tell(&t, 0.5); CHECK(!t.s.full, "full at %d refreshes a picture", per); }
    }
    return 0;
}

/* the calls of a full queue scatter, and the reserve is lost and found for 10 minutes: what was moved for it is given back each time */
static int test_gives_back(void)
{
    static const double spread[] = { 0.3, 0.5, 0.8 };
    for (int i = 0; i < 3; i++) for (unsigned seed = 1; seed <= 5; seed++) {
        told t;
        srand(seed);
        tell_start(&t, 1);
        t.want = 13;                    /* so the lock moves the deadline earlier, which costs delay */
        int entries = 0;
        double after = 0, least = 0;
        for (int j = 0; j < 36000; j++) {
            const int was = t.s.full;
            tell(&t, 0.4 + spread[i] * rnd());
            if (!was && t.s.full && ++entries == 1) after = t.moved;
            if (entries) least = fmin(least, t.moved - after);
        }
        CHECK(entries > 5, "lost and found only %d times", entries);
        CHECK(least > -9.5 && t.moved - after < 6.5, "a spread of %.1f ms: up to %.1f ms earlier than at first, %.1f at the end", spread[i], -least, after - t.moved);
    }
    /* what is given back has a limit: after a long time of ordinary moves the next reserve, in the same place as ever, is not given all of those */
    for (int again = 0; again < 2; again++) {
        static const double gone[] = { -4, -8, -21, -60 };
        for (int i = 0; i < 4; i++) {
            ff7_pace s = { 0 };
            s.gone = MS(gone[i]);
            ff7_pace_reserve(&s, MS(0.5), again, MS(1));
            const double all = -gone[i] * (again ? 1 : 0.5);
            CHECK(fabs(s.back - MS(all < 9 ? all : 9)) < 1, "%.1f of %.1f ms given back", s.back / MS(1), -gone[i]);
        }
    }
    /* a new turn, or a stop, forgets it all; and calls that stand still in a light scene are no reason to leave out a turn's jump */
    told t;
    tell_start(&t, 1);
    for (int j = 0; j < 40; j++) tell(&t, 0.5);
    ff7_pace_again(&t.s);
    CHECK(!t.s.full && !t.s.found && !t.s.still && t.s.gone == 0 && t.s.back == 0, "something is left");
    CHECK(tell(&t, 0.5) > 1, "no jump at a turn");
    return 0;
}

/* a jump only while the picture stands still; found later (HOME: the clock comes late), a near place is walked to, a far one jumped to */
static int test_late_jump(void)
{
    for (int q = 0; q < 34; q++) {
        rig r;
        rig_start(&r, 60, q * 0.5, 13, 1);
        r.scatter = 0.3;                 /* as on the console: 1 to 4 ms over 60 calls. Calls that stand still are a full queue's */
        r.k.state = FF7_RF_SEARCH;
        for (int i = 0; i < 40; i++) frame(&r, 8);
        const double was = off(&r);
        r.k.state = FF7_RF_GOOD;
        for (int i = 0; i < 12; i++) frame(&r, 8);
        CHECK(r.jumps == (fabs(was) > 5) || fabs(fabs(was) - 5) < 0.5, "%.1f ms off: %d jumps", was, r.jumps);
        for (int i = 0; i < 180; i++) frame(&r, 8);
        CHECK(fabs(off(&r)) < 0.6 && r.jumps <= 1, "%.2f ms off", off(&r));
    }
    return 0;
}

/* a display slower than the limiter fills its queue after a hitch, and the limiter owes a part of a period for ever: it gives that up, a step a
 * frame. At 60 Hz, or owing more than a period (the game is slow), or before a second is over, nothing moves */
static int test_owes(void)
{
    static const struct { double hz, owed_ms; int moves; } k[] = { { 59.94, 3, 1 }, { 60, 3, 0 }, { 60.005, 3, 0 }, { 59.995, 3, 0 }, { 59.94, 20, 0 }, { 60.05, 3, 0 } };
    for (int c = 0; c < 6; c++) {
        rig r;
        rig_start(&r, k[c].hz, 7, 13, 1);
        for (int i = 0; i < 100; i++) frame(&r, 8);
        double early = 0, late = 0;
        for (int i = 0; i < 200; i++) {
            const ff7_pace_frame f = { FREQ, 1, 1, MS(4), (uint64_t)(r.l.last += T), MS(k[c].owed_ms), (uint64_t)(r.queued += T) };
            const double shift = ff7_pace_next(&r.s, &r.k, &f);
            *(i < 60 ? &early : &late) += shift;
        }
        CHECK(early == 0 && fabs(late - (k[c].moves ? 140 * MS(0.05) : 0)) < 1, "%.3f Hz, owing %.0f ms: %.2f, then %.2f ms", k[c].hz, k[c].owed_ms, early / MS(1), late / MS(1));
    }
    return 0;
}

/* the time from the queue call to the GPU's end: 8 plainly, then a sixtieth of each; a load's is not counted. The place that follows from it */
static int test_lead(void)
{
    ff7_pace_lead l = { 0, 0 };
    for (int i = 0; i < 8; i++) {
        CHECK(ff7_pace_want(&l, MS(6), T, 1) < 0, "a place from %d times", i);
        ff7_pace_led(&l, MS(8 + i), FREQ);
        ff7_pace_led(&l, MS(33.1), FREQ);
    }
    CHECK(l.n == 8 && fabs(l.avg - MS(11.5)) < 1, "%d, %.2f ms", l.n, l.avg / MS(1));
    CHECK(fabs(ff7_pace_want(&l, MS(6), T, 1) - (T - MS(5.5))) < 1 && fabs(ff7_pace_want(&l, 0, T, 1) - (T - MS(11.5))) < 1, "within a refresh");
    ff7_pace_led(&l, MS(17.5), FREQ);
    CHECK(fabs(l.avg - MS(11.6)) < 1, "%.3f ms", l.avg / MS(1));
    for (int i = 0; i < 600; i++) ff7_pace_led(&l, MS(-0.3), FREQ);   /* a light scene: done before the queue call */
    CHECK(fabs(ff7_pace_want(&l, MS(6), T, 1) - MS(6.3)) < MS(0.01), "%.3f ms", ff7_pace_want(&l, MS(6), T, 1) / MS(1));
    /* the GPU needs longer than a picture is shown for: no place helps. At 30 FPS a picture has two refreshes */
    ff7_pace_lead slow = { MS(18), 8 };
    CHECK(ff7_pace_want(&slow, MS(6), T, 1) < 0 && fabs(ff7_pace_want(&slow, MS(6), T, 2) - (MS(6 - 18) + T)) < 1, "a GPU slower than the display");
    /* nothing is known: nothing moves, and the jump waits until it is */
    rig r;
    rig_start(&r, 60, 7, 13, 1);
    for (int i = 0; i < 100; i++) {
        const ff7_pace_frame f = { FREQ, 1, 1, -1, (uint64_t)r.l.last, r.l.owed, (uint64_t)r.queued };
        CHECK(ff7_pace_next(&r.s, &r.k, &f) == 0, "moved without a place");
        r.now = limit(&r.l, r.now + MS(8), T, 0);
        r.queued = r.now + r.lag;
    }
    for (int i = 0; i < 200; i++) frame(&r, 8);
    CHECK(r.jumps <= 1 && fabs(off(&r)) < 0.35, "%d jumps, %.2f ms off", r.jumps, off(&r));
    return 0;
}

/* ---- the whole way to the screen (screen_model.h) ---- */
static screen_model g_m;

/* The session the tester judged (Q-S1c-20, 2026-12-23): 5 s windows of the log, in turns of 10 s that began 2.5 s before the first
 * one's end, by the turn they were in (L LOCK, E EDGE, M both), and the GPU's average and longest frame. The rule was an older one. It
 * is kept here, as this check is what speaks for the model: the place was the queue call's own, 4 ms after a refresh or 1 before one, it
 * was jumped to at each turn, and a full queue was emptied. */
typedef struct { double lag, moved, slid; int lags, on_time, jump, vain, later; uint64_t queued; } then_pace;
static double then_next(then_pace *s, uint64_t grid, double owed, uint64_t queued, double want)
{
    if (owed > MS(0.5)) { s->on_time = 0; s->queued = queued; return 0; }
    if (++s->on_time > 3 && queued != s->queued) {
        const double d = ff7_pace_round((double)(int64_t)(queued - grid) - s->lag, T);
        const double by = s->lags < 8 ? d / (s->lags + 1) : fmax(-MS(2), fmin(MS(2), d)) / 16;
        if (s->lags < 8) s->lags++;
        s->lag += by;
        s->slid += by;
    }
    s->queued = queued;
    if (s->lags < 8) return 0;
    const double off = ff7_pace_round((double)grid + s->lag - want, T);
    const int jump = s->jump && fabs(off) > MS(0.5);
    s->jump = 0;
    if (jump) { s->on_time = 0; return off < 0 ? -off : T - off; }
    if (fabs(s->moved) >= MS(3)) {
        s->vain = fabs(s->moved + s->slid) >= fabs(s->moved) / 4 ? 0 : s->vain + 1;
        if (s->vain >= 2 && s->moved < 0) s->later = 1;
        s->moved = s->slid = 0;
    }
    if (!s->vain && fabs(off) <= MS(1)) s->later = 0;
    const double move = s->later || off < -MS(0.2) ? MS(0.05) : off > MS(0.2) ? -MS(0.05) : -off / 4;
    s->moved += move;
    return move;
}
typedef struct { char turn; double avg, most; } window;
static const window k_before[] = {   /* skips in LOCK, "far more often than not"; EDGE "always smooth" */
    { 'L', 12.4, 18.6 }, { 'M', 12.4, 20.2 }, { 'E', 12.4, 15.6 }, { 'M', 12.4, 18.6 }, { 'L', 11.6, 15.3 }, { 'M', 12.4, 15.6 },
    { 'E', 11.9, 15.1 }, { 'M', 9.9, 14.0 },  { 'L', 11.4, 15.1 }, { 'M', 12.0, 15.3 }, { 'E', 12.2, 15.6 }, { 'M', 11.9, 15.5 },
    { 'L', 11.6, 15.1 }, { 'M', 11.9, 15.6 }, { 'E', 11.7, 15.3 }, { 'M', 11.1, 15.1 }, { 'L', 11.1, 15.6 }, { 'M', 12.7, 18.1 },
    { 'E', 12.9, 18.4 }, { 'M', 12.2, 17.4 }, { 'L', 12.4, 18.4 }, { 'M', 13.0, 18.6 } };
static const window k_after[] = {    /* after HOME: the first LOCK smooth, the later ones not */
    { 'L', 12.2, 16.9 }, { 'M', 12.7, 18.1 }, { 'E', 12.9, 18.2 }, { 'M', 11.9, 15.3 }, { 'L', 11.7, 18.1 }, { 'M', 12.0, 16.6 },
    { 'E', 12.4, 15.5 }, { 'M', 12.2, 15.3 }, { 'L', 12.2, 18.2 } };
static int edge_turn(int frame) { return ((frame + 150) / 600) & 1; }
/* repeats per window, added to sum; piled: refreshes at the start in which the display takes nothing, 3 leave one picture in reserve */
static void session(const window *w, int n, double latch, int piled, unsigned seed, double *sum)
{
    sm_start(&g_m, latch, piled, seed);
    sm_load load[32];
    for (int i = 0; i < n; i++) sm_load_start(&load[i], w[i].avg, w[i].most, &g_m.r);
    then_pace s = { 0 };
    limiter l = { T + MS(4 - 12.5), 0 };                 /* it has been in place for a while */
    int seen_q = -1;
    for (int i = 0; i < 300 * n; i++) {
        while (seen_q + 1 < i && g_m.f[seen_q + 1].at <= g_m.game) seen_q++;
        const int edge = edge_turn(i);
        if (i && edge != edge_turn(i - 1)) { s.jump = 1; s.vain = s.later = 0; s.moved = s.slid = 0; }
        const double shift = then_next(&s, (uint64_t)l.last, l.owed, (uint64_t)(seen_q >= 0 ? g_m.f[seen_q].at : 0), edge ? T - MS(1) : MS(4));
        sm_next(&g_m, limit(&l, g_m.game, T, shift), sm_load_next(&load[i / 300], i, &g_m.r));
    }
    sm_run(&g_m.d, g_m.gpu + 5 * T);
    for (int i = 0; i < n; i++) {                        /* the jump at a turn is none */
        const int a = i * 300 + 3, b = (i + 1) * 300, turn = a - 3 + 150;
        sum[i] += w[i].turn != 'M' ? sm_repeats(&g_m, a, b, 1) : sm_repeats(&g_m, a, turn, 1) + sm_repeats(&g_m, turn + 2, b, 1);
    }
}
static int test_record(void)
{
    enum { SEEDS = 100 };
    for (int latch = 10; latch <= 14; latch += 2) {
        double before[22] = { 0 }, after[9] = { 0 }, lock = 0, edge = 0;
        for (unsigned seed = 0; seed < SEEDS; seed++) {
            session(k_before, 22, latch, 0, seed, before);
            session(k_after, 9, latch, 3, seed, after);
        }
        for (int i = 0; i < 22; i++) {
            if (k_before[i].turn == 'L') lock += before[i] / SEEDS / 6;
            if (k_before[i].turn == 'E') edge += before[i] / SEEDS / 5;
        }
        printf("  the session, latch %d: repeats in 5 s: LOCK %.1f, EDGE %.1f; after HOME LOCK %.1f, then %.1f and %.1f\n", latch, lock, edge, after[0] / SEEDS,
               after[4] / SEEDS, after[8] / SEEDS);
        CHECK(lock >= 3 && edge <= 1, "LOCK %.1f, EDGE %.1f", lock, edge);
        CHECK(after[0] == 0 && after[4] / SEEDS >= 3 && after[8] / SEEDS >= 3, "after HOME %.1f %.1f %.1f", after[0] / SEEDS, after[4] / SEEDS, after[8] / SEEDS);
    }
    return 0;
}

/* The rule as it is: the GPU's end `place` after a refresh. The views of a scene take turns of 10 s. The GPU's times reach the game when
 * bgfx looks, at the end of a later submit. place below 0: the older rule. */
typedef struct { const char *name; double avg[2], most[2]; } scene;
typedef struct { double repeats, delay, off; int counted; } played;   /* a minute; the limiter to the screen, ms; the furthest off its place, ms */
static played play(const scene *c, double latch, double phase_ms, int per, int spikes, double place, unsigned seed)
{
    const int n = 90 * 60 / per, from = 300 / per;
    sm_start(&g_m, latch, 0, seed);
    g_m.spikes = spikes;
    sm_load load[2];
    for (int i = 0; i < 2; i++) sm_load_start(&load[i], c->avg[i], c->most[i], &g_m.r);
    ff7_pace s;
    then_pace then = { .jump = 1 };
    ff7_pace_lead lead = { 0, 0 };
    memset(&s, 0, sizeof s);
    const ff7_rf_clock k = { FF7_RF_GOOD, 1, 0, T };
    limiter l = { MS(phase_ms), 0 };
    int seen_q = -1, led = 0;
    played r = { 0 };
    for (int i = 0; i < n; i++) {
        while (seen_q + 1 < i && g_m.f[seen_q + 1].at <= g_m.game) seen_q++;
        for (; led < seen_q && g_m.f[led].end <= g_m.f[seen_q].at; led++) ff7_pace_led(&lead, g_m.f[led].end - g_m.f[led].at, FREQ);
        const ff7_pace_frame f = { FREQ, per, 1, ff7_pace_want(&lead, MS(place), T, per), (uint64_t)l.last, l.owed,
                                   (uint64_t)(seen_q >= 0 ? g_m.f[seen_q].at : 0) };
        const int view = i * per / 600 % 2;
        const sm_frame *q = sm_next(&g_m, limit(&l, g_m.game, per * T, place < 0 ? then_next(&then, f.grid, f.owed, f.queued, MS(4)) : ff7_pace_next(&s, &k, &f)), sm_load_next(&load[view], i * per, &g_m.r));
        if (i >= from && place >= 0) r.off = fmax(r.off, fabs(ff7_pace_round(q->at + lead.avg - MS(place), T)) / MS(1));
    }
    sm_run(&g_m.d, g_m.gpu + 5 * T);
    r.repeats = sm_repeats(&g_m, from, n - 5, per) * 60.0 / (90 - 5);
    for (int i = from; i < n - 5; i++) if (g_m.d.shown[i]) { r.delay += (double)g_m.d.shown[i] * T - g_m.f[i].start; r.counted++; }
    r.delay /= r.counted * MS(1);
    return r;
}
/* The count from queue calls and the GPU's ends says what the model showed, but for one case: a queue call after the compositor's moment is
 * taken a refresh later, so that picture had a refresh more than the count knows of. *spared: the repeats counted there. */
static int counted(int per, int *spared)
{
    *spared = 0;
    ff7_rf_count c = { 0 };
    int n = 0;
    for (int i = 0; i < g_m.n - 5; i++) {
        const sm_frame *f = &g_m.f[i];
        const ff7_rf_picture p = { .per = per, .two = f->two, .at = (uint64_t)f->at, .begin = (uint64_t)f->begin, .end = (uint64_t)f->end };
        const ff7_rf_clock k = { FF7_RF_GOOD, 1, (uint64_t)(i / 300 * 300 * T), T };
        uint64_t shown;
        if (ff7_rf_seen(&c, &k, &p, &shown) != FF7_RF_REPEAT || i < 300 / per) continue;
        n++;
        *spared += ff7_rf_since(&k, p.at) >= g_m.d.latch;
    }
    return n;
}

static int test_scenes(void)
{
    static const scene k_calm[] = { { "the usual view", { 8, 8 }, { 12, 12 } }, { "a field", { 9.5, 9.5 }, { 13, 13 } },
                                    { "a battle, its clock changes", { 13.0, 10.9 }, { 16, 13.4 } }, { "a step of 5 ms", { 8, 13 }, { 9, 14.5 } } };
    double old = 0;
    for (int latch = 10; latch <= 14; latch += 2) for (int c = 0; c < 4; c++) for (unsigned seed = 0; seed < 8; seed++) {
        const double phase = 1 + seed * 2.1;
        const played now = play(&k_calm[c], latch, phase, 1, 0, FF7_PACE_LOCK_MS, seed);
        CHECK(now.repeats == 0, "%s, latch %d, seed %u: %.1f repeats a minute", k_calm[c].name, latch, seed, now.repeats);
        CHECK(now.off < 3, "%s: %.1f ms off its place", k_calm[c].name, now.off);   /* so the label never says NOT HELD */
        int spared;
        const int n = counted(1, &spared);
        CHECK(n == spared && (c == 3 || !n), "%s: counted %d, spared %d", k_calm[c].name, n, spared);   /* right after the step the end is near the refresh */
        old += play(&k_calm[c], latch, phase, 1, 0, -1, seed).repeats / (3 * 4 * 8);
    }
    CHECK(old >= 5, "the place of the queue call alone: %.1f a minute", old);
    /* at the horizon, with long GPU frames in runs and slow game frames: one a run, no more. What is counted is what was there */
    static const scene horizon = { "horizon", { 12.4, 12.4 }, { 18.5, 18.5 } };
    double lock = 0, wrong = 0, all = 0;
    for (int latch = 10; latch <= 14; latch += 2) for (unsigned seed = 0; seed < 8; seed++) for (int before = 0; before < 2; before++) {
        const played r = play(&horizon, latch, 1 + seed * 2.1, 1, 1, before ? -1 : FF7_PACE_LOCK_MS, seed);
        if (!before) lock += r.repeats / (3 * 8);
        const int there = sm_repeats(&g_m, 300, g_m.n - 5, 1);
        int spared;
        wrong += abs(counted(1, &spared) - there);
        all += there;
    }
    printf("  calm scenes: with the queue call held 4 ms after a refresh %.0f repeats a minute, with the GPU's end at 6 none; at the horizon %.0f; counted "
           "wrong %.0f of %.0f\n", old, lock, wrong, all);
    CHECK(lock <= 15, "horizon: %.1f a minute", lock);
    CHECK(wrong <= all / 50, "%.0f of %.0f counted wrong", wrong, all);
    /* 30 FPS */
    for (unsigned seed = 0; seed < 8; seed++) {
        const played r = play(&horizon, 12, 1 + seed * 2.1, 2, 0, FF7_PACE_LOCK_MS, seed);
        int spared;
        const int n = counted(2, &spared);
        CHECK(r.repeats == 0 && n == 0, "30 FPS: %.1f a minute, %d counted", r.repeats, n);
    }
    return 0;
}

/* ---- the game thread's side, ff7_pace.c and ff7_shown.c: ticks are ns here ---- */
int g_ff7_perf_on = 1;
static uint64_t g_ns = 5000000000ull;
static int g_tag;                       /* the frame's, for the log window */
static int g_seen[4];                   /* pictures by what became of them */
static nx_perf_picture g_picture;       /* the last one */
static int g_picture_mode;
uint64_t ff7r_perf_ticks(void) { return g_ns; }
void ff7r_perf_pace(int turn) { g_tag = turn; }
void ff7r_perf_shown(int mode, const nx_perf_picture *p) { g_seen[p->what]++; g_picture = *p; g_picture_mode = mode; }
unsigned ff7r_perf_windows(void) { return 22; }

#define P 16666667.0
#define STAMP0 (1ull << 41)             /* the GPU's counter at tick 0 */
static double d_last, d_phase;
static uint64_t d_queued;
static uint32_t d_number;
static double d_gpu = 8;                /* from the queue call to the GPU's end, ms; below 0: no result comes */
static double d_late;                   /* the queue call later than the game's work says, ms */
static int d_mode = 2;
static uint64_t stamp_of(double ns) { return STAMP0 + (uint64_t)(int64_t)ns * 32; }

/* the frame before is queued and its GPU time has come; the game enters the limiter */
static double d_enter(int per, int bank)
{
    if (d_number && d_gpu >= 0) {
        g_ns = d_queued + (uint64_t)(d_gpu * 1e6) + 1000;
        ff7r_gpu_done(d_number, stamp_of((double)d_queued - 0.3e6), stamp_of((double)d_queued + d_gpu * 1e6));
    }
    if (g_ff7_perf_on || ff7r_pace_on()) ff7r_shown_pictures();       /* as boosters.cpp */
    return ff7r_pace_on() ? ff7r_pace_shift(per, bank) * 1e9 : 0;
}
/* it leaves it at d_last, and the frame is queued at `queued` */
static void d_leave(int per, double queued)
{
    ff7r_refresh_pace(ff7r_pace_counts() ? per : 0, ff7r_pace_turn());
    ff7r_pace_waited((uint64_t)d_last, 0);
    ff7r_refresh_frame(d_mode);
    ff7r_pace_sent(d_number + 1);
    g_ns = d_queued = (uint64_t)(queued + d_late * 1e6);
    ff7r_queue_stamp(++d_number, 0);
}
/* a frame of the game with work_ms of work and a queue call 13 ms after the limiter; returns the shift, ms */
static double d_frame(int per, int bank, double work_ms)
{
    const double shift = d_enter(per, bank), now = fmax(d_last + work_ms * 1e6, d_last + (per ? per : 1) * P + shift);
    d_last = now;
    d_leave(per, now + 13e6);
    return shift / 1e6;
}
/* a frame whose queue call comes `after_ms` after a refresh whatever the limiter does (the display lets it go) */
static void d_fixed(double after_ms)
{
    const double shift = d_enter(1, 1);
    d_last = fmax(d_last + 8e6, d_last + P + shift);
    d_leave(1, d_phase + (floor((d_last - d_phase) / P) + 1) * P + after_ms * 1e6);
}
/* the GPU's end, off its place, ms */
static double d_off(double place) { return ff7_pace_round((double)d_queued + (d_gpu - place) * 1e6 - d_phase, P) / 1e6; }
static void d_clock(double phase)
{
    d_phase = phase;
    const ff7_rf_clock k = { FF7_RF_GOOD, 0, (uint64_t)phase, P };
    ff7r_refresh_put(&k);
    ff7r_gpu_clock_put(&(ff7_rf_gpu){ FF7_RF_GPU_READ, (uint64_t)phase, stamp_of(phase) });
}
#define LABEL(l) (ff7r_pace_label() && !strcmp(ff7r_pace_label(), "Frame timing: " l))

/* what a child's lines on stderr say so far */
static char g_err[1 << 17];
static const char *err_text(void)
{
    fflush(stderr);
    const off_t end = lseek(2, 0, SEEK_END);
    const ssize_t n = pread(2, g_err, sizeof g_err - 1 < (size_t)end ? sizeof g_err - 1 : (size_t)end, 0);
    g_err[n > 0 ? n : 0] = 0;
    return g_err;
}
static int said(const char *what) { int n = 0; for (const char *p = err_text(); (p = strstr(p, what)); p++) n++; return n; }

static int test_driver(void)
{
    d_last = 5e9;
    d_clock(4e9 + 1e6);
    /* 0: nothing, whatever the display does; and with FF7_PERF the pictures are counted all the same */
    for (int i = 0; i < 500; i++) CHECK(d_frame(1, 1, 8) == 0, "the knob at 0 moved it");
    CHECK(!ff7r_pace_label() && ff7r_pace_counts() && !g_tag && !ff7r_pace_turn_name(0), "no label, no tag, all counted");
    CHECK(g_seen[NX_PERF_SHOWN_OK] >= 495 && g_picture_mode == 2 && fabs(g_picture.start + 0.3) < 0.01, "%d counted", g_seen[NX_PERF_SHOWN_OK]);
    /* 1: the lock, once by a jump, no label */
    ff7r_pace_set(FF7_KNOB_ON, FF7_PACE_LINES);
    int jumps = 0;
    for (int i = 0; i < 300; i++) jumps += d_frame(1, 1, 8) > 0.051;
    CHECK(jumps <= 1 && fabs(d_off(6)) < 0.3, "%d jumps, %.2f ms off", jumps, d_off(6));
    CHECK(!ff7r_pace_label() && ff7r_pace_counts() && g_tag == 1, "no label; tagged");
    CHECK(fabs(g_picture.early - 6) < 0.3 && fabs(g_picture.room - 10.67) < 0.3 && fabs(g_picture.queue - 14.67) < 0.3, "%.2f %.2f %.2f", g_picture.early,
          g_picture.room, g_picture.queue);
    /* alt: 10 s each, named; its first second not counted; the other turn at once */
    ff7r_pace_set(FF7_KNOB_ALT, FF7_PACE_LINES);
    for (int i = 0; i < 570; i++) {
        d_frame(1, 1, 8);
        CHECK(LABEL("LOCK") && g_tag == 1, "frame %d: %s", i, ff7r_pace_label());
    }
    int n = 0;
    while (LABEL("LOCK") && n++ < 40) d_frame(1, 1, 8);
    CHECK(LABEL("EDGE") && !ff7r_pace_counts(), "the turn: %s", ff7r_pace_label());
    g_tag = 0;
    d_frame(1, 1, 8);
    CHECK(fabs(d_off(0)) < 0.4, "EDGE: %.2f ms off", d_off(0));
    for (int i = 0; i < 57; i++) d_frame(1, 1, 8);
    CHECK(!ff7r_pace_counts() && !g_tag, "still its first second: neither counted nor tagged");
    for (int i = 0; i < 4; i++) d_frame(1, 1, 8);
    CHECK(ff7r_pace_counts() && g_tag == 2, "counted and tagged from here");
    for (int i = 0; i < 560; i++) d_frame(1, 1, 8);
    CHECK(LABEL("LOCK") && fabs(d_off(6)) < 0.4, "and back: %.2f", d_off(6));
    /* the scene changes, the GPU takes 5 ms more: the end moves at once, still before the next refresh, and the lock brings it back */
    d_gpu = 13;
    d_frame(1, 1, 8);
    CHECK(fabs(d_off(6) - 5) < 0.4, "%.2f", d_off(6));
    for (int i = 0; i < 240; i++) { CHECK(d_frame(1, 1, 8) < 0.051, "a jump"); CHECK(LABEL("LOCK"), "%s", ff7r_pace_label()); }
    CHECK(fabs(d_off(6)) < 0.5, "%.2f ms off after 4 s", d_off(6));
    d_gpu = 8;
    while (LABEL("LOCK")) d_frame(1, 1, 8);
    while (LABEL("EDGE")) d_frame(1, 1, 8);
    for (int i = 0; i < 120; i++) d_frame(1, 1, 8);      /* two seconds into a turn of the lock's */
    /* HOME: both clocks go, the game stands still for 20 s, others come 0.3 s after it */
    ff7r_refresh_drop(FF7_RF_SEARCH);
    ff7r_gpu_clock_put(&(ff7_rf_gpu){ FF7_RF_GPU_NONE, 0, 0 });
    d_last += 20e9;
    for (int i = 0; i < 18; i++) CHECK(d_frame(1, 1, 8) == 0, "moved without a clock");
    CHECK(LABEL("LOCK") || LABEL("OFF"), "label");
    d_clock(d_last + 2e6);
    jumps = 0;
    for (int i = 0; i < 200; i++) jumps += d_frame(1, 1, 8) > 0.051;
    CHECK(jumps <= 1 && fabs(d_off(6)) < 0.4 && LABEL("LOCK"), "after HOME: %d jumps, %.2f", jumps, d_off(6));
    /* no signal any more, or a limiter that does not bank: OFF, after 3 s of it */
    ff7r_refresh_drop(FF7_RF_FAILED);
    for (int i = 0; i < 150; i++) d_frame(1, 1, 8);
    CHECK(LABEL("LOCK"), "not yet");
    for (int i = 0; i < 50; i++) d_frame(1, 1, 8);
    CHECK(LABEL("OFF"), "%s", ff7r_pace_label());
    d_clock(d_last);
    d_frame(1, 1, 8);
    d_frame(1, 1, 8);
    CHECK(LABEL("LOCK"), "on again");
    for (int i = 0; i < 200; i++) CHECK(d_frame(1, 0, 8) == 0, "moved without the bank");
    CHECK(LABEL("OFF"), "%s", ff7r_pace_label());
    ff7r_pace_set(FF7_KNOB_OFF, FF7_PACE_LINES);
    return 0;
}

/* the GPU's times never come (no timer query), come later, and stop again: off, said once, and nothing moves */
static int test_no_gpu_times(void)
{
    d_last = 5e9;
    d_clock(4e9 + 1e6);
    ff7r_pace_set(FF7_KNOB_ALT, FF7_PACE_LINES);
    d_gpu = -1;
    for (int i = 0; i < 1000; i++) {
        CHECK(d_frame(1, 1, 8) == 0 && LABEL("OFF"), "frame %d: %s", i, ff7r_pace_label());
        if (i == 150) CHECK(!said("[pace]"), "too soon: %s", err_text());
    }
    CHECK(said("no GPU times (0 of the 8 it takes): the frames cannot be held by when the GPU is done: off until they come") == 1 && said("\n") == 1, "%s", err_text());
    d_gpu = 8;
    for (int i = 0; i < 60; i++) d_frame(1, 1, 8);
    CHECK(LABEL("LOCK") && fabs(d_off(6)) < 0.4, "%s, %.2f ms off", ff7r_pace_label(), d_off(6));
    d_gpu = -1;
    for (int i = 0; i < 300; i++) d_frame(1, 1, 8);
    CHECK(LABEL("OFF") && said("no GPU times") == 2, "gone again, and said again: %s", err_text());
    double moved = 0;
    for (int i = 0; i < 300; i++) moved += fabs(d_frame(1, 1, 8));
    CHECK(moved == 0 && said("no GPU times") == 2, "moved by an old average, or said each time");
    /* they come, but all of them too long to be counted (over 33 ms): the average is no more of now than without any */
    d_gpu = 8;
    for (int i = 0; i < 60; i++) d_frame(1, 1, 8);
    CHECK(LABEL("LOCK"), "%s", ff7r_pace_label());
    d_gpu = 40;
    for (int i = 0; i < 300; i++) d_frame(1, 1, 8);
    CHECK(LABEL("OFF") && said("no GPU times") == 3, "%s: %s", ff7r_pace_label(), err_text());
    return 0;
}

/* the reading of the GPU's counter failed: the end is worked out from the queue call and the GPU's time, and it is held all the same. A
 * counter that is no such counter (its times fit nothing): said, then the same */
static int test_guessed(void)
{
    for (int odd = 0; odd < 2; odd++) {
        d_last += 5e9;
        d_clock(d_last - 1e9);
        ff7r_gpu_clock_put(&(ff7_rf_gpu){ odd ? FF7_RF_GPU_READ : FF7_RF_GPU_GUESS, 1, 1 });
        ff7r_pace_set(FF7_KNOB_ALT, FF7_PACE_LINES);
        for (int i = 0; i < 200; i++) d_frame(1, 1, 8);
        CHECK(LABEL("LOCK") && fabs(d_off(6)) < 0.4, "%s, %.2f ms off", ff7r_pace_label(), d_off(6));
        CHECK(said("[pace] the GPU's times do not fit the reading of its counter (60 in a row, ") == odd, "%s", err_text());
    }
    return 0;
}

/* a frame whose queue call comes 4.5 ms too early and too late by turns: the lock cannot help it. (Beginning with the other side in every
 * other turn of FF7_PACE=alt: the first frames after its jump shift the average a little, to that side) */
static void d_scattered(int i) { d_late = (i ^ ff7r_pace_turn()) & 1 ? 4.5 : -4.5; d_frame(1, 1, 8); d_late = 0; }

/* FF7_PACE=alt, 6 minutes of that: no turn is held, and screen, tag and log say so */
static int test_alt_not_held(void)
{
    d_last = 5e9;
    d_clock(4e9 + 1e6);
    ff7r_pace_set(FF7_KNOB_ALT, FF7_PACE_LINES);
    for (int i = 0; i < 12; i++) d_scattered(i);
    int named = 0, tagged = 0, frames = 6 * 60 * 60;
    for (int i = 0; i < frames; i++) {
        g_tag = 0;
        d_scattered(i);
        named += !LABEL("NOT HELD");
        CHECK(!g_tag || ff7r_pace_counts(), "tagged, but not counted");
        tagged += g_tag == 1 || g_tag == 2;
        if (i == 59) CHECK(LABEL("NOT HELD"), "after a second: %s", ff7r_pace_label());
    }
    const int turns = said("from here LOCK") + said("from here EDGE") + 1;
    CHECK(turns >= 35 && named <= turns * 45, "named in %d of %d frames, %d turns", named, frames, turns);
    CHECK(tagged <= 45, "tagged as held: %d frames", tagged);
    CHECK(said("not held") >= turns - 1 && said("not held") <= turns, "%d lines for %d turns", said("not held"), turns);
    CHECK(said("LOCK is not held: GPU done ") > 10 && said("EDGE is not held: GPU done ") > 10 && said("the 8.0 ms it takes from there), not 6.0; 0 of them within 3.0 ms of it") > 10,
          "%s", err_text());
    CHECK(!said("in place") && !said("in reserve ("), "in place, or in reserve?");
    return 0;
}

/* FF7_PACE=1, the same: the line comes after about 3 s, once; and in place again */
static int test_on_not_held(void)
{
    d_last = 5e9;
    d_clock(4e9 + 1e6);
    ff7r_pace_set(FF7_KNOB_ON, FF7_PACE_LINES);
    for (int i = 0; i < 150; i++) d_scattered(i);
    CHECK(!said("not held") && g_tag == 3, "too soon, or tagged %d", g_tag);
    for (int i = 0; i < 90; i++) d_scattered(i);
    CHECK(said("LOCK is not held: ") == 1, "after 4 s: %s", err_text());
    for (int i = 0; i < 6000; i++) d_scattered(i);
    CHECK(said("LOCK is not held: ") == 1 && !said("in place"), "%s", err_text());
    d_last += 1e9;
    for (int i = 0; i < 200; i++) d_frame(1, 1, 8);
    CHECK(said("in place") == 1 && g_tag == 1, "%s", err_text());
    return 0;
}

/* the display's queue is full, its calls come 0.5 ms after a refresh whatever the limiter does. Said as what it is, on the screen and in the
 * log, at once and in every turn; no failure, and nothing moves. When it is over the lock is back, and the next time is said again */
static int test_reserve(void)
{
    d_last = 5e9;
    d_clock(4e9 + 1e6);
    ff7r_pace_set(FF7_KNOB_ALT, FF7_PACE_LINES);
    int other = 0, moves = 0;
    for (int i = 0; i < 45 * 60; i++) {
        const double before = d_last;
        d_fixed(0.5);
        const int moved = fabs(d_last - before - P) > 10;
        if (i < 590) CHECK(!moved, "frame %d: moved by %.3f ms", i, (d_last - before - P) / 1e6);
        moves += moved;
        if (i >= 30) other += !LABEL("RESERVE");
        if (i >= 30 && LABEL("RESERVE")) CHECK(!g_tag || g_tag == 3, "tagged %d", g_tag);
    }
    /* a turn begins anew, with its jump, and has to find it out again: 3 ms twice in vain, half of it given back */
    const int turns = said("from here LOCK") + said("from here EDGE") + 1;
    CHECK(turns >= 4 && other <= turns * 200 && moves <= turns * 200, "another label in %d frames, %d moves", other, moves);
    CHECK(said("[pace] probably a picture is in reserve (the display's queue looks full: its calls come 0.5 ms after a refresh): only the search for it is taken back\n") == turns, "%s",
          err_text());
    CHECK(!said("does not show"), "a promise");
    CHECK(!said("not held") && !said("in place"), "%s", err_text());
    ff7r_pace_set(FF7_KNOB_ON, FF7_PACE_LINES);
    for (int i = 0; i < 400; i++) d_frame(1, 1, 8);
    CHECK(said("in place: LOCK") == 1 && fabs(d_off(6)) < 0.4 && g_tag == 1, "%.2f ms off: %s", d_off(6), err_text());
    /* the queue fills in play: noticed by what the limiter moves in vain, or by the place, no later than in 5 s */
    for (int i = 0; i < 300; i++) d_fixed(9);
    CHECK(said("in reserve (") == turns + 1 && !said("not held"), "%s", err_text());
    return 0;
}

/* FF7_PERF=1: where the single queue calls come, in a line a minute and one for each reserve; not in a player's run */
static int test_measures(void)
{
    d_last = 5e9;
    d_clock(4e9 + 1e6);
    ff7r_pace_set(FF7_KNOB_ON, FF7_PACE_LINES);
    for (int i = 0; i < 600; i++) d_fixed(i % 20 == 9 ? 0.9 : i % 20 == 8 ? 0.35 : 0.5);
    d_late = 0;
    for (int i = 0; i < 60 * 61; i++) { d_late = i % 100 == 50 ? 2 : 0; d_frame(1, 1, 8); }
    d_late = 0;
    const char *over = strstr(err_text(), "[pace] the reserve is over: ");
    CHECK(over && said("the reserve is over: ") == 1, "%s", err_text());
    unsigned calls, full, found;
    double seen, lo, hi, mid, a, b, lo2, hi2, mid2, a2, b2;
    CHECK(sscanf(over, "[pace] the reserve is over: a picture was seen %lf ms after its frame began; %u calls %lf to %lf ms after a refresh, middle %lf, 8 of 10 from %lf to %lf; "
                 "lost and found again %u times\n", &seen, &calls, &lo, &hi, &mid, &a, &b, &found) == 8, "%.300s", over);
    CHECK(calls > 400 && fabs(lo - 0.35) < 0.031 && fabs(mid - 0.5) < 0.031 && fabs(a - 0.5) < 0.16 && fabs(b - 0.5) < 0.031, "to 0.05 ms: %.300s", over);
    CHECK(found == 0, "%.300s", over);
    CHECK(seen > 33.3 && seen < 50.1, "the call waits for a refresh, then a picture is before it: %.300s", over);
    const char *minute = strstr(err_text(), "[pace] 60 s: ");
    CHECK(minute && said("[pace] 60 s: ") == 1, "%s", err_text());
    CHECK(sscanf(minute, "[pace] 60 s: a picture is seen %lf ms after its frame began; %u calls %lf to %lf ms after a refresh, middle %lf, 8 of 10 from %lf to %lf; of a full queue "
                 "%u calls %lf to %lf ms after a refresh, middle %lf, 8 of 10 from %lf to %lf; lost and found again %u times\n", &seen, &calls, &lo, &hi, &mid, &a, &b, &full, &lo2, &hi2,
                 &mid2, &a2, &b2, &found) == 14, "%.400s", minute);
    CHECK(calls + full >= 3500 && calls + full <= 3610 && full > 400 && fabs(mid2 - 0.5) < 0.06 && fabs(ff7_pace_round((mid + 2) * 1e6, P)) < 0.4e6, "%.400s", minute);
    g_ff7_perf_on = 0;
    for (int i = 0; i < 60 * 130; i++) d_frame(1, 1, 8);
    CHECK(said("60 s: ") == 1, "in a player's run");
    return 0;
}

/* ... and what they say of the delay and of a reserve lost and found again, in the model of the way to the screen, where both are known: a full
 * queue whose calls scatter by 0.5 ms, with hitches. The GPU's times come frames late there: each picture has to be set against its own frame */
static int test_delay_said(void)
{
    enum { MINUTES = 5, FRAMES = MINUTES * 3600 };
    const double ns = 1e9 / FREQ;
    ff7r_refresh_put(&(ff7_rf_clock){ FF7_RF_GOOD, 0, 0, 1e9 / 60 });
    ff7r_gpu_clock_put(&(ff7_rf_gpu){ FF7_RF_GPU_READ, 0, STAMP0 });
    ff7r_pace_set(FF7_KNOB_ON, FF7_PACE_LINES);
    sm_start(&g_m, 12, 3, 5);
    g_m.spread = 0.5;
    sm_load load;
    sm_load_start(&load, 9, 13, &g_m.r);
    limiter l = { MS(3), 0 };
    int queued = 0, done = 0, found = 0, reserved = 0;
    for (int i = 0; i < FRAMES; i++) {
        if (i % 1200 == 1100) g_m.game += MS(30);
        for (; queued < i && g_m.f[queued].at <= g_m.game; queued++) {
            const sm_frame *q = &g_m.f[queued];
            g_ns = (uint64_t)((q->at - MS(0.3)) * ns);
            for (; done < queued && g_m.f[done].end <= q->at - MS(0.3); done++) ff7r_gpu_done((uint32_t)done, stamp_of(g_m.f[done].begin * ns), stamp_of(g_m.f[done].end * ns));
            g_ns = (uint64_t)(q->at * ns);
            ff7r_queue_stamp((uint32_t)queued, q->two);
        }
        g_ns = (uint64_t)(g_m.game * ns);
        ff7r_shown_pictures();
        const double t = limit(&l, g_m.game, T, ff7r_pace_shift(1, 1) * FREQ);
        ff7r_pace_waited((uint64_t)(t * ns), l.owed / FREQ);
        ff7r_refresh_pace(ff7r_pace_counts() ? 1 : 0, ff7r_pace_turn());
        sm_next(&g_m, t, sm_load_next(&load, i, &g_m.r));
        ff7r_pace_sent((uint32_t)i);
        ff7r_refresh_frame(2);
    }
    sm_run(&g_m.d, g_m.gpu + 5 * T);
    const char *line = err_text();
    for (int m = 0; m < MINUTES - 1; m++) {
        double sum = 0, is = 0;
        int n = 0;
        unsigned times = 0;
        for (int k = m * 3600; k < (m + 1) * 3600; k++) if (g_m.d.shown[k]) { sum += ((double)g_m.d.shown[k] * T - g_m.f[k].start) / MS(1); n++; }
        line = strstr(line, "[pace] 60 s: ");
        CHECK(line && sscanf(line, "[pace] 60 s: a picture is seen %lf ms", &is) == 1, "minute %d", m);
        line = strstr(line, "; lost and found again ");
        CHECK(line && sscanf(line, "; lost and found again %u times", &times) == 1, "minute %d", m);
        CHECK(fabs(is - sum / n) < 1, "minute %d: %.1f ms said, %.1f in the model", m, is, sum / n);
        found += (int)times;
    }
    for (const char *p = err_text(); (p = strstr(p, "the reserve is over: ")); p++) reserved++;
    fprintf(stdout, "  a full queue's calls within 0.50 ms: lost and found again %d times in %d minutes, said to be over %d times\n", found, MINUTES - 1, reserved);
    CHECK(found >= 10, "%d times", found);
    /* the longest line, with room to spare, is not cut off */
    char longest[361];
    memset(longest, 'x', 360);
    longest[360] = 0;
    int left = 1;
    ff7r_pace_say(&left, "%s", longest);
    CHECK(strstr(err_text(), longest), "cut off");
    return 0;
}

/* each kind of line has a budget of its own: a run that loses the GPU's times or fills the queue ever again still says when it is not held */
static int test_budgets(void)
{
    d_last = 5e9;
    d_clock(4e9 + 1e6);
    ff7r_pace_set(FF7_KNOB_ON, FF7_PACE_LINES_PLAY);
    for (int n = 0; n < 15; n++) {
        d_gpu = -1;
        for (int i = 0; i < 260; i++) d_frame(1, 1, 8);
        d_gpu = 8;
        for (int i = 0; i < 100; i++) d_frame(1, 1, 8);
        for (int i = 0; i < 300; i++) d_fixed(0.5);
        d_last += 1e9;
    }
    CHECK(said("no GPU times") == FF7_PACE_LINES_PLAY && said("in reserve (") == FF7_PACE_LINES_PLAY, "%d, %d", said("no GPU times"), said("in reserve ("));
    CHECK(!said("not held"), "%s", err_text());
    for (int i = 0; i < 200; i++) d_frame(1, 1, 8);
    for (int i = 0; i < 300; i++) d_scattered(i);
    CHECK(said("LOCK is not held: ") == 1, "%s", err_text());
    return 0;
}

/* long runs do not use up the lines of the failures; every kind's last line says that it is the last */
static int test_lines_end(void)
{
    d_last = 5e9;
    d_clock(4e9 + 1e6);
    ff7r_pace_set(FF7_KNOB_ALT, FF7_PACE_LINES);
    for (int i = 0; i < 100 * 600; i++) d_frame(1, 1, 8);
    CHECK(said("in place") == 60 && said("(the last line of this kind)") == 2 && !said("not held"), "%d in place", said("in place"));
    CHECK(said("LOCK over: ") == 30 && said("EDGE over: ") == 30, "%d turns", said(" over: "));
    for (int i = 0; i < 1200; i++) d_scattered(i);
    CHECK(said("not held") >= 1, "a failure after all of them is said");
    return 0;
}

/* a slow frame now and then: no flicker. One in ten: still held. All of them off, to either side: not held, within a second */
static int test_misses(void)
{
    d_last = 5e9;
    d_clock(4e9 + 1e6);
    ff7r_pace_set(FF7_KNOB_ALT, FF7_PACE_LINES);
    for (int i = 0; i < 120; i++) d_frame(1, 1, 8);
    for (int i = 0; i < 400; i++) {
        d_late = i % 60 < 3 || i % 10 == 9 ? 4 : 0;
        d_frame(1, 1, 8);
        CHECK(LABEL("LOCK") && g_tag == 1, "frame %d: %s", i, ff7r_pace_label());
    }
    for (int i = 0; i < 60; i++) { d_late = i & 1 ? 4.5 : -4.5; d_frame(1, 1, 8); }
    CHECK(LABEL("NOT HELD") && g_tag == 3, "%s", ff7r_pace_label());
    d_late = 0;
    return 0;
}

/* the line that it is in place says what was measured, not what was asked for */
static int test_measured(void)
{
    d_last = 5e9;
    d_clock(4e9 + 9e6);                 /* far from its place: a jump, no way there in the numbers */
    ff7r_pace_set(FF7_KNOB_ON, FF7_PACE_LINES);
    for (int i = 0; i < 200; i++) { d_late = i & 1 ? 0.8 : 0; d_frame(1, 1, 8); }
    CHECK(said("in place: LOCK: GPU done 6.0 ms after a refresh (5.6 to 6.4, by the last 60 queue calls and the 8.0 ms it takes from there)") == 1, "%s", err_text());
    return 0;
}

/* a jump of the lock is no repeat: 10 long stops */
static int test_jump_not_counted(void)
{
    int jumps = 0;
    d_last = 5e9;
    d_clock(d_last - 1e9 + 1e6);
    ff7r_pace_set(FF7_KNOB_ON, FF7_PACE_LINES);
    for (int i = 0; i < 1300; i++) {
        if (i % 120 == 119) d_last += 300e6 + (i / 120) * 3.1e6;    /* a load; it leaves the grid anywhere */
        jumps += d_frame(1, 1, 8) > 0.051;
    }
    CHECK(jumps >= 8, "%d jumps", jumps);
    CHECK(!g_seen[NX_PERF_SHOWN_REPEAT] && !g_seen[NX_PERF_SHOWN_LOST], "%d repeats, %d lost from %d jumps", g_seen[NX_PERF_SHOWN_REPEAT], g_seen[NX_PERF_SHOWN_LOST], jumps);
    CHECK(g_seen[NX_PERF_SHOWN_OK] > 1300 - 11 * 7, "only %d counted", g_seen[NX_PERF_SHOWN_OK]);
    return 0;
}

/* the lines of the repeats. Without FF7_PACE: the game's mode and the seconds in it */
static int test_repeat_lines(void)
{
    d_last = 5e9;
    d_clock(4e9 + 1e6);
    d_mode = 0;
    for (int i = 0; i < 60; i++) d_fixed(4);
    d_mode = 2;
    d_gpu = 9;
    for (int i = 0; i < 300; i++) { d_gpu = i == 150 ? 14 : 9; d_fixed(4); }
    CHECK(g_seen[NX_PERF_SHOWN_REPEAT] == 1 && g_seen[NX_PERF_SHOWN_LOST] == 1, "%d %d", g_seen[2], g_seen[3]);
    CHECK(said("[pace] repeat: mode 2 2.5 s, log window 23: queue call 4.0 ms after a refresh, GPU done 18.0 after the same one (14.3 ms of work), none "
               "waiting before it\n") == 1 && said("\n") == 1, "%s", err_text());
    for (int i = 0; i < 600; i++) { d_gpu = i % 6 ? 9 : 14; d_fixed(4); }
    CHECK(g_seen[NX_PERF_SHOWN_REPEAT] == 101 && said("repeat: ") == 60 && said("(the last line of this kind)") == 1, "%d repeats, %d lines", g_seen[2], said("repeat: "));
    return 0;
}

/* a turn's line counts the repeats with a queue call over 10 ms after a refresh apart */
static int test_late_queue_calls(void)
{
    d_last = 5e9;
    d_clock(4e9 + 1e6);
    ff7r_pace_set(FF7_KNOB_ALT, FF7_PACE_LINES);
    for (int i = 0; i < 800; i++) {         /* the place is the display's; one turn and a little: 3 long frames, the move to 12, then 2 there */
        const int late = i >= 300;
        d_gpu = i == 150 || i == 200 || i == 250 || i == 400 || i == 450 ? 14 : late ? 3 : 9;
        d_fixed(late ? 12 : 4);
    }
    CHECK(said("LOCK over: ") == 1 && said(" pictures, 6 repeats (3 of them with a late queue call: may not have been seen), 6 lost; GPU done ") == 1, "%s", err_text());
    return 0;
}

/* A player's run: the knob at 1 (Switch 1's default), no FF7_PERF. An hour with a change of place every 20 s into a scene with another GPU
 * time, and HOME every 5 minutes: held, nothing counted, and a handful of lines, whose last one says that it is */
static int test_player_run(void)
{
    d_last = 5e9;
    d_clock(4e9 + 1e6);
    g_ff7_perf_on = 0;
    ff7r_pace_set(FF7_KNOB_ON, FF7_PACE_LINES_PLAY);
    int held = 0, frames = 0;
    for (int t = 0; t < 3600; t++) {
        if (t % 20 == 19) { d_last += 400e6 + t * 1.7e6; d_gpu = 5 + t / 20 % 5 * 2; d_mode = t / 20 % 3; }
        if (t % 300 == 299) {
            ff7r_refresh_drop(FF7_RF_SEARCH);
            ff7r_gpu_clock_put(&(ff7_rf_gpu){ FF7_RF_GPU_NONE, 0, 0 });
            d_last += 30e9;
            for (int i = 0; i < 20; i++) d_frame(1, 1, 8);
            d_clock(d_last + 1e6 * (t % 16));
        }
        for (int i = 0; i < 60; i++, frames++) { d_frame(1, 1, 8); held += fabs(d_off(6)) < 3; }
    }
    CHECK(held > 0.9 * frames, "held %d of %d", held, frames);
    CHECK(!ff7r_pace_label() && !g_tag && !g_seen[1] && !g_seen[2] && !g_seen[3], "a label, a tag, or something counted");
    CHECK(said("\n") <= 2 * FF7_PACE_LINES_PLAY && said("in place") == FF7_PACE_LINES_PLAY && said("(the last line of this kind)") >= 1, "%d lines", said("\n"));
    CHECK(!said("repeat") && !said(" over: ") && !said("from here"), "%s", err_text());
    /* not held again and again: the failures have an end too */
    for (int n = 0; n < 40; n++) { for (int i = 0; i < 300; i++) d_scattered(i); for (int i = 0; i < 300; i++) d_frame(1, 1, 8); d_last += 1e9; }
    CHECK(said("\n") == 2 * FF7_PACE_LINES_PLAY && said("(the last line of this kind)") == 2, "%d lines", said("\n"));
    return 0;
}

/* The knob at 1 where Q-S1c-21 did not go. Each part begins with the frames held */
static int test_player_elsewhere(void)
{
    d_last = 5e9;
    d_clock(4e9 + 1e6);
    ff7r_pace_set(FF7_KNOB_ON, FF7_PACE_LINES_PLAY);
    for (int i = 0; i < 300; i++) d_frame(1, 1, 8);
    CHECK(fabs(d_off(6)) < 0.3, "%.2f", d_off(6));
    /* 30 FPS (two refreshes a picture), 15 in battle ("Original, fixed"), and 60 again: no jump, held after the way there */
    static const int per[] = { 2, 4, 1 };
    for (int n = 0; n < 3; n++) {
        for (int i = 0; i < 200; i++) CHECK(d_frame(per[n], 1, 8) < 0.051 * per[n], "a jump at %d refreshes", per[n]);
        for (int i = 0; i < 100; i++) { d_frame(per[n], 1, 8); CHECK(fabs(d_off(6)) < 0.4, "%d refreshes: %.2f ms off", per[n], d_off(6)); }
    }
    /* sped up, a movie, the credits: nothing to hold (boosters.cpp gives 0 refreshes and no bank), nothing moved; and back */
    for (int i = 0; i < 600; i++) CHECK(d_frame(0, 0, 8) == 0, "moved at another speed");
    d_last += 5.3e6;
    for (int i = 0; i < 300; i++) CHECK(d_frame(1, 1, 8) < 0.051, "a jump back at normal speed");
    CHECK(fabs(d_off(6)) < 0.4, "%.2f ms off", d_off(6));
    /* a TV at 59.94 Hz: held, a thousandth slower */
    const double tv = 1e9 / 59.94, phase = d_last + 3e6;
    ff7r_refresh_drop(FF7_RF_SEARCH);
    d_frame(1, 1, 8);
    ff7r_refresh_put(&(ff7_rf_clock){ FF7_RF_GOOD, 0, (uint64_t)phase, tv });
    for (int i = 0; i < 500; i++) CHECK(d_frame(1, 1, 8) < 0.051, "a jump");
    const double began = d_last;
    for (int i = 0; i < 600; i++) {
        d_frame(1, 1, 8);
        CHECK(fabs(ff7_pace_round((double)d_queued + 2e6 - phase, tv)) / 1e6 < 0.5, "frame %d: %.2f ms off", i, ff7_pace_round((double)d_queued + 2e6 - phase, tv) / 1e6);
    }
    CHECK(fabs((d_last - began) / 600 / P - 1.001) < 0.0002, "%.5f of a period", (d_last - began) / 600 / P);
    /* one at 50 Hz: the clock is refused (nx_refresh.c says it), nothing moves */
    ff7r_refresh_drop(FF7_RF_FAILED);
    for (int i = 0; i < 600; i++) CHECK(d_frame(1, 1, 8) == 0, "moved without a clock");
    /* the reasons: once each, and only with the knob on */
    const int lines = said("\n");
    for (int i = 0; i < 50; i++) for (int why = 0; why < FF7_PACE_OFF_N; why++) ff7r_pace_off(why);
    CHECK(said("\n") == lines + FF7_PACE_OFF_N, "%s", err_text());
    CHECK(said("[pace] catch-up is off") == 1 && said("[pace] a movie plays") == 1 && said("[pace] another speed") == 1 && said("[pace] a pace that is not") == 1 &&
          said("[pace] the frame rate is \"Original\"") == 1, "%s", err_text());
    return 0;
}
static int test_off_says_nothing(void)
{
    /* the logos at the start run at the credits' pace: that line waits until something was held, for the credits themselves */
    d_last = 5e9;
    d_clock(4e9 + 1e6);
    ff7r_pace_set(FF7_KNOB_ON, FF7_PACE_LINES_PLAY);
    for (int i = 0; i < 100; i++) { d_frame(0, 1, 8); ff7r_pace_off(FF7_PACE_OFF_RATE); }
    CHECK(!said("\n"), "at the logos: %s", err_text());
    for (int i = 0; i < 100; i++) d_frame(1, 1, 8);
    ff7r_pace_off(FF7_PACE_OFF_RATE);
    CHECK(said("[pace] a pace that is not 60, 30 or 15") == 1, "%s", err_text());
    ff7r_pace_set(FF7_KNOB_OFF, 0);
    const int before = said("\n");
    for (int why = 0; why < FF7_PACE_OFF_N; why++) ff7r_pace_off(why);
    CHECK(said("\n") == before, "with the knob at 0: %s", err_text());
    return 0;
}

/* FF7_PACE=alt in the model of the way to the screen, at the horizon, through the real code: the label, the lines and the count */
static int g_latch;
static int test_alt_model(void)
{
    enum { TURNS = 12 };
    const double ns = 1e9 / FREQ;
    ff7r_refresh_put(&(ff7_rf_clock){ FF7_RF_GOOD, 0, 0, 1e9 / 60 });
    ff7r_gpu_clock_put(&(ff7_rf_gpu){ FF7_RF_GPU_READ, 0, STAMP0 });
    ff7r_pace_set(FF7_KNOB_ALT, FF7_PACE_LINES);
    sm_start(&g_m, g_latch, 0, 5);
    sm_load load;
    sm_load_start(&load, 12.0, 15.5, &g_m.r);
    limiter l = { MS(3), 0 };
    int queued = 0, done = 0, named[3] = { 0 };
    for (int i = 0; i < TURNS * 600; i++) {
        /* the render thread up to now: bgfx looks for results at the end of a submit, then comes the queue call */
        for (; queued < i && g_m.f[queued].at <= g_m.game; queued++) {
            const sm_frame *q = &g_m.f[queued];
            g_ns = (uint64_t)((q->at - MS(0.3)) * ns);
            for (; done < queued && g_m.f[done].end <= q->at - MS(0.3); done++) ff7r_gpu_done((uint32_t)done, stamp_of(g_m.f[done].begin * ns), stamp_of(g_m.f[done].end * ns));
            g_ns = (uint64_t)(q->at * ns);
            ff7r_queue_stamp((uint32_t)queued, q->two);
        }
        g_ns = (uint64_t)(g_m.game * ns);
        ff7r_shown_pictures();
        const double t = limit(&l, g_m.game, T, ff7r_pace_shift(1, 1) * FREQ);
        ff7r_pace_waited((uint64_t)(t * ns), l.owed / FREQ);
        ff7r_refresh_pace(ff7r_pace_counts() ? 1 : 0, ff7r_pace_turn());
        sm_next(&g_m, t, sm_load_next(&load, i, &g_m.r));
        /* ... and, before the game's next boundary, the last frame's queue call, still with that frame's pace */
        ff7r_refresh_frame(2);
        named[LABEL("LOCK") ? 0 : LABEL("EDGE") ? 1 : 2]++;
    }
    unsigned n[2] = { 0 }, repeats[2] = { 0 }, turns[2] = { 0 };
    double at[2] = { 0 };
    for (const char *p = err_text(); (p = strstr(p, " over: ")); p++) {
        const int e = !strncmp(p - 4, "EDGE", 4);
        unsigned pictures, rep, lost, late;
        double mean, lo, hi;
        CHECK(sscanf(p, " over: %u pictures, %u repeats, %u lost; GPU done %lf ms after a refresh (%lf to %lf)", &pictures, &rep, &lost, &mean, &lo, &hi) == 6 ||
              (sscanf(p, " over: %u pictures, %u repeats (%u of them with a late queue call: may not have been seen), %u lost; GPU done %lf ms after a refresh (%lf to "
                      "%lf)", &pictures, &rep, &late, &lost, &mean, &lo, &hi) == 7 && late && late <= rep), "%.160s", p);
        CHECK(pictures > 450 && lo < mean && mean < hi, "%.120s", p);
        turns[e]++, n[e] += pictures, repeats[e] += rep, at[e] += mean;
    }
    fprintf(stdout, "  FF7_PACE=alt at the horizon, latch %d: LOCK %u repeats in %u turns, EDGE %u in %u; labels LOCK %d, EDGE %d, others %d\n", g_latch, repeats[0],
            turns[0], repeats[1], turns[1], named[0], named[1], named[2]);
    CHECK(turns[0] >= 5 && turns[1] >= 5, "%s", err_text());
    CHECK(repeats[1] >= 5 * turns[1] && repeats[0] <= turns[0], "LOCK %u, EDGE %u", repeats[0], repeats[1]);
    CHECK(fabs(at[0] / turns[0] - 6) < 0.6 && fabs(at[1] / turns[1]) < 0.6, "%.2f, %.2f", at[0] / turns[0], at[1] / turns[1]);
    CHECK(named[2] < 60, "%d frames without a turn's name", named[2]);
    CHECK(said("repeat: EDGE ") == 20 && said("; no more lines for EDGE's") == 1, "%d lines", said("repeat: EDGE "));
    return 0;
}

/* ff7_pace.c and ff7_shown.c keep their state for the run: each of these gets a run of its own, its stderr in a file */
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
    if (alone(test_driver) || alone(test_no_gpu_times) || alone(test_guessed) || alone(test_alt_not_held) || alone(test_on_not_held) || alone(test_reserve) || alone(test_measures) || alone(test_delay_said) || alone(test_budgets) || alone(test_lines_end) ||
        alone(test_misses) || alone(test_measured) || alone(test_jump_not_counted) || alone(test_repeat_lines) ||
        alone(test_late_queue_calls) || alone(test_player_run) || alone(test_player_elsewhere) || alone(test_off_says_nothing)) return 1;
    for (g_latch = 10; g_latch <= 14; g_latch += 2) if (alone(test_alt_model)) return 1;
    if (test_settles() || test_jumps() || test_slow_frames() || test_off() || test_other_paces() || test_lag_changes() || test_does_not_follow() || test_full_numbers() || test_gives_back() || test_late_jump() || test_owes() || test_lead() ||
        test_record() || test_scenes()) return 1;
    printf("test_pace: %d checks passed\n", g_checks);
    return 0;
}
