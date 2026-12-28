/* ff7_perf.c - the FF7_PERF=1 probes and the window they add to: see ff7_perf.h (the rules) and src/nx/nx_perf.h (the
 * aggregate and its lines). Portable: the console and the Mac headless runner build the same file. */
#include "ff7_perf.h"
#include "ff7_pace.h"   /* ff7r_pace_sent */
#include "ff7_refresh.h"
#include "ff7_scene_format.h"
#include "ff7_battle_res.h"
#include "../nx/nx_perf.h"
#include "../hle/ff7_path_index.h"   /* its listings, per interval (hitch "list") */
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

int g_ff7_perf_on = 0;
void (*ff7r_perf_thread_sampler)(int which) = 0;

/* pcrecomp's ReadFile probe (patches/pcrecomp/nx-0010): before (phase 0) and after (phase 1, the bytes read) */
extern void (*hle_read_probe)(int phase, uint32_t bytes);
/* pcrecomp's CreateFileA probe (nx-0011): t0 0 before (returns the start), then the start, the host path, the result
 * (1 opened, 0 failed, -1 not tried: the path index said missing, nx-0013) */
extern uint64_t (*hle_open_probe)(uint64_t t0, const char *host, int ok);
/* src/ffnx_port/mode_hook.cpp, in FFNx builds only (the Mac's link names them with -U without FFNx: cmake/ff7core.cmake) */
extern int ff7_current_mode(void) __attribute__((weak));
extern void ff7_current_scene(int *field, int *battle) __attribute__((weak));
/* patches/bgfx/nx-0006 (bgfx.cpp): the frame number the last bgfx::frame returned; with bgfx only (-U likewise) */
extern uint32_t bgfx_nx_frame_num __attribute__((weak));

_Static_assert((int)FF7R_PERF_FILE_FOPEN == (int)NX_PERF_F_FOPEN && (int)FF7R_PERF_FILE_STAT == (int)NX_PERF_F_STAT &&
               (int)FF7R_PERF_FILE_ACCESS == (int)NX_PERF_F_ACCESS && (int)FF7R_PERF_FILE_FIND == (int)NX_PERF_F_FIND &&
               (int)FF7R_PERF_FILE_ABSENT == (int)NX_PERF_F_ABSENT && (int)FF7R_PERF_FILE_LIST == (int)NX_PERF_F_LIST &&
               (int)FF7R_PERF_FILE_WRITE == (int)NX_PERF_F_WRITE && (int)FF7R_PERF_FILE_CLOSE == (int)NX_PERF_F_CLOSE,
               "ff7_perf.h's file kinds are nx_perf.h's");
_Static_assert((int)FF7R_PASS_OTHER == (int)NX_PERF_PASS_OTHER && (int)FF7R_PASS_SHADOW == (int)NX_PERF_PASS_SHADOW &&
               (int)FF7R_PASS_SCENE == (int)NX_PERF_PASS_SCENE && (int)FF7R_PASS_MENU == (int)NX_PERF_PASS_MENU &&
               (int)FF7R_PASS_POST == (int)NX_PERF_PASS_POST && (int)FF7R_PASS_OVERLAY == (int)NX_PERF_PASS_OVERLAY,
               "ff7_perf.h's passes are nx_perf.h's");
_Static_assert((int)FF7_SCENE_RGBA16 == (int)NX_PERF_SCENE_RGBA16 && (int)FF7_SCENE_RGB10A2 == (int)NX_PERF_SCENE_RGB10A2,
               "ff7_scene_format.h's formats are nx_perf.h's");
_Static_assert((int)FF7_BATTLE_TAG_FULL == (int)NX_PERF_SCENE_FULL && (int)FF7_BATTLE_TAG_SCREEN == (int)NX_PERF_SCENE_SCREEN,
               "ff7_battle_res.h's tags are nx_perf.h's");

#if !(defined(__SWITCH__) && defined(__aarch64__)) && !defined(FF7_PERF_TEST_CLOCK)   /* the test supplies its own */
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

/* ---- the freeze watcher's counters ---- */
static _Atomic uint32_t g_beat[FF7R_BEAT_N], g_steps;
static _Atomic int g_beat_mode = -1;
static void beat(int which) { atomic_fetch_add_explicit(&g_beat[which], 1, memory_order_relaxed); }
static void step_done(void) { atomic_fetch_add_explicit(&g_steps, 1, memory_order_relaxed); }

void ff7r_perf_beats(uint32_t to[FF7R_BEAT_N], uint32_t *steps, int *mode)
{
    for (int i = 0; i < FF7R_BEAT_N; i++) to[i] = atomic_load_explicit(&g_beat[i], memory_order_relaxed);
    *steps = atomic_load_explicit(&g_steps, memory_order_relaxed);
    *mode = atomic_load_explicit(&g_beat_mode, memory_order_relaxed);
}

void ff7r_perf_beat_mixer(void) { if (on_acquire()) beat(FF7R_BEAT_MIXER); }

/* ---- the game thread's window ---- */
static __thread int t_game;          /* this thread is the game thread (marked by ff7r_perf_init) */
static int g_inited;
static nx_perf g_p;                  /* the window (game thread only) */
static int g_mode = -1, g_slot = -1; /* the current mode and its slot */
static int g_scene, g_slot_scene;    /* FF7_SCENE_FORMAT, FF7_BATTLE_RES=alt: the target's format or size now, and the slot's */
static uint64_t g_last;              /* the last drawn frame's boundary */
static uint64_t g_limit_t0;          /* the limiter's entry, 0 when not inside it */
static uint64_t g_pend_limit, g_pend_frame;   /* us since the last boundary */
static uint32_t g_pend_undrawn;
static uint64_t g_und_at;            /* the last undrawn frame's end since that boundary (0: none yet) */
static uint64_t g_und_spent;         /* g_pend_limit + g_pend_frame then */
static uint32_t g_gpu_frame;         /* the last GPU result counted */
static int g_gpu_timer = -2;         /* from the bgfx stats probe; -2: none seen */
static int g_said_start;
static unsigned g_windows;           /* windows logged */

