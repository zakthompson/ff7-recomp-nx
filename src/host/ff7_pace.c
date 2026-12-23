/* ff7_pace.c - FF7_PACE on the game thread: what the frame limiter (FFNx's ff7_limit_fps, patches/ffnx/nx-0036, through
 * src/ffnx_port/boosters.cpp) and the refresh clock (ff7_refresh.c) say goes to the rule (ff7_pace.h) and its answer back, with the
 * knob's turns, the label on the screen and the log's lines. With the knob at 0 every call returns at its first test.
 *
 * Whether the frames are held is not what the rule believes but where the queue calls really came, each with the average time to the
 * GPU's end after it (single GPU frames swing by more than NEAR_MS, and say nothing about the limiter): held no more once most of about
 * half a second's were over NEAR_MS from the turn's place, and again once few are. The label, the log windows' tag and the lines go by that.
 * With a picture in reserve (ff7_pace.h) nothing is to be held, and they say so instead. */
#include "ff7_pace.h"
#include "ff7_knob.h"
#include "ff7_perf.h"
#include "../nx/nx_perf.h"   /* NX_PERF_PACE_* */
#include <stdarg.h>
#include <stdio.h>

static int g_knob = FF7_KNOB_OFF;       /* set before the game thread starts */
static ff7_turn g_turn = { 0, 1 };      /* "alt": the lock first (.on: its turn) */
static ff7_pace g_s;
static uint32_t g_gen;                  /* the refresh clock g_s belongs to */
static uint64_t g_end, g_before;        /* the ends of the limiter's last wait and of the one before */
static double g_owed;                   /* what it owed then, ticks */
static int g_active, g_counted;         /* the last frame could be moved; it is one of those the refresh count looks at */
static uint64_t g_active_at;            /* the last one that could be moved, 0: none yet */
static uint32_t g_turn_ms;              /* since the turn began */
static int g_turns;                     /* turns ended */
static ff7_pace_lead g_lead;            /* from the queue call to the GPU's end */
static int g_unled;                     /* frames since the last GPU time that was counted */
static int g_blind, g_said_blind;       /* frames that only the GPU's times were missing for; said, since they were last there */
#define UNLED 60                        /* so many: the average is not of now */
#define BLIND 180                       /* so many in a row: said */

/* where the GPU was done since the turn (or the clock) began: by the queue calls */
#define NEAR_MS 3.0
#define THERE_MS 1.5                    /* "in place" is said of these: the way there is not in its numbers */
#define LOOK_MS 360.0                   /* the average's time: all of them wrong for half a second bring it over MOST */
#define MOST 0.75
#define FEW 0.25
#define LOST_MS 2500                    /* ... and so much longer not held (3 s in all): said */
#define CALLS 60
static double g_place[CALLS];           /* the last ones' places, off the one wanted, ticks */
static unsigned g_calls;
static uint64_t g_queued;               /* the last one looked at */
static uint32_t g_since;                /* ms since then */
static double g_missed;                 /* the share of them that was not near */
static int g_lost;                      /* not held */
static uint32_t g_lost_ms;
static int g_said_there, g_said_lost;
static int g_reserved;                  /* there is a reserve, and it was said; still so while the rule looks for it again (ff7_pace.h, `found`) */
static uint32_t g_searched;             /* ... for so many ms */
#define SEARCH_MS 10000                 /* so long, or FF7_PACE_LEFT calls in a row from elsewhere: it is over */
static unsigned g_aside;                /* calls in a row from elsewhere */
static double g_asides[FF7_PACE_LEFT];  /* they, ticks after a refresh: outliers of the full queue if it goes on, else none of it */

/* The lines left of each kind in this run, so that no kind leaves another without room: in place, not held, no GPU times, in reserve. */
static int g_good, g_bad, g_blinds, g_fulls;
void ff7r_pace_say(int *left, const char *fmt, ...)
{
    if (*left <= 0) return;
    char line[384];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    fprintf(stderr, "[pace] %s%s\n", line, --*left ? "" : " (the last line of this kind)");
}

/* What only the console can say (FF7_PERF=1): how long a picture takes to the screen, where in a refresh the single queue calls come (those
 * of a full queue and the others apart), and how often the rule lost a reserve and found it again. A line at the end of each reserve and one
 * for each 60 s of play. How far the deadline was moved is not said: the moves add up over many refreshes, and each whole one that is passed
 * is one picture not seen, not 16.7 ms of delay. */
