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
 *   - the render thread's placement: its core and its time on each core, sampled with its CPU time.
 * The samples are published through a sequence count per slot (one writer each), read on the game thread when the
 * window's sys line is formatted (nx_perf_sys_put, called by nx_frames_tick). Nothing here logs from another thread
 * than the pump, holds a service, makes a thread or runs at exit. */
#include "nx_frames.h"
#include "nx_log.h"
#include "nx_perf.h"
#include "nx_perf_sys.h"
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
/* the pump's last read: clocks in MHz (-1 unknown), the apm configuration, docked (-1 unknown) */
static _Atomic int g_clk[3] = { -1, -1, -1 };
static _Atomic uint32_t g_apm_conf;
static _Atomic int g_docked = -1;

/* the calling thread's CPU ticks into its slot, and its core's idle ticks when it is that core's sampler */
static void sample_self(int which)
{
    if (which < 0 || which >= FF7R_PERF_THR_N) return;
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

/* the stock (Normal mode) configuration, read once before the game starts: its own open and close */
static Result apm_read_normal(uint32_t *conf)
{
    Result rc = apmInitialize();
    if (R_FAILED(rc)) return rc;
    rc = apmGetPerformanceConfiguration(ApmPerformanceMode_Normal, conf);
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

uint32_t nx_perf_sys_mode(int mode, int *finish)
{
    *finish = 0;
    const int apm = atomic_load_explicit(&g_armed, memory_order_relaxed);
    if (!apm && g_nofinish < 0) return 0;
    unsigned k;
    const int step = nx_perf_battle_step(&g_battle, mode, &k);
    if (step) {
        atomic_store(&g_battle_k, k);      /* the number first: the pump reads "in" and then the number */
        atomic_store(&g_battle_in, step > 0);
        /* FF7_GL_NOFINISH=alt: set here, on the frame the battle starts or ends (no IPC: a flag bgfx reads) */
        if (g_nofinish == NX_PERF_NOFINISH_ALT) nofinish_set(nx_perf_nofinish_skip(g_nofinish, step > 0, k));
    }
    if (g_nofinish >= 0)
        *finish = __atomic_load_n(&bgfx_nx_gl_nofinish, __ATOMIC_RELAXED) ? NX_PERF_FINISH_SKIP : NX_PERF_FINISH_KEEP;
    return apm ? atomic_load_explicit(&g_effect, memory_order_relaxed) : 0;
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
