/* nx_frames.c - see nx_frames.h. */
#include "nx_frames.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const uint64_t k_edges_us[NX_FRAMES_BUCKETS - 1] = { 8400, 16800, 25000, 33400, 50000 };

void nx_frames_reset(nx_frames *f) { memset(f, 0, sizeof *f); }

void nx_frames_add(nx_frames *f, uint64_t dt_us, int mode)
{
    int i = 0;
    while (i < f->nmodes && f->mode[i] != mode) i++;
    if (i == f->nmodes) {
        if (i == NX_FRAMES_MODES) { f->dropped++; return; }
        f->nmodes++;
        f->mode[i] = mode;
    }
    int b = 0;
    while (b < NX_FRAMES_BUCKETS - 1 && dt_us >= k_edges_us[b]) b++;
    f->bucket[i][b]++;
    if (dt_us > 25000) f->over25[i]++;
    if (dt_us > f->max_us[i]) f->max_us[i] = dt_us;
    if (f->nsamples[i] < NX_FRAMES_SAMPLES) f->sample_us[i][f->nsamples[i]++] = dt_us > 0xffffffffu ? 0xffffffffu : (uint32_t)dt_us;
    f->n[i]++;
}

static int cmp_u32(const void *a, const void *b)
{
    const uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    return x < y ? -1 : x > y;
}

/* nearest-rank percentile of the stored samples (sorted copy) */
static double pct_ms(const nx_frames *f, int i, int pct)
{
    uint32_t tmp[NX_FRAMES_SAMPLES];
    const uint32_t ns = f->nsamples[i];
    if (!ns) return 0.0;
    memcpy(tmp, f->sample_us[i], ns * sizeof tmp[0]);
    qsort(tmp, ns, sizeof tmp[0], cmp_u32);
    uint32_t rank = (uint32_t)(((uint64_t)ns * pct + 99) / 100);   /* ceil(ns*pct/100) */
    if (rank < 1) rank = 1;
    return tmp[rank - 1] / 1000.0;
}

int nx_frames_line(const nx_frames *f, int i, char *buf, size_t n)
{
    if (i < 0 || i >= f->nmodes) return 0;
    const int r = snprintf(buf, n, "nx: frames: mode %d n %u p50 %.1fms p99 %.1fms max %.1fms >25ms %u (%u/%u/%u/%u/%u/%u buckets)",
                           f->mode[i], (unsigned)f->n[i], pct_ms(f, i, 50), pct_ms(f, i, 99), f->max_us[i] / 1000.0,
                           (unsigned)f->over25[i], (unsigned)f->bucket[i][0], (unsigned)f->bucket[i][1],
                           (unsigned)f->bucket[i][2], (unsigned)f->bucket[i][3], (unsigned)f->bucket[i][4],
                           (unsigned)f->bucket[i][5]);
    return (r < 0 || (size_t)r >= n) ? 0 : r;
}

#ifdef __SWITCH__
#include "nx_log.h"
#include <switch.h>
#if defined(__has_include)
#if __has_include(<ouncevk/profile.h>)
#include <ouncevk/profile.h>
#define NX_HAVE_OUNCEVK_PROFILE 1
#endif
#if __has_include(<switch2/services/vi2.h>)
#define NX_HAVE_VI2_REFRESH 1
#endif
#endif

#define NX_FRAMES_WINDOW_S 5

static nx_frames g_f;
static uint64_t g_last_tick, g_win_start;
static int g_started, g_logged_start;

static void log_start(void)
{
    u16 num = 0, den = 0;
    const Result rc = nwindowGetPresentInterval(nwindowGetDefault(), &num, &den);
    nx_logf("nx: nwindowGetPresentInterval rc 0x%x -> %u/%u", (unsigned)rc, (unsigned)num, (unsigned)den);
#ifdef NX_HAVE_VI2_REFRESH
    Vi2Display *d = NULL;
    u32 hz = 0;
    bool vrr = false;
    Result r2 = nwindowGetVi2Display(nwindowGetDefault(), &d);
    if (R_SUCCEEDED(r2)) r2 = vi2QueryDisplayRefreshRate(d, &hz, &vrr);
    nx_logf("nx: vi2QueryDisplayRefreshRate rc 0x%x -> %u Hz vrr %d", (unsigned)r2, (unsigned)hz, (int)vrr);
#endif
#ifndef NX_HAVE_OUNCEVK_PROFILE
    nx_logf("nx: ouncevk/profile.h not found: no ouncevk present stats");
#endif
}

#ifdef NX_HAVE_OUNCEVK_PROFILE
static void log_ouncevk(void)
{
    struct ouncevk_profile p;
    if (!ouncevk_profile_read(&p, true)) { nx_logf("nx: ouncevk: profile unavailable (native GPU device not open)"); return; }
    static const enum ouncevk_profile_timer t[3] = { OUNCEVK_PROFILE_PRESENT, OUNCEVK_PROFILE_ACQUIRE, OUNCEVK_PROFILE_SUBMIT };
    char line[256];
    int n = snprintf(line, sizeof line, "ouncevk:");
    for (int i = 0; i < 3 && n > 0 && n < (int)sizeof line; i++) {
        const struct ouncevk_profile_timer_stats *s = &p.timers[t[i]];
        n += snprintf(line + n, sizeof line - (size_t)n, " %s count %llu total %lluus max %lluus;", ouncevk_profile_timer_name(t[i]),
                      (unsigned long long)s->count, (unsigned long long)s->total_us, (unsigned long long)s->max_us);
    }
    nx_logf("%s", line);
}
#endif

void nx_frames_tick(int mode)
{
    const uint64_t now = armGetSystemTick(), freq = armGetSystemTickFreq();
    if (!g_started) {
        g_started = 1;
        g_last_tick = g_win_start = now;
        return;
    }
    const uint64_t dt_us = (now - g_last_tick) * 1000000ull / freq;
    g_last_tick = now;
    nx_frames_add(&g_f, dt_us, mode);
    if ((now - g_win_start) / freq < NX_FRAMES_WINDOW_S) return;
    if (!g_logged_start) {   /* after one window, so the swapchain owns the layer before the display query opens it */
        g_logged_start = 1;
        log_start();
    }
    char buf[256];
    for (int i = 0; i < g_f.nmodes; i++)
        if (nx_frames_line(&g_f, i, buf, sizeof buf)) nx_logf("%s", buf);
    if (g_f.dropped) nx_logf("nx: frames: %u frame(s) in more than %d modes not counted", (unsigned)g_f.dropped, NX_FRAMES_MODES);
#ifdef NX_HAVE_OUNCEVK_PROFILE
    log_ouncevk();
#endif
    nx_frames_reset(&g_f);
    g_win_start = now;
}
#endif