static nx_perf_mode *cur(void) { return g_slot >= 0 ? &g_p.m[g_slot] : NULL; }
static char g_root[512];             /* the game folder (the working directory at init), cut off the hitch paths */
static size_t g_root_len;

/* ---- hitches (src/nx/nx_perf.h nx_perf_hitch) ----
 * The game thread's interval in progress (g_hf, reset at each drawn frame), and the union of its timed spans: the
 * probes' spans nest (an fopen holds its mapping, which holds a directory scan; a texture load holds its file's read)
 * and each is reported at its end, inner ones first, so a span's own part is its length less what the union gained
 * inside it since its start. g_sp keeps each ended span's end and the union after it (newest last). */
static int append(char *buf, size_t n, size_t at, const char *line);
static nx_perf_hitch g_hf;
#define SPANS 256
static uint64_t g_sp_end[SPANS], g_sp_cov[SPANS];
static unsigned g_sp_n;              /* spans ended this interval */
static uint64_t g_sp_cov_now;        /* the union so far, ticks */

/* the span [t0, now] ended: its own part (ticks), added to the union */
static uint64_t span_add(uint64_t t0, uint64_t now)
{
    if (g_last && t0 < g_last) t0 = g_last;   /* begun before this interval: its part in it */
    if (now <= t0) return 0;
    uint64_t before = 0;   /* the union at t0: the newest span that ended by then (none kept: 0, all inside) */
    const unsigned kept = g_sp_n < SPANS ? g_sp_n : SPANS;
    for (unsigned i = 0; i < kept; i++) {
        const unsigned at = (g_sp_n - 1 - i) % SPANS;
        if (g_sp_end[at] <= t0) { before = g_sp_cov[at]; break; }
    }
    const uint64_t inside = g_sp_cov_now - before, d = now - t0, own = d > inside ? d - inside : 0;
    g_sp_cov_now += own;
    const unsigned at = g_sp_n++ % SPANS;
    g_sp_end[at] = now;
    g_sp_cov[at] = g_sp_cov_now;
    return own;
}

/* a game-thread span from t0 ended now: its length in us (*own_us: its own part, without the spans inside it) */
static uint64_t game_span(uint64_t t0, uint64_t *own_us)
{
    const uint64_t now = ff7r_perf_ticks();
    const uint64_t own = span_add(t0, now);
    if (own_us) *own_us = us_of(own);
    return us_of(now - t0);
}

/* the path under the game folder: without it */
static const char *game_rel(const char *p)
{
    if (p && g_root_len && !strncmp(p, g_root, g_root_len) && p[g_root_len] == '/') return p + g_root_len + 1;
    return p;
}

/* The render thread gathers each render frame from the end of the previous flip to the end of its own (the resource
 * commands before the submit, the submit, those after it, then the flip that presents it: bgfx flips at the start of
 * the next loop, or right after with m_flipAfterRender) and publishes it under the number its submit carried into a
 * ring with a sequence count per entry (written by the render thread only). */
enum { HR_FRAME, HR_SUBMIT, HR_CMDS, HR_FLIP, HR_TEXB, HR_UPDB, HR_DRAIN, HR_CMD_N, HR_CMD_US = HR_CMD_N + NX_PERF_CMD_N,
       HR_N = HR_CMD_US + NX_PERF_CMD_N };
#define HR_RING 16
typedef struct { _Atomic uint32_t seq; _Atomic uint64_t v[HR_N]; } hr_t;
static hr_t g_hr[HR_RING];
static uint64_t g_hr_cur[HR_N];      /* render thread only: the render frame being gathered */
static int g_hr_has;                 /* render thread only: its submit was seen */
static uint64_t g_hr_cmd_t0;         /* render thread only: the command in progress */
static uint64_t g_hr_drain_t0;       /* render thread only: the wait after a load's uploads in progress */

static void hr_publish(void)
{
    hr_t *r = &g_hr[g_hr_cur[HR_FRAME] % HR_RING];
    const uint32_t q = atomic_load_explicit(&r->seq, memory_order_relaxed);
    atomic_store_explicit(&r->seq, q + 1, memory_order_relaxed);   /* odd: being written */
    atomic_thread_fence(memory_order_release);
    for (int i = 0; i < HR_N; i++) atomic_store_explicit(&r->v[i], g_hr_cur[i], memory_order_relaxed);
    atomic_store_explicit(&r->seq, q + 2, memory_order_release);
}

/* A render frame that is not presented (BGFX_FRAME_FLUSH: no flip) ends when the next one's submit begins. It is published
 * with nothing in it, so that who waits for its number goes on; its few microseconds stay with the frame that follows. */
static void hr_publish_unpresented(void)
{
    uint64_t next[HR_N];
    memcpy(next, g_hr_cur, sizeof next);
    memset(g_hr_cur, 0, sizeof g_hr_cur);
    g_hr_cur[HR_FRAME] = next[HR_FRAME];
    hr_publish();
    memcpy(g_hr_cur, next, sizeof next);
}

static uint32_t cap32(uint64_t v) { return v > 0xffffffffu ? 0xffffffffu : (uint32_t)v; }

/* render frame `frame` into *f: 1 found, 0 not in yet, -1 gone (its ring entry already holds a later frame) */
static int hr_get(uint32_t frame, nx_perf_rtf *f)
{
    hr_t *r = &g_hr[frame % HR_RING];
    for (int tries = 0; tries < 4; tries++) {
        const uint32_t q = atomic_load_explicit(&r->seq, memory_order_acquire);
        if (!q) return 0;
        if (q & 1) continue;
        uint64_t v[HR_N];
        for (int i = 0; i < HR_N; i++) v[i] = atomic_load_explicit(&r->v[i], memory_order_relaxed);
        atomic_thread_fence(memory_order_acquire);
        if (atomic_load_explicit(&r->seq, memory_order_relaxed) != q) continue;
        const int32_t d = (int32_t)((uint32_t)v[HR_FRAME] - frame);
        if (d) return d > 0 ? -1 : 0;
        f->submit_us = cap32(v[HR_SUBMIT]);
        f->cmds_us = cap32(v[HR_CMDS]);
        f->flip_us = cap32(v[HR_FLIP]);
        f->tex_bytes = v[HR_TEXB];
        f->upd_bytes = v[HR_UPDB];
        f->drain_us = cap32(v[HR_DRAIN]);
        for (int c = 0; c < NX_PERF_CMD_N; c++) {
            f->cmd_n[c] = cap32(v[HR_CMD_N + c]);
            f->cmd_us[c] = cap32(v[HR_CMD_US + c]);
        }
        return 1;
    }
    return 0;
}

