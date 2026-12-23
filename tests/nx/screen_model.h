/* screen_model.h - a model of the way from the frame limiter to Switch 1's screen, in the console's ticks (S1c Task 38;
 * the working note "analysis-gpu-end", not in this repository): limiter, the game's work, the render thread's submit, three buffers, the queue
 * call, the GPU, the compositor, the refresh. For tests/nx/test_pace.c and test_pace_scenes.c.
 *
 * The compositor, as it fits the logs of the sessions the tester judged: `latch` ms after each refresh it takes the oldest picture of
 * the queue, one a refresh. That picture is shown at the first refresh after it at which its GPU work is done; if two are done by
 * then, the older one is never seen. */
#ifndef SCREEN_MODEL_H
#define SCREEN_MODEL_H
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define SM_FREQ 19200000.0
#define SM_MS(n) ((n) * SM_FREQ / 1000.0)
static double sm_t = SM_FREQ / 60.0;    /* a refresh: another one for a TV at 59.94 Hz */
#define SM_T sm_t
#define SM_FRAMES (60 * 600)

/* numbers that are the same everywhere */
typedef struct { uint64_t s; } sm_rnd;
static double sm_unit(sm_rnd *r)
{
    r->s = r->s * 6364136223846793005ull + 1442695040888963407ull;
    return (double)(r->s >> 11) / 9007199254740992.0;
}
static double sm_gauss(sm_rnd *r) { double s = 0; for (int i = 0; i < 12; i++) s += sm_unit(r); return s - 6.0; }

/* A stretch of frames with this GPU time: its average and its longest frame, ms (a log window's two numbers). The time swings slowly (the
 * camera turns) with some noise; a longest frame over 16.5 ms comes in a run of 16 long ones every 5 s, as `gpu late` 7 to 21 says. */
typedef struct { double avg, most, phase, noise; int run; } sm_load;
static void sm_load_start(sm_load *l, double avg, double most, sm_rnd *r)
{
    const sm_load n = { avg, most, sm_unit(r), 0, 60 + (int)(sm_unit(r) * 180) };
    *l = n;
}
static double sm_load_next(sm_load *l, int frame, sm_rnd *r)
{
    l->noise = 0.8 * l->noise + 0.25 * sm_gauss(r);
    const double swing = fmin(2.6, fmax(0, 15.0 - l->avg));
    double d = l->avg + swing * 0.8 * sin(2 * M_PI * (frame / 360.0 + l->phase)) + l->noise;
    const int j = ((frame - l->run) % 300 + 300) % 300;
    if (l->most > 16.5 && j < 16) d = fmax(d, l->most - 0.2 * abs(j - 8) - 0.4 * sm_unit(r));
    return fmax(0.3, fmin(l->most, d));
}

/* the display's queue and the compositor; pictures by their frame number */
typedef struct {
    double latch;                       /* ticks after a refresh */
    int stall;                          /* refreshes at the start at which nothing is taken or shown: pictures pile up */
    int64_t refresh, latched;           /* the next one of each to come; refresh m is at m * SM_T */
    int queued[4], nqueued, taken[4], ntaken, on;
    double done[SM_FRAMES];             /* per frame: the GPU's end */
    int64_t shown[SM_FRAMES];           /* per frame: the refresh it was first shown at, 0 never */
} sm_display;

static void sm_run(sm_display *d, double to)
{
    for (;;) {
        const double at = (double)d->refresh * SM_T, latch = (double)d->latched * SM_T + d->latch;
        if (fmin(at, latch) > to) return;
        if (at <= latch) {
            while (d->refresh >= d->stall && d->ntaken && d->done[d->taken[0]] <= at) {   /* the last of them stays */
                if (d->on >= 0 && d->shown[d->on] == d->refresh) d->shown[d->on] = 0;
                d->on = d->taken[0];
                d->shown[d->on] = d->refresh;
                memmove(d->taken, d->taken + 1, sizeof d->taken - sizeof d->taken[0]);
                d->ntaken--;
            }
            d->refresh++;
        } else {
            if (d->latched >= d->stall && d->nqueued) {
                d->taken[d->ntaken++] = d->queued[0];
                memmove(d->queued, d->queued + 1, sizeof d->queued - sizeof d->queued[0]);
                d->nqueued--;
            }
            d->latched++;
        }
    }
}

