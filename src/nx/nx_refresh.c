/* nx_refresh.c - see nx_refresh.h. The rules are src/host/ff7_refresh.h's; what is found goes to the other threads through
 * src/host/ff7_refresh.c.
 *
 * The signal is vi's GetDisplayVsyncEvent, on the same display as the default window's. The display is opened a second time for
 * that one call, and not closed: viCloseDisplay sends nothing but the display's id, on the session the default window uses, and
 * "Default" very likely has one id for both opens. Closing "ours" could close the window's in play, and end the event. It stays
 * open inside libnx's own vi session, which __nx_win_exit ends as ever. The session is not ours: the window holds a reference from
 * before main (__appInit calls __nx_win_init, and a failure there ends the program), and gives it back in __appExit, so our
 * viInitialize and viExit only count. What is ours is the event, a kernel handle. It is asked for once a run. Everything here runs on
 * the main thread; nothing runs at exit. */
#include "nx_refresh.h"
#ifndef __SWITCH2__
#include "ff7_knob.h"
#include "ff7_pace.h"
#include "ff7_perf.h"
#include "ff7_refresh.h"
#include "nx_log.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <switch.h>

extern void (*bgfx_nx_queued)(void);    /* patches/bgfx/nx-0011 (bgfx.cpp) */

static int g_wanted;                    /* FF7_PERF=1 or FF7_PACE */
static int g_asked, g_open;             /* the event was asked for; it is there */
static Event g_event;
static ff7_rf g_rf;
static int g_away, g_docked;            /* not in focus; the operation mode the clock belongs to */
static uint64_t g_seen;                 /* the pump's last look */
static int g_bad;                       /* the failure said last (FF7_RF_*), 0 when all is well */
static int g_lines;                     /* lines written; a display that comes and goes must not fill the log */
#define LINES_MAX 40

static void say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void say(const char *fmt, ...)
{
    if (g_lines >= LINES_MAX) return;
    char line[320];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    nx_logf("nx: refresh: %s%s", line, ++g_lines == LINES_MAX ? " (the last line about it in this run)" : "");
}

void nx_refresh_setup(void)
{
    const char *e = getenv("FF7_PACE");
    int bad = 0;
    const int pace = ff7_knob(e, FF7_KNOB_OFF, &bad);
    const char *how = bad ? " (not understood, 0, 1 or alt: the default)" : e && *e ? "" : " (unset: the default)";
    static const char *const text[] = {
        "0%s: off: where in a refresh the frames reach the display is left to chance",
        "1%s: the frame limiter holds the frames %.0f ms after a refresh of the display",
        "alt%s: the frame limiter holds the frames %.0f ms after a refresh (LOCK) and %.0f ms before one, on purpose (EDGE), in turns of 10 s, "
        "the one in use named on the screen",
    };
    char line[256];
    snprintf(line, sizeof line, text[pace], how, FF7_PACE_LOCK_MS, FF7_PACE_EDGE_MS);
    nx_logf("nx: pace: FF7_PACE=%s", line);
    ff7r_pace_set(pace);
    if (!pace && !ff7r_perf_requested()) return;
    g_wanted = 1;
    __atomic_store_n(&bgfx_nx_queued, ff7r_queue_stamp, __ATOMIC_RELEASE);
}

static void open_event(void)
{
    ViDisplay d;
    const char *what = "viInitialize";
    Result rc = viInitialize(ViServiceType_Default);   /* counts: the default window holds it already */
    if (R_SUCCEEDED(rc)) {
        what = "viOpenDefaultDisplay";
        rc = viOpenDefaultDisplay(&d);
        if (R_SUCCEEDED(rc)) {
            what = "viGetDisplayVsyncEvent";
            rc = viGetDisplayVsyncEvent(&d, &g_event);
            g_open = R_SUCCEEDED(rc);   /* either way d is not closed: see above */
        }
        viExit();
    }
    if (g_open) return;
    ff7r_refresh_drop(FF7_RF_FAILED);
    say("%s failed (rc 0x%x): the display's refreshes are not known: none counted, FF7_PACE holds nothing", what, (unsigned)rc);
}

static void restart(uint64_t now)
{
    ff7r_refresh_drop(FF7_RF_SEARCH);
    ff7_rf_start(&g_rf, (double)armGetSystemTickFreq(), now);
    g_bad = 0;
}

