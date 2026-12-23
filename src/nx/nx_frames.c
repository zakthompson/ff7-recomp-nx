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
        if (i == NX_FRAMES_MODES) { f->dropped++; f->last = 0; return; }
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
    f->last = i + 1;
    f->last_us = dt_us;
}

void nx_frames_extend(nx_frames *f, uint64_t more_us)
{
    const int i = f->last - 1;
    if (i < 0) return;
    const uint64_t was = f->last_us, us = was + more_us;
    int a = 0, b = 0;
    while (a < NX_FRAMES_BUCKETS - 1 && was >= k_edges_us[a]) a++;
    while (b < NX_FRAMES_BUCKETS - 1 && us >= k_edges_us[b]) b++;
    f->bucket[i][a]--;
    f->bucket[i][b]++;
    if (was <= 25000 && us > 25000) f->over25[i]++;
    if (us > f->max_us[i]) f->max_us[i] = us;
    if (f->n[i] == f->nsamples[i]) f->sample_us[i][f->nsamples[i] - 1] = us > 0xffffffffu ? 0xffffffffu : (uint32_t)us;
    f->last_us = us;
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

void nx_frames_wait(nx_frames *f, nx_frames_clock *c, uint64_t ticks, uint64_t freq)
{
    if (!f->last) return;
    nx_frames_extend(f, ticks * 1000000ull / freq);
    c->last += ticks;
}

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

uint32_t nx_frames_queue_free(nx_frames_queue *q)
{
    const uint32_t head = atomic_load_explicit(&q->head, memory_order_relaxed);
    const uint32_t tail = atomic_load_explicit(&q->tail, memory_order_acquire);
    return head - tail >= NX_FRAMES_QSLOTS ? 0 : NX_FRAMES_QSLOTS - (head - tail);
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

/* ---- the hitch lines' ring (one producer, one consumer; see nx_frames.h) ---- */

uint32_t nx_frames_hring_free(nx_frames_hring *r)
{
    const uint32_t head = atomic_load_explicit(&r->head, memory_order_relaxed);   /* only this thread writes it */
    const uint32_t tail = atomic_load_explicit(&r->tail, memory_order_acquire);   /* the pump is done with those bytes */
    return NX_FRAMES_HRING - (head - tail);
}

int nx_frames_hring_put(nx_frames_hring *r, const char *text, size_t n)
{
    if (n > nx_frames_hring_free(r)) return 0;
    const uint32_t head = atomic_load_explicit(&r->head, memory_order_relaxed);
    const uint32_t at = head % NX_FRAMES_HRING, first = NX_FRAMES_HRING - at < n ? NX_FRAMES_HRING - at : (uint32_t)n;
    memcpy(r->text + at, text, first);
    memcpy(r->text, text + first, n - first);
    atomic_store_explicit(&r->head, head + (uint32_t)n, memory_order_release);   /* the bytes before the count */
    return 1;
}

uint32_t nx_frames_hring_peek(nx_frames_hring *r, const char **a, uint32_t *na, const char **b, uint32_t *nb)
{
    const uint32_t tail = atomic_load_explicit(&r->tail, memory_order_relaxed);   /* only the pump writes it */
    const uint32_t head = atomic_load_explicit(&r->head, memory_order_acquire);
    const uint32_t n = head - tail, at = tail % NX_FRAMES_HRING;
    *na = NX_FRAMES_HRING - at < n ? NX_FRAMES_HRING - at : n;
    *nb = n - *na;
    *a = r->text + at;
    *b = r->text;
    return n;
}

void nx_frames_hring_pop(nx_frames_hring *r, uint32_t n)
{
    const uint32_t tail = atomic_load_explicit(&r->tail, memory_order_relaxed);
    const uint32_t used = atomic_load_explicit(&r->head, memory_order_acquire) - tail;
    atomic_store_explicit(&r->tail, tail + (n < used ? n : used), memory_order_release);   /* the bytes are free */
}

#ifdef __SWITCH__
#include "nx_log.h"
#include "nx_perf.h"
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

/* FF7_PERF=1 (S1c, src/host/ff7_perf.h): ff7_core's probes and window (ff7_perf.c) and the sys line's samplers
 * (nx_perf_sys.c, the game NRO's nx_game_main). Weak: the bring-up NRO links this file without them (all NULL there).
 * The game NRO's link requires them (src/nx/CMakeLists.txt). */
extern int ff7r_perf_init(void) __attribute__((weak));
extern void ff7r_perf_frame(int mode, uint64_t now, uint32_t apm_conf, int finish) __attribute__((weak));
extern int ff7r_perf_window_text(char *buf, size_t n) __attribute__((weak));
extern size_t ff7r_perf_hitch_pending(void) __attribute__((weak));
extern int ff7r_perf_hitch_take(char *buf, size_t n) __attribute__((weak));
extern void nx_perf_sys_start(void) __attribute__((weak));
extern void nx_perf_sys_put(char *t, size_t cap) __attribute__((weak));
/* FF7_PERF_APM_ALT's and FF7_GL_NOFINISH's battle count and tags, FF7_BATTLE_CLOCK's and FF7_MAP_CLOCK's per-frame
 * decision */
extern uint32_t nx_perf_sys_mode(int mode, uint64_t now, uint64_t bgfx_end, int *finish) __attribute__((weak));
static int g_apm_on;   /* FF7_PERF_APM_ALT armed, FF7_GL_NOFINISH set or FF7_BATTLE_CLOCK on (nx_main's setups, before the
                        * game thread starts) */

void nx_frames_apm_armed(void) { g_apm_on = 1; }

static uint64_t g_tick_at;     /* game thread: the last drawn frame's tick (0: none yet) */
static uint64_t g_bgfx_end;    /* game thread: the end of its bgfx::frame (0: not seen yet) */

void nx_frames_bgfx_done(void)
{
    if (g_tick_at && !g_bgfx_end) g_bgfx_end = armGetSystemTick();
}
static int g_perf;   /* FF7_PERF is on (read at the first tick) */

static unsigned g_crash_s;     /* the test crash's delay in seconds; 0: not armed (set before the game thread starts) */
static uint64_t g_crash_at;    /* its tick, from the first drawn frame */

void nx_frames_test_crash_arm(unsigned s) { g_crash_s = s; }

/* The test crash: not abort() (nx_exit.c hands that to the main thread, which exits cleanly and removes the run
 * marker) but a fault on this thread, as a real crash would be. */
static void test_crash_tick(uint64_t now, uint64_t freq)
{
    if (!g_crash_at) {
        g_crash_at = now + (uint64_t)g_crash_s * freq;
        return;
    }
    if (now < g_crash_at) return;
    g_crash_s = 0;
    nx_log_play(0);   /* the line on the card before the fault */
    nx_logf("nx: test crash: now (config/test_crash_once.txt, a data abort on the game thread)");
    __asm__ volatile("str %w0, [%1]" : : "r"(0xdeadu), "r"((uintptr_t)8) : "memory");   /* unmapped: a data abort */
}

static nx_frames g_f;
static nx_frames_clock g_clk;
static nx_frames_queue g_q;   /* to nx_main's pump (nx_frames_drain) */
static nx_frames_hring g_hr;   /* FF7_PERF's hitch lines, to the pump */
static char g_hstage[NX_PERF_HITCH_TEXT + 128];   /* the game thread's copy of them on the way into g_hr */
static int g_started, g_off, g_logged_start;
static atomic_int g_drawing;   /* the first frame was drawn */

int nx_frames_drawing(void) { return atomic_load_explicit(&g_drawing, memory_order_relaxed); }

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

/* The CPU, GPU and EMC clocks (Q-S1-4 reads them to tell a stock-clock run from an overclocked one). Each service session
 * is opened, read and closed inside this one function: nothing is held across __appExit. clkrst is 8.0.0+; before that
 * pcv. A failure leaves that clock 0 and returns its rc; there is no other source. The pump's thread (S1c). */
uint32_t nx_frames_read_clocks(unsigned mhz[3], const char **via)
{
    static const PcvModuleId ids[3] = { PcvModuleId_CpuBus, PcvModuleId_GPU, PcvModuleId_EMC };
    static const PcvModule old_ids[3] = { PcvModule_CpuBus, PcvModule_GPU, PcvModule_EMC };   /* pcv's own numbering */
    u32 hz[3] = { 0, 0, 0 };
    Result rc = 0;
    *via = "clkrst";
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
        *via = "pcv";
        rc = pcvInitialize();
        if (R_SUCCEEDED(rc)) {
            for (int i = 0; i < 3; i++) {
                const Result r = pcvGetClockRate(old_ids[i], &hz[i]);
                if (R_FAILED(r) && R_SUCCEEDED(rc)) rc = r;
            }
            pcvExit();
        }
    }
    for (int i = 0; i < 3; i++) mhz[i] = (unsigned)(hz[i] / 1000000);
    return (uint32_t)rc;
}

static atomic_int g_clocks_wanted;   /* the game thread asks the pump for the clocks line (the first window) */

void nx_frames_pump(int exiting)
{
    if (exiting || !atomic_exchange(&g_clocks_wanted, 0)) return;
    unsigned mhz[3];
    const char *via;
    const uint32_t rc = nx_frames_read_clocks(mhz, &via);
    nx_logf("nx: clocks cpu %u MHz gpu %u MHz emc %u MHz (%s rc 0x%x)", mhz[0], mhz[1], mhz[2], via,
            (unsigned)rc);
}

/* The display read-backs, once, after the first window (so the swapchain owns the layer before the query opens it). */
static void put_start(char *t)
{
    atomic_store(&g_clocks_wanted, 1);   /* the pump reads and logs them (nx_frames_pump): no IPC on this thread */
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

void nx_frames_waited(uint64_t ticks)
{
    if (!g_started || g_off) return;
    nx_frames_wait(&g_f, &g_clk, ticks, armGetSystemTickFreq());
}

void nx_frames_tick(int mode)
{
    /* the drawn frame's tick (just before bgfx::frame): the frame clock's, FF7_PERF's and the battle clock's */
    const uint64_t now = armGetSystemTick(), freq = armGetSystemTickFreq();
    /* FF7_PERF_APM_ALT, FF7_GL_NOFINISH, FF7_BATTLE_CLOCK (S1c): battles counted and the battle clock decided on every
     * drawn frame, frame log on or off; 0 when none runs */
    int finish = 0;
    const uint64_t bgfx_end = g_bgfx_end;   /* the previous drawn frame's bgfx::frame end */
    g_tick_at = now;
    g_bgfx_end = 0;
    if (!nx_frames_drawing()) atomic_store_explicit(&g_drawing, 1, memory_order_relaxed);
    const uint32_t apm = g_apm_on && nx_perf_sys_mode ? nx_perf_sys_mode(mode, now, bgfx_end, &finish) : 0;
    if (g_crash_s) test_crash_tick(now, freq);
    if (g_off) return;
    if (!g_started) {
        g_started = 1;
        const char *e = getenv("FF7_FRAME_LOG");
        g_off = e && !strcmp(e, "0");
        char *t = nx_frames_queue_begin(&g_q);
        if (t) {
            if (g_off) {
                put(t, "nx: frames: FF7_FRAME_LOG=0: the frame log is off (no frame-time, display or OunceVK lines)");
                const char *pe = getenv("FF7_PERF");
                if (pe && pe[0] == '1')
                    put(t, "nx: frames: FF7_PERF=1 is ignored: its lines ride on the frame log (FF7_FRAME_LOG=0)");
            }
            else
                put(t, "nx: frames: frame log on: a line per game mode every %d s, written by the main thread's pump "
                       "(FF7_FRAME_LOG=0 turns it off)", NX_FRAMES_WINDOW_S);
            nx_frames_queue_commit(&g_q);
        }
        /* FF7_PERF (S1c): read here, on the game thread, at the first frame; the frame log carries its lines */
        if (!g_off && ff7r_perf_init && ff7r_perf_frame && ff7r_perf_window_text && nx_perf_sys_start && nx_perf_sys_put &&
            ff7r_perf_init()) {
            g_perf = 1;
            nx_perf_sys_start();
            ff7r_perf_frame(mode, now, apm, finish);
        }
        nx_frames_clock_rebase(&g_clk, now);
        return;
    }
    if (g_perf) {
        ff7r_perf_frame(mode, now, apm, finish);
        /* FF7_PERF's hitch lines into their ring as soon as they are decided, when the ring has room for all of them;
         * they wait in ff7_perf.c otherwise (which counts what it has to drop when its own buffer fills, and says so).
         * No SD write here or at the pump until a window's lines go out (see nx_frames.h). */
        const size_t pend = ff7r_perf_hitch_pending && ff7r_perf_hitch_take ? ff7r_perf_hitch_pending() : 0;
        if (pend && pend + 1 <= nx_frames_hring_free(&g_hr)) {
            const int r = ff7r_perf_hitch_take(g_hstage, sizeof g_hstage - 1);
            if (r > 0) {
                g_hstage[r] = '\n';
                nx_frames_hring_put(&g_hr, g_hstage, (size_t)r + 1);   /* fits: r <= pend */
            }
        }
    }
    nx_frames_add(&g_f, nx_frames_clock_step(&g_clk, now, freq), mode);
    if (!nx_frames_window_due(&g_clk, now, freq, NX_FRAMES_WINDOW_S)) return;
    /* the window's text goes to a queue slot; nx_main's pump writes it (one fsync per slot, off this thread). A full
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
        if (g_perf) {   /* FF7_PERF: the window's perf lines, then the sys line */
            const size_t at = strlen(t);
            if (at + 2 < NX_FRAMES_QTEXT) {
                const int pr = ff7r_perf_window_text(t + at, NX_FRAMES_QTEXT - at - 1);
                if (pr > 0) { t[at + (size_t)pr] = '\n'; t[at + (size_t)pr + 1] = 0; }
                else t[at] = 0;
            }
            nx_perf_sys_put(t, NX_FRAMES_QTEXT);
        }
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

/* the hitch lines in their ring, out in one write (sync: then one fsync) */
static void hitch_out(int sync)
{
    const char *a, *b;
    uint32_t na, nb;
    const uint32_t n = nx_frames_hring_peek(&g_hr, &a, &na, &b, &nb);
    if (!n) return;
    nx_log_lines(a, na, b, nb, sync);
    nx_frames_hring_pop(&g_hr, n);
}

int nx_frames_drain(void)
{
    const char *t;
    int wrote = 0;
    while ((t = nx_frames_queue_front(&g_q))) {
        hitch_out(0);   /* the hitches decided so far, first */
        nx_log_lines(t, strlen(t), NULL, 0, 1);   /* the slot's lines under one lock; nx_main's pump syncs them right after */
        nx_frames_queue_pop(&g_q);
        wrote = 1;
    }
    /* a long cluster of hitches: room made before the ring fills, written but not synced (the next window syncs) */
    const char *a, *b;
    uint32_t na, nb;
    if (nx_frames_hring_peek(&g_hr, &a, &na, &b, &nb) >= NX_FRAMES_HRING / 2) hitch_out(0);
    return wrote;
}

void nx_frames_drain_all(void)
{
    nx_frames_drain();
    hitch_out(1);
}
#endif
