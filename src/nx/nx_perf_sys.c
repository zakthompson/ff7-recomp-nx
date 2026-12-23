/* nx_perf_sys.c - the console's side of FF7_PERF=1 (src/host/ff7_perf.h, src/nx/nx_perf.h): the once-per-window sys
 * line's numbers. The game NRO only (nx_game_main): it calls into ff7_core.
 *
 *   - threads' CPU time: each thread samples itself (svcGetInfo ThreadTickCount on CUR_THREAD_HANDLE, total over the
 *     cores): the game thread at the window's end, the render thread about once a second (bgfx probe), the feeder every
 *     100 blocks (ff7_audio_out_audren.c), the main thread's pump once a second;
 *   - cores' idle time: svcGetInfo IdleTickCount reads the calling thread's own core only, so each core has one
 *     sampler: the game thread core 1, the feeder core 2, the pump core 0 (each only when it runs on that core);
 *   - clocks, the apm performance configuration and the operation mode: read on the pump every 5 s, each service
 *     opened and closed inside nx_perf_sys_pump's reading function; none once an exit has begun;
 *   - FF7_PERF_APM_ALT (the battle GPU clock experiment): the game thread counts battles from the mode, the pump sets
 *     the configuration at a battle's entry and restores the stock one when it ends (or the game's teardown begins,
 *     or nx_main exits), each apm call opening and closing its session;
 *   - FF7_GL_NOFINISH (Switch 1; independent of FF7_PERF): bgfx's flip() skips its glFinish while bgfx_nx_gl_nofinish
 *     (patches/bgfx/nx-0006) is set: set once here for "1" (Switch 1's default since S1c Task 9); for "alt" the game
 *     thread sets it at each battle's entry and end (the same battle count), and the pump logs each battle's choice;
 *   - FF7_GL_BUFRING (Switch 1; independent of FF7_PERF; default 1): bgfx writes each dynamic buffer update through a
 *     ring of 3 GL buffers while bgfx_nx_gl_bufring (patches/bgfx/nx-0007) is set: set once here;
 *   - FF7_GL_TRANSIENT_RING (Switch 1; independent of FF7_PERF; default 1): bgfx writes each frame's transient buffer
 *     update through a ring of 3 GL buffers while bgfx_nx_gl_tring (patches/bgfx/nx-0008) is set: set once here;
 *   - FF7_GL_LOAD_DRAIN (Switch 1; independent of FF7_PERF; default 1): FFNx waits for a load's texture uploads inside
 *     the load frame while bgfx_nx_gl_load_drain (patches/bgfx/nx-0009) is set: set once here;
 *   - FF7_GL_BOCACHE (Switch 1; independent of FF7_PERF; default 1): the driver keeps its deleted buffers while
 *     nx_gl_bocache (nx_gl_bocache.h) is set, and bgfx sends the uploads it has every 32 or 2 MB while
 *     bgfx_nx_gl_upload_flush (patches/bgfx/nx-0010) is: both set once here;
 *   - FF7_BATTLE_CLOCK and FF7_MAP_CLOCK (S1c Tasks 14 and 36, Switch 1; independent of FF7_PERF; default 2): the battle
 *     clock policy, in battles and on the world map while Advanced lighting draws it. The game thread decides each drawn
 *     frame which configuration is wanted (nx_perf.h nx_bclk: the battle count above, the game's mode, and whether the
 *     frame was late, from its interval and the frame limiter's stamps) and publishes it in one atomic; the pump carries
 *     it out through the same held apm reference as the experiment, logs each battle's and each map visit's line at its
 *     end, and nx_perf_apm_restore puts stock back on every exit path;
 *   - the render thread's placement: its core and its time on each core, sampled with its CPU time.
 * The samples are published through a sequence count per slot (one writer each), read on the game thread when the
 * window's sys line is formatted (nx_perf_sys_put, called by nx_frames_tick). Nothing here logs from another thread
 * than the pump (and nx_main's exit paths, on the same main thread), holds a service past an exit path, makes a thread
 * or runs at exit. */
#include "nx_frames.h"
#include "nx_gl_bocache.h"
#include "nx_log.h"
#include "nx_perf.h"
#include "nx_perf_sys.h"
#include "ff7_load_drain.h"
#include "ff7_perf.h"
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <switch.h>

/* a (value, tick) pair with one writer and a reader on another thread */
typedef struct { _Atomic uint32_t seq; _Atomic uint64_t v, at; } sample_t;

static void sample_put(sample_t *s, uint64_t v, uint64_t at)
{
    const uint32_t q = atomic_load_explicit(&s->seq, memory_order_relaxed);
    atomic_store_explicit(&s->seq, q + 1, memory_order_relaxed);
    atomic_thread_fence(memory_order_release);
    atomic_store_explicit(&s->v, v, memory_order_relaxed);
    atomic_store_explicit(&s->at, at, memory_order_relaxed);
    atomic_store_explicit(&s->seq, q + 2, memory_order_release);
}

static int sample_get(sample_t *s, uint64_t *v, uint64_t *at)
{
    for (int tries = 0; tries < 8; tries++) {
        const uint32_t q = atomic_load_explicit(&s->seq, memory_order_acquire);
        if (q & 1) continue;
        *v = atomic_load_explicit(&s->v, memory_order_relaxed);
        *at = atomic_load_explicit(&s->at, memory_order_relaxed);
        atomic_thread_fence(memory_order_acquire);
        if (atomic_load_explicit(&s->seq, memory_order_relaxed) == q) return q != 0;
    }
    return 0;
}

static sample_t g_thr[FF7R_PERF_THR_N];   /* each thread's own CPU ticks */
static sample_t g_rt_core_ticks[3];        /* the render thread's CPU ticks on cores 0..2 */
static atomic_int g_rt_core = -1;          /* the core the render thread was on at its last sample */
static sample_t g_idle[3];                 /* cores 0..2: their idle threads' ticks */
static _Atomic uint32_t g_thr_rc;          /* the first failed ThreadTickCount read (0 none) */
static _Atomic uint32_t g_idle_rc;
/* the game thread's previous window's samples */
static uint64_t g_prev_thr_v[FF7R_PERF_THR_N], g_prev_thr_at[FF7R_PERF_THR_N];
static uint64_t g_prev_idle_v[3], g_prev_idle_at[3];
static uint64_t g_prev_rtc_v[3], g_prev_rtc_at[3];
static int g_said_rc;
static atomic_uint g_role[FF7R_PERF_THR_N];   /* the handle of the thread that samples itself as each */

