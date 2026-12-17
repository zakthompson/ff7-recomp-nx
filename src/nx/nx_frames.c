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
    if (r < 0 || (size_t)r >= n) return 0;
    if (f->n[i] > f->nsamples[i]) {   /* percentiles from the first samples only */
        const int r2 = snprintf(buf + r, n - (size_t)r, " (sampled %u)", (unsigned)NX_FRAMES_SAMPLES);
        if (r2 < 0 || (size_t)r2 >= n - (size_t)r) return 0;
        return r + r2;
    }
    return r;
}

uint64_t nx_frames_clock_step(nx_frames_clock *c, uint64_t now, uint64_t freq)
{
    const uint64_t dt = (now - c->last) * 1000000ull / freq;
    c->last = now;
    return dt;
}

int nx_frames_window_due(const nx_frames_clock *c, uint64_t now, uint64_t freq, unsigned seconds)
{
    return (now - c->win_start) / freq >= seconds;
}

void nx_frames_clock_rebase(nx_frames_clock *c, uint64_t t) { c->last = c->win_start = t; }

int nx_frames_window_text(const nx_frames *f, char *buf, size_t n)
{
    size_t len = 0;
    buf[0] = 0;
    for (int i = 0; i < f->nmodes; i++) {
        const int r = nx_frames_line(f, i, buf + len, n - len);
        if (!r) break;
        len += (size_t)r;
        if (len + 1 < n) { buf[len++] = '\n'; buf[len] = 0; }
    }
    if (len && buf[len - 1] == '\n') buf[--len] = 0;
    return (int)len;
}

/* ---- the queue to the pump (one producer, one consumer; see nx_frames.h) ---- */

char *nx_frames_queue_begin(nx_frames_queue *q)
{
    const uint32_t head = atomic_load_explicit(&q->head, memory_order_relaxed);   /* only this thread writes it */
    const uint32_t tail = atomic_load_explicit(&q->tail, memory_order_acquire);   /* the pump is done with that slot */
    if (head - tail >= NX_FRAMES_QSLOTS) { q->lost++; return NULL; }
    char *t = q->text[head % NX_FRAMES_QSLOTS];
    t[0] = 0;
    if (q->lost) {
        snprintf(t, NX_FRAMES_QTEXT, "nx: frames: %u window(s) not logged: the pump was behind\n", (unsigned)q->lost);
        q->lost = 0;
    }
    return t;
}

void nx_frames_queue_commit(nx_frames_queue *q)
{
    const uint32_t head = atomic_load_explicit(&q->head, memory_order_relaxed);
    atomic_store_explicit(&q->head, head + 1, memory_order_release);   /* the text above is visible before the count */
}

const char *nx_frames_queue_front(nx_frames_queue *q)
{
    const uint32_t tail = atomic_load_explicit(&q->tail, memory_order_relaxed);   /* only the pump writes it */
    const uint32_t head = atomic_load_explicit(&q->head, memory_order_acquire);
    return head == tail ? NULL : q->text[tail % NX_FRAMES_QSLOTS];
}

void nx_frames_queue_pop(nx_frames_queue *q)
{
    const uint32_t tail = atomic_load_explicit(&q->tail, memory_order_relaxed);
    if (tail == atomic_load_explicit(&q->head, memory_order_acquire)) return;
    atomic_store_explicit(&q->tail, tail + 1, memory_order_release);   /* the slot is free once the count moves */
}

#ifdef __SWITCH__
#include "nx_log.h"
#include <stdarg.h>
#include <switch.h>
/* Switch 2 only (libounce): libnx has no OunceVK, no vi2 and no nwindowGetPresentInterval */
#if defined(__SWITCH2__) && defined(__has_include)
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
static nx_frames_clock g_clk;
static nx_frames_queue g_q;   /* to nx_main's pump (nx_frames_drain) */
static int g_started, g_off, g_logged_start;

