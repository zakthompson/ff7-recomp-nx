/* ff7_refresh.h - when the display refreshes, and at which refresh each picture is seen (S1c Tasks 37 and 38). Switch 1: the "shown"
 * part of FF7_PERF's lines (ff7_shown.c), and what FF7_PACE steers by. The rules are pure (all here, times in ticks of the CPU's
 * counter); what the threads share is ff7_refresh.c's; the console's side is src/nx/nx_refresh.c. Tests: tests/nx/test_refresh.c.
 *
 * A picture is handed to the display's queue (eglSwapBuffers, "the queue call") before the GPU has drawn it. It is seen from the first
 * refresh on after both the queue call and the GPU's end. The display takes one a refresh, so one that finds another waiting comes a
 * refresh after that one at the earliest. If a refresh goes by without a new one, the old picture stays for one more: a repeat, which
 * the time between two frames does not show (16.9 ms can be one, 24 ms need not be).
 *
 * The clock: the system signals an event at each refresh. The display and the CPU's counter run evenly, so a few samples
 * are enough. A thread that is woken for one can only be late: of a round of FF7_RF_SAMPLES the earliest counts. A round begins only
 * when the budget has room for all of it (the first one only with room for the second too), so that no round is cut in two. They are
 * 0.25 s, 1 s and then 5 s apart: each step is short enough that the period known by then says how many refreshes went by.
 *
 * The GPU's end: bgfx's timer query stamps it with the GPU's own counter (patches/bgfx/nx-0012). Both counters come from the
 * console's one crystal, 614.4 and 19.2 MHz, whatever clock the GPU's cores run at: 32 to 1. So one reading of both at the same
 * moment turns a stamp into a tick. */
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

/* ---- when the GPU was done ---- */
#define FF7_RF_GPU_RATIO 32            /* the GPU's stamps to one tick */
#define FF7_RF_GPU_WIDE_MS 0.1         /* the two counters read further apart than this: refused */
#define FF7_RF_GPU_MOVED_MS 0.2        /* another reading this far off the last one: said */
#define FF7_RF_SENT_MS 0.3             /* without a reading: the GPU gets a frame this long before its queue call */
#define FF7_RF_ODD_MS 100.0            /* an end this long before the queue call is no time */

/* How stamps become ticks. NONE: not known (yet); READ: the stamp `stamp` was the tick `tick`; GUESS: there is no reading: from the
 * queue call and the GPU's time alone, about 0.5 ms exact */
enum { FF7_RF_GPU_NONE = 0, FF7_RF_GPU_READ, FF7_RF_GPU_GUESS };
typedef struct { int how; uint64_t tick, stamp; } ff7_rf_gpu;
static inline uint64_t ff7_rf_gpu_tick(const ff7_rf_gpu *g, uint64_t stamp)
{
    return g->tick + (uint64_t)((int64_t)(stamp - g->stamp) / FF7_RF_GPU_RATIO);
}

/* A picture: bgfx's frame number, its queue call, whether two were waiting in the display's queue then, what the game thread said of
 * it (ff7r_refresh_frame), and the GPU's begin and end: stamps, then (ff7_rf_times) ticks. gap: one before it is missing */
typedef struct {
    uint32_t frame;
    int two, gap;
    int per, mode, turn;
    uint64_t at, begin, end;
} ff7_rf_picture;

/* The stamps to ticks. last: the end of the picture before. 0: no times (nothing known yet, or not a time at all: before the queue call by
 * far, or in the future) */
static inline int ff7_rf_times(const ff7_rf_gpu *g, double freq, ff7_rf_picture *p, uint64_t last, uint64_t now)
{
    const double ms = freq / 1000.0;
    if (g->how == FF7_RF_GPU_NONE) return 0;
    if (g->how == FF7_RF_GPU_READ) {
        p->begin = ff7_rf_gpu_tick(g, p->begin);
        p->end = ff7_rf_gpu_tick(g, p->end);
    } else {
        const uint64_t ran = (p->end - p->begin) / FF7_RF_GPU_RATIO, sent = p->at - (uint64_t)(FF7_RF_SENT_MS * ms);
        p->begin = (int64_t)(last - sent) > 0 ? last : sent;
        p->end = p->begin + ran;
    }
    return (int64_t)(p->end - p->begin) >= 0 && (double)(int64_t)(p->end - now) < ms && (double)(int64_t)(p->at - p->end) < FF7_RF_ODD_MS * ms;
}

/* The pictures whose timer query is still out (bgfx's render thread). The results come some frames later, in order. */
#define FF7_RF_RING 8
typedef struct { ff7_rf_picture p[FF7_RF_RING]; unsigned from, to; int gap; } ff7_rf_ring;
static inline void ff7_rf_called(ff7_rf_ring *r, const ff7_rf_picture *p)
{
    if (r->to - r->from == FF7_RF_RING) { r->from++; r->gap = 1; }   /* the oldest one's result never came */
    r->p[r->to++ % FF7_RF_RING] = *p;
}
/* The result of `frame`: 1, *out is that picture with its stamps. 0: not one of them (never queued, or given up). Older ones still out
 * have lost theirs. */