int nx_perf_sys_role(uint32_t handle)
{
    for (int i = 0; i < FF7R_PERF_THR_N; i++) if (handle && atomic_load(&g_role[i]) == handle) return i;
    return -1;
}

/* the pump's last read: clocks in MHz (-1 unknown), the apm configuration, docked (-1 unknown) */
static _Atomic int g_clk[3] = { -1, -1, -1 };
static _Atomic uint32_t g_apm_conf;
static _Atomic int g_docked = -1;

/* the calling thread's CPU ticks into its slot, and its core's idle ticks when it is that core's sampler */
static void sample_self(int which)
{
    if (which < 0 || which >= FF7R_PERF_THR_N) return;
    atomic_store(&g_role[which], threadGetCurHandle());
    const uint64_t info = hosversionAtLeast(13, 0, 0) ? (uint64_t)InfoType_ThreadTickCount
                                                      : (uint64_t)InfoType_ThreadTickCountDeprecated;
    u64 v = 0;
    Result rc = svcGetInfo(&v, (u32)info, CUR_THREAD_HANDLE, TickCountInfo_Total);
    const uint64_t now = armGetSystemTick();
    if (R_SUCCEEDED(rc)) sample_put(&g_thr[which], v, now);
    else { uint32_t z = 0; atomic_compare_exchange_strong(&g_thr_rc, &z, (uint32_t)rc); }
    if (which == FF7R_PERF_THR_RENDER) {   /* where it runs: its core now, its time per core (the subtype is the core) */
        atomic_store_explicit(&g_rt_core, (int)svcGetCurrentProcessorNumber(), memory_order_relaxed);
        for (int c = 0; c < 3; c++) {
            u64 t = 0;
            if (R_SUCCEEDED(svcGetInfo(&t, (u32)info, CUR_THREAD_HANDLE, (u64)c))) sample_put(&g_rt_core_ticks[c], t, now);
        }
    }
    static const int core_of[FF7R_PERF_THR_N] = { 1, -1, 0, 2 };   /* game, render (none), main, feeder */
    const int want = core_of[which];
    if (want < 0) return;
    const u32 core = svcGetCurrentProcessorNumber();
    if ((int)core != want) return;
    u64 idle = 0;
    rc = svcGetInfo(&idle, InfoType_IdleTickCount, INVALID_HANDLE, TickCountInfo_Total);
    if (R_SUCCEEDED(rc) && svcGetCurrentProcessorNumber() == core) sample_put(&g_idle[want], idle, armGetSystemTick());
    else if (R_FAILED(rc)) { uint32_t z = 0; atomic_compare_exchange_strong(&g_idle_rc, &z, (uint32_t)rc); }
}

void nx_perf_sys_start(void)
{
    __atomic_store_n(&ff7r_perf_thread_sampler, sample_self, __ATOMIC_RELEASE);
    sample_self(FF7R_PERF_THR_GAME);
}

/* ---- the pump ---- */

/* clocks (clkrst, pcv before 8.0.0: nx_frames_read_clocks), the apm configuration of the current performance mode,
 * the operation mode; every service opened and closed here */
static void read_sys(void)
{
    unsigned mhz[3];
    const char *via;
    nx_frames_read_clocks(mhz, &via);
    for (int i = 0; i < 3; i++) atomic_store(&g_clk[i], mhz[i] ? (int)mhz[i] : -1);
    uint32_t conf = 0;
    Result rc = apmInitialize();
    if (R_SUCCEEDED(rc)) {
        ApmPerformanceMode pm = ApmPerformanceMode_Invalid;
        rc = apmGetPerformanceMode(&pm);
        if (R_SUCCEEDED(rc)) rc = apmGetPerformanceConfiguration(pm, &conf);
        apmExit();
    }
    atomic_store(&g_apm_conf, R_SUCCEEDED(rc) ? conf : 0);
    atomic_store(&g_docked, appletGetOperationMode() == AppletOperationMode_Console ? 1 : 0);
}

/* ---- FF7_PERF_APM_ALT: the battle GPU clock experiment ---- */

/* The state machine is nx_perf.h's (pure, host-tested); this carries out its actions on the main thread. While a
 * configuration other than stock is set, this file holds a reference on the apm session (apm_hold, from the set until
 * stock is back on it, then apm_release), so Horizon cannot see the session close while the raised clock is meant to
 * hold. libnx's apmInitialize/apmExit are refcounted (a mutex-guarded count; under title takeover the applet holds
 * one for the whole run), so the reference is the same ISession the 5 s reads use. Every exit path releases it:
 * nx_perf_apm_restore runs before exit(), main's return and both svcExitProcess calls, so nothing is held across
 * __appExit. */
static nx_perf_apm g_apm;               /* main thread */
static int g_held;                      /* main thread: this file's apm reference is held */
static int g_said_off;
static atomic_int g_armed;              /* the experiment runs (the game thread counts battles) */
static atomic_uint g_battle_k;          /* game thread: the current or last battle's number */
static atomic_int g_battle_in;          /* game thread: in a battle */
static _Atomic uint32_t g_effect;       /* main thread: the configuration in effect for the windows' tag (0 docked) */
static nx_perf_battle g_battle;         /* game thread */

static const char *clocks_of(uint32_t conf)
{
    const nx_perf_apm_conf *c = nx_perf_apm_find(conf);
    return c ? c->clocks : "?";
}

/* this file's reference on the apm session; apm_release drops it (tests/nx/test_service_balance_guard.py's PAIRS) */
static Result apm_hold(void)
{
    const Result rc = apmInitialize();
    if (R_SUCCEEDED(rc)) g_held = 1;
    return rc;
}

