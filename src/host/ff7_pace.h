/* ff7_pace.h - the frame limiter keeps a fixed distance from the display's refreshes (FF7_PACE, Switch 1; S1c Tasks 37 and 38). The rule,
 * pure and header only; ff7_pace.c feeds it. Tests: tests/nx/test_pace.c.
 *
 * The limiter and the display both run at 60 Hz, but nothing ties them together: where in a refresh the GPU is done with the frames is
 * left to chance at every long stop, and stays so until the next one. If that is right before a refresh, a frame a
 * little slower than the others misses it, and the picture before stays for one more.
 *
 * The lock moves the limiter's deadlines (its grid) until the GPU is done FF7_PACE_LOCK_MS after a refresh: 10.7 ms of room for a
 * longer frame, 6 for a shorter one. It steers by the queue call (eglSwapBuffers), whose wanted place is that minus the average time from it to
 * the GPU's end (ff7_pace_led), so it moves with the scene. By FF7_PACE_STEP_MS a frame at most: 0.3% of the speed for 3 s at most,
 * then none. After a long stop, when the picture stood still anyway, once by all of it: always later, so that no frame looks late to the
 * limiter's bank, the clock rules or the load drain: they see a longer pause.
 * Only while the limiter banks (normal speed, no movie, catch-up on), at 60, 30 or 15 FPS, with a clock for the refreshes and with the
 * GPU's times.
 *
 * The queue call follows the limiter by the game's work and the render thread's (`lag`, modulo a refresh: about 13 ms on the map).
 * When the display's queue is full it does not: then the display lets the render thread go, and moving earlier only fills the queue.
 * That shows: the lag grows by what the deadline moves back. When it did so over FF7_PACE_TRY_MS twice in a row, the lock goes the
 * other way, which empties the queue; if three refreshes of that do not either, it stops until something new happens. */
#ifndef FF7_PACE_H
#define FF7_PACE_H
#include "ff7_refresh.h"

#define FF7_PACE_LOCK_MS 6.0           /* the lock: the GPU done this long after a refresh */
#define FF7_PACE_EDGE_MS 0.0           /* "edge" (FF7_PACE=alt's other turn): right at one, on purpose */
#define FF7_PACE_LEADS 8               /* GPU times before anything is moved; so many are averaged plainly, then */
#define FF7_PACE_LEAD_PART 60          /* ... each new one is this part of it */
#define FF7_PACE_LEAD_MAX_MS 33.0      /* a longer one is a load's: not counted */
#define FF7_PACE_STEP_MS 0.05          /* a frame's largest move */
#define FF7_PACE_NEAR_MS 1.0           /* arrived */
#define FF7_PACE_TRY_MS 3.0            /* moved by this much: at least a quarter of it must show at the queue call */

typedef struct {
    double lag;                        /* the queue call after the limiter's deadline, within a refresh, ticks (an average) */
    int lags;                          /* queue calls in it, up to 8 */
    int on_time;                       /* frames in a row the limiter had time to wait for, none of them moved by a jump */
    uint64_t queued, grid;             /* the last frame's */
    int jump;                          /* the picture stood still: the next move may be all of it */
    double moved, slid;                /* since the last look: the deadline's moves, and the lag's */
    int vain;                          /* looks in a row at which the queue call had not followed */
    double on;                         /* moved later in vain */
    int later, stuck;                  /* earlier did not help: go the other way; neither did that */
} ff7_pace;

/* At the limiter's entry. */
typedef struct {
    double freq;                       /* ticks a second */
    int per;                           /* refreshes a picture is shown for (ff7_rf_per); 0: not one to lock */
    int bank;                          /* the limiter banks */
    double want;                       /* the queue call's place after a refresh, ticks (ff7_pace_want); below 0: not known yet */
    uint64_t grid;                     /* its last deadline: the end of its last wait, less what it owes */
    double owed;                       /* ... which is this, ticks */
    uint64_t queued;                   /* the last queue call; 0: none yet */
} ff7_pace_frame;

/* The time from the queue call to the GPU's end, ticks: an average. 0: this one is not counted. */
typedef struct { double avg; int n; } ff7_pace_lead;
static inline int ff7_pace_led(ff7_pace_lead *l, double lead, double freq)
{
    if (fabs(lead) > FF7_PACE_LEAD_MAX_MS * freq / 1000.0) return 0;
    l->avg += (lead - l->avg) / (l->n < FF7_PACE_LEADS ? l->n + 1 : FF7_PACE_LEAD_PART);
    if (l->n < FF7_PACE_LEADS) l->n++;
    return 1;
}
/* The queue call's place for the GPU to be done `end` after a refresh; p: a refresh. */
static inline double ff7_pace_want(const ff7_pace_lead *l, double end, double p)
{
    if (l->n < FF7_PACE_LEADS || !(p > 0)) return -1;
    const double d = end - l->avg;
    return d - floor(d / p) * p;
}

/* d as the nearest way round a refresh: -p/2 to p/2 */
static inline double ff7_pace_round(double d, double p) { return d - floor(d / p + 0.5) * p; }

/* The other turn began, or the clock is another one: what was moved so far says nothing; the next move may be a jump (after a turn). */
static inline void ff7_pace_again(ff7_pace *s)
{
    s->jump = 1;
    s->moved = s->slid = s->on = 0;
    s->vain = s->later = s->stuck = 0;
}