typedef struct { double at, begin, end, start; int two, skipped; } sm_frame;   /* queue call; GPU; the limiter's wait ended; two waiting then; not drawn */
typedef struct {
    sm_rnd r;
    sm_display d;
    sm_frame f[SM_FRAMES];
    int n;
    double game, rt, gpu;               /* when each is free again */
    double work, submit;                /* averages, ms */
    int spikes;                         /* the work of a frame every 5 s is 3 to 9 ms longer */
    double hitch;                       /* the next frame's submit is so much longer, ms */
    double spread, far;                 /* the calls of a full queue: this late at the most, ms, all alike; this share of them up to 0.5 ms more */
} screen_model;

static void sm_start(screen_model *m, double latch_ms, int stall, unsigned seed)
{
    memset(m, 0, sizeof *m);
    m->r.s = seed * 1000003ull + 17;
    for (int i = 0; i < 4; i++) sm_unit(&m->r);
    m->d.latch = SM_MS(latch_ms);
    m->d.stall = stall;
    m->d.on = -1;
    m->work = 7.5;
    m->submit = 5.0;
    m->spikes = 1;
}

/* The frame whose wait in the limiter ended at `start`; gpu_ms: its GPU time. m->game is then when the next one enters the limiter. */
static const sm_frame *sm_next(screen_model *m, double start, double gpu_ms)
{
    const int k = m->n++;
    double work = m->work + 0.15 * sm_gauss(&m->r) + 0.5 * sin(k / 60.0);
    if (m->spikes && sm_unit(&m->r) < 1 / 300.0) work += 3 + 6 * sm_unit(&m->r);
    m->game = fmax(start + SM_MS(work), m->rt);          /* bgfx::frame waits for the render thread */
    double t = m->game + SM_MS(m->submit + m->hitch + 0.2 * sm_gauss(&m->r) - 0.3);
    m->hitch = 0;
    const double free_at = t;
    sm_run(&m->d, t);
    while (m->d.nqueued + m->d.ntaken + (m->d.on >= 0) >= 3) {   /* no buffer is free before a refresh */
        t = fmax(t, (double)m->d.refresh * SM_T) + SM_MS(0.05);
        sm_run(&m->d, t);
    }
    if (t > free_at && m->spread > 0) t += SM_MS(m->spread) * sm_unit(&m->r) + (sm_unit(&m->r) < m->far ? SM_MS(0.5) * sm_unit(&m->r) : 0);
    sm_frame *f = &m->f[k];
    f->start = start;
    f->at = m->rt = t + SM_MS(0.3);
    f->begin = fmax(t, m->gpu);                          /* sent just before the queue call, and after the frame before */
    f->end = m->gpu = f->begin + SM_MS(gpu_ms);
    sm_run(&m->d, f->at);
    m->d.done[k] = f->end;
    m->d.queued[m->d.nqueued++] = k;
    f->two = m->d.nqueued > 1;
    return f;
}

/* A frame that is not drawn (the catch-up): 1.5 ms of the game's work, nothing for the render thread. */
__attribute__((unused)) static void sm_skip(screen_model *m, double start)
{
    m->f[m->n].start = start;
    m->f[m->n++].skipped = 1;
    m->game = start + SM_MS(1.5);
}

/* the extra refreshes a picture stayed, of the frames from..to (per: the refreshes one is meant to stay) */
__attribute__((unused)) static int sm_repeats(const screen_model *m, int from, int to, int per)
{
    int64_t last = 0;
    int n = 0;
    for (int k = from; k < to; k++) {
        if (!m->d.shown[k]) continue;
        if (last && m->d.shown[k] - last > per) n += (int)(m->d.shown[k] - last - per);
        last = m->d.shown[k];
    }
    return n;
}
#endif