static void apm_release(void)
{
    if (!g_held) return;
    g_held = 0;
    apmExit();
}

/* the stock (Normal mode) configuration, read once before the game starts: its own open and close. A raised one left behind
 * (nx_bclk_stock_of) is set back at once, and never becomes this run's stock. */
static Result apm_read_normal(uint32_t *conf)
{
    Result rc = apmInitialize();
    if (R_FAILED(rc)) return rc;
    rc = apmGetPerformanceConfiguration(ApmPerformanceMode_Normal, conf);
    if (R_SUCCEEDED(rc) && nx_bclk_stock_of(*conf) != *conf) {
        const uint32_t left = *conf;
        *conf = nx_bclk_stock_of(left);
        const Result set = apmSetPerformanceConfiguration(ApmPerformanceMode_Normal, *conf);
        nx_logf("nx: battle clock: the last run ended with 0x%08X (%s MHz) in place: set back to the stock 0x%08X (%s MHz), rc 0x%x",
                (unsigned)left, clocks_of(left), (unsigned)*conf, clocks_of(*conf), (unsigned)set);
    }
    apmExit();
    return rc;
}

void nx_perf_apm_setup(void)
{
    const char *e = getenv("FF7_PERF_APM_ALT");
    if (!e || !*e) return;
    uint32_t v = 0;
    const nx_perf_apm_conf *c = nx_perf_apm_parse(e, &v) ? nx_perf_apm_find(v) : NULL;
    if (!c || !c->alt_ok) {
        char allow[160];
        nx_perf_apm_allow_text(allow, sizeof allow);
        nx_logf("nx: perf: apm: FF7_PERF_APM_ALT=%s refused: not a handheld configuration on the allow-list (%s); the "
                "battle clock experiment is off", e, allow);
        return;
    }
    uint32_t stock = 0;
    const Result rc = apm_read_normal(&stock);
    if (R_FAILED(rc)) {
        nx_logf("nx: perf: apm: reading the handheld configuration failed (rc 0x%x): the battle clock experiment is off",
                (unsigned)rc);
        return;
    }
    nx_perf_apm_init(&g_apm, v, stock);
    atomic_store(&g_armed, 1);
    nx_frames_apm_armed();
    nx_logf("nx: perf: apm: FF7_PERF_APM_ALT=0x%08X (%s MHz): handheld, battles 2, 4, 6, ... run at it, the others at "
            "the stock 0x%08X (%s MHz); docked, nothing is set", (unsigned)v, c->clocks, (unsigned)stock, clocks_of(stock));
}

/* ---- FF7_BATTLE_CLOCK, FF7_MAP_CLOCK: the battle clock policy (Switch 1) ---- */

/* The game thread's machine (nx_bclk) decides; it publishes the battle's or map visit's number, its want, whether it began
 * docked, the late frames in the window and its frame counts in one word, g_bclk_pub (nx_perf.h nx_bclk_pack). The pump's
 * machine (nx_bclk_apm) carries it out on the main thread and says a failed apm call back through g_bclk_stop, after
 * which the game thread wants stock for the rest of the run. */
static int g_bclk_on;                   /* the policy runs: written by nx_perf_bclk_setup before the game thread starts */
static nx_bclk_apm g_bc;                /* main thread */
static _Atomic uint64_t g_bclk_pub;     /* game thread -> pump */
static atomic_int g_bclk_stop;          /* pump -> game thread: an apm call failed */

static uint64_t us_of(uint64_t ticks) { return armTicksToNs(ticks) / 1000; }

/* FFNx's ff7_fps_limiter once its config is read (0: "Original"), else -1: src/ffnx_port/ffnx_boot.cpp */
extern long ff7_ffnx_fps_limiter(void) __attribute__((weak));

#ifndef __SWITCH2__
/* src/ffnx_port (FFNx's frame limiter, ff7_limit_fps, on the game thread): the system tick at its wait's start
 * (ffnx_recomp::step_code) and end (ffnx_catch_up_owed), each frame. */
extern uint64_t ff7r_limit_wait_begin, ff7r_limit_wait_end;
extern int ff7_map_lit(void);           /* src/ffnx_port/mode_hook.cpp: Advanced lighting draws the world map */
static nx_bclk g_bclk;                  /* game thread (set up by nx_perf_bclk_setup before it starts) */
static uint64_t g_bclk_prev;            /* game thread: the previous drawn frame's tick */
static uint64_t g_bclk_said;            /* game thread: the word last published */
#endif

#ifndef __SWITCH2__
/* one knob's setting, and how it came about for its line; a text that is not understood is said here */
static int bclk_knob(const char *var, const char **how)
{
    const char *e = getenv(var);
    int from = NX_BCLK_FROM_UNSET;
    const int v = nx_bclk_choose(e, NULL, &from);
    *how = "";
    if (from == NX_BCLK_FROM_INVALID) {
        nx_logf("nx: battle clock: %s=%s: not understood (0, 1 or 2): Switch 1's default %d", var, e, NX_BCLK_DEFAULT);
        *how = " (Switch 1's default)";
    } else if (from == NX_BCLK_FROM_UNSET) {
        *how = " (unset: Switch 1's default)";
    }
    return v;
}

