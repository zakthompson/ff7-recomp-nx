/* ff7_perf.c - the FF7_PERF=1 probes and the window they add to: see ff7_perf.h (the rules) and src/nx/nx_perf.h (the
 * aggregate and its lines). Portable: the console and the Mac headless runner build the same file. */
#include "ff7_perf.h"
#include "../nx/nx_perf.h"
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

int g_ff7_perf_on = 0;
void (*ff7r_perf_thread_sampler)(int which) = 0;

/* pcrecomp's ReadFile probe (patches/pcrecomp/nx-0010): before (phase 0) and after (phase 1, the bytes read) */
extern void (*hle_read_probe)(int phase, uint32_t bytes);
/* src/ffnx_port/mode_hook.cpp, in FFNx builds only (the Mac's link names it with -U without FFNx: cmake/ff7core.cmake) */
extern int ff7_current_mode(void) __attribute__((weak));

#if !(defined(__SWITCH__) && defined(__aarch64__))
uint64_t ff7r_perf_ticks(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}
#endif

/* "on", seen from another thread: acquire (pairs with ff7r_perf_init's release store) */
static int on_acquire(void) { return __atomic_load_n(&g_ff7_perf_on, __ATOMIC_ACQUIRE); }
/* the tick rate needs no init: no thread can see "on" before it */
static uint64_t us_of(uint64_t ticks) { return ticks * 1000000ull / ff7r_perf_freq(); }
static uint64_t us_since(uint64_t t0) { return us_of(ff7r_perf_ticks() - t0); }

/* ---- the game thread's window ---- */
static __thread int t_game;          /* this thread is the game thread (marked by ff7r_perf_init) */
static int g_inited;
static nx_perf g_p;                  /* the window (game thread only) */
static int g_mode = -1, g_slot = -1; /* the current mode and its slot */
static uint64_t g_last;              /* the last drawn frame's boundary */
static uint64_t g_limit_t0;          /* the limiter's entry, 0 when not inside it */
static uint64_t g_pend_limit, g_pend_frame;   /* us since the last boundary */
static uint32_t g_pend_undrawn;
static uint32_t g_gpu_frame;         /* the last GPU result counted */
static int g_gpu_timer = -2;         /* from the bgfx stats probe; -2: none seen */
static int g_said_start;

static nx_perf_mode *cur(void) { return g_slot >= 0 ? &g_p.m[g_slot] : NULL; }

/* ---- the render thread's and the feeder's numbers (relaxed atomics, collected at the window's end) ---- */
enum { RS_N, RS_SUM, RS_MAX, RS_BYTES, RS_FIELDS };
enum { RT_SUBMIT, RT_FLIP, RT_CMDS, RT_TEX, RT_UPD, RT_SHADER, RT_PROG, RT_KINDS };
static _Atomic uint64_t g_rt[NX_PERF_MODES][RT_KINDS][RS_FIELDS];
static _Atomic int g_rt_slot = -1;   /* the slot the render thread adds to (the game thread's current mode) */
static uint64_t g_rt_t0[RT_KINDS];   /* render thread only */
static uint64_t g_rt_sampled;        /* render thread only: its last thread-CPU sample */
static uint64_t g_rt_cmds;           /* render thread only: this render frame's command batches so far, us */
static _Atomic uint64_t g_au_n, g_au_sum, g_au_max, g_au_under;
static uint32_t g_au_blocks;         /* feeder only */

static void rt_add(int kind, uint64_t us, uint64_t n, uint64_t bytes)
{
    const int s = atomic_load_explicit(&g_rt_slot, memory_order_relaxed);
    if (s < 0 || s >= NX_PERF_MODES) return;
    _Atomic uint64_t *f = g_rt[s][kind];
    atomic_fetch_add_explicit(&f[RS_N], n, memory_order_relaxed);
    atomic_fetch_add_explicit(&f[RS_SUM], us, memory_order_relaxed);
    atomic_fetch_add_explicit(&f[RS_BYTES], bytes, memory_order_relaxed);
    if (us > atomic_load_explicit(&f[RS_MAX], memory_order_relaxed))   /* one writer: the render thread */
        atomic_store_explicit(&f[RS_MAX], us, memory_order_relaxed);
}

static uint64_t take(_Atomic uint64_t *v) { return atomic_exchange_explicit(v, 0, memory_order_relaxed); }

