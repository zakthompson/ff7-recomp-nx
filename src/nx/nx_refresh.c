/* nx_refresh.c - see nx_refresh.h. The rules are src/host/ff7_refresh.h's; what is found goes to the other threads through
 * src/host/ff7_refresh.c.
 *
 * The signal is vi's GetDisplayVsyncEvent. libnx's vi session is the game window's: "Default" is open there already, and a second
 * OpenDisplay is refused (0x1272 on the console). What works is not known, so a run walks through a fixed list, one way at a pump step,
 * each asked once, until one gives an event that signals (FF7_RF_MISSES waits decide, in ff7_refresh.h's budget):
 *   1. a vi session of its own (vi:u, or vi:s when that one is refused), where the display is opened for it. Whether the event
 *      outlives that session is not known, so it stays open as long as the event is used;
 *   2. the window's session, by the display's id: the one OpenDisplay gave in 1, if it did, then 0 to 4. Nothing is opened or closed
 *      there: the window holds its reference from before main (__appInit's __nx_win_init; a failure there ends the program) until
 *      __appExit, so no viInitialize is needed.
 * What a way opened is closed before the next one. Once an event has signalled the walk is over for good: if it falls silent later
 * (sleep, a dock change), or its rate is of no use, no other way is tried.
 * The GPU's counter (S1c Task 38): nvGpuGetTimestamp, an ioctl on /dev/nvhost-ctrl-gpu. libnx keeps that device's file and the nv
 * service's sessions; the OpenGL driver opened them (nvInitialize, nvGpuInit: src/nx/libdrm_nouveau/source/nouveau.c) before the
 * first queue call and closes them when it goes, late in the game's teardown. So nothing is opened or closed here, and it is read
 * at the beginning of a pump step alone, which has just been told that no teardown has begun: no wait lies in between.
 *
 * nx_refresh_close closes the event, then the display and the session of its own. It is an IPC session, and none may be held across
 * __appExit: nx_main calls it on every way out, as nx_perf_apm_restore. Everything here runs on the main thread; nothing runs at exit. */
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
extern uint32_t bgfx_nx_gl_frame;       /* ... nx-0012 */
extern void (*bgfx_nx_gpu_done)(uint32_t frame, uint64_t begin, uint64_t end);

static int g_wanted;                    /* FF7_PACE (Switch 1's default) or FF7_PERF=1 */
static int g_begun, g_open;             /* the walk began; there is an event */
static unsigned g_way;                  /* the ways tried so far (k_ways) */
static int g_signalled;                 /* an event signalled: the walk is over */
static int g_none;                      /* all ways used up */
static char g_through[72];              /* the way in use, for the log */
static Event g_event;
static int g_own;                       /* ... through a session of its own, which is open with its display */
static Service g_vi;                    /* that session (IApplicationDisplayService) */
static u64 g_display_id;                /* what its OpenDisplay gave */
static int g_learnt;                    /* ... and it did */
static int g_guess;                     /* the way in use asked for another id */
static ff7_rf g_rf;
static int g_away, g_docked;            /* not in focus; the operation mode the clock belongs to */
static uint64_t g_seen;                 /* the pump's last look */
static int g_bad;                       /* the failure said last (FF7_RF_*), 0 when all is well */
static int g_gpu_due;                   /* a round of samples is done: the GPU's counter is read at the next step */
static ff7_rf_gpu g_gpu;                /* the last good reading, to compare the next one with */
static int g_gpu_bad;                   /* why the last one was none, GPU_FAILED or GPU_WIDE, and GPU_GUESS if none is left; 0 */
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

/* bgfx's render thread, after each eglSwapBuffers: that call left in the window whether two pictures wait in the display's queue */
static void queued(void) { ff7r_queue_stamp(bgfx_nx_gl_frame, nwindowIsConsumerRunningBehind(nwindowGetDefault())); }

void nx_refresh_setup(void)
{
    const char *e = getenv("FF7_PACE");
    int bad = 0;
    const int pace = ff7_knob(e, FF7_PACE_DEFAULT, &bad), perf = ff7r_perf_requested();
    const char *how = bad ? " (not understood, 0, 1 or alt: the default)" : e && *e ? "" : " (unset: the default)";
    static const char *const text[] = {
        "0%s: off: where in a refresh the GPU is done with the frames is left to chance",
        "1%s: the frame limiter holds the frames so that the GPU is done %.0f ms after a refresh of the display",
        "alt%s: the frame limiter holds the frames so that the GPU is done %.0f ms after a refresh (LOCK) or right at one, on purpose (EDGE), in "
        "turns of 10 s, the one in use named on the screen",
    };
    char line[256];
    snprintf(line, sizeof line, text[pace], how, FF7_PACE_LOCK_MS);
    nx_logf("nx: pace: FF7_PACE=%s", line);
    ff7r_pace_set(pace, perf || pace == FF7_KNOB_ALT ? FF7_PACE_LINES : FF7_PACE_LINES_PLAY);
    if (!pace && !perf) return;
    g_wanted = 1;
    __atomic_store_n(&bgfx_nx_queued, queued, __ATOMIC_RELEASE);
    __atomic_store_n(&bgfx_nx_gpu_done, ff7r_gpu_done, __ATOMIC_RELEASE);
}