/* one knob's line: where it applies (handheld), the frames its late ones are counted in, what the grace belongs to */
static void bclk_say(const char *var, int v, const char *how, const char *where, int window, const char *first,
                     uint32_t stock)
{
    if (v == NX_BCLK_OFF)
        nx_logf("nx: battle clock: %s=0: off: %s at the stock 0x%08X (%s MHz)", var, where, (unsigned)stock, clocks_of(stock));
    else if (v == NX_BCLK_BOOST)
        nx_logf("nx: battle clock: %s=2%s: %s at 0x%08X (%s MHz), boosted to 0x%08X (%s MHz) while frames run late (%d of "
                "the last %d drawn frames over %.1f ms with game work under %.1f ms and no frame-limiter wait, %s first %d "
                "judged frames not counted; back after %u s without one; at most one change per %u ms); elsewhere the stock "
                "0x%08X (%s MHz); docked, nothing is set", var, how, where, NX_BCLK_BATTLE_CONF,
                clocks_of(NX_BCLK_BATTLE_CONF), NX_BCLK_BOOST_CONF, clocks_of(NX_BCLK_BOOST_CONF), NX_BCLK_BOOST_LATE,
                window, NX_BCLK_LATE_PRESENT_US / 1000.0, NX_BCLK_LATE_WORK_US / 1000.0, first, NX_BCLK_ENTRY_GRACE,
                NX_BCLK_QUIET_US / 1000000u, NX_BCLK_GAP_US / 1000u, (unsigned)stock, clocks_of(stock));
    else
        nx_logf("nx: battle clock: %s=1: %s at 0x%08X (%s MHz), no boost; elsewhere the stock 0x%08X (%s MHz); docked, "
                "nothing is set", var, where, NX_BCLK_BATTLE_CONF, clocks_of(NX_BCLK_BATTLE_CONF), (unsigned)stock,
                clocks_of(stock));
}
#endif

void nx_perf_bclk_setup(void)
{
#ifdef __SWITCH2__
    static const char *const vars[2] = { "FF7_BATTLE_CLOCK", "FF7_MAP_CLOCK" };
    for (int i = 0; i < 2; i++) {
        const char *e = getenv(vars[i]);
        if (e && *e)
            nx_logf("nx: battle clock: %s=%s: ignored: the battle clock policy is Switch 1's (Switch 2 runs stock clocks)",
                    vars[i], e);
    }
#else
    int from = NX_BCLK_FROM_UNSET;
    nx_bclk_choose(NULL, getenv("FF7_PERF_APM_ALT"), &from);
    if (from == NX_BCLK_FROM_EXPERIMENT) {
        nx_logf("nx: battle clock: off, in battles and on the world map: FF7_PERF_APM_ALT is set (its battle clock experiment "
                "runs instead; one per run)");
        return;
    }
    const char *bhow, *mhow;
    const int battle = bclk_knob("FF7_BATTLE_CLOCK", &bhow), map = bclk_knob("FF7_MAP_CLOCK", &mhow);
    uint32_t stock = 0;
    const Result rc = apm_read_normal(&stock);
    if (R_FAILED(rc)) {
        nx_logf("nx: battle clock: reading the handheld configuration failed (rc 0x%x): off, stock clocks everywhere",
                (unsigned)rc);
        return;
    }
    bclk_say("FF7_BATTLE_CLOCK", battle, bhow, "handheld battles run", NX_BCLK_WINDOW, "a battle's", stock);
    bclk_say("FF7_MAP_CLOCK", map, mhow, "the handheld world map, while Advanced lighting draws it, runs", NX_BCLK_MAP_WINDOW,
             "a visit's", stock);
    if (battle == NX_BCLK_OFF && map == NX_BCLK_OFF) return;
    nx_bclk_init(&g_bclk, battle, map);
    nx_bclk_apm_init(&g_bc, stock);
    g_bclk_on = 1;
    nx_frames_apm_armed();   /* nx_frames_tick calls nx_perf_sys_mode: the battle count, the clock's decisions */
#endif
}

/* The game thread, each drawn frame (now: its tick, taken just before bgfx::frame): was the frame late, and what the
 * battle or the lit map wants. The signals, all in system ticks on this thread (nx_perf.h nx_bclk_late):
 *   interval = now - the previous drawn frame's tick (nx_frames_tick's, as the frame log's frame time);
 *   frame    = bgfx_end - that tick: the previous frame's bgfx::frame, where the game thread waits for the render thread
 *              (nx_frames_bgfx_done, from ff7_platform_window right after it);
 *   wait     = ff7r_limit_wait_end - ff7r_limit_wait_begin: FFNx's frame-limiter wait (src/ffnx_port's stamps);
 *   work     = interval - wait - frame (as FF7_PERF's work column).
 * A frame whose bgfx::frame end or limiter wait does not fall inside its interval is not judged. FFNx's wait for a load's
 * uploads (FF7_GL_LOAD_DRAIN) begins after bgfx_end: it is work, so that frame is not late. No IPC:
 * appletGetOperationMode is libnx's cached read. */
static void bclk_frame(int step, unsigned k, int mode, uint64_t now, uint64_t bgfx_end)
{
#ifdef __SWITCH2__
    (void)step; (void)k; (void)mode; (void)now; (void)bgfx_end;
#else
    if (atomic_load_explicit(&g_bclk_stop, memory_order_relaxed) && !g_bclk.off) nx_bclk_stop(&g_bclk);
    int late = -1;
    if (g_bclk_prev && now > g_bclk_prev) {
        const uint64_t b = ff7r_limit_wait_begin, e = ff7r_limit_wait_end;
        const int measured = b > g_bclk_prev && e >= b && e <= now && bgfx_end > g_bclk_prev && bgfx_end <= now;
        late = nx_bclk_late(measured, us_of(now - g_bclk_prev), measured ? us_of(e - b) : 0,
                            measured ? us_of(bgfx_end - g_bclk_prev) : 0);
    }
    g_bclk_prev = now;
    const int handheld = appletGetOperationMode() == AppletOperationMode_Handheld;
    nx_bclk_frame(&g_bclk, step, k, mode, mode == NX_BCLK_MODE_MAP && ff7_map_lit(), handheld, us_of(now), late);
    const uint64_t pub = nx_bclk_pack(&g_bclk);
    if (pub != g_bclk_said) {
        g_bclk_said = pub;
        atomic_store_explicit(&g_bclk_pub, pub, memory_order_release);
    }
#endif
}

/* a finished battle's or map visit's line, when one is due (and the line saying it judged no frame, when it did not) */
static void bclk_line(void)
{
    char line[160], warn[256];
    g_bc.original = ff7_ffnx_fps_limiter && ff7_ffnx_fps_limiter() == 0;
    if (nx_bclk_apm_take_line(&g_bc, line, sizeof line, warn, sizeof warn) <= 0) return;
    nx_logf("%s", line);
    if (warn[0]) nx_logf("%s", warn);
}

