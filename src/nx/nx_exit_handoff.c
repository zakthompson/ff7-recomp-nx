#include "nx_exit_handoff.h"

enum { IDLE, CLAIMED, POSTED, TAKEN };

void nx_exit_handoff_init(nx_exit_handoff *h)
{
    h->code = 0;
    h->posted_at = h->taken_at = 0;
    atomic_init(&h->hold, 0);
    atomic_init(&h->state, IDLE);
}

int nx_exit_handoff_post(nx_exit_handoff *h, int code, uint64_t now)
{
    int idle = IDLE;
    if (!atomic_compare_exchange_strong(&h->state, &idle, CLAIMED)) return 0;
    h->code = code;
    h->posted_at = now;
    atomic_store_explicit(&h->state, POSTED, memory_order_release);   /* code and time visible before the state */
    return 1;
}

int nx_exit_handoff_take(nx_exit_handoff *h, uint64_t now, int *code)
{
    int posted = POSTED;
    if (atomic_load_explicit(&h->state, memory_order_acquire) != POSTED) return 0;
    h->taken_at = now;   /* only the main thread takes, and the poster reads it after seeing TAKEN */
    if (!atomic_compare_exchange_strong(&h->state, &posted, TAKEN)) return 0;
    *code = h->code;
    return 1;
}

void nx_exit_handoff_hold(nx_exit_handoff *h, int on, uint64_t now)
{
    if (on) {
        atomic_store_explicit(&h->hold, 1, memory_order_release);
        return;
    }
    h->taken_at = now;   /* before the flag drops: the watcher reads the flag first */
    atomic_store_explicit(&h->hold, 0, memory_order_release);
}

int nx_exit_handoff_watch(const nx_exit_handoff *h, uint64_t now, uint64_t take_limit, uint64_t exit_limit)
{
    if (atomic_load_explicit(&((nx_exit_handoff *)h)->hold, memory_order_acquire)) return NX_EXIT_WAIT;
    const int s = atomic_load_explicit(&((nx_exit_handoff *)h)->state, memory_order_acquire);
    if (s == POSTED && now - h->posted_at >= take_limit) return NX_EXIT_NOT_TAKEN;
    if (s == TAKEN && now - h->taken_at >= exit_limit) return NX_EXIT_EXIT_HUNG;
    return NX_EXIT_WAIT;
}