#define RC_FORMAT "%04u-%04u"   /* as the console shows it */
#define RC_PARTS(rc) 2000u + ((unsigned)(rc) & 0x1FFu), (unsigned)(rc) >> 9 & 0x1FFFu
static void failed(const char *way, const char *step, Result rc)
{
    say("%s: %s failed (rc 0x%x, " RC_FORMAT ")", way, step, (unsigned)rc, RC_PARTS(rc));
}

#define OWN "a vi session of its own"
/* The service `name`'s IApplicationDisplayService into g_vi: GetDisplayService is command 0 of vi:u and 1 of vi:s, and its input is
 * the same number. The root session is not kept. */
static int open_session(const char *name, u32 kind)
{
    char step[48];
    Service root;
    snprintf(step, sizeof step, "smGetService(%s)", name);
    Result rc = smGetService(&root, name);
    if (R_SUCCEEDED(rc)) {
        snprintf(step, sizeof step, "GetDisplayService (%s)", name);
        rc = serviceDispatchIn(&root, kind, kind, .out_num_objects = 1, .out_objects = &g_vi);
        serviceClose(&root);
    }
    if (R_FAILED(rc)) failed(OWN, step, rc);
    return R_SUCCEEDED(rc);
}

/* The display and the session of its own; what CloseDisplay said, with a line when it failed. */
static Result close_session(int display)
{
    const Result rc = display ? serviceDispatchIn(&g_vi, 1020, g_display_id) : 0;   /* CloseDisplay: this session's */
    serviceClose(&g_vi);
    g_own = 0;
    if (R_FAILED(rc)) failed(OWN, "CloseDisplay", rc);
    return rc;
}

/* 1. */
static int open_own(void)
{
    const char *name = "vi:u";
    if (!open_session(name, 0) && !open_session(name = "vi:s", 1)) return 0;
    char step[48];
    static const ViDisplayName display = { "Default" };
    Handle h = INVALID_HANDLE;
    snprintf(step, sizeof step, "OpenDisplay (%s)", name);
    Result rc = serviceDispatchInOut(&g_vi, 1010, display, g_display_id);
    g_learnt = R_SUCCEEDED(rc);
    if (g_learnt) {
        snprintf(step, sizeof step, "GetDisplayVsyncEvent (%s)", name);
        rc = serviceDispatchIn(&g_vi, 5202, g_display_id, .out_handle_attrs = { SfOutHandleAttr_HipcCopy }, .out_handles = &h);
    }
    if (R_FAILED(rc)) {
        failed(OWN, step, rc);
        close_session(g_learnt);
        return 0;
    }
    eventLoadRemote(&g_event, h, true);
    g_own = 1;
    snprintf(g_through, sizeof g_through, OWN " (%s), display id %llu", name, (unsigned long long)g_display_id);
    return 1;
}

/* 2. */
static int open_window(u64 id)
{
    ViDisplay d = { 0 };
    d.display_id = id;
    d.initialized = true;
    snprintf(g_through, sizeof g_through, "the window's session, display id %llu", (unsigned long long)id);
    const Result rc = viGetDisplayVsyncEvent(&d, &g_event);
    if (R_FAILED(rc)) failed(g_through, "GetDisplayVsyncEvent", rc);
    return R_SUCCEEDED(rc);
}

/* The event, and what it came through; what CloseDisplay said (0: it had no display of its own). */
static Result close_event(void)
{
    g_open = 0;
    eventClose(&g_event);
    return g_own ? close_session(1) : 0;
}

static void gpu_forget(void) { ff7r_gpu_clock_put(&(ff7_rf_gpu){ FF7_RF_GPU_NONE, 0, 0 }); g_gpu_due = 0; }

/* The GPU's counter and the CPU's at one moment, the closest of three tries. In play after each round of samples. A reading that failed
 * or took too long leaves the one before in use; without one the GPU's end is worked out from the queue calls. */
