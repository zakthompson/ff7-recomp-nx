/* FF7_PACE=1 against 0 in play as the second review of Task 38 made it up (S1c, fix P): the whole of src/host/ff7_pace.c and ff7_shown.c in
 * the model of the way to the screen (screen_model.h), with loads, hitches, skipped frames, a GPU time that wanders, and with the display's
 * queue full from the start. In no scene may the lock repeat more pictures than chance does without it, but for one (below). */
#include "ff7_knob.h"
#include "ff7_pace.h"
#include "ff7_perf.h"
#include "ff7_shown.h"
#include "screen_model.h"
#include "../../src/nx/nx_perf.h"
#include <stdio.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

int g_ff7_perf_on;                      /* a player's run */
static uint64_t g_ns;
uint64_t ff7r_perf_ticks(void) { return g_ns; }
void ff7r_perf_pace(int turn) { (void)turn; }
void ff7r_perf_shown(int mode, const nx_perf_picture *p) { (void)mode; (void)p; }
unsigned ff7r_perf_windows(void) { return 0; }

#define T60 (SM_FREQ / 60.0)
#define NS (1e9 / SM_FREQ)
#define STAMP0 (1ull << 41)
static uint64_t stamp_of(double ticks) { return STAMP0 + (uint64_t)(int64_t)(ticks * NS) * 32; }

/* lo, hi: the GPU's average wanders between them, a new aim about every `swing` s; over: the longest frame is so much above hi, ms; load: a
 * long stop about every so many s; hitch: a slow frame, of the game or of the render thread, likewise; piled: refreshes at the start in
 * which the display takes nothing, which leaves its queue full. limit: repeats a minute the lock may have; hz of the display; spread, far: how the calls of a
 * full queue scatter (screen_model.h); per: refreshes a picture is shown for */
typedef struct { const char *name; double lo, hi, over, swing, load, hitch; int piled; double limit, hz, spread, far; int per; } scene;
typedef struct { double repeats, undrawn, delay; } result;   /* a minute; from the limiter to the screen, ms */
#define MINUTES 10

/* FFNx's limiter while it banks (test_pace.c has the same) */
static double limit(double *last, double *owed, double now, double period, double shift)
{
    const double due = *last + period + shift, t = now > due ? now : due, late = t - due;
    *owed = late < 8 * period ? fmin(late, 3 * period) : 0;
    *last = t - *owed;
    return t;
}

static result play(const scene *c, int knob, double latch, unsigned seed)
{
    static screen_model m;
    sm_rnd e = { seed * 77777ull + 5 };
    for (int i = 0; i < 4; i++) sm_unit(&e);
    sm_t = SM_FREQ / c->hz;
    ff7r_refresh_put(&(ff7_rf_clock){ FF7_RF_GOOD, 0, 0, sm_t * NS });
    ff7r_gpu_clock_put(&(ff7_rf_gpu){ FF7_RF_GPU_READ, 0, STAMP0 });
    ff7r_pace_set(knob, FF7_PACE_LINES_PLAY);
    const int per = c->per ? c->per : 1;
    sm_start(&m, latch, c->piled, seed);
    m.spread = c->spread;
    m.far = c->far;
    m.work = 5.5 + 3 * sm_unit(&e);
    m.submit = 3.5 + 3.5 * sm_unit(&e);
    sm_load load;
    sm_load_start(&load, (c->lo + c->hi) / 2, c->hi + c->over, &m.r);
    double avg = c->lo + (c->hi - c->lo) * sm_unit(&e), aim = avg, last = SM_MS(16.6667 * sm_unit(&e)), owed = 0;
    int queued = 0, done = 0, behind = 0, skipped = 0, undrawn = 0;
    const int n = MINUTES * 3600 / per;
    for (int i = 0; i < n; i++) {
        double u[6];
        for (int j = 0; j < 6; j++) u[j] = sm_unit(&e);
        if (u[0] < 1 / (60 * c->swing)) aim = c->lo + (c->hi - c->lo) * u[1];
        load.avg = avg += (aim - avg) * 0.05;
        if (c->load > 0 && u[2] < 1 / (60 * c->load)) m.game += SM_MS(200 + 1500 * u[3]);
        else if (c->hitch > 0 && u[2] > 1 - 1 / (60 * c->hitch)) {
            if (u[3] < 0.5) m.game += SM_MS(10 + 40 * u[4]);
            else m.hitch = 5 + 25 * u[4];
        }
        for (; queued < i; queued++) {  /* the render thread up to now, as in test_pace.c */
            const sm_frame *q = &m.f[queued];
            if (q->skipped) continue;
            if (q->at > m.game) break;
            g_ns = (uint64_t)((q->at - SM_MS(0.3)) * NS);
            for (; done < queued; done++) {
                if (m.f[done].skipped) continue;
                if (m.f[done].end > q->at - SM_MS(0.3)) break;
                ff7r_gpu_done((uint32_t)done, stamp_of(m.f[done].begin), stamp_of(m.f[done].end));
            }
            g_ns = (uint64_t)(q->at * NS);
            ff7r_queue_stamp((uint32_t)queued, q->two);
        }
        g_ns = (uint64_t)(m.game * NS);
        if (knob) ff7r_shown_pictures();
        const double t = limit(&last, &owed, m.game, per * T60, ff7r_pace_shift(per, 1) * SM_FREQ);
        ff7r_pace_waited((uint64_t)(t * NS), owed / SM_FREQ);
        behind = owed > per * T60 ? behind + 1 : 0;       /* boosters.cpp: which frames are not drawn */
        skipped = behind >= 2 && skipped < 3 ? skipped + 1 : 0;
        const double gpu = sm_load_next(&load, i, &m.r);
        if (skipped) { sm_skip(&m, t); undrawn++; }
        else sm_next(&m, t, gpu);
        ff7r_refresh_frame(2);
    }
    sm_run(&m.d, m.gpu + 5 * sm_t);
    result r = { 0, (double)undrawn / MINUTES, 0 };
    int64_t was = 0;
    int seen = 0;
    for (int k = 0; k < n - 5; k++) {
        if (!m.d.shown[k]) continue;
        const int64_t more = was ? m.d.shown[k] - was - per : 0;
        was = m.d.shown[k];
        r.delay += ((double)was * sm_t - m.f[k].start) / SM_MS(1);
        seen++;
        if (more > 0 && more < 8) r.repeats += (double)more / MINUTES;   /* a load is a stop, no repeat */
    }
    r.delay /= seen;
    return r;
}

