/* src/nx/nx_refresh.c on the host (tests/nx/refresh_host for libnx): the pump against a made-up display and console. Its
 * vi reference is given back, the display it opened (by its id very likely the game window's) is never closed, the event's handle
 * is; nothing runs without the setting, HOME, a dock change and a stop begin anew, failures are said once. */
#include "nx_refresh.h"
#include "ff7_pace.h"
#include "ff7_perf.h"
#include "ff7_refresh.h"
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <switch.h>

static int g_checks;
#define CHECK(c, ...) do { g_checks++; if (!(c)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n%s", g_log); return 1; } } while (0)
#define FREQ 19200000.0
#define MS(n) ((n) * FREQ / 1000.0)

static double g_t = 1e9, g_hz = 60.0, g_phase = 1234;
static int g_silent, g_docked, g_focus = AppletFocusState_InFocus, g_vsync_rc;
static int g_vi = 1, g_opens, g_closes, g_events, g_waits, g_calls;   /* g_vi: 1 is the default window's, from before main */
static char g_log[16384];
int g_ff7_perf_on;
void (*bgfx_nx_queued)(void);

void nx_logf(const char *fmt, ...)
{
    const size_t n = strlen(g_log);
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g_log + n, sizeof g_log - n - 1, fmt, ap);
    va_end(ap);
    strcat(g_log, "\n");
}
uint64_t ff7r_perf_ticks(void) { return (uint64_t)g_t; }
int ff7r_perf_requested(void) { const char *e = getenv("FF7_PERF"); return e && e[0] == '1'; }
Result viInitialize(ViServiceType t) { (void)t; g_calls++; g_vi++; return 0; }
void viExit(void) { if (--g_vi < 1) abort(); }   /* the last one would end the window's session */
Result viOpenDefaultDisplay(ViDisplay *d) { d->open = 1; g_opens++; return 0; }
Result viCloseDisplay(ViDisplay *d) { d->open = 0; g_closes++; return 0; }
Result viGetDisplayVsyncEvent(ViDisplay *d, Event *e)
{
    if (!d->open || g_vi < 2) abort();
    if (g_vsync_rc) return (Result)g_vsync_rc;
    e->handle = 7;
    g_events++;
    return 0;
}
Result eventClear(Event *e) { if (e->handle != 7) abort(); return 0; }
Result eventWait(Event *e, u64 ns)
{
    if (e->handle != 7) abort();
    g_waits++;
    const double p = FREQ / g_hz, next = g_phase + ceil((g_t - g_phase) / p) * p, end = g_t + ns * FREQ / 1e9;
    if (g_silent || next > end) { g_t = end; return 0xEA01; }
    g_t = next;
    return 0;
}
void eventClose(Event *e) { if (e->handle != 7) abort(); e->handle = 0; g_events--; }
AppletOperationMode appletGetOperationMode(void) { return g_docked ? AppletOperationMode_Console : AppletOperationMode_Handheld; }
AppletFocusState appletGetFocusState(void) { return (AppletFocusState)g_focus; }
u64 armGetSystemTick(void) { return (u64)g_t; }
u64 armGetSystemTickFreq(void) { return (u64)FREQ; }

static void pump(double ms) { for (const double end = g_t + MS(ms); g_t < end; g_t += MS(10)) nx_refresh_pump(0); }
static int state(void) { ff7_rf_clock k; ff7r_refresh_get(&k); return k.state; }
static int said(const char *what) { int n = 0; for (const char *p = g_log; (p = strstr(p, what)); p++) n++; return n; }