#define PLACES 336                      /* 0.05 ms each */
typedef struct {
    uint16_t n[PLACES];                 /* by their distance from `from`, half a refresh to either side */
    unsigned calls, seen;
    double from, delay;                 /* delay: the `seen` pictures' together, from the limiter's end to the refresh each is seen at, ticks */
} spots;
static spots g_reserve, g_minute[2];    /* this reserve's; this minute's: [1] a full queue's */
static uint32_t g_minute_ms;
static unsigned g_again, g_agains;      /* how often the rule lost this reserve and found it again; in this minute */
static int g_measured = 120;            /* lines left */
static struct { uint32_t frame; uint64_t end; } g_sent[16];   /* the limiter's ends of the pictures on their way, by bgfx's frame number */

static void spot(spots *s, double place, double p)
{
    if (!s->calls) s->from = place;
    if (s->calls == 0xFFFF) return;
    const int i = (int)((ff7_pace_round(place - s->from, p) / p + 0.5) * PLACES);
    s->n[i < 0 ? 0 : i < PLACES ? i : PLACES - 1]++;
    s->calls++;
}

/* "740 calls 0.32 to 0.92 ms after a refresh, middle 0.52, 8 of 10 from 0.42 to 0.62" */
static const char *spots_text(const spots *s, char *buf, size_t n, double p, double ms)
{
    static const double part[5] = { 0, 0.1, 0.5, 0.9, 1 };
    double at[5] = { 0 };
    unsigned sum = 0;
    for (int i = 0, k = 0; i < PLACES; i++) {
        sum += s->n[i];
        for (; k < 5 && sum && sum >= part[k] * s->calls; k++) at[k] = (s->from + ((i + 0.5) / PLACES - 0.5) * p) / ms;
    }
    if (!s->calls) return "no calls";
    snprintf(buf, n, "%u calls %.2f to %.2f ms after a refresh, middle %.2f, 8 of 10 from %.2f to %.2f", s->calls, at[0], at[4], at[2], at[1], at[3]);
    return buf;
}

/* the reserve ended (nothing, if there was none) */
static void reserve_over(double p, double ms)
{
    char text[140];
    if (g_reserve.calls)
        ff7r_pace_say(&g_measured, "the reserve is over: a picture was seen %.1f ms after its frame began; %s; lost and found again %u times",
                      g_reserve.seen ? g_reserve.delay / g_reserve.seen / ms : 0, spots_text(&g_reserve, text, sizeof text, p, ms), g_again);
    memset(&g_reserve, 0, sizeof g_reserve);
    g_again = 0;
}

/* a queue call at `place` after a refresh; full: of a full queue */
static void measure(double place, int full, double p)
{
    spot(&g_minute[full], place, p);
    if (full) spot(&g_reserve, place, p);
}
static void minute(uint32_t frame_ms, double p, double ms)
{
    if ((g_minute_ms += frame_ms) < 60000) return;
    char own[140], full[140];
    const unsigned seen = g_minute[0].seen + g_minute[1].seen;
    ff7r_pace_say(&g_measured, "60 s: a picture is seen %.1f ms after its frame began; %s; of a full queue %s; lost and found again %u times",
                  seen ? (g_minute[0].delay + g_minute[1].delay) / seen / ms : 0, spots_text(&g_minute[0], own, sizeof own, p, ms),
                  spots_text(&g_minute[1], full, sizeof full, p, ms), g_agains);
    memset(g_minute, 0, sizeof g_minute);
    g_minute_ms = g_agains = 0;
}