/* The game thread's finished frames: each waits until bgfx::frame has named its render frame (bgfx_nx_frame_num,
 * read right after it) and that frame is in; a hitch then waits for the next NX_PERF_HITCH_NEXT render frames. */
#define HP_N 16
#define HP_WAIT_OWN 8                /* boundaries to wait for its own render frame before it is decided without */
#define HP_WAIT_ALL 40               /* ... and for all of them before it is logged with what came */
typedef struct { nx_perf_hitch h; int state; uint32_t frame, next; unsigned age; } hp_t;   /* state: 0 free, 1 own, 2 next */
enum { HP_FREE, HP_OWN, HP_NEXT };
static hp_t g_hp[HP_N];
static int g_hp_last = -1;           /* the frame pushed at the last boundary, until bgfx::frame names its render frame */
static int g_hp_sent = -1;           /* the frame pushed at the last boundary, until the next one */
static int g_hp_named[HP_N];         /* its render frame is known */
#define HTEXT NX_PERF_HITCH_TEXT      /* the hitch lines waiting for the frame log's hitch ring (nx_frames.c) */
static char g_htext[HTEXT];
static size_t g_hlen;
static uint32_t g_hn;                /* hitches in g_htext */
static uint32_t g_hlost;             /* hitches dropped: no room */

static void hitch_log(hp_t *e)
{
    e->state = HP_FREE;
    const size_t sep = g_hlen ? 1 : 0;
    if (g_hlen + sep + 2 > HTEXT) { g_hlost++; return; }
    const int r = nx_perf_hitch_text(&e->h, g_htext + g_hlen + sep, HTEXT - g_hlen - sep);
    if (r <= 0) { g_htext[g_hlen] = 0; g_hlost++; return; }
    if (sep) g_htext[g_hlen] = '\n';
    g_hlen += sep + (size_t)r;
    g_hn++;
}

/* its own render frame is in (or will not come): a hitch waits for the next ones, anything else is dropped */
static void hitch_decide(hp_t *e)
{
    if (!nx_perf_hitch_is(&e->h)) { e->state = HP_FREE; return; }
    if (!e->h.rt_n) { hitch_log(e); return; }
    e->state = HP_NEXT;
    e->next = e->frame + 1;
}

static void hitch_step(void)
{
    for (int i = 0; i < HP_N; i++) {
        hp_t *e = &g_hp[i];
        if (e->state == HP_FREE) continue;
        e->age++;
        nx_perf_rtf f;
        if (e->state == HP_OWN) {
            const int r = g_hp_named[i] ? hr_get(e->frame, &f) : 0;
            if (r > 0) {
                /* the two before its own first: this interval's bgfx.frame waited for own-2 (nx_perf.h) */
                for (uint32_t d = NX_PERF_HITCH_PREV; d >= 1; d--) {
                    nx_perf_rtf p;
                    if (hr_get(e->frame - d, &p) > 0) nx_perf_hitch_rt_prev(&e->h, &p, -(int)d);
                }
                nx_perf_hitch_rt(&e->h, &f);
            }
            if (r != 0 || e->age >= HP_WAIT_OWN) hitch_decide(e);
            if (e->state != HP_NEXT) continue;
        }
        while (e->next - e->frame <= NX_PERF_HITCH_NEXT) {
            const int r = hr_get(e->next, &f);
            if (!r) break;
            if (r > 0) nx_perf_hitch_rt(&e->h, &f);
            e->next++;
        }
        if (e->next - e->frame > NX_PERF_HITCH_NEXT || e->age >= HP_WAIT_ALL) hitch_log(e);
    }
}

/* The path index's listings in the interval (any thread's: the game thread's lookups, FFNx's loader threads), from
 * its stats: the change since the last interval. */
static ff7pi_stats g_pi_last;
static void hitch_listings(nx_perf_hitch *h)
{
    ff7pi_stats s;
    ff7_pathindex_stats(&s);
    if (s.lists < g_pi_last.lists) g_pi_last = (ff7pi_stats){0};   /* the index was started again (tests) */
    h->f[NX_PERF_F_LIST].n = (uint32_t)(s.lists - g_pi_last.lists);
    h->f[NX_PERF_F_LIST].us = us_of(s.list_ticks - g_pi_last.list_ticks);
    h->list_untyped = (uint32_t)(s.type_stats - g_pi_last.type_stats);
    g_pi_last = s;
}

/* the interval that just ended joins the waiting frames */
static void hitch_push(int mode, uint64_t interval_us)
{
    int at = -1;
    for (int i = 0; i < HP_N && at < 0; i++) if (g_hp[i].state == HP_FREE) at = i;
    if (at < 0) {   /* all waiting: the oldest goes now, with what it has */
        at = 0;
        for (int i = 1; i < HP_N; i++) if (g_hp[i].age > g_hp[at].age) at = i;
        if (g_hp[at].state == HP_OWN) hitch_decide(&g_hp[at]);
        if (g_hp[at].state != HP_FREE) hitch_log(&g_hp[at]);
    }
    hp_t *e = &g_hp[at];
    nx_perf_hitch *h = &g_hf;
    h->mode = mode;
    if (ff7_current_scene) ff7_current_scene(&h->field, &h->battle);
    h->interval_us = cap32(interval_us);
    h->limit_us = cap32(g_pend_limit);
    h->frame_us = cap32(g_pend_frame);
    const uint64_t spent = g_pend_limit + g_pend_frame;
    h->work_us = interval_us > spent ? cap32(interval_us - spent) : 0;
    h->timed_us = us_of(g_sp_cov_now);
    hitch_listings(h);
    e->h = *h;
    e->state = HP_OWN;
    e->age = 0;
    g_hp_named[at] = 0;
    g_hp_last = g_hp_sent = at;
}