/* The ticks to move the coming deadline by: 0; up to a step either way; or a jump, later by less than a refresh. */
static inline double ff7_pace_next(ff7_pace *s, const ff7_rf_clock *k, const ff7_pace_frame *f)
{
    const double ms = f->freq / 1000.0, nominal = f->freq / 60.0, p = k->period;
    const int stopped = !s->grid || (double)(f->grid - s->grid) >= FF7_RF_STOP * (f->per ? f->per : 1) * nominal;
    s->grid = f->grid;
    if (stopped) ff7_pace_again(s);
    if (!f->bank || !f->per || k->state != FF7_RF_GOOD || fabs(p / nominal - 1.0) > FF7_RF_RATE_OFF) { s->on_time = 0; return 0; }
    if (f->owed > 0.5 * ms) { s->on_time = 0; s->queued = f->queued; return 0; }   /* it catches up: the grid stays */
    s->on_time++;
    if (f->queued != s->queued && s->on_time > 3) {   /* a queue call of a frame that was on time, after the last jump */
        const double d = ff7_pace_round((double)(int64_t)(f->queued - f->grid) - s->lag, p);
        const double by = s->lags < 8 ? d / (s->lags + 1) : (d > 2 * ms ? 2 * ms : d < -2 * ms ? -2 * ms : d) / 16.0;
        if (s->lags < 8) s->lags++;
        s->lag += by;                  /* one slow frame moves it little */
        s->slid += by;
    }
    s->queued = f->queued;
    if (s->lags < 8 || f->want < 0) return 0;

    const double off = ff7_pace_round((double)(int64_t)(f->grid - k->at) + s->lag - f->want, p);
    if (s->jump) {
        s->jump = 0;
        if (fabs(off) > 0.5 * ms) {
            s->on_time = 0;
            return off < 0 ? -off : p - off;
        }
    }
    if (s->stuck) return 0;
    if (fabs(s->moved) >= FF7_PACE_TRY_MS * ms) {
        const int followed = fabs(s->moved + s->slid) >= fabs(s->moved) / 4;
        s->vain = followed ? 0 : s->vain + 1;
        s->on = followed ? 0 : s->on + (s->moved > 0 ? s->moved : 0);
        if (s->vain >= 2 && s->moved < 0) s->later = 1;
        if (s->on > 3 * p) s->stuck = 1;
        s->moved = s->slid = 0;
    }
    if (!s->vain && fabs(off) <= FF7_PACE_NEAR_MS * ms) s->later = 0;
    const double step = FF7_PACE_STEP_MS * ms;
    const double move = s->later || off < -4 * step ? step : off > 4 * step ? -step : -off / 4;
    s->moved += move;
    return move;
}

/* ---- ff7_pace.c: the game thread's side ---- */
#ifdef __cplusplus
extern "C" {
#endif
/* FF7_PACE (ff7_knob.h: 0, 1, alt), before the game thread starts (src/nx/nx_refresh.c, Switch 1; nowhere else: 0). lines: ff7.log
 * gets so many of each kind in the run, held and not held. */
#define FF7_PACE_DEFAULT FF7_KNOB_ON   /* Switch 1's (Q-S1c-21, 2026-12-23) */
#define FF7_PACE_LINES 60              /* a test build's run (FF7_PERF=1, or alt) */
#define FF7_PACE_LINES_PLAY 10         /* a player's */
void ff7r_pace_set(int knob, int lines);
int ff7r_pace_on(void);
/* The limiter, before its wait: the seconds to move this frame's deadline by (0 with the knob at 0). per: the refreshes its
 * pictures are shown for (ff7_rf_per; 0: not one to lock); bank: it banks lost time. */
double ff7r_pace_shift(int per, int bank);
/* The limiter, after its wait: when that ended (ff7r_perf_ticks) and the seconds it still owes. */
void ff7r_pace_waited(uint64_t end, double owed);
/* The game thread: there is nothing to hold now, and why. One line for each reason in a run, none with the knob at 0. */
enum { FF7_PACE_OFF_CATCHUP = 0, FF7_PACE_OFF_MOVIE, FF7_PACE_OFF_SPEED, FF7_PACE_OFF_RATE, FF7_PACE_OFF_ORIGINAL, FF7_PACE_OFF_N };
void ff7r_pace_off(int why);
/* The game thread, for each picture whose GPU times have come (ff7_shown.c): from its queue call to the GPU's end, ticks. */
void ff7r_pace_led(double lead);
/* 0 in the first second of a turn (FF7_PACE=alt): the count of what is seen leaves it out. */
int ff7r_pace_counts(void);
/* The turn, for ff7r_refresh_pace: a number of its own for each; and its name ("LOCK", "EDGE"; NULL with the knob at 0). */
int ff7r_pace_turn(void);
const char *ff7r_pace_turn_name(int turn);
/* FF7_PACE=alt, for the screen: whose turn it is; "NOT HELD" while the GPU's end is mostly over 3 ms from its place; "OFF" when no
 * frame could be moved for 3 s; else NULL. */
const char *ff7r_pace_label(void);
/* A line of ff7.log that ff7_pace.c and ff7_shown.c have a budget for: *left counts down, the last one says so, then none. */
void ff7r_pace_say(int *left, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
#ifdef __cplusplus
}
#endif
#endif