/* Carries out a's action (the main thread): a set through this file's held apm reference (taken first if not held), kept
 * while a configuration other than stock is in place and dropped once stock is back, or always when final (an exit
 * path). A failed call: one line with its rc, and the policy is off for the rest of the run (the game thread is told;
 * stock is set back once, then on the exit paths). With FF7_PERF on, each change is logged with what apm reads back and
 * the clocks clkrst reads after it. nlate: the late frames in the window when the game thread published (for that
 * line). */
static void bclk_apply(const nx_bclk_action *a, int final, unsigned nlate)
{
    char name[24];
    nx_bclk_name(a->k, name, sizeof name);
    if (a->act == NX_BCLK_ACT_SAY_DOCKED) {
        nx_logf("nx: battle clock: %s: docked: nothing set (the battle clock runs handheld only; this is said once)", name);
        return;
    }
    if (a->act != NX_BCLK_ACT_SET) {
        if (final) apm_release();
        bclk_line();
        return;
    }
    uint32_t back = 0;
    Result rc = g_held ? 0 : apm_hold();
    if (R_SUCCEEDED(rc)) rc = apmSetPerformanceConfiguration(ApmPerformanceMode_Normal, a->conf);
    if (R_SUCCEEDED(rc)) rc = apmGetPerformanceConfiguration(ApmPerformanceMode_Normal, &back);
    const int restore = a->conf == g_bc.stock;
    nx_bclk_apm_done(&g_bc, a, R_SUCCEEDED(rc), us_of(armGetSystemTick()));
    if (final || g_bc.set == g_bc.stock) apm_release();
    char what[64] = "";
    if (a->why[0]) snprintf(what, sizeof what, " (%s)", a->why);
    if (R_FAILED(rc)) {
        atomic_store_explicit(&g_bclk_stop, 1, memory_order_relaxed);
        nx_logf("nx: battle clock: %s%s: apm configuration 0x%08X (%s MHz) failed (rc 0x%x): the battle clock is "
                "off for the rest of this run (stock clocks)%s; apm session %s", name, what, (unsigned)a->conf,
                clocks_of(a->conf), (unsigned)rc,
                g_bc.set == g_bc.stock ? "" : restore ? "; stock is tried again at the exit" : "; stock is set back next",
                g_held ? "still held (stock not back yet)" : "released");
        return;
    }
    if (__atomic_load_n(&g_ff7_perf_on, __ATOMIC_ACQUIRE)) {
        unsigned mhz[3];
        const char *via;
        nx_frames_read_clocks(mhz, &via);
        nx_logf("nx: battle clock: %s%s: 0x%08X (%s MHz) rc 0x0 (late frames %u of the last %u); apm reads back "
                "0x%08X, %s clocks now %u/%u/%u MHz; apm session %s", name, what, (unsigned)a->conf, clocks_of(a->conf),
                nlate, nx_bclk_window(a->k), (unsigned)back, via, mhz[0], mhz[1], mhz[2],
                g_held ? "held until stock is back" : "released");
    }
    bclk_line();
}

/* the pump, every 10 ms: the game thread's want carried out; exiting (the game's teardown): stock */
static void bclk_pump(int exiting)
{
    if (!g_bclk_on) return;
    const nx_bclk_pub p = nx_bclk_unpack(atomic_load_explicit(&g_bclk_pub, memory_order_acquire));
    nx_bclk_apm_counts(&g_bc, p.k, p.frames, p.judged);
    const nx_bclk_action a = nx_bclk_apm_step(&g_bc, p.want, p.k, p.docked, exiting, us_of(armGetSystemTick()));
    bclk_apply(&a, 0, p.nlate);
    const int handheld = appletGetOperationMode() == AppletOperationMode_Handheld;
    atomic_store_explicit(&g_effect, handheld ? g_bc.set : 0, memory_order_relaxed);
}

/* an exit path (nx_perf_apm_restore): stock back if anything else is in place, the reference released */
static void bclk_restore(const char *why)
{
    if (!g_bclk_on) return;
    const nx_bclk_action a = nx_bclk_apm_exit(&g_bc, why);
    bclk_apply(&a, 1, 0);
}

/* ---- FF7_GL_NOFINISH: bgfx's glFinish after the swap (Switch 1) ---- */

/* patches/bgfx/nx-0006 (bgfx.cpp): non-zero, the OpenGL renderer's flip() skips its glFinish; read there once a frame */
extern int bgfx_nx_gl_nofinish;
static int g_nofinish = -1;             /* NX_PERF_NOFINISH_* in use (-1: not set); written before the game thread */
static unsigned g_nofinish_said;        /* main thread: the last battle whose choice was logged */

static void nofinish_set(int skip) { __atomic_store_n(&bgfx_nx_gl_nofinish, skip ? 1 : 0, __ATOMIC_RELAXED); }

void nx_perf_nofinish_setup(void)
{
    const char *e = getenv("FF7_GL_NOFINISH");
#ifdef __SWITCH2__
    if (!e || !*e) return;
    nx_logf("nx: perf: glfinish: FF7_GL_NOFINISH=%s: ignored: Switch 2 renders with Vulkan (no glFinish to skip)", e);
#else
    /* unset, empty or not understood: Switch 1's default (S1c Task 9: skipped, with FF7_GL_BUFRING's ring) */
    int v = NX_PERF_NOFINISH_DEFAULT;
    const char *how = " (Switch 1's default)";
    if (!e || !*e) {
        how = " (unset: Switch 1's default)";
    } else {
        v = nx_perf_nofinish_parse(e);
        if (v < 0) {
            nx_logf("nx: perf: glfinish: FF7_GL_NOFINISH=%s: not understood (0, 1 or alt)", e);
            v = NX_PERF_NOFINISH_DEFAULT;
        } else if (v == NX_PERF_NOFINISH_ALT && atomic_load(&g_armed)) {
            nx_logf("nx: perf: glfinish: FF7_GL_NOFINISH=alt: not run: FF7_PERF_APM_ALT's battle clock experiment runs "
                    "(one experiment per run)");
            v = NX_PERF_NOFINISH_DEFAULT;
        } else {
            how = "";
        }
    }
    g_nofinish = v;
    nofinish_set(v == NX_PERF_NOFINISH_ALL);
    nx_frames_apm_armed();   /* nx_frames_tick calls nx_perf_sys_mode: the battle count, the windows' "finish" tag */
    if (v == NX_PERF_NOFINISH_OFF)
        nx_logf("nx: perf: glfinish: FF7_GL_NOFINISH=0: stock: bgfx's flip calls glFinish after every swap (while GPU "
                "timer queries are pending)");
    else if (v == NX_PERF_NOFINISH_ALL)
        nx_logf("nx: perf: glfinish: FF7_GL_NOFINISH=1%s: bgfx's flip skips its glFinish after the swap on every frame",
                how);
    else
        nx_logf("nx: perf: glfinish: FF7_GL_NOFINISH=alt: battles 2, 4, 6, ... skip bgfx's glFinish after the swap; "
                "battles 1, 3, 5, ... and everything outside battles keep it");
#endif
}