static void hitch_interval_reset(void)
{
    nx_perf_hitch_reset(&g_hf);
    g_sp_n = 0;
    g_sp_cov_now = 0;
}

#define HLOST_LINE 64                /* room for the "not logged" line and its newline */
size_t ff7r_perf_hitch_pending(void) { return g_hlen + (g_hlost ? HLOST_LINE : 0); }

int ff7r_perf_hitch_take(char *buf, size_t n)
{
    if (!n) return 0;
    buf[0] = 0;
    size_t at = 0;
    if (g_hlen && g_hlen + 1 <= n) {
        memcpy(buf, g_htext, g_hlen + 1);
        at = g_hlen;
    } else if (g_hlen) {
        g_hlost += g_hn;   /* this caller's room is short: the waiting hitches are dropped */
    }
    if (g_hlost) {
        char line[HLOST_LINE];
        snprintf(line, sizeof line, "nx: perf: %u hitch(es) not logged (no room)", (unsigned)g_hlost);
        at = (size_t)append(buf, n, at, line);
    }
    g_hlen = 0;
    g_htext[0] = 0;
    g_hn = 0;
    g_hlost = 0;
    return (int)at;
}

/* ---- the render thread's and the feeder's numbers (relaxed atomics, collected at the window's end) ---- */
enum { RS_N, RS_SUM, RS_MAX, RS_BYTES, RS_FIELDS };
enum { RT_SUBMIT, RT_FLIP, RT_CMDS, RT_TEX, RT_UPD, RT_SHADER, RT_PROG, RT_SWAP, RT_FINISH, RT_TBUF, RT_BO_HIT, RT_BO_MADE, RT_BO_DEL,
       RT_KINDS };
static _Atomic uint64_t g_rt[NX_PERF_MODES][RT_KINDS][RS_FIELDS];
static _Atomic uint32_t g_rt_present[NX_PERF_MODES][NX_PERF_PRESENT];   /* swap-to-swap intervals per bucket */
static uint64_t g_rt_swapped;        /* render thread only: the last swap's end (0: none yet) */
/* the GPU timer's rate check (patches/bgfx/nx-0006): two points, each GL_TIMESTAMP read with the CPU counter stamped
 * when the event arrives, then the two query counters' results. Written on the render thread; published to the game
 * thread (which logs them at a window's end) by g_rate_ready's release stores: bit 0 the points, bit 1 the queries. */
static uint64_t g_rate_gl[2], g_rate_cpu[2], g_rate_query[2];
static int g_rate_points, g_rate_queries;   /* render thread only */
static _Atomic int g_rate_ready;
static int g_rate_said;              /* game thread: the bits already logged */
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
static uint64_t k_open_probe(uint64_t t0, const char *host, int ok);

int ff7r_perf_requested(void)
{
    const char *e = getenv("FF7_PERF");
    return e && e[0] == '1';
}

int ff7r_perf_init(void)
{
    if (g_inited) return g_ff7_perf_on;
    g_inited = 1;
    t_game = 1;
    if (!ff7r_perf_requested()) return 0;
    nx_perf_reset(&g_p);
    hitch_interval_reset();
    ff7_pathindex_stats(&g_pi_last);   /* the listings before FF7_PERF began are not an interval's */
    if (getcwd(g_root, sizeof g_root)) g_root_len = strlen(g_root);
    while (g_root_len > 1 && g_root[g_root_len - 1] == '/') g_root[--g_root_len] = 0;
    __atomic_store_n(&hle_read_probe, k_read_probe, __ATOMIC_RELEASE);
    __atomic_store_n(&hle_open_probe, k_open_probe, __ATOMIC_RELEASE);
    __atomic_store_n(&g_ff7_perf_on, 1, __ATOMIC_RELEASE);   /* last: every probe may run from here on */
    return 1;
}

void ff7r_perf_frame(int mode, uint64_t now, uint32_t apm_conf, int finish)
{
    if (!FF7R_PERF_ON() || !t_game) return;
    ff7r_refresh_frame(mode);
    beat(FF7R_BEAT_GAME);
    atomic_store_explicit(&g_beat_mode, mode, memory_order_relaxed);
    if (mode != g_mode || g_scene != g_slot_scene || g_slot < 0) {
        g_mode = mode;
        g_slot_scene = g_scene;
        g_slot = nx_perf_slot_in(&g_p, mode, g_scene);
        atomic_store_explicit(&g_rt_slot, g_slot, memory_order_relaxed);
    }
    nx_perf_mode *m = cur();
    if (g_last && m) nx_perf_interval(m, us_of(now - g_last), g_pend_limit, g_pend_frame, g_pend_undrawn);
    hitch_step();
    if (g_last) hitch_push(mode, us_of(now - g_last));
    hitch_interval_reset();
    if (m && apm_conf) nx_perf_tag_apm(m, apm_conf);
    if (m && finish) nx_perf_tag_finish(m, finish);
    g_last = now;
    g_pend_limit = g_pend_frame = 0;
    g_pend_undrawn = 0;
    g_und_at = g_und_spent = 0;
}

static int append(char *buf, size_t n, size_t at, const char *line)
{
    const size_t len = strlen(line);
    if (at + (at ? 1 : 0) + len + 1 > n) return (int)at;
    if (at) buf[at++] = '\n';
    memcpy(buf + at, line, len + 1);
    return (int)(at + len);
}

