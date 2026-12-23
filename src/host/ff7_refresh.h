/* ff7_refresh.h - when the display refreshes, and which refresh each frame's queue call falls in (S1c Task 37). Switch 1: the
 * "refresh" part of FF7_PERF's lines, and the clock FF7_PACE steers by. The rules are pure (all here, times in ticks of the CPU's
 * counter); what the threads share is ff7_refresh.c's; the samples come from src/nx/nx_refresh.c. Tests: tests/nx/test_refresh.c.
 *
 * The display's queue takes one frame a refresh. A frame that is handed over (eglSwapBuffers, "the queue call") in the refresh
 * after the last one's is shown right after it. If a refresh goes by without one, the old picture stays for one more: a repeat,
 * which the time between two frames does not show (16.9 ms can be one, 24 ms need not be).
 *
 * The clock: the system signals an event at each refresh. The display and the CPU's counter run evenly, so a few samples
 * are enough. A thread that is woken for one can only be late: of a round of FF7_RF_SAMPLES the earliest counts. A round begins only
 * when the budget has room for all of it (the first one only with room for the second too), so that no round is cut in two. They are
 * 0.25 s, 1 s and then 5 s apart: each step is short enough that the period known by then says how many refreshes went by. */
#ifndef FF7_REFRESH_H
#define FF7_REFRESH_H
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#ifdef __cplusplus
extern "C" {
#endif

#define FF7_RF_SAMPLES 3
#define FF7_RF_WAIT_MS 20              /* the longest wait for one signal */
#define FF7_RF_MISSES 4                /* waits in a row without one: it does not signal */
#define FF7_RF_BUDGET_MS 80            /* no more waits after this much in the last 5 s (so under 100 ms in any 5 s) */
#define FF7_RF_WAITS 32                /* waits remembered for that; so many in 5 s are enough too */
#define FF7_RF_NEAR_MS 8               /* once the refreshes are known a round begins this shortly before one: it waits less */
#define FF7_RF_FIRST_ROOM_MS 46        /* a first round's waits (17 + 7 + 7: the pump sleeps 10 ms in between) and the second one's up to its last */
#define FF7_RF_ROOM_MS 15              /* the others' up to the last (8 + 7) */
#define FF7_RF_GAP_MS 100              /* samples further apart are not of one round */
#define FF7_RF_ROUGH_MS 0.75           /* two samples of a round this far from a whole number of 60 Hz refreshes: another rate */
#define FF7_RF_RATE_OFF 0.003          /* the period, as a part of 1/60 s, further off than this: another rate */
#define FF7_RF_APART_MS 0.5            /* rounds that disagree by more: not one steady clock */
#define FF7_RF_STOP 8                  /* an interval of this many periods is a stop (as the frame limiter has it), no repeat */

/* The refreshes: one was at `at`, and one is every `period` ticks. gen: another one after each loss of the clock. */
enum { FF7_RF_SEARCH = 0, FF7_RF_GOOD, FF7_RF_FAILED };
typedef struct { int state; uint32_t gen; uint64_t at; double period; } ff7_rf_clock;

/* The refresh interval t lies in, counted from `at`; the ticks since it began. */
static inline int64_t ff7_rf_index(const ff7_rf_clock *k, uint64_t t) { return (int64_t)floor((double)(int64_t)(t - k->at) / k->period); }
static inline double ff7_rf_since(const ff7_rf_clock *k, uint64_t t)
{
    return (double)(int64_t)(t - k->at) - (double)ff7_rf_index(k, t) * k->period;
}

/* ---- the clock from samples (the main thread's pump) ---- */
typedef struct { uint64_t at; uint64_t n; } ff7_rf_mark;   /* refresh number n, at `at` */
typedef struct {
    double freq;                       /* ticks a second */
    int round, got, missed;            /* rounds done; samples of this one; waits in a row without a signal */
    uint64_t s[FF7_RF_SAMPLES];
    uint64_t due;                      /* the next round begins */
    ff7_rf_mark first, mid, last;      /* the period is measured from first (30 to 60 s back) to last */
    double period;
    double hz;                         /* the rate measured last, a refused one too */
    double spread;                     /* the last round: how much later its latest sample was than its earliest, ticks */
    int on_time;                       /* this round: waits that began before the refresh after the last sample was due */
    /* the last waits. From here on a new start keeps everything (ff7_rf_start clears up to `wait`): the budget goes on */
    struct { uint64_t at; double ticks; } wait[FF7_RF_WAITS];
    unsigned waits;
} ff7_rf;
enum { FF7_RF_MORE = 0, FF7_RF_CLOCK, FF7_RF_NOT_60, FF7_RF_APART, FF7_RF_SILENT };

/* From nothing: at the start, and when the display may have started anew (HOME, sleep, a dock change). */
static inline void ff7_rf_start(ff7_rf *r, double freq, uint64_t now)
{
    memset(r, 0, offsetof(ff7_rf, wait));
    r->freq = freq;
    r->due = now;
}

/* 1: wait for a refresh now (FF7_RF_WAIT_MS at most), then ff7_rf_sample. */
static inline int ff7_rf_due(ff7_rf *r, uint64_t now)
{
    const double ms = r->freq / 1000.0;
    double spent = 0;
    unsigned n = 0;
    for (; n < FF7_RF_WAITS && n < r->waits; n++) {
        const unsigned i = (r->waits - 1 - n) % FF7_RF_WAITS;
        if ((double)(now - r->wait[i].at) >= 5.0 * r->freq) break;
        spent += r->wait[i].ticks;
    }
    if (n == FF7_RF_WAITS || spent >= FF7_RF_BUDGET_MS * ms) { r->got = 0; return 0; }   /* a round it interrupts begins again */
    if (r->got > 0 || r->missed > 0) return 1;
    if (now < r->due || spent > (FF7_RF_BUDGET_MS - (r->round ? FF7_RF_ROOM_MS : FF7_RF_FIRST_ROOM_MS)) * ms) return 0;
    if (!r->round || (double)(now - r->due) > 0.5 * r->freq) return 1;
    const double left = r->period - fmod((double)(now - r->last.at), r->period);
    return left > ms && left < FF7_RF_NEAR_MS * ms;
}

static inline int ff7_rf_fail(ff7_rf *r, uint64_t now, double period, int why)
{
    ff7_rf_start(r, r->freq, now + (uint64_t)(5.0 * r->freq));
    if (period > 0) r->hz = r->freq / period;
    return why;
}

/* A wait from t0 to t1; signalled: a refresh ended it. CLOCK: *k is the clock (state and period; gen is ff7_refresh.c's).
 * NOT_60, APART, SILENT: no clock; it begins again in 5 s. */
static inline int ff7_rf_sample(ff7_rf *r, uint64_t t0, uint64_t t1, int signalled, ff7_rf_clock *k)
{
    const double nominal = r->freq / 60.0, ms = r->freq / 1000.0;
    r->wait[r->waits % FF7_RF_WAITS].at = t0;
    r->wait[r->waits++ % FF7_RF_WAITS].ticks = (double)(t1 - t0);
    if (!signalled) return ++r->missed < FF7_RF_MISSES ? FF7_RF_MORE : ff7_rf_fail(r, t1, 0, FF7_RF_SILENT);
    r->missed = 0;
    const double idle = r->got ? (double)(t0 - r->s[r->got - 1]) : 0;
    if (!r->got || idle > FF7_RF_GAP_MS * ms) r->got = r->on_time = 0;   /* the first of a round */
    else if (idle < 0.9 * nominal) r->on_time++;
    r->s[r->got++] = t1;
    if (r->got < FF7_RF_SAMPLES) return FF7_RF_MORE;
    r->got = 0;

    /* the round: its earliest sample, as if it were the first one */
    double shortest = 0, early = 0, late = 0;
    for (int i = 1; i < FF7_RF_SAMPLES; i++) {
        const double d = (double)(r->s[i] - r->s[i - 1]);
        if (i == 1 || d < shortest) shortest = d;
    }
    const double p = r->round ? r->period : nominal;
    for (int i = 1; i < FF7_RF_SAMPLES; i++) {
        const double d = (double)(r->s[i] - r->s[0]), off = d - round(d / p) * p;
        if (off < early) early = off;
        if (off > late) late = off;
    }
    const uint64_t at = r->s[0] - (uint64_t)(-early);
    if (!r->round) {
        if (shortest > 1.5 * nominal && !r->on_time) return FF7_RF_MORE;   /* the pump was late each time, not the display: once more */
        if (shortest > 1.5 * nominal || fabs(shortest - round(shortest / nominal) * nominal) > FF7_RF_ROUGH_MS * ms)
            return ff7_rf_fail(r, t1, shortest, FF7_RF_NOT_60);
        const ff7_rf_mark one = { at, 0 };
        r->first = r->mid = r->last = one;
        r->period = nominal;
        r->spread = late - early;
        r->round = 1;
        r->due = t1 + (uint64_t)(0.25 * r->freq);
        return FF7_RF_MORE;
    }
    const ff7_rf_mark now = { at, r->last.n + (uint64_t)llround((double)(at - r->last.at) / r->period) };
    const double period = (double)(now.at - r->first.at) / (double)(now.n - r->first.n);
    if (fabs(period / nominal - 1.0) > FF7_RF_RATE_OFF) return ff7_rf_fail(r, t1, period, FF7_RF_NOT_60);
    const double bend = (double)(r->last.at - r->first.at) - (double)(r->last.n - r->first.n) * period;
    if (fabs(bend) > FF7_RF_APART_MS * ms) return ff7_rf_fail(r, t1, period, FF7_RF_APART);
    r->last = now;
    r->period = period;
    r->hz = r->freq / period;
    r->spread = late - early;
    if ((double)(now.at - r->mid.at) >= 30.0 * r->freq) { r->first = r->mid; r->mid = now; }
    r->due = t1 + (uint64_t)((r->round == 1 ? 1.0 : 5.0) * r->freq);
    r->round++;
    k->state = FF7_RF_GOOD;
    k->at = at;
    k->period = period;
    return FF7_RF_CLOCK;
}

/* ---- the refresh a queue call falls in (bgfx's render thread) ---- */
/* The refreshes a picture is shown for at this rate: 60, 30 and 15 a second; 0: no whole number, or not looked at. */
static inline int ff7_rf_per(double rate)
{
    for (int n = 1; n <= 4; n *= 2)
        if (fabs(rate * n - 60.0) < 0.05) return n;
    return 0;
}

typedef struct { uint64_t last; uint32_t gen; int per, begun; } ff7_rf_count;
enum { FF7_RF_NO = 0, FF7_RF_OK, FF7_RF_REPEAT, FF7_RF_DOUBLE };
/* A queue call at `at`, `per` refreshes after the last one if all is well: OK; more of them: REPEAT; fewer: DOUBLE. *left: the
 * ticks to the next refresh. NO, *left not set: not counted (no clock, a pace that is no whole number of refreshes, the first
 * intervals after a change of either, a stop). */
static inline int ff7_rf_queued(ff7_rf_count *c, const ff7_rf_clock *k, int per, uint64_t at, uint64_t *left)
{
    const uint64_t last = c->last;
    c->last = at;
    if (k->state != FF7_RF_GOOD || !per) { c->per = 0; return FF7_RF_NO; }
    if (c->per != per || c->gen != k->gen) { c->per = per; c->gen = k->gen; c->begun = 0; return FF7_RF_NO; }
    if (!c->begun) { c->begun = 1; return FF7_RF_NO; }
    const int64_t n = ff7_rf_index(k, at) - ff7_rf_index(k, last);
    if (n >= FF7_RF_STOP * per) return FF7_RF_NO;
    *left = (uint64_t)(k->period - ff7_rf_since(k, at));
    return n == per ? FF7_RF_OK : n > per ? FF7_RF_REPEAT : FF7_RF_DOUBLE;
}

/* ---- what the threads share (ff7_refresh.c; atomics, no locks) ---- */
/* The pump: a round's clock; no clock any more (state: SEARCH, it looks again; FAILED, there is none to be had now). */
void ff7r_refresh_put(const ff7_rf_clock *k);
void ff7r_refresh_drop(int state);
/* Any thread. */
void ff7r_refresh_get(ff7_rf_clock *k);
/* The render thread, right after eglSwapBuffers (patches/bgfx/nx-0011's bgfx_nx_queued: installed with FF7_PERF or FF7_PACE
 * only); any thread: the last one's tick, 0 before the first. */
void ff7r_queue_stamp(void);
uint64_t ff7r_queued_at(void);
/* The game thread: the frame limiter ran, for pictures of so many refreshes each (ff7_rf_per; 0: not counted); then, at a
 * drawn frame, what the limiter said since the last one is for this frame (nothing said: 0). The render thread reads it. */
void ff7r_refresh_pace(int per);
void ff7r_refresh_frame(void);
/* The game thread: this frame is longer on purpose (a jump of FF7_PACE's lock): not counted, nor is the next drawn one, as its
 * swap may read the one's or the other's pace. */
void ff7r_refresh_leave_out(void);
int ff7r_refresh_per(void);

#ifdef __cplusplus
}
#endif
#endif