/* ---- FF7_GL_BUFRING: bgfx's dynamic buffer updates through a ring of 3 GL buffers (Switch 1) ---- */

/* patches/bgfx/nx-0007 (bgfx.cpp): non-zero, the OpenGL renderer writes each dynamic buffer's updates through a ring;
 * a buffer reads it at its first update, so it is set once, here, before the game thread starts */
extern int bgfx_nx_gl_bufring;

void nx_perf_bufring_setup(void)
{
    const char *e = getenv("FF7_GL_BUFRING");
#ifdef __SWITCH2__
    if (e && *e)
        nx_logf("nx: perf: bufring: FF7_GL_BUFRING=%s: ignored: Switch 2 renders with Vulkan (no OpenGL buffers)", e);
#else
    int v = NX_PERF_BUFRING_DEFAULT;
    const char *how = " (Switch 1's default)";
    if (!e || !*e) {
        how = " (unset: Switch 1's default)";
    } else {
        v = nx_perf_bufring_parse(e);
        if (v < 0) {
            nx_logf("nx: perf: bufring: FF7_GL_BUFRING=%s: not understood (0 or 1)", e);
            v = NX_PERF_BUFRING_DEFAULT;
        } else {
            how = "";
        }
    }
    __atomic_store_n(&bgfx_nx_gl_bufring, v, __ATOMIC_RELAXED);
    if (v)
        nx_logf("nx: perf: bufring: FF7_GL_BUFRING=1%s: bgfx writes each dynamic vertex/index buffer update through a "
                "ring of 3 GL buffers (no wait for the GPU)", how);
    else
        nx_logf("nx: perf: bufring: FF7_GL_BUFRING=0: stock: bgfx writes each dynamic buffer update into its one GL "
                "buffer (it waits while the GPU draws from it)");
#endif
}

/* ---- FF7_GL_TRANSIENT_RING: bgfx's transient buffer updates through a ring of 3 GL buffers (Switch 1) ---- */

/* patches/bgfx/nx-0008 (bgfx.cpp): non-zero, the OpenGL renderer writes each frame's transient vertex and index buffer
 * through a ring; read at each such update, so it is set once, here, before the game thread starts */
extern int bgfx_nx_gl_tring;

void nx_perf_tring_setup(void)
{
    const char *e = getenv("FF7_GL_TRANSIENT_RING");
#ifdef __SWITCH2__
    if (e && *e)
        nx_logf("nx: perf: tring: FF7_GL_TRANSIENT_RING=%s: ignored: Switch 2 renders with Vulkan (no OpenGL buffers)", e);
#else
    int v = NX_PERF_TRING_DEFAULT;
    const char *how = " (Switch 1's default)";
    if (!e || !*e) {
        how = " (unset: Switch 1's default)";
    } else {
        v = nx_perf_bufring_parse(e);
        if (v < 0) {
            nx_logf("nx: perf: tring: FF7_GL_TRANSIENT_RING=%s: not understood (0 or 1)", e);
            v = NX_PERF_TRING_DEFAULT;
        } else {
            how = "";
        }
    }
    __atomic_store_n(&bgfx_nx_gl_tring, v, __ATOMIC_RELAXED);
    if (v)
        nx_logf("nx: perf: tring: FF7_GL_TRANSIENT_RING=1%s: bgfx writes each frame's transient vertex/index buffer "
                "through a ring of 3 GL buffers sized to the bytes used (no 8 MB of buffers made per frame)", how);
    else
        nx_logf("nx: perf: tring: FF7_GL_TRANSIENT_RING=0: stock: bgfx deletes and makes its 6 MB + 2 MB transient "
                "buffers in every frame that uses one");
#endif
}

/* ---- FF7_GL_LOAD_DRAIN: a load's texture uploads end inside the load frame (Switch 1) ---- */

/* patches/bgfx/nx-0009 (bgfx.cpp): non-zero, FFNx (patches/ffnx/nx-0032) waits after a load frame until the render thread
 * and the GPU are done with its textures; read on the game thread at each frame, so it is set once, here, before that
 * thread starts */
extern int bgfx_nx_gl_load_drain;

void nx_perf_ldrain_setup(void)
{
    const char *e = getenv("FF7_GL_LOAD_DRAIN");
#ifdef __SWITCH2__
    if (e && *e)
        nx_logf("nx: perf: load drain: FF7_GL_LOAD_DRAIN=%s: ignored: Switch 2 renders with Vulkan (its uploads do not hold "
                "the next frames up)", e);
#else
    int v = NX_PERF_LDRAIN_DEFAULT;
    const char *how = " (Switch 1's default)";
    if (!e || !*e) {
        how = " (unset: Switch 1's default)";
    } else {
        v = nx_perf_bufring_parse(e);
        if (v < 0) {
            nx_logf("nx: perf: load drain: FF7_GL_LOAD_DRAIN=%s: not understood (0 or 1)", e);
            v = NX_PERF_LDRAIN_DEFAULT;
        } else {
            how = "";
        }
    }
    __atomic_store_n(&bgfx_nx_gl_load_drain, v, __ATOMIC_RELAXED);
    if (v)
        nx_logf("nx: perf: load drain: FF7_GL_LOAD_DRAIN=1%s: after a frame of %u ms or more, the limiter's pause not "
                "counted, that made %u textures or %u MB, the game waits for their uploads at once (not in the next two "
                "frames)", how, FF7_LD_STOP_US / 1000u, FF7_LD_TEXTURES, (unsigned)(FF7_LD_BYTES >> 20));
    else
        nx_logf("nx: perf: load drain: FF7_GL_LOAD_DRAIN=0: off: the two frames after a load wait for its texture uploads");
#endif
}