/* The GPU timer's rate check's lines, each once, as soon as the render thread has published its numbers. */
static void rate_lines(char *buf, size_t n, size_t *at)
{
    const int ready = atomic_load_explicit(&g_rate_ready, memory_order_acquire);
    if (!(ready & ~g_rate_said)) return;
    /* the CPU counter's ticks to ns (cntfrq is 19.2 MHz on the console: no overflow in 64 bits for minutes) */
    const uint64_t cpu_ns = (g_rate_cpu[1] - g_rate_cpu[0]) * 1000000000ull / ff7r_perf_freq();
    char line[320];
    if ((ready & 1) && !(g_rate_said & 1)) {
        g_rate_said |= 1;
        const int64_t gl_ns = (int64_t)(g_rate_gl[1] - g_rate_gl[0]);
        snprintf(line, sizeof line, "nx: perf: gpu timer rate: %lld / %llu = %.4f (glGetInteger64v GL_TIMESTAMP against "
                 "the CPU counter, two flips %.1f s apart; about 0.614: the gpu column reads 1.63x short; about 1: it is "
                 "real ns; 0: the driver gave no timestamp)", (long long)gl_ns, (unsigned long long)cpu_ns,
                 cpu_ns ? (double)gl_ns / (double)cpu_ns : 0.0, cpu_ns / 1e9);
        *at = (size_t)append(buf, n, *at, line);
    }
    if ((ready & 2) && !(g_rate_said & 2)) {
        g_rate_said |= 2;
        const int64_t q_ns = (int64_t)(g_rate_query[1] - g_rate_query[0]);
        snprintf(line, sizeof line, "nx: perf: gpu timer rate: %lld / %llu = %.4f (glQueryCounter GL_TIMESTAMP results, "
                 "the gpu column's clock, issued at the same two flips: each carries the GPU queue's delay then)",
                 (long long)q_ns, (unsigned long long)cpu_ns, cpu_ns ? (double)q_ns / (double)cpu_ns : 0.0);
        *at = (size_t)append(buf, n, *at, line);
    }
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
    rate_lines(buf, n, &at);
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
        collect_io(&m->tbuf_rt, g_rt[s][RT_TBUF]);
        collect_io(&m->bo_hit, g_rt[s][RT_BO_HIT]);
        collect_io(&m->bo_made, g_rt[s][RT_BO_MADE]);
        collect_io(&m->bo_del, g_rt[s][RT_BO_DEL]);
        collect_stat(&m->swap, g_rt[s][RT_SWAP]);
        collect_stat(&m->finish, g_rt[s][RT_FINISH]);
        for (int b = 0; b < NX_PERF_PRESENT; b++)
            m->present[b] += atomic_exchange_explicit(&g_rt_present[s][b], 0, memory_order_relaxed);
    }
    g_windows++;
    static nx_perf done;   /* game thread only */
    done = g_p;
    nx_perf_reset(&g_p);
    g_slot = nx_perf_slot_in(&g_p, g_mode, g_slot_scene);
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
    ff7r_perf_frame(ff7_current_mode ? ff7_current_mode() : -1, now, 0, 0);
    static char htext[NX_PERF_HITCH_TEXT + 128];
    if (ff7r_perf_hitch_pending() && ff7r_perf_hitch_take(htext, sizeof htext) > 0) fprintf(stderr, "%s\n", htext);
    if (!started) { started = 1; win_start = now; return; }
    if (now - win_start < 5 * ff7r_perf_freq()) return;
    win_start = now;
    static char text[8192];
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
    if (!t_game) return;
    beat(FF7R_BEAT_GAME);
    g_pend_undrawn++;
    if (!g_last) return;
    const uint64_t now = ff7r_perf_ticks(), us = us_of(now - (g_und_at ? g_und_at : g_last));
    const uint64_t spent = g_pend_limit + g_pend_frame - g_und_spent;
    g_und_at = now;
    g_und_spent += spent;
    nx_perf_mode *m = cur();
    if (m) nx_perf_undrawn_work(m, us > spent ? us - spent : 0);
}

/* ---- the GPU's passes (FF7_GPU_PASSES) ----
 * The render thread puts each result into a ring that the game thread empties once a frame; neither waits for the other. A full ring
 * drops what comes, and the next result that fits says so (lost). */
#define PQ_N 1024                    /* about a hundred frames' */
typedef struct { uint32_t frame, view; int lost; uint64_t begin, end; } pq_t;
static pq_t g_pq[PQ_N];
static _Atomic uint32_t g_pq_put, g_pq_got;
static int g_pq_lost;                /* render thread only */
static nx_perf_passes g_ps;          /* game thread only */
int g_ff7_gpu_passes = 0;

void ff7r_perf_passes_on(void) { __atomic_store_n(&g_ff7_gpu_passes, 1, __ATOMIC_RELEASE); }
void ff7r_perf_view(uint32_t view, int role) { nx_perf_pass_view(&g_ps, view, role); }
void ff7r_perf_scene(int tag) { g_scene = tag; }

void ff7r_perf_gpu_view(uint32_t frame, uint32_t view, uint64_t begin, uint64_t end)
{
    if (!__atomic_load_n(&g_ff7_gpu_passes, __ATOMIC_ACQUIRE) || !on_acquire()) return;
    const uint32_t put = atomic_load_explicit(&g_pq_put, memory_order_relaxed);
    if (put - atomic_load_explicit(&g_pq_got, memory_order_acquire) >= PQ_N) { g_pq_lost = 1; return; }
    g_pq[put % PQ_N] = (pq_t){ frame, view, g_pq_lost, begin, end };
    g_pq_lost = 0;
    atomic_store_explicit(&g_pq_put, put + 1, memory_order_release);
}

/* the GPU's ticks to ns: 614.4 MHz whatever clock its cores run at (ff7_refresh.h) */
static uint64_t gpu_ns(uint64_t ticks) { return ticks * 625 / 384; }

static void passes_take(void)
{
    const uint32_t put = atomic_load_explicit(&g_pq_put, memory_order_acquire);
    uint32_t got = atomic_load_explicit(&g_pq_got, memory_order_relaxed);
    for (; got != put; got++) {
        const pq_t *q = &g_pq[got % PQ_N];
        nx_perf_pass_sum f;
        if (!nx_perf_pass_result(&g_ps, q->frame, q->view, gpu_ns(q->begin), gpu_ns(q->end), q->lost, &f)) continue;
        const int s = nx_perf_slot_in(&g_p, f.mode, f.scene);   /* its own mode and format, not the ones that have begun since */
        if (s >= 0) nx_perf_pass_add(&g_p.m[s], &f);
    }
    atomic_store_explicit(&g_pq_got, got, memory_order_release);
}