/* a render-thread stat into the window's: one sample per render frame (submit, flip, cmds), or summed counts */
static void collect_stat(nx_perf_stat *dst, _Atomic uint64_t *f)
{
    const uint64_t n = take(&f[RS_N]), sum = take(&f[RS_SUM]), mx = take(&f[RS_MAX]);
    take(&f[RS_BYTES]);
    dst->n += (uint32_t)n;
    dst->sum_us += sum;
    if (mx > dst->max_us) dst->max_us = mx > 0xffffffffu ? 0xffffffffu : (uint32_t)mx;
}
static void collect_io(nx_perf_io *dst, _Atomic uint64_t *f)
{
    const uint64_t n = take(&f[RS_N]), sum = take(&f[RS_SUM]), mx = take(&f[RS_MAX]), b = take(&f[RS_BYTES]);
    dst->n += (uint32_t)n;
    dst->sum_us += sum;
    dst->bytes += b;
    if (mx > dst->max_us) dst->max_us = mx > 0xffffffffu ? 0xffffffffu : (uint32_t)mx;
}

static void k_read_probe(int phase, uint32_t bytes);

int ff7r_perf_init(void)
{
    if (g_inited) return g_ff7_perf_on;
    g_inited = 1;
    t_game = 1;
    const char *e = getenv("FF7_PERF");
    if (!(e && e[0] == '1')) return 0;
    nx_perf_reset(&g_p);
    __atomic_store_n(&hle_read_probe, k_read_probe, __ATOMIC_RELEASE);
    __atomic_store_n(&g_ff7_perf_on, 1, __ATOMIC_RELEASE);   /* last: every probe may run from here on */
    return 1;
}

void ff7r_perf_frame(int mode, uint64_t now, uint32_t apm_conf)
{
    if (!FF7R_PERF_ON() || !t_game) return;
    if (mode != g_mode || g_slot < 0) {
        g_mode = mode;
        g_slot = nx_perf_slot(&g_p, mode);
        atomic_store_explicit(&g_rt_slot, g_slot, memory_order_relaxed);
    }
    nx_perf_mode *m = cur();
    if (g_last && m) nx_perf_interval(m, us_of(now - g_last), g_pend_limit, g_pend_frame, g_pend_undrawn);
    if (m && apm_conf) nx_perf_tag_apm(m, apm_conf);
    g_last = now;
    g_pend_limit = g_pend_frame = 0;
    g_pend_undrawn = 0;
}

static int append(char *buf, size_t n, size_t at, const char *line)
{
    const size_t len = strlen(line);
    if (at + (at ? 1 : 0) + len + 1 > n) return (int)at;
    if (at) buf[at++] = '\n';
    memcpy(buf + at, line, len + 1);
    return (int)(at + len);
}

int ff7r_perf_window_text(char *buf, size_t n)
{
    if (!n) return 0;
    buf[0] = 0;
    if (!FF7R_PERF_ON() || !t_game) return 0;
    size_t at = 0;
    if (!g_said_start) {
        g_said_start = 1;
        at = (size_t)append(buf, n, at, "nx: perf: on (FF7_PERF=1): per 5 s window and game mode, three lines (frame split, "
                                        "resources and files, interpreter) and a sys line; times avg/max in ms");
        char line[256];
        if (g_gpu_timer == 1)
            snprintf(line, sizeof line, "nx: perf: gpu timer: available (the renderer's timer queries are on): gpu is the "
                                        "GPU's time per frame");
        else if (g_gpu_timer == 0)
            snprintf(line, sizeof line, "nx: perf: gpu timer: NOT available (no timer query extension): gpu stays -");
        else
            snprintf(line, sizeof line, "nx: perf: gpu timer: not reported by this renderer (%s): gpu shows what bgfx's "
                                        "stats carry", g_gpu_timer == -1 ? "no OpenGL probe" : "no bgfx stats seen");
        at = (size_t)append(buf, n, at, line);
    }
    /* The render thread stops adding (slot -1: its samples for these few microseconds are dropped, none is put under
     * another mode), its numbers since the last window go into the modes they were added under (take() zeroes them),
     * the window is copied out and reset, and the render thread adds to the current mode's new slot (0) again. */
    atomic_store_explicit(&g_rt_slot, -1, memory_order_relaxed);
    for (int s = 0; s < g_p.nmodes; s++) {
        nx_perf_mode *m = &g_p.m[s];
        collect_stat(&m->submit, g_rt[s][RT_SUBMIT]);
        collect_stat(&m->flip, g_rt[s][RT_FLIP]);
        collect_stat(&m->cmds, g_rt[s][RT_CMDS]);
        collect_io(&m->tex_rt, g_rt[s][RT_TEX]);
        collect_io(&m->upd_rt, g_rt[s][RT_UPD]);
        collect_io(&m->shader_rt, g_rt[s][RT_SHADER]);
        collect_io(&m->prog_rt, g_rt[s][RT_PROG]);
    }
    static nx_perf done;   /* game thread only */
    done = g_p;
    nx_perf_reset(&g_p);
    g_slot = nx_perf_slot(&g_p, g_mode);
    atomic_store_explicit(&g_rt_slot, g_slot, memory_order_relaxed);
    if (at + 2 < n) {
        const size_t sep = at ? 1 : 0;
        const int r = nx_perf_window_text(&done, buf + at + sep, n - at - sep);
        if (r > 0) {
            if (sep) buf[at] = '\n';
            at += sep + (size_t)r;
        } else {
            buf[at] = 0;
        }
    }
    return (int)at;
}

