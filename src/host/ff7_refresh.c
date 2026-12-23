/* ff7_refresh.c - what the threads share of ff7_refresh.h: the pump's clock (a sequence count around it, one writer), the
 * render thread's queue stamp and the game thread's pace. */
#include "ff7_refresh.h"
#include "ff7_perf.h"   /* ff7r_perf_ticks */
#include <stdatomic.h>

static _Atomic uint32_t g_seq, g_gen;
static atomic_int g_state;
static _Atomic uint64_t g_at, g_period;   /* g_period: the double's bits */
static _Atomic uint64_t g_queued;
static atomic_int g_per;
static int g_said_per;                    /* game thread: since the last drawn frame */
static int g_leave_out;                   /* game thread: drawn frames not to count */

static void put(int state, uint32_t gen, uint64_t at, double period)
{
    uint64_t bits;
    memcpy(&bits, &period, sizeof bits);
    const uint32_t q = atomic_load_explicit(&g_seq, memory_order_relaxed);
    atomic_store_explicit(&g_seq, q + 1, memory_order_relaxed);   /* odd: being written */
    atomic_thread_fence(memory_order_release);
    atomic_store_explicit(&g_state, state, memory_order_relaxed);
    atomic_store_explicit(&g_gen, gen, memory_order_relaxed);
    atomic_store_explicit(&g_at, at, memory_order_relaxed);
    atomic_store_explicit(&g_period, bits, memory_order_relaxed);
    atomic_store_explicit(&g_seq, q + 2, memory_order_release);
}

void ff7r_refresh_put(const ff7_rf_clock *k)
{
    const int lost = atomic_load_explicit(&g_state, memory_order_relaxed) != FF7_RF_GOOD;
    put(FF7_RF_GOOD, atomic_load_explicit(&g_gen, memory_order_relaxed) + (lost ? 1 : 0), k->at, k->period);
}

void ff7r_refresh_drop(int state) { put(state, atomic_load_explicit(&g_gen, memory_order_relaxed), 0, 0); }

void ff7r_refresh_get(ff7_rf_clock *k)
{
    for (int tries = 0; tries < 8; tries++) {
        const uint32_t q = atomic_load_explicit(&g_seq, memory_order_acquire);
        if (q & 1) continue;
        k->state = atomic_load_explicit(&g_state, memory_order_relaxed);
        k->gen = atomic_load_explicit(&g_gen, memory_order_relaxed);
        k->at = atomic_load_explicit(&g_at, memory_order_relaxed);
        const uint64_t bits = atomic_load_explicit(&g_period, memory_order_relaxed);
        memcpy(&k->period, &bits, sizeof k->period);
        atomic_thread_fence(memory_order_acquire);
        if (atomic_load_explicit(&g_seq, memory_order_relaxed) == q) return;
    }
    memset(k, 0, sizeof *k);   /* the pump is in the middle of it (every 5 s): this frame goes without */
}

void ff7r_queue_stamp(void) { atomic_store_explicit(&g_queued, ff7r_perf_ticks(), memory_order_release); }
uint64_t ff7r_queued_at(void) { return atomic_load_explicit(&g_queued, memory_order_acquire); }

void ff7r_refresh_pace(int per) { g_said_per = per; }
void ff7r_refresh_frame(void)
{
    atomic_store_explicit(&g_per, g_leave_out ? 0 : g_said_per, memory_order_relaxed);
    if (g_leave_out) g_leave_out--;
    g_said_per = 0;
}
void ff7r_refresh_leave_out(void) { g_leave_out = 2; }
int ff7r_refresh_per(void) { return atomic_load_explicit(&g_per, memory_order_relaxed); }