static void result(int what, const ff7_rf_clock *k, Result rc)
{
    if (what == FF7_RF_CLOCK) {
        ff7r_refresh_put(k);
        g_bad = 0;
        /* after 1.25 s the rate is good to about 0.01%, after 31 s to 0.0005% */
        if (g_rf.round == 3 || g_rf.round == 9)
            say("%.4f Hz (%.4f ms, %+.4f%% from 60 Hz) over %.1f s; the last %d samples within %.2f ms", g_rf.hz, 1000.0 / g_rf.hz,
                (g_rf.hz / 60.0 - 1.0) * 100.0, (double)(g_rf.last.at - g_rf.first.at) / g_rf.freq, FF7_RF_SAMPLES,
                g_rf.spread * 1000.0 / g_rf.freq);
        return;
    }
    ff7r_refresh_drop(FF7_RF_FAILED);
    if (g_bad == what) return;          /* it is looked for again every 5 s: said when something changes */
    g_bad = what;
    if (what == FF7_RF_SILENT)
        say("the display's event did not signal in %d waits of %d ms (rc 0x%x): no refreshes counted, FF7_PACE holds nothing", FF7_RF_MISSES,
            FF7_RF_WAIT_MS, (unsigned)rc);
    else if (what == FF7_RF_NOT_60)
        say("about %.2f Hz, more than %.1f%% from 60 Hz: no refreshes counted, FF7_PACE holds nothing", g_rf.hz, FF7_RF_RATE_OFF * 100.0);
    else
        say("the samples disagree by more than %.1f ms: no refreshes counted and nothing held by FF7_PACE until they agree again", FF7_RF_APART_MS);
}

void nx_refresh_pump(int exiting)
{
    if (!g_wanted) return;
    if (exiting) { nx_refresh_close(); return; }
    if (!(ff7r_pace_on() || __atomic_load_n(&g_ff7_perf_on, __ATOMIC_ACQUIRE)) || !ff7r_queued_at()) return;   /* no frame yet */
    const uint64_t now = armGetSystemTick(), freq = armGetSystemTickFreq();
    const int docked = appletGetOperationMode() == AppletOperationMode_Console;
    if (!g_asked) {
        g_asked = 1;
        open_event();
        g_docked = docked;
        g_seen = now;
        restart(now);
        if (!g_open) ff7r_refresh_drop(FF7_RF_FAILED);
    }
    if (!g_open) return;
    if (appletGetFocusState() != AppletFocusState_InFocus) {
        if (!g_away) ff7r_refresh_drop(FF7_RF_SEARCH);
        g_away = 1;
        return;
    }
    const char *why = g_away ? "back in focus" : now - g_seen >= freq ? "the program stood still" :
                      docked != g_docked ? (docked ? "docked" : "undocked") : NULL;
    if (why) {
        restart(now);
        say("%s: measured anew", why);
    }
    g_away = 0;
    g_docked = docked;
    g_seen = now;
    if (!ff7_rf_due(&g_rf, now)) return;
    eventClear(&g_event);
    const uint64_t t0 = armGetSystemTick();
    const Result rc = eventWait(&g_event, FF7_RF_WAIT_MS * 1000000ull);
    const uint64_t t1 = armGetSystemTick();
    ff7_rf_clock k;
    const int what = ff7_rf_sample(&g_rf, t0, t1, R_SUCCEEDED(rc), &k);
    if (what != FF7_RF_MORE) result(what, &k, rc);
    g_seen = armGetSystemTick();
}

void nx_refresh_close(void)
{
    if (!g_open) return;
    g_open = 0;
    g_wanted = 0;
    ff7r_refresh_drop(FF7_RF_FAILED);
    eventClose(&g_event);
    nx_logf("nx: refresh: the display's event closed");
}
#else
#include "nx_log.h"
#include <stdlib.h>
void nx_refresh_setup(void)
{
    const char *e = getenv("FF7_PACE");
    if (e && *e) nx_logf("nx: pace: FF7_PACE=%s: ignored: Switch 2's own screen follows the frames", e);
}
void nx_refresh_pump(int exiting) { (void)exiting; }
void nx_refresh_close(void) {}
#endif