void ff7r_perf_bgfx_frame(uint64_t t0, const ff7r_perf_bgfx *s)
{
    if (!t0 || !t_game) return;
    const uint64_t us = us_since(t0);
    g_pend_frame += us;
    g_gpu_timer = s->gpu_timer;
    /* the frame that ended just before this bgfx::frame became render frame bgfx_nx_frame_num */
    if (g_hp_last >= 0 && &bgfx_nx_frame_num) {
        g_hp[g_hp_last].frame = bgfx_nx_frame_num;
        g_hp_named[g_hp_last] = 1;
    }
    g_hp_last = -1;
    if (&bgfx_nx_frame_num) ff7r_pace_sent(bgfx_nx_frame_num);
    if (g_ff7_gpu_passes) {
        if (&bgfx_nx_frame_num) nx_perf_pass_sent(&g_ps, bgfx_nx_frame_num, g_mode, g_scene);
        passes_take();
    }
    nx_perf_mode *m = cur();
    if (!m) return;
    if (g_ff7_gpu_passes) nx_perf_prims(m, s->prims);
    nx_perf_stat_add(&m->frame, us);
    if (s->cpu_freq > 0 && s->wait_submit >= 0)
        nx_perf_stat_add(&m->wait_submit, (uint64_t)s->wait_submit * 1000000ull / (uint64_t)s->cpu_freq);
    nx_perf_stat_add(&m->draws, s->draws);
    if (s->gpu_frame != g_gpu_frame && s->gpu_end > s->gpu_begin && s->gpu_freq > 0) {
        g_gpu_frame = s->gpu_frame;
        nx_perf_stat_add(&m->gpu, (uint64_t)(s->gpu_end - s->gpu_begin) * 1000000ull / (uint64_t)s->gpu_freq);
    }
}

void ff7r_perf_drain(uint64_t ticks, uint32_t textures, uint64_t bytes)
{
    if (!FF7R_PERF_ON() || !t_game || !g_last) return;
    g_last += ticks;
    if (g_hp_sent < 0) return;
    nx_perf_hitch *h = &g_hp[g_hp_sent].h;
    const uint64_t us = us_of(ticks);
    h->interval_us = cap32(h->interval_us + us);
    h->drain.n += textures;
    h->drain.bytes += bytes;
    h->drain.sum_us += us;
}

void ff7r_perf_tex(uint64_t t0, uint64_t bytes, int png)
{
    if (!t0 || !t_game) return;   /* perf came on after this probe's T0; not the game thread */
    const uint64_t us = game_span(t0, NULL);
    step_done();
    nx_perf_io_add(&g_hf.tex_mod, us, bytes);
    if (png) nx_perf_io_add(&g_hf.decode, us, bytes);
    nx_perf_mode *m = cur();
    if (!m) return;
    nx_perf_io_add(&m->tex, us, bytes);
    if (png) nx_perf_io_add(&m->decode, us, bytes);
}

void ff7r_perf_tex_game(uint64_t t0)
{
    if (!t0 || !t_game) return;
    uint64_t own;
    game_span(t0, &own);
    nx_perf_io_add(&g_hf.tex_game, own, 0);
}

void ff7r_perf_tex_kept(uint64_t bytes)
{
    if (!t_game) return;
    nx_perf_io_add(&g_hf.tex_kept, 0, bytes);
    nx_perf_mode *m = cur();
    if (m) nx_perf_io_add(&m->tex_kept, 0, bytes);
}

void ff7r_perf_tex_aside(uint64_t bytes)
{
    if (!t_game) return;
    nx_perf_mode *m = cur();
    if (m) m->tex_aside = bytes;
}

void ff7r_perf_wmesh(uint32_t kept, uint32_t shadow, uint32_t of, uint32_t draws, uint32_t sdraws)
{
    if (!FF7R_PERF_ON() || !t_game) return;
    nx_perf_mode *m = cur();
    if (m) nx_perf_wmesh(m, kept, shadow, of, draws, sdraws);
}

void ff7r_perf_terrain(uint64_t t0, uint32_t blocks)
{
    if (!t0 || !t_game) return;
    nx_perf_mode *m = cur();
    if (m) nx_perf_terrain(m, us_of(ff7r_perf_ticks() - t0), blocks);
}

void ff7r_perf_field_tiles(uint64_t t0, uint32_t tiles)
{
    if (!t0 || !t_game) return;
    nx_perf_mode *m = cur();
    if (m) nx_perf_field_tiles(m, us_of(ff7r_perf_ticks() - t0), tiles);
}

/* the model in progress: its parts, in ticks (they are a few microseconds each) */
static struct { uint64_t t0, part_t0, draw; uint32_t parts; } g_model;

uint64_t ff7r_perf_model_begin(void)
{
    if (!FF7R_PERF_ON() || !t_game) return 0;
    memset(&g_model, 0, sizeof g_model);
    return g_model.t0 = ff7r_perf_ticks();
}

void ff7r_perf_model_end(uint64_t t0)
{
    if (!t0 || !t_game) return;
    nx_perf_mode *m = cur();
    if (m) nx_perf_field_model(m, us_of(ff7r_perf_ticks() - t0), g_model.parts, us_of(g_model.draw));
    g_model.t0 = 0;
}

uint64_t ff7r_perf_part_begin(void)
{
    if (!FF7R_PERF_ON() || !t_game || !g_model.t0 || g_model.part_t0) return 0;
    return g_model.part_t0 = ff7r_perf_ticks();
}

void ff7r_perf_part_end(uint64_t t0)
{
    if (!t0 || !t_game) return;
    g_model.draw += ff7r_perf_ticks() - t0;
    g_model.parts++;
    g_model.part_t0 = 0;
}

void ff7r_perf_native(int state)
{
    if (!FF7R_PERF_ON() || !t_game) return;
    nx_perf_mode *m = cur();
    if (m) nx_perf_tag_native(m, state);
}

void ff7r_perf_pace(int turn)
{
    if (!FF7R_PERF_ON() || !t_game) return;
    nx_perf_mode *m = cur();
    if (m) nx_perf_tag_pace(m, turn);
}