/* ff7_pace.c keeps its state for the run: each run is a process of its own */
enum { LATCHES = 3, SEEDS = 24, RUNS = LATCHES * SEEDS, AT_ONCE = 4 };
static result *g_runs[2];               /* of the last average(), by the knob */
static result average(const scene *c, int knob)
{
    result *out = g_runs[knob];
    if (!out) out = g_runs[knob] = mmap(NULL, RUNS * sizeof *out, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANON, -1, 0);
    fflush(stdout);
    int running = 0, st, bad = 0;
    for (int i = 0; i < RUNS; i++) {
        if (running == AT_ONCE) { wait(&st); running--; bad |= st; }
        const pid_t pid = fork();
        if (!pid) {
            if (!freopen("/dev/null", "w", stderr)) _exit(1);
            out[i] = play(c, knob, 10 + 2 * (i % LATCHES), 1 + (unsigned)(i / LATCHES));
            _exit(0);
        }
        running++;
    }
    while (running--) { wait(&st); bad |= st; }
    result a = { bad ? 1e9 : 0, 0, 0 };
    for (int i = 0; i < RUNS; i++) { a.repeats += out[i].repeats / RUNS; a.undrawn += out[i].undrawn / RUNS; a.delay += out[i].delay / RUNS; }
    return a;
}

/* The calls of a full queue scatter, however they do: the lock must not lose the reserve and find it again for ever, the deadline earlier each
 * time (the review of fix P: 12 ms more delay at 0.5, 20 in a run). Against no lock: 5.5 ms more on average, 16 in any run, and 0.1 frames
 * a minute more not drawn, 0.16 with a GPU that leaves less room */
static int spreads(void)
{
    static const struct { double spread, far; } how[] = { { 0, 0 }, { 0.3, 0 }, { 0.5, 0 }, { 0.8, 0 }, { 0.15, 0.2 } };
    static const struct { const char *name; double lo, hi, over, load, undrawn; } gpu[] = {
        { "8 to 12", 8, 12, 2, 0, 0.11 }, { "8 to 12, loads", 8, 12, 2, 45, 0.11 }, { "12 to 15", 12, 15, 1.4, 0, 0.16 } };
    int bad = 0;
    for (int g = 0; g < 3; g++) for (int h = 0; h < 5; h++) {
        const scene c = { "", gpu[g].lo, gpu[g].hi, gpu[g].over, 15, gpu[g].load, 20, 0, 0, 60, how[h].spread, how[h].far, 1 };
        const result off = average(&c, FF7_KNOB_OFF), on = average(&c, FF7_KNOB_ON);
        double most = -1e9;
        for (int i = 0; i < RUNS; i++) most = fmax(most, g_runs[1][i].delay - g_runs[0][i].delay);
        printf("  a full queue's calls within %.2f ms, %2.0f%% of them 0.5 more; %-15s delay off %4.1f ms, on %+5.1f, at most %+5.1f; repeats %5.2f, %4.2f; not drawn %4.2f, %4.2f\n",
               how[h].spread, how[h].far * 100, gpu[g].name, off.delay, on.delay - off.delay, most, off.repeats, on.repeats, off.undrawn, on.undrawn);
        if (on.delay - off.delay > 5.5 || most > 16 || on.undrawn > off.undrawn + gpu[g].undrawn || on.repeats > off.repeats) { printf("FAIL: the spread\n"); bad = 1; }
    }
    return bad;
}