void ff7r_pace_sent(uint32_t frame)
{
    if (!g_knob) return;
    g_sent[frame % 16].frame = frame;
    g_sent[frame % 16].end = g_end;
}
void ff7r_pace_seen(const ff7_rf_clock *k, const ff7_rf_picture *p, uint64_t shown)
{
    const int i = p->frame % 16;
    if (!g_knob || !g_sent[i].end || g_sent[i].frame != p->frame) return;
    double delay = (double)(int64_t)(shown - g_sent[i].end);
    if (g_reserved) {   /* the call waited for a refresh: one picture came on then, another waits. The count of what is seen knows of that one only since a hitch */
        const double place = (double)(int64_t)(p->at - k->at), came = place - ff7_pace_round(place - g_s.full_at, k->period) - g_s.full_at;
        if (fabs(place - came - g_s.full_at) <= FF7_PACE_LEFT_MS * (double)ff7r_perf_freq() / 1000.0)
            delay = fmax(delay, came + 2 * k->period - (double)(int64_t)(g_sent[i].end - k->at));
    }
    g_minute[g_reserved].delay += delay;
    g_minute[g_reserved].seen++;
    if (!g_reserved) return;
    g_reserve.delay += delay;
    g_reserve.seen++;
}

void ff7r_pace_set(int knob, int lines) { g_knob = knob; g_good = g_bad = g_blinds = g_fulls = lines; }
int ff7r_pace_on(void) { return g_knob != FF7_KNOB_OFF; }
static int edge(void) { return g_knob == FF7_KNOB_ALT && !g_turn.on; }
int ff7r_pace_turn(void) { return g_turns << 1 | edge(); }
const char *ff7r_pace_turn_name(int turn) { return !g_knob ? NULL : turn & 1 ? "EDGE" : "LOCK"; }

void ff7r_pace_led(double lead)
{
    if (ff7_pace_led(&g_lead, lead, (double)ff7r_perf_freq())) g_unled = 0;
}

void ff7r_pace_off(int why)
{
    static const char *const text[FF7_PACE_OFF_N] = {
        "catch-up is off (Settings, Frame rate, \"Skip frames to keep normal speed\"): the limiter counts from each frame's end, so FF7_PACE has "
        "nothing to hold: off",
        "a movie plays: its frames are not the limiter's, so FF7_PACE holds nothing until it ends (said once)",
        "another speed than normal: FF7_PACE holds nothing until it is normal again (said once)",
        "a pace that is not 60, 30 or 15 pictures a second, or not made up for when late (the credits, the submarine, 120 FPS): FF7_PACE holds nothing "
        "there (said once)",
        "the frame rate is \"Original\" (Settings, Frame rate): the game's own limiter runs, so FF7_PACE has nothing to hold: off",
    };
    static unsigned said;
    if (!g_knob || why < 0 || why >= FF7_PACE_OFF_N || said & 1u << why) return;
    if (why == FF7_PACE_OFF_RATE && !g_active_at) return;   /* the logos at the start: nothing was held yet, and the credits come later */
    said |= 1u << why;
    fprintf(stderr, "[pace] %s\n", text[why]);
}

static void look_again(void)
{
    g_calls = 0;
    g_missed = 0;
    g_lost = g_said_there = g_said_lost = 0;
    g_lost_ms = 0;
}

/* The last ones: "GPU done 6.0 ms after a refresh (5.7 to 6.3)". Before one is a time below 0. */
static void places(char *buf, size_t n, double want, double p, double ms)
{
    const unsigned have = g_calls < CALLS ? g_calls : CALLS;
    double x = 0, y = 0, lo = 0, hi = 0;
    for (unsigned i = 0; i < have; i++) {   /* the mean on the circle of a refresh */
        x += cos(g_place[i] / p * 2 * 3.14159265358979);
        y += sin(g_place[i] / p * 2 * 3.14159265358979);
    }
    const double at = want + atan2(y, x) / (2 * 3.14159265358979) * p;
    for (unsigned i = 0; i < have; i++) {
        const double d = ff7_pace_round(want + g_place[i] - at, p);
        if (d < lo) lo = d;
        if (d > hi) hi = d;
    }
    snprintf(buf, n, "GPU done %.1f ms after a refresh (%.1f to %.1f, by the last %u queue calls and the %.1f ms it takes from there)", at / ms,
             (at + lo) / ms, (at + hi) / ms, have, g_lead.avg / ms);
}

static unsigned near_ones(double within)
{
    unsigned n = 0;
    for (unsigned i = 0; i < CALLS && i < g_calls; i++) n += fabs(g_place[i]) <= within;
    return n;
}

static void say_lost(double want, double p, double ms)
{
    char where[160];
    g_said_lost = 1;
    g_said_there = 0;
    places(where, sizeof where, want, p, ms);
    ff7r_pace_say(&g_bad, "%s is not held: %s, not %.1f; %u of them within %.1f ms of it", edge() ? "EDGE" : "LOCK", where, want / ms, near_ones(NEAR_MS * ms), NEAR_MS);
}