/* ---- FF7_GL_BOCACHE: the OpenGL driver's deleted buffers are used again (Switch 1) ---- */

/* nx_gl_bocache (nx_gl_bocache.h): read by the driver's part of the port, src/nx/libdrm_nouveau/source/nouveau.c.
 * patches/bgfx/nx-0010 (bgfx.cpp): non-zero, bgfx sends its commands after every 32 texture uploads or 2 MB of them, so
 * that the buffers they were copied from come back while the load still runs */
#ifndef __SWITCH2__
extern int bgfx_nx_gl_upload_flush;
#endif

void nx_perf_bocache_setup(void)
{
    const char *e = getenv("FF7_GL_BOCACHE");
#ifdef __SWITCH2__
    if (e && *e)
        nx_logf("nx: perf: bocache: FF7_GL_BOCACHE=%s: ignored: Switch 2 renders with Vulkan (another driver)", e);
#else
    int v = NX_PERF_BOCACHE_DEFAULT;
    const char *how = " (Switch 1's default)";
    if (!e || !*e) {
        how = " (unset: Switch 1's default)";
    } else {
        v = nx_perf_bufring_parse(e);
        if (v < 0) {
            nx_logf("nx: perf: bocache: FF7_GL_BOCACHE=%s: not understood (0 or 1)", e);
            v = NX_PERF_BOCACHE_DEFAULT;
        } else {
            how = "";
        }
    }
    nx_gl_bocache = v;
    __atomic_store_n(&bgfx_nx_gl_upload_flush, v, __ATOMIC_RELAXED);
    if (v)
        nx_logf("nx: perf: bocache: FF7_GL_BOCACHE=1%s: the OpenGL driver keeps deleted buffers and uses them again (up to %u MB "
                "of upload buffers and %u MB of textures, %u of each; none with under %u MB of the heap free)", how,
                (unsigned)(NX_BOC_CAP_STAGING >> 20), (unsigned)(NX_BOC_CAP_TEXTURE >> 20), NX_BOC_CAP_COUNT,
                (unsigned)(NX_BOC_RESERVE >> 20));
    else
        nx_logf("nx: perf: bocache: FF7_GL_BOCACHE=0: off: the OpenGL driver makes and destroys a buffer for each texture upload");
#endif
}

/* the pump: each alternated battle's choice, logged once at its entry */
static void nofinish_pump(void)
{
    if (g_nofinish != NX_PERF_NOFINISH_ALT || !atomic_load(&g_battle_in)) return;
    const unsigned k = atomic_load(&g_battle_k);
    if (k == g_nofinish_said) return;
    g_nofinish_said = k;
    if (nx_perf_nofinish_skip(NX_PERF_NOFINISH_ALT, 1, k))
        nx_logf("nx: perf: glfinish battle %u: skip (no glFinish after the swap until this battle ends)", k);
    else
        nx_logf("nx: perf: glfinish battle %u: keep (stock: glFinish after every swap)", k);
}

uint32_t nx_perf_sys_mode(int mode, uint64_t now, uint64_t bgfx_end, int *finish)
{
    *finish = 0;
    const int apm = atomic_load_explicit(&g_armed, memory_order_relaxed);
    if (!apm && g_nofinish < 0 && !g_bclk_on) return 0;
    unsigned k;
    const int step = nx_perf_battle_step(&g_battle, mode, &k);
    if (step) {
        atomic_store(&g_battle_k, k);      /* the number first: the pump reads "in" and then the number */
        atomic_store(&g_battle_in, step > 0);
        /* FF7_GL_NOFINISH=alt: set here, on the frame the battle starts or ends (no IPC: a flag bgfx reads) */
        if (g_nofinish == NX_PERF_NOFINISH_ALT) nofinish_set(nx_perf_nofinish_skip(g_nofinish, step > 0, k));
    }
    if (g_bclk_on) bclk_frame(step, k, mode, now, bgfx_end);
    if (g_nofinish >= 0)
        *finish = __atomic_load_n(&bgfx_nx_gl_nofinish, __ATOMIC_RELAXED) ? NX_PERF_FINISH_SKIP : NX_PERF_FINISH_KEEP;
    return apm || g_bclk_on ? atomic_load_explicit(&g_effect, memory_order_relaxed) : 0;
}

/* Carries out a's action. A set goes through this file's held reference (taken first if not held); the reference is
 * kept while the configuration in place differs from stock and dropped once stock is back, or always when final (an
 * exit path). Each set is logged with what apm reads back and the clocks clkrst reads after it. */