void ff7r_perf_take_audio(uint32_t *n, uint64_t *sum_us, uint32_t *max_us, uint32_t *underruns)
{
    *n = (uint32_t)take(&g_au_n);
    *sum_us = take(&g_au_sum);
    const uint64_t mx = take(&g_au_max);
    *max_us = mx > 0xffffffffu ? 0xffffffffu : (uint32_t)mx;
    *underruns = (uint32_t)take(&g_au_under);
}

void ff7r_perf_headless_frame(void)
{
    static int started;
    static uint64_t win_start;
    if (!ff7r_perf_init()) return;
    const uint64_t now = ff7r_perf_ticks();
    ff7r_perf_frame(ff7_current_mode ? ff7_current_mode() : -1, now, 0);
    if (!started) { started = 1; win_start = now; return; }
    if (now - win_start < 5 * ff7r_perf_freq()) return;
    win_start = now;
    static char text[4096];
    if (ff7r_perf_window_text(text, sizeof text) > 0) fprintf(stderr, "%s\n", text);
}

/* ---- the probes ---- */

void ff7r_perf_limit_begin(void)
{
    if (t_game) g_limit_t0 = ff7r_perf_ticks();
}

void ff7r_perf_limit_end(void)
{
    if (!t_game || !g_limit_t0) return;
    g_pend_limit += us_since(g_limit_t0);
    g_limit_t0 = 0;
}

void ff7r_perf_undrawn(void)
{
    if (t_game) g_pend_undrawn++;
}

void ff7r_perf_bgfx_frame(uint64_t t0, const ff7r_perf_bgfx *s)
{
    if (!t0 || !t_game) return;
    const uint64_t us = us_since(t0);
    g_pend_frame += us;
    g_gpu_timer = s->gpu_timer;
    nx_perf_mode *m = cur();
    if (!m) return;
    nx_perf_stat_add(&m->frame, us);
    if (s->cpu_freq > 0 && s->wait_submit >= 0)
        nx_perf_stat_add(&m->wait_submit, (uint64_t)s->wait_submit * 1000000ull / (uint64_t)s->cpu_freq);
    nx_perf_stat_add(&m->draws, s->draws);
    if (s->gpu_frame != g_gpu_frame && s->gpu_end > s->gpu_begin && s->gpu_freq > 0) {
        g_gpu_frame = s->gpu_frame;
        nx_perf_stat_add(&m->gpu, (uint64_t)(s->gpu_end - s->gpu_begin) * 1000000ull / (uint64_t)s->gpu_freq);
    }
}

void ff7r_perf_tex(uint64_t t0, uint64_t bytes, int png)
{
    if (!t0) return;   /* perf came on after this probe's T0 */
    nx_perf_mode *m = t_game ? cur() : NULL;
    if (!m) return;
    const uint64_t us = us_since(t0);
    nx_perf_io_add(&m->tex, us, bytes);
    if (png) nx_perf_io_add(&m->decode, us, bytes);
}

