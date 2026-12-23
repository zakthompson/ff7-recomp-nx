/* ff7_pace.h - the frame limiter keeps a fixed distance from the display's refreshes (FF7_PACE, Switch 1; S1c Tasks 37 and 38). The rule,
 * pure and header only; ff7_pace.c feeds it. Tests: tests/nx/test_pace.c.
 *
 * The limiter and the display both run at 60 Hz, but nothing ties them together: where in a refresh the GPU is done with the frames is
 * left to chance at every long stop, and stays so until the next one. If that is right before a refresh, a frame a
 * little slower than the others misses it, and the picture before stays for one more.
 *
 * The lock moves the limiter's deadlines (its grid) until the GPU is done FF7_PACE_LOCK_MS after a refresh: 10.7 ms of room for a
 * longer frame, 6 for a shorter one. It steers by the queue call (eglSwapBuffers), whose wanted place is that minus the average time from it to
 * the GPU's end (ff7_pace_led), so it moves with the scene. By FF7_PACE_STEP_MS a refresh at most: 0.3% of the speed for 3 s at most,
 * then none. Right after a long stop, while the picture stands still anyway, once by all of it; later on, when the place is found only then,
 * only if it is over FF7_PACE_FAR_MS off, as the way there would show more than the one longer frame. Always later, so that no frame looks
 * late to the limiter's bank, the clock rules or the load drain: they see a longer pause.
 * Only while the limiter banks (normal speed, no movie, catch-up on), at 60, 30 or 15 FPS, with a clock for the refreshes, with the
 * GPU's times, and while the GPU needs no longer for a picture than it is shown.
 *
 * A picture in reserve. The queue call follows the limiter by the game's work and the render thread's (`lag`, modulo a refresh: about
 * 13 ms on the map). When the display's queue is full it does not: a buffer is free only when the display takes a picture, so the call comes
 * right after a refresh, about 0.5 ms, frame after frame. Then a picture waits in reserve, and a late one is not seen at all: better than
 * any place in the refresh, and the lock leaves it alone. (Once it emptied the queue; the way out of it carried the GPU's end through a
 * refresh, with repeats.) It shows in two ways: the calls stand still in that place, looked at before a jump; or the lag grows by what the deadline
 * was moved by, over FF7_PACE_TRY_MS twice in a row. The display's own flag for two waiting pictures says 0 all the while. It is over when the
 * calls come from elsewhere for half a second, or no longer stand still (the lock may want them in that very place).
 * But the calls of a full queue may scatter too: then it is found again in the same place, by moving the deadline earlier in vain once more. All
 * that was moved since is given back, or every few seconds would take the picture 6 ms further from the player's hand. Of the first time's
 * moves half stay: that much more room keeps the reserve through a hitch. (Moves later stay too: they cost no delay, and giving them back
 * left more frames undrawn in the model.)
 * Only at 60 pictures a second: the display takes two or four refreshes' worth of time for each one at 30 and 15, and its queue runs empty.
 *
 * A display that is slower than the limiter (a TV at 59.94 Hz) fills the queue after each hitch: the limiter owes a part of a period and can
 * never make up for it. When it has owed that long, the grid goes later by steps until it owes nothing. */
#ifndef FF7_PACE_H
#define FF7_PACE_H
#include "ff7_refresh.h"

#define FF7_PACE_LOCK_MS 6.0           /* the lock: the GPU done this long after a refresh */
#define FF7_PACE_EDGE_MS 0.0           /* "edge" (FF7_PACE=alt's other turn): right at one, on purpose */
#define FF7_PACE_LEADS 8               /* GPU times before anything is moved; so many are averaged plainly, then */
#define FF7_PACE_LEAD_PART 60          /* ... each new one is this part of it */
#define FF7_PACE_LEAD_MAX_MS 33.0      /* a longer one is a load's: not counted */
#define FF7_PACE_STEP_MS 0.05          /* a frame's largest move, for each refresh its picture is shown */
#define FF7_PACE_TRY_MS 3.0            /* moved by this much: at least a quarter of it must show at the queue call */
#define FF7_PACE_FRESH 4               /* frames after a stop (or a turn) in which a jump is no matter */
#define FF7_PACE_FAR_MS 5.0            /* after them: only when the place is this far off */
#define FF7_PACE_FULL_MS 1.0           /* the queue is full: its calls come this shortly after a refresh, */
#define FF7_PACE_STILL_MS 0.2          /* ... within this of each other, */
#define FF7_PACE_STILL 16              /* ... so many in a row; */
#define FF7_PACE_LEFT_MS 1.0           /* ... and it is not any more when they come this far off, */
#define FF7_PACE_LEFT 30               /* ... so many in a row, */
#define FF7_PACE_LOOSE 180             /* ... or have not stood still for so many frames */
#define FF7_PACE_BACK 0.5              /* of the first moves in vain, given back; */
#define FF7_PACE_BACK_MS 9.0           /* ... never more than this: a look that found it again moved 6 ms, or up to 9 */
#define FF7_PACE_SLOW 1.0003           /* a display slower than the limiter by more than a clock's error */
#define FF7_PACE_OWES 60               /* it has owed for so many frames in a row */