enum { GPU_FAILED = 1, GPU_WIDE = 2, GPU_GUESS = 4 };
static void read_gpu(void)
{
    const double ms = (double)armGetSystemTickFreq() / 1000.0;
    ff7_rf_gpu was, now = { FF7_RF_GPU_READ, 0, 0 };
    Result rc = 0;
    u64 best = 0;
    ff7r_gpu_clock_get(&was);
    g_gpu_due = 0;
    for (int i = 0; i < 3 && R_SUCCEEDED(rc); i++) {
        u64 stamp = 0;
        const u64 t0 = armGetSystemTick();
        rc = nvGpuGetTimestamp(&stamp);
        const u64 took = armGetSystemTick() - t0;
        if (R_FAILED(rc) || (i && took >= best)) continue;
        best = took;
        now.tick = t0 + took / 2;
        now.stamp = stamp;
    }
    const int why = R_FAILED(rc) ? GPU_FAILED : (double)best > FF7_RF_GPU_WIDE_MS * ms ? GPU_WIDE : 0;
    const int bad = why && was.how != FF7_RF_GPU_READ ? why | GPU_GUESS : why;
    if (bad) {
        const char *use = bad & GPU_GUESS ? "the GPU's end is worked out from the queue calls, to about 0.5 ms" : "the last reading stays in use";
        if (bad & GPU_GUESS) ff7r_gpu_clock_put(&(ff7_rf_gpu){ FF7_RF_GPU_GUESS, 0, 0 });
        if (bad == g_gpu_bad) return;   /* said */
        if (why == GPU_FAILED) say("the GPU's counter: nvGpuGetTimestamp failed (rc 0x%x, " RC_FORMAT "): %s", (unsigned)rc, RC_PARTS(rc), use);
        else say("the GPU's counter: the best of 3 readings took %.3f ms, more than %.1f: %s", (double)best / ms, FF7_RF_GPU_WIDE_MS, use);
    } else {
        const double moved = g_gpu.how ? (double)(int64_t)(now.tick - ff7_rf_gpu_tick(&g_gpu, now.stamp)) / ms : 0;
        if (!g_gpu.how || g_gpu_bad) say("the GPU's counter: read in %.3f ms", (double)best / ms);
        if (fabs(moved) > FF7_RF_GPU_MOVED_MS) say("the GPU's counter: %+.2f ms off the reading before", moved);
        ff7r_gpu_clock_put(&now);
        g_gpu = now;
    }
    g_gpu_bad = bad;
}

static void restart(uint64_t now)
{
    ff7r_refresh_drop(FF7_RF_SEARCH);
    gpu_forget();
    ff7_rf_start(&g_rf, (double)armGetSystemTickFreq(), now);
    g_bad = 0;
}

enum { WAY_OWN = -2, WAY_LEARNT = -1 };   /* others: the window's session with this display id */
static const signed char k_ways[] = { WAY_OWN, WAY_LEARNT, 0, 1, 2, 3, 4 };

/* The next way of the list, one at a pump step. */
static void next_way(uint64_t now)
{
    while (g_way < sizeof k_ways) {
        const int way = k_ways[g_way++];
        if (way == WAY_LEARNT ? !g_learnt : way >= 0 && g_learnt && g_display_id == (u64)way) continue;   /* none, or asked already */
        g_guess = way >= 0;
        g_open = way == WAY_OWN ? open_own() : open_window(way == WAY_LEARNT ? g_display_id : (u64)way);
        if (g_open) restart(now);
        return;
    }
    g_none = 1;
    ff7r_refresh_drop(FF7_RF_FAILED);
    say("no way left: the display's refreshes are not known: none counted, FF7_PACE holds nothing");
}

static void result(int what, const ff7_rf_clock *k, Result rc)
{
    if (what == FF7_RF_SILENT && !g_signalled) {   /* this way's event is of no use: the next one, at a later step */
        say("%s: the event did not signal in %d waits of %d ms (rc 0x%x, " RC_FORMAT ")", g_through, FF7_RF_MISSES, FF7_RF_WAIT_MS,
            (unsigned)rc, RC_PARTS(rc));
        close_event();
        return;
    }
    if (what == FF7_RF_CLOCK) {
        ff7r_refresh_put(k);
        g_bad = 0;
        g_gpu_due = 1;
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
    if (g_none) return;
    if (!g_begun) {
        g_begun = 1;
        g_docked = docked;
        g_seen = now;
        restart(now);
    }
    if (appletGetFocusState() != AppletFocusState_InFocus) {
        if (!g_away) { ff7r_refresh_drop(FF7_RF_SEARCH); gpu_forget(); }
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
    if (g_gpu_due) { read_gpu(); return; }
    if (!g_open) { next_way(now); return; }
    if (!ff7_rf_due(&g_rf, now)) return;
    eventClear(&g_event);
    const uint64_t t0 = armGetSystemTick();
    const Result rc = eventWait(&g_event, FF7_RF_WAIT_MS * 1000000ull);
    const uint64_t t1 = armGetSystemTick();
    if (R_SUCCEEDED(rc) && !g_signalled) {
        g_signalled = 1;
        say("the display's event through %s%s", g_through, g_own ? "" : g_guess ? " (a guess: not proven to be this display's)" : " (OpenDisplay's)");
    }
    ff7_rf_clock k;
    const int what = ff7_rf_sample(&g_rf, t0, t1, R_SUCCEEDED(rc), &k);
    if (what != FF7_RF_MORE) result(what, &k, rc);
    g_seen = armGetSystemTick();
}

void nx_refresh_close(void)
{
    g_wanted = 0;                       /* the pump opens nothing any more */
    if (!g_open) return;
    ff7r_refresh_drop(FF7_RF_FAILED);
    const int own = g_own;
    const Result rc = close_event();
    if (own) nx_logf("nx: refresh: the display's event closed, and its vi session (CloseDisplay rc 0x%x)", (unsigned)rc);
    else nx_logf("nx: refresh: the display's event closed");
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