void ff7r_perf_open(uint64_t t0)
{
    if (!t0) return;   /* perf came on after this probe's T0 */
    nx_perf_mode *m = t_game ? cur() : NULL;
    if (m) nx_perf_io_add(&m->open, us_since(t0), 0);
}

void ff7r_perf_stat(uint64_t t0)
{
    if (!t0) return;   /* perf came on after this probe's T0 */
    nx_perf_mode *m = t_game ? cur() : NULL;
    if (m) nx_perf_io_add(&m->stat, us_since(t0), 0);
}

void ff7r_perf_extract(uint64_t t0, uint64_t bytes)
{
    if (!t0) return;   /* perf came on after this probe's T0 */
    nx_perf_mode *m = t_game ? cur() : NULL;
    if (m) nx_perf_io_add(&m->extract, us_since(t0), bytes);
}

void ff7r_perf_read(uint64_t t0, uint64_t bytes)
{
    if (!t0) return;   /* perf came on after this probe's T0 */
    nx_perf_mode *m = t_game ? cur() : NULL;
    if (m) nx_perf_io_add(&m->read, us_since(t0), bytes);
}

static __thread uint64_t t_read_t0;
static void k_read_probe(int phase, uint32_t bytes)
{
    if (!FF7R_PERF_ON() || !t_game) return;
    if (phase == 0) { t_read_t0 = ff7r_perf_ticks(); return; }
    if (t_read_t0) ff7r_perf_read(t_read_t0, bytes);
    t_read_t0 = 0;
}

void ff7r_perf_interp(uint32_t va, uint64_t t0, uint64_t steps)
{
    if (!t0) return;   /* perf came on after this probe's T0 */
    nx_perf_mode *m = t_game ? cur() : NULL;
    if (m) nx_perf_interp(m, va, us_since(t0), steps);
}

void ff7r_perf_audio_mix(uint64_t t0)
{
    if (!t0 || !on_acquire()) return;
    const uint64_t us = us_since(t0);
    atomic_fetch_add_explicit(&g_au_n, 1, memory_order_relaxed);
    atomic_fetch_add_explicit(&g_au_sum, us, memory_order_relaxed);
    if (us > atomic_load_explicit(&g_au_max, memory_order_relaxed)) atomic_store_explicit(&g_au_max, us, memory_order_relaxed);
    void (*sampler)(int) = __atomic_load_n(&ff7r_perf_thread_sampler, __ATOMIC_ACQUIRE);
    if (++g_au_blocks % 100 == 0 && sampler) sampler(FF7R_PERF_THR_FEEDER);
}

void ff7r_perf_audio_underrun(void)
{
    if (!on_acquire()) return;
    atomic_fetch_add_explicit(&g_au_under, 1, memory_order_relaxed);
}

void ff7r_perf_bgfx_event(int ev, uint32_t a, uint32_t b)
{
    if (!on_acquire() || ev < 0 || ev >= FF7R_PERF_RT_N) return;
    static const int kind_of[FF7R_PERF_RT_N / 2] = { RT_FLIP, RT_CMDS, RT_SUBMIT, RT_TEX, RT_UPD, RT_SHADER, RT_PROG };
    const int kind = kind_of[ev / 2];
    const uint64_t now = ff7r_perf_ticks();
    if (!(ev & 1)) { g_rt_t0[kind] = now; return; }
    if (!g_rt_t0[kind]) return;
    const uint64_t us = us_of(now - g_rt_t0[kind]);
    g_rt_t0[kind] = 0;
    switch (kind) {
    case RT_TEX: case RT_SHADER: rt_add(kind, us, 1, a); break;
    case RT_UPD: rt_add(kind, us, a, b); break;
    case RT_CMDS:   /* a render frame runs two batches (before and after the submit): one sample per frame */
        g_rt_cmds += us;
        if (a) { rt_add(kind, g_rt_cmds, 1, 0); g_rt_cmds = 0; }
        break;
    default: rt_add(kind, us, 1, 0); break;
    }
    if (kind == RT_FLIP && now - g_rt_sampled >= ff7r_perf_freq()) {
        void (*sampler)(int) = __atomic_load_n(&ff7r_perf_thread_sampler, __ATOMIC_ACQUIRE);
        g_rt_sampled = now;
        if (sampler) sampler(FF7R_PERF_THR_RENDER);
    }
}
