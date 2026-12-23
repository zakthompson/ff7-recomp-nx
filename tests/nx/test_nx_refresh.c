/* src/nx/nx_refresh.c on the host (tests/nx/refresh_host for libnx): the pump against a made-up display, console and vi service. The
 * event comes through a vi session of its own, or else through the window's, whichever way first gives one that signals; what each way opened
 * is closed once, in order, and libnx's shared session and display are never opened or closed; nothing runs without the setting, HOME, a dock change and a stop begin
 * anew, failures are said once. And the GPU's counter: read with each round and never while anything waits, before the first frame, in the
 * background or once the teardown has begun; a reading that fails, takes long or jumps. */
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
static int g_silent, g_docked, g_focus = AppletFocusState_InFocus;
static int g_events, g_waits, g_calls;                      /* events open; waits; calls of vi and sm */
/* the vi service: what it refuses (an rc, 0: nothing), and what is open there */
static Result g_no_u, g_no_s, g_no_session, g_no_display, g_no_event, g_no_window[5], g_no_close;
static unsigned g_dead;                                     /* events that are given and never signal: 1 << display id, 1 << 8 its own */
static int g_roots, g_sessions, g_displays;
static char g_order[64];                                    /* what was closed, in order: Event, Display, Session */
static char g_asked[16];                                    /* the display ids the window's session was asked for, in order */
enum { ROOT_U = 0x10, ROOT_S, SESSION, OWN_EVENT = 7, WINDOW_EVENT = 0x20, DISPLAY_ID = 3 };
static char g_log[16384];
static double g_wait_at[8192][2];                           /* each wait, from and to */
int g_ff7_perf_on;
void (*bgfx_nx_queued)(void);
uint32_t bgfx_nx_gl_frame;
void (*bgfx_nx_gpu_done)(uint32_t, uint64_t, uint64_t);
/* the GPU's counter: 32 to a tick, from anywhere */
static double g_gpu0 = 5e12, g_read_ms[3] = { 0.03, 0.03, 0.03 };   /* how long each of a reading's three calls takes */
static Result g_no_gpu;
static int g_gpu_reads, g_leaving;
static NWindow g_window;
NWindow *nwindowGetDefault(void) { return &g_window; }
Result nvGpuGetTimestamp(u64 *ts)
{
    if (!ff7r_queued_at() || g_leaving || g_focus != AppletFocusState_InFocus) abort();   /* the driver is not there, or may be gone */
    const double took = MS(g_read_ms[g_gpu_reads++ % 3]);
    g_t += took / 2;
    if (!g_no_gpu) *ts = (u64)(g_gpu0 + g_t * 32);
    g_t += took / 2;
    return g_no_gpu;
}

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
/* the window's session is libnx's: its count and its display are not ours to touch */
Result viInitialize(ViServiceType t) { (void)t; abort(); }
void viExit(void) { abort(); }
Result viOpenDisplay(const char *n, ViDisplay *d) { (void)n; (void)d; abort(); }
Result viOpenDefaultDisplay(ViDisplay *d) { (void)d; abort(); }
Result viCloseDisplay(ViDisplay *d) { (void)d; abort(); }
Result viGetDisplayVsyncEvent(ViDisplay *d, Event *e)
{
    if (!d->initialized || d->display_id > 4 || g_events) abort();   /* one event at a time */
    g_calls++;
    strncat(g_asked, &"01234"[d->display_id], 1);
    if (g_no_window[d->display_id]) return g_no_window[d->display_id];
    e->handle = WINDOW_EVENT + (int)d->display_id;
    g_events++;
    return 0;
}
Result smGetService(Service *s, const char *name)
{
    g_calls++;
    const int u = !strcmp(name, "vi:u");
    if (!u && strcmp(name, "vi:s")) abort();
    if (u ? g_no_u : g_no_s) return u ? g_no_u : g_no_s;
    s->session = u ? ROOT_U : ROOT_S;
    g_roots++;
    return 0;
}
void serviceClose(Service *s)
{
    if (s->session == ROOT_U || s->session == ROOT_S) g_roots--;
    else if (s->session == SESSION) { g_sessions--; strcat(g_order, "S"); }
    else abort();                                           /* never opened, or closed already */
    s->session = 0;
}
Result serviceDispatchImpl(Service *s, u32 cmd, const void *in, u32 in_size, void *out, u32 out_size, SfDispatchParams p)
{
    g_calls++;
    if (s->session == ROOT_U || s->session == ROOT_S) {     /* GetDisplayService */
        const u32 kind = s->session == ROOT_U ? 0 : 1;
        if (cmd != kind || in_size != 4 || memcmp(in, &kind, 4) || p.out_num_objects != 1 || !p.out_objects) abort();
        if (g_no_session) return g_no_session;
        p.out_objects->session = SESSION;
        g_sessions++;
        return 0;
    }
    if (s->session != SESSION || !g_sessions) abort();
    const u64 id = DISPLAY_ID;
    if (cmd == 1010) {                                      /* OpenDisplay */
        static const char name[0x40] = "Default";
        if (in_size != 0x40 || memcmp(in, name, 0x40) || out_size != 8) abort();
        if (g_no_display) return g_no_display;
        memcpy(out, &id, 8);
        g_displays++;
        return 0;
    }
    if (in_size != 8 || memcmp(in, &id, 8) || !g_displays) abort();
    if (cmd == 1020) { g_displays--; strcat(g_order, "D"); return g_no_close; }   /* CloseDisplay */
    if (cmd != 5202 || p.out_handle_attrs.attr0 != SfOutHandleAttr_HipcCopy) abort();   /* GetDisplayVsyncEvent */
    if (g_no_event) return g_no_event;
    *p.out_handles = OWN_EVENT;
    return 0;
}
void eventLoadRemote(Event *e, Handle handle, bool autoclear)
{
    if (handle != OWN_EVENT || !autoclear) abort();
    e->handle = (int)handle;
    g_events++;
}
static int open_event(const Event *e) { return (e->handle == OWN_EVENT && g_sessions == 1 && g_displays == 1) || (e->handle >= WINDOW_EVENT && e->handle <= WINDOW_EVENT + 4); }
Result eventClear(Event *e) { if (!open_event(e)) abort(); return 0; }
Result eventWait(Event *e, u64 ns)
{
    if (!open_event(e)) abort();
    g_waits++;
    const double p = FREQ / g_hz, next = g_phase + ceil((g_t - g_phase) / p) * p, end = g_t + ns * FREQ / 1e9;
    const int dead = g_silent || (g_dead >> (e->handle == OWN_EVENT ? 8 : e->handle - WINDOW_EVENT) & 1);
    double *w = g_wait_at[g_waits % 8192];
    w[0] = g_t;
    w[1] = g_t = dead || next > end ? end : next;
    if (dead || next > end) return 0xEA01;
    return 0;
}
void eventClose(Event *e) { if (!open_event(e)) abort(); e->handle = 0; g_events--; strcat(g_order, "E"); }
AppletOperationMode appletGetOperationMode(void) { return g_docked ? AppletOperationMode_Console : AppletOperationMode_Handheld; }
AppletFocusState appletGetFocusState(void) { return (AppletFocusState)g_focus; }
u64 armGetSystemTick(void) { return (u64)g_t; }
u64 armGetSystemTickFreq(void) { return (u64)FREQ; }