void ff7r_perf_shown(int mode, const struct nx_perf_picture *p)
{
    if (!FF7R_PERF_ON() || !t_game) return;
    const int s = nx_perf_slot_in(&g_p, mode, g_slot_scene);   /* its own mode, not the one that has begun since */
    if (s >= 0) nx_perf_shown_add(&g_p.m[s], p);
}

unsigned ff7r_perf_windows(void) { return g_windows; }

void ff7r_perf_lit(int lean_set, uint32_t lean, uint32_t full, uint32_t box)
{
    if (!FF7R_PERF_ON() || !t_game) return;
    nx_perf_mode *m = cur();
    if (m) nx_perf_lit(m, lean_set, lean, full, box);
}

void ff7r_perf_lzss(uint64_t t0)
{
    if (!t0 || !t_game) return;
    step_done();
    nx_perf_io_add(&g_hf.lzss, game_span(t0, NULL), 0);
}

void ff7r_perf_open(uint64_t t0, const char *host, int flags)
{
    if (!t0 || !t_game) return;
    const uint64_t us = game_span(t0, NULL);
    const int missing = (flags & FF7R_PERF_OPEN_MISSING) != 0;
    nx_perf_hitch_file(&g_hf, NX_PERF_F_MAP, us, missing, NULL);
    if (flags & FF7R_PERF_OPEN_REL) {
        g_hf.map_rel_n++;
        g_hf.map_rel_us += us;
    }
    (void)host;
    nx_perf_mode *m = cur();
    if (!m) return;
    nx_perf_io_add(&m->open, us, 0);
    m->open_failed += (uint32_t)missing;
}

void ff7r_perf_file(int kind, uint64_t t0, int ok, const char *host)
{
    if (!t0 || !t_game) return;
    if (kind != FF7R_PERF_FILE_ABSENT) step_done();   /* that one never went to the card */
    nx_perf_hitch_file(&g_hf, kind, game_span(t0, NULL), !ok, game_rel(host));
}

void ff7r_perf_seek(void)
{
    if (!FF7R_PERF_ON() || !t_game) return;
    nx_perf_hitch_file(&g_hf, NX_PERF_F_SEEK, 0, 0, NULL);
}

void ff7r_perf_pgen(uint64_t t0)
{
    if (!t0 || !t_game) return;
    nx_perf_io_add(&g_hf.pgen, game_span(t0, NULL), 0);
}

void ff7r_perf_pmem(int read)
{
    if (!FF7R_PERF_ON() || !t_game) return;
    if (read) g_hf.pmem_read++;
    else g_hf.pmem_create++;
}

void ff7r_perf_scan(uint64_t t0, int found, const char *dir, const char *name)
{
    if (!t0 || !t_game) return;
    char p[NX_PERF_HITCH_PATHLEN];
    snprintf(p, sizeof p, "%s/%s", dir && dir[0] && strcmp(dir, ".") ? game_rel(dir) : ".", name ? name : "");
    nx_perf_hitch_file(&g_hf, NX_PERF_F_SCAN, game_span(t0, NULL), !found, p);
}

void ff7r_perf_stat(uint64_t t0, const char *path)
{
    if (!t0 || !t_game) return;
    const uint64_t us = game_span(t0, NULL);
    nx_perf_hitch_file(&g_hf, NX_PERF_F_MODSTAT, us, 0, game_rel(path));
    nx_perf_mode *m = cur();
    if (m) nx_perf_io_add(&m->stat, us, 0);
}

void ff7r_perf_extract(uint64_t t0, uint64_t bytes, const char *path)
{
    if (!t0 || !t_game) return;
    const uint64_t us = game_span(t0, NULL);
    step_done();
    nx_perf_hitch_file(&g_hf, NX_PERF_F_EXTRACT, us, 0, game_rel(path));
    g_hf.extract_bytes += bytes;
    nx_perf_mode *m = cur();
    if (m) nx_perf_io_add(&m->extract, us, bytes);
}

void ff7r_perf_read(uint64_t t0, uint64_t bytes)
{
    if (!t0 || !t_game) return;
    const uint64_t us = game_span(t0, NULL);
    step_done();
    nx_perf_io_add(&g_hf.read, us, bytes);
    nx_perf_mode *m = cur();
    if (m) nx_perf_io_add(&m->read, us, bytes);
}

static __thread uint64_t t_read_t0;
static void k_read_probe(int phase, uint32_t bytes)
{
    if (!FF7R_PERF_ON() || !t_game) return;
    if (phase == 0) { t_read_t0 = ff7r_perf_ticks(); return; }
    if (t_read_t0) ff7r_perf_read(t_read_t0, bytes);
    t_read_t0 = 0;
}

static uint64_t k_open_probe(uint64_t t0, const char *host, int ok)
{
    if (t0) {   /* the end of a timed call; ok -1: not opened, the path index said missing (pcrecomp nx-0013) */
        ff7r_perf_file(ok < 0 ? FF7R_PERF_FILE_ABSENT : FF7R_PERF_FILE_FOPEN, t0, ok > 0, host);
        return 0;
    }
    if (host) return 0;   /* the end of an untimed one: no clock read */
    return FF7R_PERF_ON() && t_game ? ff7r_perf_ticks() : 0;   /* a call's start (host NULL) */
}

