/* ff7_refresh.c - what the threads share of ff7_refresh.h: the pump's two clocks (a sequence count around each, one writer), the
 * render thread's pictures on their way to the game thread, and what the game thread says of the coming one. */
#include "ff7_refresh.h"
#include "ff7_perf.h"   /* ff7r_perf_ticks */
#include <stdatomic.h>

/* four numbers that belong together: one writer, any reader */
typedef struct { _Atomic uint32_t seq; _Atomic uint64_t v[4]; } shared;
static shared g_clock, g_gpu;

static void put(shared *s, const uint64_t v[4])
{
    const uint32_t q = atomic_load_explicit(&s->seq, memory_order_relaxed);
    atomic_store_explicit(&s->seq, q + 1, memory_order_relaxed);   /* odd: being written */
    atomic_thread_fence(memory_order_release);
    for (int i = 0; i < 4; i++) atomic_store_explicit(&s->v[i], v[i], memory_order_relaxed);
    atomic_store_explicit(&s->seq, q + 2, memory_order_release);
}

/* 0 (and all 0): the pump is in the middle of it (every 5 s): this frame goes without */
static int get(shared *s, uint64_t v[4])
{
    for (int tries = 0; tries < 8; tries++) {
        const uint32_t q = atomic_load_explicit(&s->seq, memory_order_acquire);
        if (q & 1) continue;
        for (int i = 0; i < 4; i++) v[i] = atomic_load_explicit(&s->v[i], memory_order_relaxed);
        atomic_thread_fence(memory_order_acquire);
        if (atomic_load_explicit(&s->seq, memory_order_relaxed) == q) return 1;
    }
    memset(v, 0, 4 * sizeof *v);
    return 0;
}

void ff7r_refresh_put(const ff7_rf_clock *k)
{
    ff7_rf_clock was;
    ff7r_refresh_get(&was);             /* the writer's own: never in the middle */
    uint64_t v[4] = { FF7_RF_GOOD, was.gen + (was.state != FF7_RF_GOOD ? 1u : 0u), k->at, 0 };
    memcpy(&v[3], &k->period, sizeof v[3]);
    put(&g_clock, v);
}

void ff7r_refresh_drop(int state)
{
    ff7_rf_clock was;
    ff7r_refresh_get(&was);
    put(&g_clock, (const uint64_t[4]){ (uint64_t)state, was.gen, 0, 0 });
}

void ff7r_refresh_get(ff7_rf_clock *k)
{
    uint64_t v[4];
    get(&g_clock, v);
    k->state = (int)v[0];
    k->gen = (uint32_t)v[1];
    k->at = v[2];
    memcpy(&k->period, &v[3], sizeof k->period);
}

void ff7r_gpu_clock_put(const ff7_rf_gpu *g) { put(&g_gpu, (const uint64_t[4]){ (uint64_t)g->how, g->tick, g->stamp, 0 }); }

void ff7r_gpu_clock_get(ff7_rf_gpu *g)
{
    uint64_t v[4];
    get(&g_gpu, v);
    g->how = (int)v[0];
    g->tick = v[1];
    g->stamp = v[2];
}

/* ---- the pictures ---- */
static _Atomic uint64_t g_queued;
static _Atomic uint32_t g_tag;          /* the coming picture's: per | (mode + 1) << 8 | turn << 16 */
static ff7_rf_ring g_ring;              /* render thread */
static ff7_rf_picture g_ready[FF7_RF_READY];   /* from the render thread to the game thread: one writer, one reader */
static _Atomic uint32_t g_written, g_taken;

void ff7r_queue_stamp(uint32_t frame, int two)
{
    const uint64_t at = ff7r_perf_ticks();
    const uint32_t tag = atomic_load_explicit(&g_tag, memory_order_relaxed);
    const ff7_rf_picture p = { .frame = frame, .two = two != 0, .per = (int)(tag & 0xFF), .mode = (int)(tag >> 8 & 0xFF) - 1,
                               .turn = (int)(tag >> 16), .at = at };
    ff7_rf_called(&g_ring, &p);
    atomic_store_explicit(&g_queued, at, memory_order_release);
}
uint64_t ff7r_queued_at(void) { return atomic_load_explicit(&g_queued, memory_order_acquire); }

void ff7r_gpu_done(uint32_t frame, uint64_t begin, uint64_t end)
{
    ff7_rf_picture p;
    if (!ff7_rf_done(&g_ring, frame, begin, end, &p)) return;
    const uint32_t w = atomic_load_explicit(&g_written, memory_order_relaxed);
    if (w - atomic_load_explicit(&g_taken, memory_order_acquire) == FF7_RF_READY) { g_ring.gap = 1; return; }   /* the game loads */
    g_ready[w % FF7_RF_READY] = p;
    atomic_store_explicit(&g_written, w + 1, memory_order_release);
}

int ff7r_picture_take(ff7_rf_picture *p)
{
    const uint32_t t = atomic_load_explicit(&g_taken, memory_order_relaxed);
    if (t == atomic_load_explicit(&g_written, memory_order_acquire)) return 0;
    *p = g_ready[t % FF7_RF_READY];
    atomic_store_explicit(&g_taken, t + 1, memory_order_release);
    return 1;
}

/* game thread */
static int g_said_per, g_said_turn;     /* since the last drawn frame */
static int g_leave_out;                 /* drawn frames not to count */
void ff7r_refresh_pace(int per, int turn) { g_said_per = per; g_said_turn = turn; }
void ff7r_refresh_frame(int mode)
{
    const int per = g_leave_out ? 0 : g_said_per;
    atomic_store_explicit(&g_tag, (uint32_t)per | (uint32_t)((mode + 1) & 0xFF) << 8 | (uint32_t)(g_said_turn & 0xFFFF) << 16, memory_order_relaxed);
    if (g_leave_out) g_leave_out--;
    g_said_per = 0;
}
void ff7r_refresh_leave_out(void) { g_leave_out = 2; }