int main(void)
{
    static const scene k[] = {
        /*                                      GPU ms    over swing load hitch piled limit  Hz */
        { "5 to 8 ms, loads and hitches",       5, 8,     2,   15,   45,  20,   0,    3.2,   60 },
        { "8 to 12",                            8, 12,    2,   15,   45,  20,   0,    3.2,   60 },
        { "12 to 15",                           12, 15,   1.4, 15,   45,  20,   0,    3.5,   60 },
        { "5 to 15, a new view every 8 s",      5, 15,    1.4, 8,    45,  20,   0,    3.5,   60 },
        { "14 to 15, long frames of 18",        14, 15,   3.2, 15,   45,  20,   0,    12,    60 },
        { "15 to 18",                           15, 18,   1,   15,   45,  20,   0,    90,    60 },
        { "5 to 18, a new view every 8 s",      5, 18,    1,   8,    45,  20,   0,    40,    60 },
        { "8 to 12, no loads",                  8, 12,    2,   15,   0,   20,   0,    1.1,   60 },
        { "8 to 12, full from the start",       8, 12,    2,   15,   0,   0,    3,    0.15,  60 },
        { "12 to 15, full from the start",      12, 15,   1.4, 15,   0,   0,    3,    0.15,  60 },
        { "5 to 15, full from the start",       5, 15,    1.4, 8,    0,   20,   3,    1.3,   60 },
        { "14 to 15 and 18, full from the start", 14, 15, 3.2, 15,   0,   0,    3,    9,     60 },
        { "8 to 12, a hitch every 5 s",         8, 12,    2,   15,   45,  5,    0,    6.5,   60 },
        { "a TV at 59.94 Hz, 8 to 12, hitches", 8, 12,    2,   15,   0,   20,   0,    1.2,   59.94 },
        { "30 pictures a second",               8, 12,    2,   15,   45,  20,   0,    2,     60, 0, 0, 2 },
        { "15 pictures a second",               8, 12,    2,   15,   45,  20,   0,    2,     60, 0, 0, 4 },
        { "the TV, 30 pictures a second",       8, 12,    2,   15,   45,  20,   0,    2,     59.94, 0, 0, 2 },
        { "the TV, 15 pictures a second",       8, 12,    2,   15,   45,  20,   0,    2,     59.94, 0, 0, 4 },
    };
    int bad = spreads();
    for (size_t i = 0; i < sizeof k / sizeof k[0]; i++) {
        const result off = average(&k[i], FF7_KNOB_OFF), on = average(&k[i], FF7_KNOB_ON);
        printf("  %-38s repeats a minute: off %6.2f, on %6.2f; not drawn %5.2f, %5.2f\n", k[i].name, off.repeats, on.repeats, off.undrawn, on.undrawn);
        /* Two exceptions. "14 to 15 and 18, full": a picture in reserve hides the long frames, and one that does not hold up the queue call cannot
         * be seen, so the lock uses it up. The other two that are full with nothing else: a start may cost the one repeat of the jump. At 59.94 Hz see below */
        const double slack = !strncmp(k[i].name, "14 to 15 and", 12) ? 1e9 : strstr(k[i].name, "full from the start") && !k[i].hitch ? 0.1 : k[i].hz < 60 ? 0.4 : 0.02 + off.repeats / 100;
        if (on.repeats > k[i].limit || on.repeats > off.repeats + slack) { printf("FAIL: %s\n", k[i].name); bad = 1; }
        /* the display is slower than the game: what a hitch leaves behind is given up, not caught up again and again by frames not drawn */
        if (k[i].hz < 60 && !k[i].per && on.undrawn > off.undrawn / 2) { printf("FAIL: %s: not drawn\n", k[i].name); bad = 1; }
    }
    if (!bad) printf("test_pace_scenes: all passed\n");
    return bad;
}