typedef struct {
    double lag;                        /* the queue call after the limiter's deadline, within a refresh, ticks (an average) */
    int lags;                          /* queue calls in it, up to 8 */
    int on_time;                       /* frames in a row the limiter had time to wait for, none of them moved by a jump */
    uint64_t queued, grid;             /* the last frame's */
    int jump;                          /* the picture stood still: the next move may be all of it */
    int fresh;                         /* frames since then */
    double moved, slid;                /* since the last look: the deadline's moves, and the lag's */
    int vain;                          /* looks in a row at which the queue call had not followed */
    int still;                         /* queue calls in a row in one place after a refresh, */
    double still_at;                   /* ... which is this, ticks */
    int full;                          /* the display's queue is full: nothing is moved but what is given back */
    double full_at;                    /* the place of its calls */
    int left, loose;                   /* frames in a row whose call came from elsewhere; since the calls last stood still */
    int found;                         /* there was a reserve, and it ended only because the calls did not stand still */
    double gone, back;                 /* moved since then, or in vain; still to be given back */
    int owes;                          /* frames in a row at which the limiter owed something */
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
/* The queue call's place for the GPU to be done `end` after a refresh; p: a refresh; per: a picture is shown for so many. -1: there is none:
 * not known, or the GPU needs longer than that for a picture, and its end follows from the one before, not from the queue call. */
static inline double ff7_pace_want(const ff7_pace_lead *l, double end, double p, int per)
{
    if (l->n < FF7_PACE_LEADS || !(p > 0) || l->avg > (per ? per : 1) * p) return -1;
    const double d = end - l->avg;
    return d - floor(d / p) * p;
}

/* d as the nearest way round a refresh: -p/2 to p/2 */
static inline double ff7_pace_round(double d, double p) { return d - floor(d / p + 0.5) * p; }

/* The other turn began, or the clock is another one: what was moved so far says nothing; the next move may be a jump (after a turn). */
static inline void ff7_pace_again(ff7_pace *s)
{
    s->jump = 1;
    s->fresh = 0;
    s->moved = s->slid = s->gone = s->back = 0;
    s->vain = s->full = s->found = s->still = 0;
}

/* `calls` queue calls in a row right after a refresh, all in one place: the sign of a full queue. ms: ticks */
static inline int ff7_pace_looks_full(const ff7_pace *s, int calls, double ms)
{
    return s->still >= calls && s->still_at > -0.1 * ms && s->still_at < FF7_PACE_FULL_MS * ms;
}

/* The queue is full, its calls come at `at` after a refresh: nothing is moved until they do not, but for what was moved to find it out.
 * again: it is the reserve that was there before. */
static inline double ff7_pace_reserve(ff7_pace *s, double at, int again, double ms)
{
    s->full = s->found = 1;
    s->full_at = at;
    s->left = s->loose = s->vain = 0;
    s->back = s->gone < 0 ? fmin(-s->gone * (again ? 1 : FF7_PACE_BACK), FF7_PACE_BACK_MS * ms) : 0;
    s->moved = s->slid = s->gone = 0;
    return 0;
}

/* The ticks to move the coming deadline by: 0; up to a step either way; or a jump, later by less than a refresh. */
static inline double ff7_pace_next(ff7_pace *s, const ff7_rf_clock *k, const ff7_pace_frame *f)
{
    const double ms = f->freq / 1000.0, nominal = f->freq / 60.0, p = k->period;
    const int stopped = !s->grid || (double)(f->grid - s->grid) >= FF7_RF_STOP * (f->per ? f->per : 1) * nominal;
    s->grid = f->grid;
    if (stopped) ff7_pace_again(s);
    s->fresh++;
    if (!f->bank || !f->per || k->state != FF7_RF_GOOD || fabs(p / nominal - 1.0) > FF7_RF_RATE_OFF) { s->on_time = 0; return 0; }
    const double step = FF7_PACE_STEP_MS * ms * f->per;
    s->owes = f->owed > 0.5 * ms ? s->owes + 1 : 0;
    if (s->owes) {                     /* it catches up: the grid stays */
        s->on_time = 0;
        s->queued = f->queued;
        return p > FF7_PACE_SLOW * nominal && s->owes > FF7_PACE_OWES && f->owed < p ? step : 0;
    }
    s->on_time++;
    const double place = ff7_pace_round((double)(int64_t)(f->queued - k->at), p);   /* of the last queue call, after a refresh */
    if (f->queued != s->queued) {
        if (!s->still || fabs(ff7_pace_round(place - s->still_at, p)) > FF7_PACE_STILL_MS * ms) { s->still = 0; s->still_at = place; }
        s->still++;
    }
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
        if (f->per == 1 && ff7_pace_looks_full(s, 4, ms)) {
            if (!ff7_pace_looks_full(s, FF7_PACE_STILL, ms)) return 0;   /* it looks full: sure in a moment */
            s->jump = 0;
            return ff7_pace_reserve(s, s->still_at, 0, ms);
        }
        s->jump = 0;
        if (fabs(off) > (s->fresh <= FF7_PACE_FRESH ? 0.5 : FF7_PACE_FAR_MS) * ms) {
            s->on_time = 0;
            return off < 0 ? -off : p - off;
        }
    }
    if (s->full) {
        s->left = fabs(ff7_pace_round(place - s->full_at, p)) > FF7_PACE_LEFT_MS * ms ? s->left + 1 : 0;
        s->loose = s->still >= FF7_PACE_STILL ? 0 : s->loose + 1;
        if (f->per == 1 && s->left < FF7_PACE_LEFT && (s->loose < FF7_PACE_LOOSE || s->back > 0)) {
            const double back = s->left ? 0 : fmin(step, s->back);
            s->back -= back;
            return back;
        }
        s->found = f->per == 1 && s->left < FF7_PACE_LEFT;
        s->full = 0;
        s->moved = s->slid = s->back = 0;   /* what was given back is in the lag: no sign that the calls follow */
    }
    if (fabs(s->moved) >= FF7_PACE_TRY_MS * ms) {
        s->vain = fabs(s->moved + s->slid) >= fabs(s->moved) / 4 ? 0 : s->vain + 1;
        s->gone = s->vain || s->found ? s->gone + s->moved : 0;
        s->moved = s->slid = 0;
        if (f->per == 1 && s->vain >= 2)
            return ff7_pace_reserve(s, place, s->found && fabs(ff7_pace_round(place - s->full_at, p)) <= FF7_PACE_LEFT_MS * ms, ms);
    }
    const double move = off < -4 * step ? step : off > 4 * step ? -step : -off / 4;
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
/* FF7_PERF=1, the game thread, for the lines that say how long a picture takes to the screen: the frame the limiter let go last is bgfx's frame
 * number `frame` (ff7_perf.c); the counted picture p is seen at the refresh `shown` (ff7_shown.c). */
void ff7r_pace_sent(uint32_t frame);
void ff7r_pace_seen(const ff7_rf_clock *k, const ff7_rf_picture *p, uint64_t shown);
/* 0 in the first second of a turn (FF7_PACE=alt): the count of what is seen leaves it out. */
int ff7r_pace_counts(void);
/* The turn, for ff7r_refresh_pace: a number of its own for each; and its name ("LOCK", "EDGE"; NULL with the knob at 0). */
int ff7r_pace_turn(void);
const char *ff7r_pace_turn_name(int turn);
/* FF7_PACE=alt, for the screen: whose turn it is; "RESERVE" while the display's queue is full and the
 * lock leaves it so; "NOT HELD" while the GPU's end is mostly over 3 ms from its place; "OFF" when no
 * frame could be moved for 3 s; else NULL. */
const char *ff7r_pace_label(void);
/* A line of ff7.log that ff7_pace.c and ff7_shown.c have a budget for: *left counts down, the last one says so, then none. */
void ff7r_pace_say(int *left, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
#ifdef __cplusplus
}
#endif
#endif
