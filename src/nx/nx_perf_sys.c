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
 *     or nx_main exits), each apm call opening and closing its session.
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
static sample_t g_idle[3];                 /* cores 0..2: their idle threads' ticks */
static _Atomic uint32_t g_thr_rc;          /* the first failed ThreadTickCount read (0 none) */
static _Atomic uint32_t g_idle_rc;
/* the game thread's previous window's samples */
static uint64_t g_prev_thr_v[FF7R_PERF_THR_N], g_prev_thr_at[FF7R_PERF_THR_N];
static uint64_t g_prev_idle_v[3], g_prev_idle_at[3];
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
    ff7r_perf_thread_sampler = sample_self;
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

static uint32_t g_alt;                  /* main thread: the alt configuration; 0: the experiment is off */
static uint32_t g_stock;                /* main thread: the Normal (handheld) configuration at the start */
static uint32_t g_set;                  /* main thread: the configuration last set (g_stock until a battle sets one) */
static unsigned g_acted;                /* main thread: the battle whose entry was handled */
static int g_said_docked;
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

/* Normal mode's configuration (the handheld one), set to conf when conf is not 0; *now: what apm reports after. The
 * session is opened and closed here. */
static Result apm_normal(uint32_t conf, uint32_t *now)
{
    Result rc = apmInitialize();
    if (R_FAILED(rc)) return rc;
    if (conf) rc = apmSetPerformanceConfiguration(ApmPerformanceMode_Normal, conf);
    if (R_SUCCEEDED(rc)) rc = apmGetPerformanceConfiguration(ApmPerformanceMode_Normal, now);
    apmExit();
    return rc;
}

static void apm_off(const char *what, Result rc)
{
    g_alt = 0;
    atomic_store(&g_armed, 0);
    atomic_store(&g_effect, 0);
    nx_logf("nx: perf: apm: %s failed (rc 0x%x): the battle clock experiment is off for this run", what, (unsigned)rc);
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
    const Result rc = apm_normal(0, &stock);
    if (R_FAILED(rc)) {
        nx_logf("nx: perf: apm: reading the handheld configuration failed (rc 0x%x): the battle clock experiment is off",
                (unsigned)rc);
        return;
    }
    g_alt = v;
    g_stock = g_set = stock;
    atomic_store(&g_armed, 1);
    nx_logf("nx: perf: apm: FF7_PERF_APM_ALT=0x%08X (%s MHz): handheld, battles 2, 4, 6, ... run at it, the others at "
            "the stock 0x%08X (%s MHz); docked, nothing is set", (unsigned)v, c->clocks, (unsigned)stock, clocks_of(stock));
}

uint32_t nx_perf_sys_mode(int mode)
{
    if (!atomic_load_explicit(&g_armed, memory_order_relaxed)) return 0;
    unsigned k;
    const int step = nx_perf_battle_step(&g_battle, mode, &k);
    if (step) {
        atomic_store(&g_battle_k, k);      /* the number first: the pump reads "in" and then the number */
        atomic_store(&g_battle_in, step > 0);
    }
    return atomic_load_explicit(&g_effect, memory_order_relaxed);
}

/* sets conf for battle k and logs it, with the clocks read back */
static void apm_switch(unsigned k, uint32_t conf, const char *what)
{
    uint32_t now = 0;
    const Result rc = apm_normal(conf, &now);
    if (R_FAILED(rc)) {
        nx_logf("nx: perf: apm battle %u%s: config 0x%08X (%s MHz) rc 0x%x", k, what, (unsigned)conf, clocks_of(conf),
                (unsigned)rc);
        apm_off("apmSetPerformanceConfiguration", rc);
        return;
    }
    g_set = conf;
    unsigned mhz[3];
    const char *via;
    nx_frames_read_clocks(mhz, &via);
    nx_logf("nx: perf: apm battle %u%s: config 0x%08X (%s MHz) rc 0x%x; apm reads back 0x%08X, %s clocks now %u/%u/%u MHz",
            k, what, (unsigned)conf, clocks_of(conf), (unsigned)rc, (unsigned)now, via, mhz[0], mhz[1], mhz[2]);
}

void nx_perf_apm_restore(const char *why)
{
    if (!g_alt || g_set == g_stock) return;
    char what[64];
    snprintf(what, sizeof what, " over (%s)", why);
    apm_switch(atomic_load(&g_battle_k), g_stock, what);
}

/* the pump, every 10 ms: a battle's entry sets its configuration, its end restores the stock one */
static void apm_pump(int exiting)
{
    if (!g_alt) return;
    if (exiting) {
        nx_perf_apm_restore("the game's teardown");
        return;
    }
    const int handheld = appletGetOperationMode() == AppletOperationMode_Handheld;
    atomic_store_explicit(&g_effect, handheld ? g_set : 0, memory_order_relaxed);
    const int in = atomic_load(&g_battle_in);
    const unsigned k = atomic_load(&g_battle_k);
    if (in && k != g_acted) {
        g_acted = k;
        const uint32_t conf = nx_perf_apm_battle_config(k, handheld, g_alt, g_stock);
        if (!conf) {
            if (!g_said_docked) {
                g_said_docked = 1;
                nx_logf("nx: perf: apm battle %u: docked: the battle clock experiment only runs handheld (nothing set "
                        "while docked; this is said once)", k);
            }
            return;
        }
        apm_switch(k, conf, "");
        atomic_store_explicit(&g_effect, g_alt ? g_set : 0, memory_order_relaxed);
    } else if (!in && g_set != g_stock) {
        nx_perf_apm_restore("left");
        atomic_store_explicit(&g_effect, g_alt && handheld ? g_set : 0, memory_order_relaxed);
    }
}

void nx_perf_sys_pump(int exiting)
{
    static uint64_t last_sample, last_read;
    apm_pump(exiting);
    if (!g_ff7_perf_on) return;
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