static void pump(double ms) { for (const double end = g_t + MS(ms); g_t < end; g_t += MS(10)) nx_refresh_pump(0); }
static int state(void) { ff7_rf_clock k; ff7r_refresh_get(&k); return k.state; }
static int said(const char *what) { int n = 0; for (const char *p = g_log; (p = strstr(p, what)); p++) n++; return n; }

#define OWN "the display's event through a vi session of its own"
#define WINDOW "the display's event through the window's session"
/* never 0.1 s of waiting in any 5 s */
static int in_budget(void)
{
    for (int i = 1; i <= g_waits; i++) {
        double sum = 0;
        for (int j = i; j <= g_waits && g_wait_at[j][0] < g_wait_at[i][0] + MS(5000); j++) sum += g_wait_at[j][1] - g_wait_at[j][0];
        if (sum >= MS(100)) return 0;
    }
    return g_waits < 8192;
}
static int nothing_open(void) { return !g_events && !g_roots && !g_sessions && !g_displays; }

int main(int argc, char **argv)
{
    const char *how = argc > 1 ? argv[1] : "";
    /* FF7_PACE=0 without FF7_PERF: no stamp, no event, no wait; one line */
    setenv("FF7_PACE", "0", 1);
    nx_refresh_setup();
    ff7r_queue_stamp(1, 0);
    pump(3000);
    CHECK(!bgfx_nx_queued && !bgfx_nx_gpu_done && !g_gpu_reads && !g_calls && !g_waits && !ff7r_pace_on() && said("\n") == 1 &&
          said("nx: pace: FF7_PACE=0: off: where in a refresh the GPU is done with the frames is left to chance") == 1, "off");
    if (!strcmp(how, "default")) {   /* Switch 1's default: the lock, in a player's run: no FF7_PERF, and nothing set, or nonsense */
#define ON "the frame limiter holds the frames so that the GPU is done 6 ms after a refresh of the display\n"
        static const char *const on[][2] = { { "2", "nx: pace: FF7_PACE=1 (not understood, 0, 1 or alt: the default): " ON }, { "", "nx: pace: FF7_PACE=1 (unset: the default): " ON },
                                             { "1", "nx: pace: FF7_PACE=1: " ON }, { NULL, "nx: pace: FF7_PACE=1 (unset: the default): " ON } };
        for (int i = 0; i < 4; i++) {
            g_log[0] = 0;
            if (on[i][0]) setenv("FF7_PACE", on[i][0], 1);
            else unsetenv("FF7_PACE");
            nx_refresh_setup();
            CHECK(ff7r_pace_on() && !ff7r_pace_label() && bgfx_nx_queued && bgfx_nx_gpu_done == ff7r_gpu_done && said("\n") == 1 && said(on[i][1]) == 1, "case %d", i);
        }
        setenv("FF7_PERF", "1", 1);      /* the same in a measuring run */
        nx_refresh_setup();
        CHECK(ff7r_pace_on() && said(on[3][1]) == 2, "with FF7_PERF");
        unsetenv("FF7_PERF");
        nx_refresh_setup();
        g_log[0] = 0;
        pump(2000);
        ff7_rf_gpu g;
        ff7r_gpu_clock_get(&g);
        CHECK(state() == FF7_RF_GOOD && g_events == 1 && g.how == FF7_RF_GPU_READ && said("\n") == 3, "both clocks");
        pump(7000);
        /* docked to a TV at 59.94 Hz: held to it; at 50: not, and one line says so for as long as it stays */
        g_docked = 1; g_hz = 59.94;
        pump(3000);
        ff7_rf_clock k;
        ff7r_refresh_get(&k);
        CHECK(k.state == FF7_RF_GOOD && fabs(FREQ / k.period - 59.94) < 0.02 && said("nx: refresh: docked: measured anew") == 1, "%.3f Hz", FREQ / k.period);
        g_docked = 0; pump(20); g_docked = 1; g_hz = 50;
        pump(600000);
        CHECK(state() == FF7_RF_FAILED && said("about 50.00 Hz, more than 0.3% from 60 Hz: no refreshes counted, FF7_PACE holds nothing") == 1, "50 Hz");
        /* an hour with HOME or sleep every two minutes: nx.log has an end */
        g_docked = 0; g_hz = 60;
        for (int i = 0; i < 30; i++) {
            g_focus = AppletFocusState_Background; pump(1000);
            g_focus = AppletFocusState_InFocus; pump(119000);
            CHECK(state() == FF7_RF_GOOD, "back after %d", i);
        }
        CHECK(said("\n") == 40 && said("(the last line about it in this run)") == 1 && in_budget(), "%d lines", said("\n"));
        nx_refresh_pump(1);
        CHECK(nothing_open() && !strcmp(g_order, "EDS"), "closed: %s", g_order);
        printf("test_nx_refresh default: ok\n");
        return 0;
    }
    if (!strcmp(how, "pace")) {   /* FF7_PACE alone, without FF7_PERF */
        setenv("FF7_PACE", "alt", 1);
        g_log[0] = 0;
        nx_refresh_setup();
        CHECK(ff7r_pace_on() && bgfx_nx_queued && bgfx_nx_gpu_done == ff7r_gpu_done, "on");
        CHECK(said("nx: pace: FF7_PACE=alt: the frame limiter holds the frames so that the GPU is done 6 ms after a refresh (LOCK) or right at one, on "
                   "purpose (EDGE), in turns of 10 s, the one in use named on the screen\n") == 1, "said");
        pump(500);
        CHECK(state() == FF7_RF_GOOD && g_events == 1 && said(OWN " (vi:u), display id 3") == 1, "found");
        nx_refresh_pump(1);
        CHECK(nothing_open() && !strcmp(g_order, "EDS") && state() == FF7_RF_FAILED, "closed: %s", g_order);
        printf("test_nx_refresh pace: ok\n");
        return 0;
    }
    setenv("FF7_PERF", "1", 1);
    nx_refresh_setup();
    g_log[0] = 0;
    CHECK(bgfx_nx_queued && bgfx_nx_gpu_done == ff7r_gpu_done && !ff7r_pace_on(), "the stamps are in place");
    pump(1000);
    CHECK(!g_calls, "nothing before the first frame");
    CHECK(!g_gpu_reads, "the GPU's counter before the first frame");
    g_ff7_perf_on = 1;
    /* a picture: the frame's number and the window's flag go with it */
    ff7_rf_picture pic;
    while (ff7r_picture_take(&pic)) {}
    bgfx_nx_gl_frame = 77;
    g_window.consumer_running_behind = true;
    bgfx_nx_queued();
    bgfx_nx_gpu_done(77, 1, 2);
    CHECK(ff7r_picture_take(&pic) && pic.frame == 77 && pic.two == 1 && pic.at == (uint64_t)g_t, "the picture's number and its flag");
    if (!strcmp(how, "system")) {   /* no vi:u: once more with vi:s */
        g_no_u = 0xE15;             /* sm's 2021-0007 */
        pump(1000);
        CHECK(state() == FF7_RF_GOOD && !g_roots && !g_asked[0], "through vi:s");
        CHECK(said("a vi session of its own: smGetService(vi:u) failed (rc 0xe15, 2021-0007)") == 1 && said(OWN " (vi:s), display id 3") == 1, "said");
        nx_refresh_close();
        CHECK(nothing_open() && !strcmp(g_order, "EDS"), "closed: %s", g_order);
        printf("test_nx_refresh system: ok\n");
        return 0;
    }
    if (!strcmp(how, "display")) {   /* the display is refused there too, as on the console's shared session: the window's session, id 0 */
        g_no_display = 0x1272;
        pump(1000);
        CHECK(state() == FF7_RF_GOOD && !strcmp(g_asked, "0") && g_events == 1, "through the window's, ids %s", g_asked);
        CHECK(!g_roots && !g_sessions && !strcmp(g_order, "S"), "its own session is closed at once: %s", g_order);
        CHECK(said("a vi session of its own: OpenDisplay (vi:u) failed (rc 0x1272, 2114-0009)") == 1 && said(WINDOW ", display id 0 (a guess: not proven to be this display's)") == 1 && !said("vi:s"), "said");
        nx_refresh_pump(1);
        nx_refresh_close();
        CHECK(nothing_open() && !strcmp(g_order, "SE") && said("the display's event closed") == 1, "closed: %s", g_order);
        printf("test_nx_refresh display: ok\n");
        return 0;
    }
    if (!strcmp(how, "event")) {     /* the display opens, the event is refused: the window's session, with the id learnt */
        g_no_event = 0xA72;
        g_no_close = 0x472;
        pump(1000);
        CHECK(state() == FF7_RF_GOOD && !strcmp(g_asked, "3") && !g_sessions && !g_displays && !strcmp(g_order, "DS"), "ids %s, %s", g_asked, g_order);
        CHECK(said("a vi session of its own: GetDisplayVsyncEvent (vi:u) failed (rc 0xa72, 2114-0005)") == 1 && said(WINDOW ", display id 3") == 1, "said");
        CHECK(said("a vi session of its own: CloseDisplay failed (rc 0x472, 2114-0002)") == 1, "the failed close is said");
        nx_refresh_close();
        CHECK(nothing_open() && !strcmp(g_order, "DSE"), "closed: %s", g_order);
        printf("test_nx_refresh event: ok\n");
        return 0;
    }
    if (!strcmp(how, "ownsilent")) {   /* its own session gives an event that never signals: the window's, with the id learnt */
        g_dead = 1 << 8;
        g_no_close = 0x472;
        pump(9000);
        CHECK(state() == FF7_RF_GOOD && !strcmp(g_asked, "3") && !strcmp(g_order, "EDS") && g_events == 1 && !g_sessions, "ids %s, %s", g_asked, g_order);
        CHECK(said("a vi session of its own (vi:u), display id 3: the event did not signal in 4 waits of 20 ms (rc 0xea01, 2001-0117)") == 1 &&
              said(WINDOW ", display id 3 (OpenDisplay's)") == 1 && !said(OWN), "said");
        CHECK(said("a vi session of its own: CloseDisplay failed (rc 0x472, 2114-0002)") == 1, "the failed close is said");
        CHECK(in_budget(), "too much waiting");
        nx_refresh_pump(1);
        CHECK(nothing_open() && !strcmp(g_order, "EDSE"), "closed: %s", g_order);
        printf("test_nx_refresh ownsilent: ok\n");
        return 0;
    }
    if (!strcmp(how, "ids")) {         /* no display of its own; ids 0 and 1 refused, 2 works; 3 and 4 are not asked */
        g_no_display = 0x1272;
        g_no_window[0] = g_no_window[1] = 0x272;
        pump(1000);
        CHECK(state() == FF7_RF_GOOD && !strcmp(g_asked, "012") && !strcmp(g_order, "S") && g_events == 1, "ids %s, %s", g_asked, g_order);
        CHECK(said("the window's session, display id 0: GetDisplayVsyncEvent failed (rc 0x272, 2114-0001)") == 1 &&
              said("the window's session, display id 1: GetDisplayVsyncEvent failed") == 1 && said(WINDOW ", display id 2 (a guess: not proven to be this display's)") == 1, "said");
        /* asleep: the event is silent for a while. No new way is tried, and it goes on with this one */
        const int calls = g_calls;
        g_silent = 1;
        pump(30000);
        CHECK(state() == FF7_RF_FAILED && said("the display's event did not signal in 4 waits of 20 ms (rc 0xea01)") == 1, "asleep");
        g_focus = AppletFocusState_Background;
        pump(5000);
        g_focus = AppletFocusState_InFocus;
        g_docked = 1;
        pump(12000);
        g_silent = 0;
        pump(9000);
        CHECK(state() == FF7_RF_GOOD && g_calls == calls && !strcmp(g_order, "S") && !strcmp(g_asked, "012"), "the walk began again: %d calls", g_calls - calls);
        CHECK(in_budget(), "too much waiting");
        nx_refresh_close();
        CHECK(nothing_open() && !strcmp(g_order, "SE"), "closed: %s", g_order);
        printf("test_nx_refresh ids: ok\n");
        return 0;
    }
    if (!strcmp(how, "rate")) {        /* an event that signals, at 50 Hz: said, and no other way tried */
        g_hz = 50;
        pump(40000);
        CHECK(state() == FF7_RF_FAILED && !g_asked[0] && !g_order[0] && g_calls == 4, "ids %s", g_asked);
        CHECK(said("about 50.00 Hz, more than 0.3% from 60 Hz") == 1 && said(OWN) == 1 && in_budget(), "said");
        nx_refresh_close();
        CHECK(nothing_open() && !strcmp(g_order, "EDS"), "closed: %s", g_order);
        printf("test_nx_refresh rate: ok\n");
        return 0;
    }
    if (!strcmp(how, "refused")) {     /* everything is */
        g_no_session = 0x272;
        for (int i = 0; i < 5; i++) g_no_window[i] = 0x1272;
        pump(20000);
        CHECK(g_calls == 9 && nothing_open() && !g_waits && !g_order[0] && state() == FF7_RF_FAILED && !strcmp(g_asked, "01234"), "once: %d calls, ids %s", g_calls, g_asked);
        CHECK(said("a vi session of its own: GetDisplayService (vi:u) failed (rc 0x272, 2114-0001)") == 1 &&
              said("a vi session of its own: GetDisplayService (vi:s) failed (rc 0x272, 2114-0001)") == 1 &&
              said("the window's session, display id 4: GetDisplayVsyncEvent failed (rc 0x1272, 2114-0009)") == 1 &&
              said("no way left: the display's refreshes are not known: none counted, FF7_PACE holds nothing") == 1 && said("\n") == 8, "and said");
        nx_refresh_pump(1);
        nx_refresh_close();
        CHECK(!said("closed"), "there was nothing to close");
        printf("test_nx_refresh refused: ok\n");
        return 0;
    }
    if (!strcmp(how, "silent")) {      /* some refused, all others silent: each once, each closed, then nothing for the rest of the run */
        g_silent = 1;
        g_no_window[1] = g_no_window[4] = 0x272;
        pump(60000);
        CHECK(state() == FF7_RF_FAILED && !strcmp(g_asked, "30124") && nothing_open() && !strcmp(g_order, "EDSEEE"), "ids %s, %s", g_asked, g_order);
        CHECK(said("the event did not signal in 4 waits of 20 ms") == 4 && said("failed (rc 0x272") == 2 && said("no way left: ") == 1 && said("\n") == 7, "said");
        CHECK(g_waits == 16 && in_budget(), "%d waits", g_waits);
        const int calls = g_calls;
        g_silent = 0;
        g_focus = AppletFocusState_Background;
        pump(1000);
        g_focus = AppletFocusState_InFocus;
        pump(30000);
        CHECK(g_calls == calls && g_waits == 16 && state() == FF7_RF_FAILED && said("\n") == 7, "it went on");
        nx_refresh_close();
        CHECK(!strcmp(g_order, "EDSEEE") && !said("closed"), "there was nothing to close");
        printf("test_nx_refresh silent: ok\n");
        return 0;
    }
    if (!strcmp(how, "leave")) {       /* the game ends in the middle of the walk */
        g_silent = 1;
        while (!g_waits) nx_refresh_pump(0), g_t += MS(10);
        CHECK(g_events == 1 && g_sessions == 1, "in the middle");
        nx_refresh_close();
        CHECK(nothing_open() && !strcmp(g_order, "EDS"), "closed: %s", g_order);
        const int calls = g_calls;
        pump(9000);
        CHECK(g_calls == calls && nothing_open(), "nothing after it");
        printf("test_nx_refresh leave: ok\n");
        return 0;
    }
    if (!strcmp(how, "gpu")) {         /* the GPU's counter */
        ff7_rf_gpu g;
        pump(500);
        ff7r_gpu_clock_get(&g);
        CHECK(g_gpu_reads == 3 && g.how == FF7_RF_GPU_READ, "read with the first clock: %d", g_gpu_reads);
        CHECK(fabs((double)ff7_rf_gpu_tick(&g, (uint64_t)(g_gpu0 + 1.5e9 * 32)) - 1.5e9) < 2, "a stamp's tick");
        CHECK(said("nx: refresh: the GPU's counter: read in 0.030 ms\n") == 1, "said");
        /* one slow call of three: the best counts, and the reading is exact */
        g_read_ms[0] = 3;
        g_read_ms[2] = 0.09;
        pump(20000);
        ff7r_gpu_clock_get(&g);
        CHECK(g_gpu_reads >= 12 && g_gpu_reads <= 18 && fabs((double)ff7_rf_gpu_tick(&g, (uint64_t)(g_gpu0 + 1.5e9 * 32)) - 1.5e9) < 2, "%d reads", g_gpu_reads);
        CHECK(said("the GPU's counter") == 1, "nothing more to say");
        /* all slow, then refused: the last good one stays, each said once */
        const uint64_t kept = g.stamp;
        g_read_ms[0] = g_read_ms[1] = g_read_ms[2] = 0.2;
        pump(12000);
        ff7r_gpu_clock_get(&g);
        CHECK(g.how == FF7_RF_GPU_READ && g.stamp == kept, "kept");
        CHECK(said("the GPU's counter: the best of 3 readings took 0.200 ms, more than 0.1: the last reading stays in use\n") == 1, "said once");
        g_no_gpu = 0x35B;
        const int before = g_gpu_reads;
        pump(12000);
        CHECK(said("the GPU's counter: nvGpuGetTimestamp failed (rc 0x35b, 2347-0001): the last reading stays in use\n") == 1, "said once");
        CHECK(g_gpu_reads - before <= 3, "one call a round when it fails: %d", g_gpu_reads - before);
        /* HOME, and it still fails: that one is forgotten, and the end is worked out */
        g_focus = AppletFocusState_Background;
        pump(1000);
        ff7r_gpu_clock_get(&g);
        CHECK(g.how == FF7_RF_GPU_NONE, "forgotten");
        g_focus = AppletFocusState_InFocus;
        pump(1000);
        ff7r_gpu_clock_get(&g);
        CHECK(g.how == FF7_RF_GPU_GUESS && state() == FF7_RF_GOOD, "worked out: %d", g.how);
        pump(12000);
        CHECK(said("the GPU's counter: nvGpuGetTimestamp failed (rc 0x35b, 2347-0001): the GPU's end is worked out from the queue calls, to about 0.5 ms\n") == 1, "said, once");
        /* it works again, from another start (sleep): said, with how far it moved */
        g_no_gpu = 0;
        g_read_ms[0] = g_read_ms[1] = g_read_ms[2] = 0.03;
        g_gpu0 -= MS(250) * 32;
        pump(6000);
        ff7r_gpu_clock_get(&g);
        CHECK(g.how == FF7_RF_GPU_READ && fabs((double)ff7_rf_gpu_tick(&g, (uint64_t)(g_gpu0 + 1.5e9 * 32)) - 1.5e9) < 2, "read again");
        CHECK(said("the GPU's counter: read in 0.030 ms\n") == 2 && said("the GPU's counter: +250.00 ms off the reading before\n") == 1, "the jump is said");
        /* a dock change: read anew */
        const int reads = g_gpu_reads;
        g_docked = 1;
        nx_refresh_pump(0);
        ff7r_gpu_clock_get(&g);
        CHECK(g.how == FF7_RF_GPU_NONE, "docked");
        pump(1000);
        CHECK(g_gpu_reads == reads + 3 && said("off the reading before") == 1, "%d", g_gpu_reads - reads);
        CHECK(in_budget(), "too much waiting");
        /* the teardown begins right after a round, when a reading is due: it is not made */
        for (int again = 0; again < 2; again++) {
            const int all = g_gpu_reads, waits = g_waits;
            for (; g_waits < waits + 3; g_t += MS(10)) nx_refresh_pump(0);
            g_leaving = again;
            nx_refresh_pump(again);
            CHECK(g_gpu_reads == all + (again ? 0 : 3), "%d", g_gpu_reads - all);
        }
        const int all = g_gpu_reads;
        pump(9000);
        CHECK(g_gpu_reads == all && nothing_open(), "after the teardown began");
        printf("test_nx_refresh gpu: ok\n");
        return 0;
    }
    pump(500);
    CHECK(state() == FF7_RF_GOOD && g_calls == 4 && !g_roots && g_sessions == 1 && g_displays == 1 && g_events == 1 && !g_asked[0], "found; the session is kept");
    pump(40000);
    CHECK(said(" 60.0000 Hz (16.6667 ms, ") == 2 && said("the GPU's counter: read in ") == 1 && said("\n") == 4, "how, the rate twice, the GPU's counter, and no more");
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
    g_leaving = 1;
    nx_refresh_pump(1);
    CHECK(nothing_open() && !strcmp(g_order, "EDS") && state() == FF7_RF_FAILED && said("the display's event closed, and its vi session") == 1, "closed: %s", g_order);
    pump(9000);
    nx_refresh_close();
    CHECK(g_waits == waits && said("the display's event closed") == 1, "once");
    CHECK(in_budget(), "too much waiting");
    CHECK(g_calls == 5 && !strcmp(g_order, "EDS"), "one open and one close in the whole run: %d calls", g_calls);
    printf("test_nx_refresh: %d checks passed\n", g_checks);
    return 0;
}