static void say_there(double want, double p, double ms)
{
    char where[160];
    g_said_there = 1;
    g_said_lost = 0;
    places(where, sizeof where, want, p, ms);
    ff7r_pace_say(&g_good, "in place: %s: %s", edge() ? "EDGE" : "LOCK", where);
}

/* the turn's place for the GPU's end, ticks after a refresh */
static double wanted(double ms) { return (edge() ? FF7_PACE_EDGE_MS : FF7_PACE_LOCK_MS) * ms; }

/* A frame that could be moved: where did the last queue call come, and the GPU's end with it? */
static void look(const ff7_rf_clock *k, uint32_t frame_ms)
{
    const double p = k->period, ms = (double)ff7r_perf_freq() / 1000.0, want = wanted(ms);
    const uint64_t at = ff7r_queued_at();
    g_since += frame_ms < FF7_TURN_FRAME_MS ? frame_ms : FF7_TURN_FRAME_MS;
    if (!at || at == g_queued) return;                    /* the frame was not drawn */
    g_queued = at;
    const double off = ff7_pace_round((double)(int64_t)(at - k->at) + g_lead.avg - want, p), weight = g_since / LOOK_MS;
    g_place[g_calls++ % CALLS] = off;
    const double place = ff7_pace_round((double)(int64_t)(at - k->at), p);
    if (g_reserved && fabs(ff7_pace_round(place - g_s.full_at, p)) > FF7_PACE_LEFT_MS * ms) {
        if (g_aside < FF7_PACE_LEFT) g_asides[g_aside++] = place;
    } else {
        for (unsigned i = 0; i < g_aside; i++) if (FF7R_PERF_ON()) measure(g_asides[i], g_reserved, p);
        g_aside = 0;
        if (FF7R_PERF_ON()) measure(place, g_reserved, p);
    }
    if (FF7R_PERF_ON()) minute(g_since, p, ms);
    g_missed += ((fabs(off) > NEAR_MS * ms) - g_missed) * (weight < 1 ? weight : 1);
    if (g_missed > MOST) g_lost = 1;
    else if (g_missed < FEW) g_lost = 0;
    g_lost_ms = g_lost ? g_lost_ms + g_since : 0;
    g_since = 0;
    if (g_reserved || g_s.vain || ff7_pace_looks_full(&g_s, FF7_PACE_STILL, ms)) return;   /* a full queue, or it may be: said when it is sure */
    if (g_lost && g_lost_ms >= LOST_MS && !g_said_lost) say_lost(want, p, ms);
    if (g_lost || g_said_there || g_calls < CALLS) return;
    const unsigned near = near_ones(THERE_MS * ms);       /* all of them, or after a while most */
    if (near == CALLS || (g_calls >= 4 * CALLS && near >= CALLS * MOST)) say_there(want, p, ms);
}

static void turn(uint32_t ms, const ff7_rf_clock *k)
{
    if (g_knob != FF7_KNOB_ALT) return;
    g_turn_ms += ms;
    const int on = g_turn.on;
    if (!ff7_turn_frame(&g_turn, ms, g_active)) return;
    if (g_calls && !g_said_there && !g_said_lost && !g_s.full) {       /* nothing said of the turn that ends (few frames, or it came and went) */
        const double tick = (double)ff7r_perf_freq() / 1000.0;
        const unsigned have = g_calls < CALLS ? g_calls : CALLS;
        g_turn.on = on;
        const double want = wanted(tick);
        if (!g_lost && near_ones(NEAR_MS * tick) >= have * MOST) say_there(want, k->period, tick);
        else say_lost(want, k->period, tick);
        g_turn.on = !on;
    }
    g_turn_ms = 0;
    g_turns++;
    ff7_pace_again(&g_s);
    look_again();
    reserve_over(k->period, (double)ff7r_perf_freq() / 1000.0);
    g_reserved = 0;                                       /* each turn says it */
    fprintf(stderr, "[pace] FF7_PACE=alt: from here %s\n", g_turn.on ? "LOCK" : "EDGE (the GPU done right at a refresh, on purpose)");
}