static void apm_apply(const nx_perf_apm_action *a, int final)
{
    if (a->act == NX_PERF_APM_SAY_DOCKED) {
        nx_logf("nx: perf: apm battle %u: docked: the battle clock experiment only runs handheld (nothing set while "
                "docked; this is said once)", a->k);
        return;
    }
    if (a->act != NX_PERF_APM_SET) {
        if (final) apm_release();
        return;
    }
    uint32_t now = 0;
    Result rc = g_held ? 0 : apm_hold();
    if (R_SUCCEEDED(rc)) rc = apmSetPerformanceConfiguration(ApmPerformanceMode_Normal, a->conf);
    if (R_SUCCEEDED(rc)) rc = apmGetPerformanceConfiguration(ApmPerformanceMode_Normal, &now);
    const int was_off = g_apm.off;
    nx_perf_apm_done(&g_apm, a, R_SUCCEEDED(rc));
    if (final || g_apm.set == g_apm.stock) apm_release();
    char what[64] = "";
    if (a->why[0]) snprintf(what, sizeof what, " over (%s)", a->why);
    if (R_FAILED(rc)) {
        nx_logf("nx: perf: apm battle %u%s: config 0x%08X (%s MHz) rc 0x%x; apm session %s", a->k, what,
                (unsigned)a->conf, clocks_of(a->conf), (unsigned)rc, g_held ? "still held (stock not back yet)" : "released");
        if (!was_off && g_apm.off && !g_said_off) {
            g_said_off = 1;
            nx_logf("nx: perf: apm: apmSetPerformanceConfiguration failed (rc 0x%x): the battle clock experiment is off "
                    "for this run%s", (unsigned)rc, g_apm.set != g_apm.stock ? "; stock is tried again at the exit" : "");
        }
        return;
    }
    unsigned mhz[3];
    const char *via;
    nx_frames_read_clocks(mhz, &via);
    nx_logf("nx: perf: apm battle %u%s: config 0x%08X (%s MHz) rc 0x%x; apm reads back 0x%08X, %s clocks now %u/%u/%u MHz; "
            "apm session %s", a->k, what, (unsigned)a->conf, clocks_of(a->conf), (unsigned)rc, (unsigned)now, via, mhz[0],
            mhz[1], mhz[2], g_held ? "held until stock is back" : "released");
}

void nx_perf_apm_restore(const char *why)
{
    bclk_restore(why);   /* the battle clock's stock back first (it and the experiment never both run) */
    if (!g_apm.alt && !g_held) return;
    const nx_perf_apm_action a = nx_perf_apm_exit(&g_apm, atomic_load(&g_battle_k), why);
    apm_apply(&a, 1);
    atomic_store_explicit(&g_effect, 0, memory_order_relaxed);
}

/* the pump, every 10 ms: a battle's entry sets its configuration, its end restores the stock one */
static void apm_pump(int exiting)
{
    if (!g_apm.alt) return;
    const int handheld = appletGetOperationMode() == AppletOperationMode_Handheld;
    const nx_perf_apm_action a = nx_perf_apm_step(&g_apm, atomic_load(&g_battle_in), atomic_load(&g_battle_k),
                                                  handheld, exiting);
    if (a.act != NX_PERF_APM_NONE) apm_apply(&a, 0);
    atomic_store_explicit(&g_effect, nx_perf_apm_effect(&g_apm, handheld), memory_order_relaxed);
}

void nx_perf_sys_pump(int exiting)
{
    static uint64_t last_sample, last_read;
    apm_pump(exiting);
    bclk_pump(exiting);
    if (!exiting) nofinish_pump();
    if (!__atomic_load_n(&g_ff7_perf_on, __ATOMIC_ACQUIRE)) return;
    const uint64_t now = armGetSystemTick(), freq = armGetSystemTickFreq();
    if (now - last_sample >= freq) {
        last_sample = now;
        sample_self(FF7R_PERF_THR_MAIN);
    }
    if (!exiting && (!last_read || now - last_read >= 5 * freq)) {
        last_read = now;
        read_sys();
    }
}

/* ---- the game thread, at the window's end ---- */

void nx_perf_sys_put(char *t, size_t cap)
{
    sample_self(FF7R_PERF_THR_GAME);
    nx_perf_sys s;
    memset(&s, 0, sizeof s);
    for (int i = 0; i < 3; i++) s.clk_mhz[i] = atomic_load(&g_clk[i]);
    s.apm_conf = atomic_load(&g_apm_conf);
    s.docked = atomic_load(&g_docked);
    for (int i = 0; i < FF7R_PERF_THR_N; i++) {
        uint64_t v = 0, at = 0;
        s.cpu_pct[i] = -1;
        if (!sample_get(&g_thr[i], &v, &at)) continue;
        s.cpu_pct[i] = nx_perf_pct(g_prev_thr_v[i], v, g_prev_thr_at[i], at);
        g_prev_thr_v[i] = v;
        g_prev_thr_at[i] = at;
    }
    s.render_core = atomic_load_explicit(&g_rt_core, memory_order_relaxed);
    for (int c = 0; c < 3; c++) {
        uint64_t v = 0, at = 0;
        s.render_core_pct[c] = -1;
        if (!sample_get(&g_rt_core_ticks[c], &v, &at)) continue;
        s.render_core_pct[c] = nx_perf_pct(g_prev_rtc_v[c], v, g_prev_rtc_at[c], at);
        g_prev_rtc_v[c] = v;
        g_prev_rtc_at[c] = at;
    }
    for (int c = 0; c < 3; c++) {
        uint64_t v = 0, at = 0;
        s.idle_pct[c] = -1;
        if (!sample_get(&g_idle[c], &v, &at)) continue;
        s.idle_pct[c] = nx_perf_pct(g_prev_idle_v[c], v, g_prev_idle_at[c], at);
        g_prev_idle_v[c] = v;
        g_prev_idle_at[c] = at;
    }
    ff7r_perf_take_audio(&s.audio.n, &s.audio.sum_us, &s.audio.max_us, &s.underruns);
    const size_t len = strlen(t);
    if (len + 2 >= cap) return;
    if (!g_said_rc) {
        const uint32_t trc = atomic_load(&g_thr_rc), irc = atomic_load(&g_idle_rc);
        if (trc || irc) {
            g_said_rc = 1;
            const int r = snprintf(t + len, cap - len, "nx: perf: svcGetInfo failed: ThreadTickCount rc 0x%x, IdleTickCount rc "
                                   "0x%x (0: fine): those columns show -\n", (unsigned)trc, (unsigned)irc);
            if (r < 0 || (size_t)r >= cap - len) { t[len] = 0; return; }
        }
    }
    const size_t at = strlen(t);
    const int r = nx_perf_sys_line(&s, t + at, cap - at - 1);
    if (r > 0) { t[at + (size_t)r] = '\n'; t[at + (size_t)r + 1] = 0; }
    else t[at] = 0;
}
