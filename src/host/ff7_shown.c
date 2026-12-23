/* ff7_shown.c - see ff7_shown.h. The rules are ff7_refresh.h's. Everything here runs on the game thread. */
#include "ff7_shown.h"
#include "ff7_pace.h"
#include "ff7_perf.h"
#include "ff7_refresh.h"
#include "../nx/nx_perf.h"
#include <stdio.h>

static ff7_rf_count g_count;
static uint64_t g_last_end;             /* the GPU's end of the picture before */
static int g_gap;                       /* one was dropped here: it is missing for the count */
static int g_odd, g_guess;              /* pictures in a row whose times are none; so the GPU's counter is left alone */
#define ODD_MAX 60

/* where in the game: the mode (or FF7_PACE's turn) the pictures are of, and since when */
static int g_mode = -2, g_turn = -1;
static uint64_t g_mode_at, g_turn_at;

/* the turn so far; late: repeats with a queue call over LATE_MS after a refresh. The display may take such a picture a refresh later: it has
 * one more than the count knows of */
#define LATE_MS 10.0
static struct { unsigned n, repeats, late, lost; double sum, lo, hi; } g_t;

static int g_repeats = 60, g_edges = 20, g_overs = 60;   /* lines left */

static void turn_over(double ms)
{
    const char *name = ff7r_pace_turn_name(g_turn);
    if (g_t.n && name) {
        const double place = g_turn & 1 ? FF7_PACE_EDGE_MS : FF7_PACE_LOCK_MS;
        char late[72] = "";
        if (g_t.late) snprintf(late, sizeof late, " (%u of them with a late queue call: may not have been seen)", g_t.late);
        ff7r_pace_say(&g_overs, "%s over: %u pictures, %u repeats%s, %u lost; GPU done %.1f ms after a refresh (%.1f to %.1f)", name, g_t.n, g_t.repeats,
                      late, g_t.lost, place + g_t.sum / g_t.n / ms, place + g_t.lo / ms, place + g_t.hi / ms);
    }
    memset(&g_t, 0, sizeof g_t);
}

/* the GPU's end of a counted picture, against the turn's place: before a refresh is below 0 */
static void turn_picture(const ff7_rf_clock *k, const ff7_rf_picture *p, int what, double ms)
{
    const double place = (g_turn & 1 ? FF7_PACE_EDGE_MS : FF7_PACE_LOCK_MS) * ms, d = ff7_pace_round(ff7_rf_since(k, p->end) - place, k->period);
    if (!g_t.n || d < g_t.lo) g_t.lo = d;
    if (!g_t.n || d > g_t.hi) g_t.hi = d;
    g_t.sum += d;
    g_t.n++;
    g_t.repeats += what == FF7_RF_REPEAT;
    g_t.late += what == FF7_RF_REPEAT && ff7_rf_since(k, p->at) > LATE_MS * ms;
    g_t.lost += what == FF7_RF_LOST;
}

static void say_repeat(const ff7_rf_clock *k, const ff7_rf_picture *p, double ms)
{
    const char *name = ff7r_pace_turn_name(p->turn);
    const char *last = "";
    char where[48] = "";
    if (name && ff7r_pace_label()) {     /* there are turns */
        snprintf(where, sizeof where, "%s %.1f s, ", name, (double)(p->at - g_turn_at) / ms / 1000.0);
        if (p->turn & 1) {
            if (!g_edges) return;
            if (!--g_edges) last = "; no more lines for EDGE's";
        }
    }
    const double queue = ff7_rf_since(k, p->at) / ms;
    ff7r_pace_say(&g_repeats, "repeat: %smode %d %.1f s, log window %u: queue call %.1f ms after a refresh, GPU done %.1f after the same one (%.1f ms of work), "
                  "%s%s", where, p->mode, (double)(p->at - g_mode_at) / ms / 1000.0, ff7r_perf_windows() + 1, queue,
                  queue + (double)(int64_t)(p->end - p->at) / ms, (double)(p->end - p->begin) / ms, p->two ? "two waiting" : "none waiting before it", last);
}

static void picture(ff7_rf_picture *p)
{
    const double freq = (double)ff7r_perf_freq(), ms = freq / 1000.0;
    ff7_rf_clock k;
    ff7_rf_gpu g;
    ff7r_refresh_get(&k);
    ff7r_gpu_clock_get(&g);
    if (p->mode != g_mode) { g_mode = p->mode; g_mode_at = p->at; }
    if (p->turn != g_turn) { turn_over(ms); g_turn = p->turn; g_turn_at = p->at; }
    if (g_guess && g.how == FF7_RF_GPU_READ) g.how = FF7_RF_GPU_GUESS;
    if (!ff7_rf_times(&g, freq, p, g_last_end, ff7r_perf_ticks())) {
        g_gap = 1;
        if (g.how != FF7_RF_GPU_READ || ++g_odd < ODD_MAX) return;
        g_guess = 1;
        fprintf(stderr, "[pace] the GPU's times do not fit the reading of its counter (%d in a row, the last end %.1f ms after its queue call): from "
                        "here its end is worked out from the queue calls\n", g_odd, (double)(int64_t)(p->end - p->at) / ms);
        return;
    }
    g_odd = 0;
    p->gap |= g_gap;
    g_gap = 0;
    const uint64_t before = g_last_end;
    g_last_end = p->end;
    if (ff7r_pace_on()) ff7r_pace_led((double)(int64_t)(p->end - p->at));
    if (!FF7R_PERF_ON()) return;
    uint64_t shown = 0;
    const int what = ff7_rf_seen(&g_count, &k, p, &shown);
    if (what == FF7_RF_NO) return;
    const nx_perf_picture seen = {
        .what = what, .two = p->two, .gpu_late = (int64_t)(before - p->at) > 0,
        .room = (double)(int64_t)(shown - p->end) / ms, .early = ff7_rf_since(&k, p->end) / ms,
        .queue = ff7_rf_since(&k, p->at) / ms, .start = (double)(int64_t)(p->begin - p->at) / ms, .refresh = k.period / ms,
    };
    ff7r_perf_shown(p->mode, &seen);
    ff7r_pace_seen(&k, p, shown);
    turn_picture(&k, p, what, ms);
    if (what == FF7_RF_REPEAT) say_repeat(&k, p, ms);
}

void ff7r_shown_pictures(void)
{
    ff7_rf_picture p;
    while (ff7r_picture_take(&p)) picture(&p);
}

_Static_assert((int)FF7_RF_OK == (int)NX_PERF_SHOWN_OK && (int)FF7_RF_REPEAT == (int)NX_PERF_SHOWN_REPEAT && (int)FF7_RF_LOST == (int)NX_PERF_SHOWN_LOST,
               "ff7_refresh.h's names are nx_perf.h's");
