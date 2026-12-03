#include "nx_thread_reg.h"
#include <string.h>
#ifdef __SWITCH__
#include <switch.h>
_Static_assert(sizeof(Mutex) == sizeof(uint32_t), "nx_thread_reg.mutex_word holds a libnx Mutex");
#else
#include <sched.h>
#endif

#ifdef __SWITCH__
/* A libnx Mutex (zero is unlocked, as the registry's static storage starts): waiters sleep in the kernel and the
 * holder inherits their priority, so a strict-priority scheduler cannot livelock it (M2-R34 review). */
static void lock(nx_thread_reg *r) { mutexLock((Mutex *)&r->mutex_word); }
static void unlock(nx_thread_reg *r) { mutexUnlock((Mutex *)&r->mutex_word); }
#else
/* The Mac tests: a spin lock that yields the CPU while it waits. */
static void lock(nx_thread_reg *r)
{
    while (atomic_flag_test_and_set_explicit(&r->lock, memory_order_acquire)) sched_yield();
}

static void unlock(nx_thread_reg *r)
{
    atomic_flag_clear_explicit(&r->lock, memory_order_release);
}
#endif

static int same_kind(const nx_thread_kind *k, const nx_thread_rec *rec)
{
    return k->entry == rec->entry && !memcmp(k->creator, rec->creator, sizeof k->creator);
}

/* With the lock held: the kind of rec (made counts a new thread), or NULL when no room is left. */
static nx_thread_kind *kind_of(nx_thread_reg *r, const nx_thread_rec *rec, int make)
{
    for (int i = 0; i < r->nkinds; i++)
        if (same_kind(&r->kind[i], rec)) return &r->kind[i];
    if (!make || r->nkinds == NX_THREAD_KINDS) return NULL;
    nx_thread_kind *k = &r->kind[r->nkinds++];
    memset(k, 0, sizeof *k);
    k->entry = rec->entry;
    memcpy(k->creator, rec->creator, sizeof k->creator);
    return k;
}

int nx_thread_reg_add(nx_thread_reg *r, const nx_thread_rec *rec)
{
    int rc = 0;
    lock(r);
    nx_thread_kind *k = kind_of(r, rec, 1);
    if (k) k->made++; else r->other_made++;
    if (r->n < NX_THREAD_REG_MAX) {
        r->rec[r->n++] = *rec;
        r->created++;
    } else {
        r->overflow = 1;
        rc = -1;
    }
    unlock(r);
    return rc;
}

int nx_thread_reg_remove(nx_thread_reg *r, const void *thread)
{
    int found = 0;
    lock(r);
    for (int i = 0; i < r->n; i++)
        if (r->rec[i].thread == thread) {
            nx_thread_kind *k = kind_of(r, &r->rec[i], 0);
            if (k) k->closed++; else r->other_closed++;
            memmove(&r->rec[i], &r->rec[i + 1], sizeof r->rec[0] * (size_t)(r->n - i - 1));   /* keeps the order */
            r->n--;
            found = 1;
            break;
        }
    unlock(r);
    return found;
}

int nx_thread_reg_mark_parked(nx_thread_reg *r, uint32_t handle)
{
    int found = 0;
    lock(r);
    for (int i = 0; i < r->n; i++)
        if (r->rec[i].handle == handle) {
            r->rec[i].parked = 1;
            found = 1;
            break;
        }
    unlock(r);
    return found;
}

int nx_thread_reg_mark_detached(nx_thread_reg *r, const void *thread)
{
    int found = 0;
    lock(r);
    for (int i = 0; i < r->n; i++)
        if (r->rec[i].thread == thread) {
            r->rec[i].detached = 1;
            found = 1;
            break;
        }
    unlock(r);
    return found;
}

int nx_thread_reg_reapable(nx_thread_reg *r, void **out, int max, int (*ended)(const nx_thread_rec *))
{
    int n = 0;
    lock(r);
    for (int i = 0; i < r->n && n < max; i++)
        if (r->rec[i].detached && !r->rec[i].reap_failed && ended(&r->rec[i])) out[n++] = r->rec[i].thread;
    unlock(r);
    return n;
}

int nx_thread_reg_reap_pass(nx_thread_reg *r, int (*ended)(const nx_thread_rec *), void (*join)(void *, void *),
                            void (*left)(void *, void *), void *ctx)
{
    void *out[16];
    const int n = nx_thread_reg_reapable(r, out, 16, ended);
    int reaped = 0;
    for (int i = 0; i < n; i++) {
        join(out[i], ctx);
        int still = 0;
        lock(r);
        for (int j = 0; j < r->n; j++)
            if (r->rec[j].thread == out[i]) {
                r->rec[j].reap_failed = 1;
                still = 1;
                break;
            }
        unlock(r);
        if (still) left(out[i], ctx); else reaped++;
    }
    return reaped;
}

int nx_thread_reg_count(nx_thread_reg *r)
{
    lock(r);
    const int n = r->n;
    unlock(r);
    return n;
}

int nx_thread_reg_snapshot(nx_thread_reg *r, nx_thread_rec *out, int max, int *overflow)
{
    lock(r);
    const int n = r->n < max ? r->n : max;
    memcpy(out, r->rec, sizeof r->rec[0] * (size_t)n);
    *overflow = r->overflow || r->n > max;
    unlock(r);
    return n;
}

int nx_thread_reg_kinds(nx_thread_reg *r, nx_thread_kind *out, int max, uint32_t *other_made, uint32_t *other_closed)
{
    lock(r);
    const int n = r->nkinds < max ? r->nkinds : max;
    memcpy(out, r->kind, sizeof r->kind[0] * (size_t)n);
    *other_made = r->other_made;
    *other_closed = r->other_closed;
    unlock(r);
    return n;
}

int nx_exit_decision(const int *states, int n, int overflow, nx_thread_tally *t)
{
    memset(t, 0, sizeof *t);
    for (int i = 0; i < n; i++)
        switch (states[i]) {
        case NX_THR_ENDED: t->ended++; break;
        case NX_THR_PARKED: t->parked++; break;
        case NX_THR_GONE: t->gone++; break;
        default: t->live++; break;
        }
    return t->live == 0 && !overflow ? NX_EXIT_TO_LOADER : NX_EXIT_END_PROCESS;
}

int nx_exit_finish(int decision, const nx_exit_steps *s)
{
    if (decision != NX_EXIT_TO_LOADER) return NX_EXIT_END_PROCESS;
    if (s->release_window(s->ctx) != 0) return NX_EXIT_END_PROCESS;
    if (s->restore_heap(s->ctx) != 0) return NX_EXIT_END_PROCESS;
    return NX_EXIT_TO_LOADER;
}