int main(int argc, char **argv)
{
    const char *how = argc > 1 ? argv[1] : "";
    /* without FF7_PERF and FF7_PACE: no stamp, no event, no wait; one line */
    static const char *const off[][2] = { { NULL, "nx: pace: FF7_PACE=0 (unset: the default): off: " }, { "0", "nx: pace: FF7_PACE=0: off: " },
                                          { "2", "nx: pace: FF7_PACE=0 (not understood, 0, 1 or alt: the default): off: " } };
    for (int i = 0; i < 3; i++) {
        g_log[0] = 0;
        if (off[i][0]) setenv("FF7_PACE", off[i][0], 1);
        nx_refresh_setup();
        ff7r_queue_stamp();
        pump(3000);
        CHECK(!bgfx_nx_queued && !g_calls && !g_waits && !ff7r_pace_on() && said("\n") == 1 && said(off[i][1]) == 1, "off");
    }
    unsetenv("FF7_PACE");
    if (!strcmp(how, "pace")) {   /* FF7_PACE alone, without FF7_PERF */
        setenv("FF7_PACE", "alt", 1);
        g_log[0] = 0;
        nx_refresh_setup();
        CHECK(ff7r_pace_on() && bgfx_nx_queued == ff7r_queue_stamp, "on");
        CHECK(said("nx: pace: FF7_PACE=alt: the frame limiter holds the frames 4 ms after a refresh (LOCK) and 1 ms before one, on purpose (EDGE), "
                   "in turns of 10 s, the one in use named on the screen\n") == 1, "said");
        pump(500);
        CHECK(state() == FF7_RF_GOOD && g_events == 1, "found");
        nx_refresh_pump(1);
        CHECK(!g_events && g_vi == 1 && !g_closes && state() == FF7_RF_FAILED, "the event closed, the display not");
        printf("test_nx_refresh pace: ok\n");
        return 0;
    }
    setenv("FF7_PERF", "1", 1);
    nx_refresh_setup();
    g_log[0] = 0;
    CHECK(bgfx_nx_queued == ff7r_queue_stamp && !ff7r_pace_on(), "the stamp is in place");
    pump(1000);
    CHECK(!g_calls, "nothing before the first frame");
    g_ff7_perf_on = 1;
    bgfx_nx_queued();
    if (!strcmp(how, "refused")) {
        g_vsync_rc = 0x1234;
        pump(20000);
        CHECK(g_calls == 1 && g_vi == 1 && g_opens == 1 && !g_closes && !g_events && !g_waits && state() == FF7_RF_FAILED, "refused once");
        CHECK(said("viGetDisplayVsyncEvent failed (rc 0x1234)") == 1, "and said");
        nx_refresh_pump(1);
        nx_refresh_close();
        printf("test_nx_refresh refused: ok\n");
        return 0;
    }
    if (!strcmp(how, "silent")) {
        g_silent = 1;
        pump(60000);
        CHECK(state() == FF7_RF_FAILED && said("did not signal in 4 waits of 20 ms (rc 0xea01)") == 1 && said("\n") == 1, "silent: said once");
        CHECK(g_waits <= 4 * 12, "%d waits in a minute", g_waits);
        g_silent = 0;
        pump(8000);
        CHECK(state() == FF7_RF_GOOD && said(" 60.0000 Hz") == 1, "it came after all");
        nx_refresh_close();
        CHECK(!g_events && g_vi == 1 && !g_closes, "the event closed, the display not");
        printf("test_nx_refresh silent: ok\n");
        return 0;
    }
    pump(500);
    CHECK(state() == FF7_RF_GOOD && g_calls == 1 && g_vi == 1 && g_opens == 1 && !g_closes && g_events == 1, "found; the reference given back, the display left open");
    pump(40000);
    CHECK(said(" 60.0000 Hz (16.6667 ms, ") == 2 && said("\n") == 2, "the rate twice, and no more");
    /* HOME: no waits while away, then another clock */
    ff7_rf_clock a, b;
    ff7r_refresh_get(&a);
    g_focus = AppletFocusState_Background;
    pump(20);
    CHECK(state() == FF7_RF_SEARCH, "away");
    int waits = g_waits;
    pump(30000);
    CHECK(g_waits == waits, "waited in the background");
    g_focus = AppletFocusState_InFocus;
    g_phase += MS(5);
    pump(500);
    ff7r_refresh_get(&b);
    CHECK(b.state == FF7_RF_GOOD && b.gen != a.gen && said("back in focus: measured anew") == 1, "back");
    CHECK(fabs(fmod((double)b.at - g_phase, FREQ / 60) / (FREQ / 60) - 0.5) > 0.49, "the new phase");
    /* a dock change, to a TV of 50 Hz: refused, once; and back */
    g_docked = 1; g_hz = 50;
    pump(30000);
    CHECK(state() == FF7_RF_FAILED && said(" docked: measured anew") == 1 && said("about 50.00 Hz, more than 0.3% from 60 Hz") == 1, "50 Hz");
    g_docked = 0; g_hz = 60;
    pump(1000);
    CHECK(state() == FF7_RF_GOOD && said("undocked: measured anew") == 1, "undocked");
    /* the whole program stood still (sleep without a word) */
    pump(5000);
    g_t += MS(1500);
    nx_refresh_pump(0);
    CHECK(state() == FF7_RF_SEARCH && said("the program stood still: measured anew") == 1, "stood still");
    pump(500);
    CHECK(state() == FF7_RF_GOOD, "and found again");
    /* the lines have an end */
    for (int i = 0; i < 100; i++) { g_docked = !g_docked; pump(3000); }
    CHECK(said("\n") == 40 && said("(the last line about it in this run)") == 1, "%d lines", said("\n"));
    /* the teardown */
    waits = g_waits;
    nx_refresh_pump(1);
    CHECK(!g_events && state() == FF7_RF_FAILED && said("the display's event closed") == 1, "closed");
    pump(9000);
    nx_refresh_close();
    CHECK(g_waits == waits && said("the display's event closed") == 1, "once");
    CHECK(g_calls == 1 && g_opens == 1 && g_vi == 1 && !g_closes, "one open in the whole run, and no close of the display");
    printf("test_nx_refresh: %d checks passed\n", g_checks);
    return 0;
}