static inline int ff7_rf_done(ff7_rf_ring *r, uint32_t frame, uint64_t begin, uint64_t end, ff7_rf_picture *out)
{
    while (r->from != r->to) {
        const ff7_rf_picture *p = &r->p[r->from % FF7_RF_RING];
        if ((int32_t)(p->frame - frame) > 0) return 0;
        r->from++;
        if (p->frame != frame) { r->gap = 1; continue; }
        *out = *p;
        out->gap = r->gap;
        out->begin = begin;
        out->end = end;
        r->gap = 0;
        return 1;
    }
    return 0;
}

/* ---- at which refresh a picture is seen ---- */
/* The refreshes a picture is shown for at this rate: 60, 30 and 15 a second; 0: no whole number, or not looked at. */
static inline int ff7_rf_per(double rate)
{
    for (int n = 1; n <= 4; n *= 2)
        if (fabs(rate * n - 60.0) < 0.05) return n;
    return 0;
}

typedef struct { uint64_t shown; uint32_t gen; int per, begun; } ff7_rf_count;
enum { FF7_RF_NO = 0, FF7_RF_OK, FF7_RF_REPEAT, FF7_RF_LOST };
/* The picture p (its times in ticks), meant to come up to p->per refreshes after the last one. OK: so it did; REPEAT: later, the old one
 * stayed; LOST: at the same refresh, so the old one was never seen. *shown: when that refresh was. NO: not counted (no clock, a
 * pace that is no whole number of refreshes, the first pictures after a change of either or after a missing one, a stop). */
static inline int ff7_rf_seen(ff7_rf_count *c, const ff7_rf_clock *k, const ff7_rf_picture *p, uint64_t *shown)
{
    if (k->state != FF7_RF_GOOD || !p->per) { c->per = 0; return FF7_RF_NO; }
    int64_t n = ff7_rf_index(k, (int64_t)(p->end - p->at) > 0 ? p->end : p->at) + 1, last = n;
    if (c->per != p->per || c->gen != k->gen || p->gap) {
        c->per = p->per;
        c->gen = k->gen;
        c->begun = 0;
    } else {
        last = llround((double)(int64_t)(c->shown - k->at) / k->period);
        if (n < last + p->two) n = last + p->two;
        c->begun++;
    }
    c->shown = *shown = k->at + (uint64_t)llround((double)n * k->period);
    if (c->begun < 2 || n - last >= FF7_RF_STOP * p->per) return FF7_RF_NO;
    return n - last > p->per ? FF7_RF_REPEAT : n > last ? FF7_RF_OK : FF7_RF_LOST;
}

/* ---- what the threads share (ff7_refresh.c; atomics, no locks) ---- */
/* The pump: a round's clock; no clock any more (state: SEARCH, it looks again; FAILED, there is none to be had now). */
void ff7r_refresh_put(const ff7_rf_clock *k);
void ff7r_refresh_drop(int state);
/* Any thread. */
void ff7r_refresh_get(ff7_rf_clock *k);
/* The same for the GPU's counter. */
void ff7r_gpu_clock_put(const ff7_rf_gpu *g);
void ff7r_gpu_clock_get(ff7_rf_gpu *g);
/* The render thread, right after eglSwapBuffers (patches/bgfx/nx-0011's bgfx_nx_queued, through src/nx/nx_refresh.c; installed with
 * FF7_PERF or FF7_PACE only): the frame's number, and whether two pictures wait in the display's queue now. ff7r_queued_at, any
 * thread: the last one's tick, 0 before the first. */
void ff7r_queue_stamp(uint32_t frame, int two);
uint64_t ff7r_queued_at(void);
/* The render thread: the GPU's stamps of a frame (patches/bgfx/nx-0012's bgfx_nx_gpu_done, installed likewise). */
void ff7r_gpu_done(uint32_t frame, uint64_t begin, uint64_t end);
/* The game thread: the next picture whose GPU stamps have come (1), or 0. Up to FF7_RF_READY wait; further ones are missing (gap). */
#define FF7_RF_READY 64
int ff7r_picture_take(ff7_rf_picture *p);
/* The game thread: the frame limiter ran, for pictures of so many refreshes each (ff7_rf_per; 0: not counted), in FF7_PACE's turn
 * (ff7r_pace_turn); then, at a drawn frame of the game's mode, what the limiter said since the last one is for this frame
 * (nothing said: 0). The render thread puts it on the picture. */
void ff7r_refresh_pace(int per, int turn);
void ff7r_refresh_frame(int mode);
/* The game thread: this frame is longer on purpose (a jump of FF7_PACE's lock): not counted, nor is the next drawn one, as its
 * swap may read the one's or the other's pace. */
void ff7r_refresh_leave_out(void);

#ifdef __cplusplus
}
#endif
#endif
