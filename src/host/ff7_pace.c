/* ff7_pace.c - FF7_PACE on the game thread: what the frame limiter (FFNx's ff7_limit_fps, patches/ffnx/nx-0036, through
 * src/ffnx_port/boosters.cpp) and the refresh clock (ff7_refresh.c) say goes to the rule (ff7_pace.h) and its answer back, with the
 * knob's turns, the label on the screen and the log's lines. With the knob at 0 every call returns at its first test. */
#include "ff7_pace.h"
#include "ff7_knob.h"
#include "ff7_perf.h"
#include "../nx/nx_perf.h"   /* NX_PERF_PACE_* */
#include <stdio.h>

static int g_knob = FF7_KNOB_OFF;       /* set before the game thread starts */
static ff7_turn g_turn = { 0, 1 };      /* "alt": the lock first (.on: its turn) */
static ff7_pace g_s;
static uint32_t g_gen;                  /* the refresh clock g_s belongs to */
static uint64_t g_end, g_before;        /* the ends of the limiter's last wait and of the one before */
static double g_owed;                   /* what it owed then, ticks */
static int g_active;                    /* the last frame could be moved */
static uint64_t g_active_at;            /* ... the last one that could, 0: none yet */
static uint32_t g_turn_ms;              /* since the turn began */
static int g_there;                     /* frames in a row in place since the last new start; -1: said */
static int g_said_stuck, g_lines;
#define LINES_MAX 20

void ff7r_pace_set(int knob) { g_knob = knob; }
int ff7r_pace_on(void) { return g_knob != FF7_KNOB_OFF; }
static int edge(void) { return g_knob == FF7_KNOB_ALT && !g_turn.on; }

static void turn(uint32_t ms)
{
    if (g_knob != FF7_KNOB_ALT) return;
    g_turn_ms += ms;
    if (!ff7_turn_frame(&g_turn, ms, g_active)) return;
    g_turn_ms = 0;
    ff7_pace_again(&g_s);
    g_there = 0;
    fprintf(stderr, "[pace] FF7_PACE=alt: from here %s\n", g_turn.on ? "LOCK" : "EDGE (each frame 1 ms before a refresh, on purpose)");
}

static void lines(const ff7_rf_clock *k)
{
    const double ms = (double)ff7r_perf_freq() / 1000.0;
    if (g_s.stuck && !g_said_stuck && g_lines < LINES_MAX) {
        g_lines++;
        fprintf(stderr, "[pace] the frames do not follow the limiter (the display's queue stays full): not moved until the next stop\n");
    }
    g_said_stuck = g_s.stuck;
    if (g_there < 0) return;
    g_there = g_s.lags >= 8 && fabs(g_s.off) < 0.3 * ms ? g_there + 1 : 0;
    if (g_there < 60) return;
    g_there = -1;
    if (g_lines >= LINES_MAX) return;
    g_lines++;
    fprintf(stderr, "[pace] in place: the frames reach the display's queue %.1f ms after a refresh, %.1f before the next (%.1f ms after the "
                    "limiter, within a refresh)%s\n", edge() ? k->period / ms - FF7_PACE_EDGE_MS : FF7_PACE_LOCK_MS,
            edge() ? FF7_PACE_EDGE_MS : k->period / ms - FF7_PACE_LOCK_MS, (g_s.lag - floor(g_s.lag / k->period) * k->period) / ms,
            g_lines == LINES_MAX ? " (not said any more)" : "");
}

double ff7r_pace_shift(int per, int bank)
{
    if (!g_knob || !g_end) return 0;
    ff7_rf_clock k;
    ff7r_refresh_get(&k);
    g_active = bank && per && k.state == FF7_RF_GOOD;
    if (g_active) g_active_at = g_end;
    const uint64_t freq = ff7r_perf_freq(), passed = g_before ? ((g_end - g_before) * 1000u + freq / 2) / freq : 0;
    turn(passed < 1000 ? (uint32_t)passed : 1000);
    if (g_active && k.gen != g_gen) {   /* another clock: nothing learnt of the old one counts; a jump only if the picture stood still */
        const int jump = g_s.jump;
        ff7_pace_again(&g_s);
        g_s.jump = jump;
        g_gen = k.gen;
        g_there = 0;
    }
    const ff7_pace_frame f = { (double)freq, per, bank, edge(), g_end - (uint64_t)g_owed, g_owed, ff7r_queued_at() };
    const double shift = ff7_pace_next(&g_s, &k, &f);
    if (g_active) lines(&k);
    return shift / (double)freq;
}

void ff7r_pace_waited(uint64_t end, double owed)
{
    if (!g_knob) return;
    g_before = g_end;
    g_end = end;
    g_owed = owed * (double)ff7r_perf_freq();
    if (g_active) FF7R_PERF(ff7r_perf_pace(edge() ? NX_PERF_PACE_EDGE : NX_PERF_PACE_LOCK));
}

int ff7r_pace_counts(void) { return g_knob != FF7_KNOB_ALT || g_turn_ms >= 1000; }

const char *ff7r_pace_label(void)
{
    if (g_knob != FF7_KNOB_ALT) return NULL;
    if (!g_active_at || g_end - g_active_at > 3 * ff7r_perf_freq()) return "Frame timing: OFF";
    return g_turn.on ? "Frame timing: LOCK" : "Frame timing: EDGE";
}