/* Appends one line (and its newline) to a queue slot; a line past the slot's end is cut, and still ends in a newline. */
static void put(char *t, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void put(char *t, const char *fmt, ...)
{
    size_t len = strlen(t);
    if (len + 2 >= NX_FRAMES_QTEXT) return;
    const size_t cap = NX_FRAMES_QTEXT - len - 1;   /* one byte kept for the newline */
    va_list ap;
    va_start(ap, fmt);
    const int r = vsnprintf(t + len, cap, fmt, ap);
    va_end(ap);
    if (r < 0) { t[len] = 0; return; }
    len += (size_t)r < cap ? (size_t)r : cap - 1;
    t[len++] = '\n';
    t[len] = 0;
}

/* The CPU, GPU and EMC clocks, once (Q-S1-4 reads them to tell a stock-clock run from an overclocked one). The service
 * session is opened, read and closed inside this one function: nothing is held across __appExit. clkrst is
 * 8.0.0+; before that pcv. A failure logs its rc and leaves that clock 0; there is no other source. */
static void put_clocks(char *t)
{
    static const PcvModuleId ids[3] = { PcvModuleId_CpuBus, PcvModuleId_GPU, PcvModuleId_EMC };
    static const PcvModule old_ids[3] = { PcvModule_CpuBus, PcvModule_GPU, PcvModule_EMC };   /* pcv's own numbering */
    u32 hz[3] = { 0, 0, 0 };
    Result rc = 0;
    const char *via = "clkrst";
    if (hosversionAtLeast(8, 0, 0)) {
        rc = clkrstInitialize();
        if (R_SUCCEEDED(rc)) {
            for (int i = 0; i < 3; i++) {
                ClkrstSession s;
                Result r = clkrstOpenSession(&s, ids[i], 3);
                if (R_SUCCEEDED(r)) {
                    r = clkrstGetClockRate(&s, &hz[i]);
                    clkrstCloseSession(&s);
                }
                if (R_FAILED(r) && R_SUCCEEDED(rc)) rc = r;   /* the first failure; the others still read */
            }
            clkrstExit();
        }
    } else {
        via = "pcv";
        rc = pcvInitialize();
        if (R_SUCCEEDED(rc)) {
            for (int i = 0; i < 3; i++) {
                const Result r = pcvGetClockRate(old_ids[i], &hz[i]);
                if (R_FAILED(r) && R_SUCCEEDED(rc)) rc = r;
            }
            pcvExit();
        }
    }
    put(t, "nx: clocks cpu %u MHz gpu %u MHz emc %u MHz (%s rc 0x%x)", (unsigned)(hz[0] / 1000000), (unsigned)(hz[1] / 1000000),
        (unsigned)(hz[2] / 1000000), via, (unsigned)rc);
}

/* The display read-backs, once, after the first window (so the swapchain owns the layer before the query opens it). */
static void put_start(char *t)
{
    put_clocks(t);
#ifdef __SWITCH2__
    u16 num = 0, den = 0;
    const Result rc = nwindowGetPresentInterval(nwindowGetDefault(), &num, &den);
    put(t, "nx: nwindowGetPresentInterval rc 0x%x -> %u/%u", (unsigned)rc, (unsigned)num, (unsigned)den);
#else
    put(t, "nx: Switch 1: no present interval, refresh rate or ouncevk read-backs (libnx has none)");
#endif
#ifdef NX_HAVE_VI2_REFRESH
    Vi2Display *d = NULL;
    u32 hz = 0;
    bool vrr = false;
    Result r2 = nwindowGetVi2Display(nwindowGetDefault(), &d);
    if (R_SUCCEEDED(r2)) r2 = vi2QueryDisplayRefreshRate(d, &hz, &vrr);
    put(t, "nx: vi2QueryDisplayRefreshRate rc 0x%x -> %u Hz vrr %d", (unsigned)r2, (unsigned)hz, (int)vrr);
#endif
#if defined(__SWITCH2__) && !defined(NX_HAVE_OUNCEVK_PROFILE)
    put(t, "nx: ouncevk/profile.h not found: no ouncevk present stats");
#endif
}

#ifdef NX_HAVE_OUNCEVK_PROFILE
static void put_ouncevk(char *t)
{
    struct ouncevk_profile p;
    if (!ouncevk_profile_read(&p, true)) { put(t, "nx: ouncevk: profile unavailable (native GPU device not open)"); return; }
    static const enum ouncevk_profile_timer k[3] = { OUNCEVK_PROFILE_PRESENT, OUNCEVK_PROFILE_ACQUIRE, OUNCEVK_PROFILE_SUBMIT };
    char line[256];
    int n = snprintf(line, sizeof line, "ouncevk:");
    for (int i = 0; i < 3 && n > 0 && n < (int)sizeof line; i++) {
        const struct ouncevk_profile_timer_stats *s = &p.timers[k[i]];
        n += snprintf(line + n, sizeof line - (size_t)n, " %s count %llu total %lluus max %lluus;", ouncevk_profile_timer_name(k[i]),
                      (unsigned long long)s->count, (unsigned long long)s->total_us, (unsigned long long)s->max_us);
    }
    put(t, "%s", line);
}
#endif

void nx_frames_tick(int mode)
{
    if (g_off) return;
    const uint64_t now = armGetSystemTick(), freq = armGetSystemTickFreq();
    if (!g_started) {
        g_started = 1;
        const char *e = getenv("FF7_FRAME_LOG");
        g_off = e && !strcmp(e, "0");
        char *t = nx_frames_queue_begin(&g_q);
        if (t) {
            if (g_off)
                put(t, "nx: frames: FF7_FRAME_LOG=0: the frame log is off (no frame-time, display or OunceVK lines)");
            else
                put(t, "nx: frames: frame log on: a line per game mode every %d s, written by the main thread's pump "
                       "(FF7_FRAME_LOG=0 turns it off)", NX_FRAMES_WINDOW_S);
            nx_frames_queue_commit(&g_q);
        }
        nx_frames_clock_rebase(&g_clk, now);
        return;
    }
    nx_frames_add(&g_f, nx_frames_clock_step(&g_clk, now, freq), mode);
    if (!nx_frames_window_due(&g_clk, now, freq, NX_FRAMES_WINDOW_S)) return;
    /* the window's text goes to a queue slot; nx_main's pump writes it (an fsync per line, off this thread). A full
     * queue drops the window (counted, said in the next slot); its OunceVK counters carry over to the next one. */
    char *t = nx_frames_queue_begin(&g_q);
    if (t) {
        if (!g_logged_start) {
            g_logged_start = 1;
            put_start(t);
        }
        if (g_f.dropped) put(t, "nx: frames: %u frame(s) in more than %d modes not counted", (unsigned)g_f.dropped, NX_FRAMES_MODES);
        const size_t len = strlen(t);
        const int r = len + 2 < NX_FRAMES_QTEXT ? nx_frames_window_text(&g_f, t + len, NX_FRAMES_QTEXT - len - 1) : 0;
        if (r > 0) { t[len + (size_t)r] = '\n'; t[len + (size_t)r + 1] = 0; }
#ifdef NX_HAVE_OUNCEVK_PROFILE
        put_ouncevk(t);
#endif
        /* this thread's share of the frame log, on the window's own text (it used to be the fsync stall, reported a
         * window late) */
        put(t, "nx: frames: window took %.2fms on the game thread", (armGetSystemTick() - now) * 1000000ull / freq / 1000.0);
        nx_frames_queue_commit(&g_q);
    }
    nx_frames_reset(&g_f);
    /* the next window starts at this frame's tick: the formatting above is counted in the next frame (M3-R15's
     * exclusion was for the fsync stall, which no longer happens here; see nx_frames.h) */
    nx_frames_clock_rebase(&g_clk, now);
}

void nx_frames_drain(void)
{
    const char *t;
    while ((t = nx_frames_queue_front(&g_q))) {
        for (const char *p = t; *p;) {
            const char *e = strchr(p, '\n');
            const int n = e ? (int)(e - p) : (int)strlen(p);
            if (n) nx_logf("%.*s", n, p);
            p += n + (e ? 1 : 0);
        }
        nx_frames_queue_pop(&g_q);
    }
}
#endif