double ff7r_pace_shift(int per, int bank)
{
    if (!g_knob || !g_end) return 0;
    ff7_rf_clock k;
    ff7r_refresh_get(&k);
    g_counted = per && k.state == FF7_RF_GOOD;
    if (++g_unled > UNLED) g_lead.n = 0;
    const int could = bank && g_counted;
    g_active = could && g_lead.n >= FF7_PACE_LEADS;
    g_blind = could && !g_active ? g_blind + 1 : 0;
    if (g_blind == BLIND && !g_said_blind) {
        g_said_blind = 1;
        ff7r_pace_say(&g_blinds, "no GPU times (%d of the %d it takes): the frames cannot be held by when the GPU is done: off until they come", g_lead.n,
                      FF7_PACE_LEADS);
    }
    if (g_active) {
        g_active_at = g_end;
        g_said_blind = 0;               /* another loss of them is news */
    }
    const uint64_t freq = ff7r_perf_freq(), passed = g_before ? ((g_end - g_before) * 1000u + freq / 2) / freq : 0;
    const uint32_t frame_ms = passed < 1000 ? (uint32_t)passed : 1000;
    turn(frame_ms, &k);
    if (g_active && k.gen != g_gen) {   /* another clock: nothing learnt of the old one counts; a jump only if the picture stood still */
        const ff7_pace was = g_s;
        ff7_pace_again(&g_s);
        g_s.jump = was.jump;
        g_s.fresh = was.fresh;
        g_s.still = was.still;          /* seen by this clock already: whether the queue is full is looked at before that jump */
        g_gen = k.gen;
        look_again();
    }
    if (g_active) look(&k, frame_ms);
    const ff7_pace_frame f = { (double)freq, per, bank, ff7_pace_want(&g_lead, wanted((double)freq / 1000.0), k.period, per),
                               g_end - (uint64_t)g_owed, g_owed, ff7r_queued_at() };
    const int was_full = g_s.full;
    const double shift = ff7_pace_next(&g_s, &k, &f);
    if (shift > 2 * FF7_PACE_STEP_MS * (per ? per : 1) * (double)freq / 1000.0) ff7r_refresh_leave_out();   /* a jump: this frame is longer on purpose */
    g_searched = g_s.full ? 0 : g_searched + frame_ms;
    if (g_s.full && !g_reserved)
        ff7r_pace_say(&g_fulls, "probably a picture is in reserve (the display's queue looks full: its calls come %.1f ms after a refresh): only the search for it is taken back",
                      g_s.full_at * 1000.0 / (double)freq);
    if (g_reserved && !g_s.full && (!g_s.found || g_searched > SEARCH_MS || g_aside >= FF7_PACE_LEFT)) {
        g_reserved = 0;
        look_again();                                     /* what was seen meanwhile says nothing of the place */
        reserve_over(k.period, (double)freq / 1000.0);
    }
    if (g_reserved && g_s.full && !was_full) { g_again++; g_agains++; }
    if (g_s.full) g_reserved = 1;
    return shift / (double)freq;
}

void ff7r_pace_waited(uint64_t end, double owed)
{
    if (!g_knob) return;
    g_before = g_end;
    g_end = end;
    g_owed = owed * (double)ff7r_perf_freq();
    if (g_counted && ff7r_pace_counts())   /* the frames the refresh count has, and no others */
        FF7R_PERF(ff7r_perf_pace(!g_active || g_lost || g_s.full ? NX_PERF_PACE_NONE : edge() ? NX_PERF_PACE_EDGE : NX_PERF_PACE_LOCK));
}

int ff7r_pace_counts(void) { return g_knob != FF7_KNOB_ALT || g_turn_ms >= 1000; }

const char *ff7r_pace_label(void)
{
    if (g_knob != FF7_KNOB_ALT) return NULL;
    if (!g_active_at || g_end - g_active_at > 3 * ff7r_perf_freq()) return "Frame timing: OFF";
    if (g_s.full || (g_lost && ff7_pace_looks_full(&g_s, FF7_PACE_STILL, (double)ff7r_perf_freq() / 1000.0))) return "Frame timing: RESERVE";
    if (g_lost) return "Frame timing: NOT HELD";
    return g_turn.on ? "Frame timing: LOCK" : "Frame timing: EDGE";
}