void ff7r_perf_interp(uint32_t va, uint64_t t0, uint64_t steps)
{
    if (!t0 || !t_game) return;
    const uint64_t us = game_span(t0, NULL);
    g_hf.interp_us += us;
    nx_perf_mode *m = cur();
    if (m) nx_perf_interp(m, va, us, steps);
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

/* The OpenGL driver's buffers (src/nx/libdrm_nouveau/source/nouveau.c). us_of cuts each call to whole us; a call is 100 us
 * and more in the nv service, so what is lost is what costs nothing. */
uint64_t ff7r_perf_bo_begin(void) { return on_acquire() ? ff7r_perf_ticks() : 0; }

void ff7r_perf_bo(int kind, uint64_t t0, uint64_t bytes)
{
    if (!t0 || kind < 0 || kind >= FF7R_PERF_BO_KINDS) return;
    static const int to[FF7R_PERF_BO_KINDS] = { RT_BO_HIT, RT_BO_MADE, RT_BO_DEL };
    rt_add(to[kind], us_since(t0), 1, bytes);
}

void ff7r_perf_bgfx_event(int ev, uint32_t a, uint32_t b)
{
    if (!on_acquire() || ev < 0 || ev >= FF7R_PERF_RT_N) return;
    const uint64_t now = ff7r_perf_ticks();
    if (ev == FF7R_PERF_RT_GPU_RATE_POINT) {
        if (g_rate_points >= 2) return;
        g_rate_gl[g_rate_points] = (uint64_t)b << 32 | a;
        g_rate_cpu[g_rate_points] = now;
        if (++g_rate_points == 2) atomic_fetch_or_explicit(&g_rate_ready, 1, memory_order_release);
        return;
    }
    if (ev == FF7R_PERF_RT_GPU_RATE_QUERY) {
        if (g_rate_queries >= 2 || g_rate_points < 2) return;
        g_rate_query[g_rate_queries] = (uint64_t)b << 32 | a;
        if (++g_rate_queries == 2) atomic_fetch_or_explicit(&g_rate_ready, 2, memory_order_release);
        return;
    }
    if (ev == FF7R_PERF_RT_CMD_BEGIN) { g_hr_cmd_t0 = now; return; }
    if (ev == FF7R_PERF_RT_CMD_END) {   /* the hitch's render frame only: by command type */
        if (!g_hr_cmd_t0) return;
        const int g = nx_perf_cmd_group(a);
        g_hr_cur[HR_CMD_N + g]++;
        g_hr_cur[HR_CMD_US + g] += us_of(now - g_hr_cmd_t0);
        g_hr_cmd_t0 = 0;
        return;
    }
    if (ev == FF7R_PERF_RT_DRAIN_BEGIN) { g_hr_drain_t0 = now; return; }
    if (ev == FF7R_PERF_RT_DRAIN_END) {   /* the hitch's render frame only; its submit holds it too */
        if (g_hr_drain_t0) g_hr_cur[HR_DRAIN] += us_of(now - g_hr_drain_t0);
        g_hr_drain_t0 = 0;
        return;
    }
    if (ev == FF7R_PERF_RT_TBUF_BEGIN) { g_rt_t0[RT_TBUF] = now; return; }
    if (ev == FF7R_PERF_RT_TBUF_END) {   /* a: the GL buffers the update made or grew, b: their bytes */
        if (!g_rt_t0[RT_TBUF]) return;
        rt_add(RT_TBUF, us_of(now - g_rt_t0[RT_TBUF]), a, b);
        g_rt_t0[RT_TBUF] = 0;
        return;
    }
    static const int kind_of[FF7R_PERF_RT_PAIRS / 2] = { RT_FLIP, RT_CMDS, RT_SUBMIT, RT_TEX, RT_UPD, RT_SHADER, RT_PROG,
                                                         RT_SWAP, RT_FINISH };
    const int kind = kind_of[ev / 2];
    if (!(ev & 1)) {
        g_rt_t0[kind] = now;
        if (ev == FF7R_PERF_RT_SUBMIT_BEGIN) {   /* a: the render frame's number (nx-0006) */
            if (g_hr_has && g_hr_cur[HR_FRAME] != a) hr_publish_unpresented();
            g_hr_cur[HR_FRAME] = a;
            g_hr_has = 1;
        }
        return;
    }
    if (!g_rt_t0[kind]) return;
    const uint64_t us = us_of(now - g_rt_t0[kind]);
    g_rt_t0[kind] = 0;
    if (kind == RT_FLIP) beat(FF7R_BEAT_RENDER);
    else if (kind == RT_TEX || kind == RT_SHADER || kind == RT_PROG) step_done();
    switch (kind) {   /* the hitch's render frame first */
    case RT_SUBMIT: g_hr_cur[HR_SUBMIT] += us; break;
    case RT_CMDS: g_hr_cur[HR_CMDS] += us; break;
    case RT_TEX: g_hr_cur[HR_TEXB] += a; break;
    case RT_UPD:
        g_hr_cur[HR_UPDB] += b;
        /* bgfx batches UpdateTexture and runs the batch after the last command (flushTextureUpdateBatch): its time is
         * upd's. A batch flushed inside a command (a full batch, a clear) is already that command's time. */
        if (!g_hr_cmd_t0) g_hr_cur[HR_CMD_US + NX_PERF_CMD_UPD] += us;
        break;
    case RT_FLIP:   /* the flip ends the render frame whose submit came before it */
        g_hr_cur[HR_FLIP] += us;
        if (g_hr_has) hr_publish();
        memset(g_hr_cur, 0, sizeof g_hr_cur);
        g_hr_has = 0;
        break;
    default: break;
    }
    switch (kind) {
    case RT_TEX: case RT_SHADER: rt_add(kind, us, 1, a); break;
    case RT_UPD: rt_add(kind, us, a, b); break;
    case RT_CMDS:   /* a render frame runs two batches (before and after the submit): one sample per frame */
        g_rt_cmds += us;
        if (a) { rt_add(kind, g_rt_cmds, 1, 0); g_rt_cmds = 0; }
        break;
    case RT_SWAP: {   /* also a present: the interval since the last swap's end, bucketed */
        rt_add(kind, us, 1, 0);
        const int s = atomic_load_explicit(&g_rt_slot, memory_order_relaxed);
        if (g_rt_swapped && s >= 0 && s < NX_PERF_MODES)
            atomic_fetch_add_explicit(&g_rt_present[s][nx_perf_present_bucket(us_of(now - g_rt_swapped))], 1,
                                      memory_order_relaxed);
        g_rt_swapped = now;
        break;
    }
    default: rt_add(kind, us, 1, 0); break;
    }
    if (kind == RT_FLIP && now - g_rt_sampled >= ff7r_perf_freq()) {
        void (*sampler)(int) = __atomic_load_n(&ff7r_perf_thread_sampler, __ATOMIC_ACQUIRE);
        g_rt_sampled = now;
        if (sampler) sampler(FF7R_PERF_THR_RENDER);
    }
}
