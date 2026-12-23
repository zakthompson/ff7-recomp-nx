/* nx thread registry (M2-R34): every thread the game NRO makes. The link wraps threadCreate and threadClose
 * (src/nx/nx_exit.c), so pthreads, std::thread, bgfx's render thread and the audio feeder are all seen: libounce's
 * pthread is threadCreate/threadStart underneath. An entry goes in when a thread is made and out when its handle is
 * closed; the exit asks the kernel whether each remaining one has ended. Pure apart from the lock (a libnx Mutex under
 * __SWITCH__): tools/test_nx_pure.sh builds it on the Mac. */
#ifndef NX_THREAD_REG_H
#define NX_THREAD_REG_H
#include <stdatomic.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

#define NX_THREAD_REG_MAX 256
#define NX_THREAD_CALLERS 4

typedef struct {
    void *thread;                         /* the Thread struct (threadClose's argument) */
    uint32_t handle;
    uint64_t tid;                         /* svcGetThreadId at creation: a reused handle is not this thread */
    uint64_t creator[NX_THREAD_CALLERS];  /* return addresses (NRO offsets) up the creating call chain */
    uint64_t entry;                       /* its entry (pthread start routine when made through pthread_create) */
    int detached;                         /* pthread_detach was called on it (nx_thread_detach.c): the pump joins it once it ended */
    int reap_failed;                      /* a join left it registered: logged once, never retried by the reaper */
    int parked;                           /* it posted or joined an exit and waits for the way out (nx_exit.c) */
    uint64_t stack, stack_mirror, stack_sz;   /* its Thread's stack_mem, stack_mirror, stack_sz at creation (M4b fix round 6:
                                           * the launcher's lease scans leave the mirrored stack out) */
} nx_thread_rec;

/* The inventory: threads made, by creator (entry and calling chain), and how many of them were closed. */
#define NX_THREAD_KINDS 48
typedef struct {
    uint64_t entry, creator[NX_THREAD_CALLERS];
    uint32_t made, closed;
} nx_thread_kind;

typedef struct {
    /* The lock: a libnx Mutex on the Switch (mutex_word: it sleeps in the kernel with priority inheritance, so a
     * higher-priority thread never spins out a lower-priority holder), the atomic_flag elsewhere (the Mac tests). */
    uint32_t mutex_word;
    atomic_flag lock;
    int n, overflow;
    uint32_t created;                     /* every thread registered so far */
    nx_thread_rec rec[NX_THREAD_REG_MAX];
    int nkinds;
    uint32_t other_made, other_closed;    /* threads of kinds past NX_THREAD_KINDS */
    nx_thread_kind kind[NX_THREAD_KINDS];
} nx_thread_reg;

/* 0, or -1 when full: overflow is then set and stays set (an untracked thread makes "all ended" unknowable). */
int nx_thread_reg_add(nx_thread_reg *r, const nx_thread_rec *rec);
/* 1 when thread was there (removed), else 0. */
int nx_thread_reg_remove(nx_thread_reg *r, const void *thread);
/* 1 when the thread with this handle was there (marked parked), else 0. */
int nx_thread_reg_mark_parked(nx_thread_reg *r, uint32_t handle);
/* 1 when the thread was there (marked detached), else 0. */
int nx_thread_reg_mark_detached(nx_thread_reg *r, const void *thread);
/* One bounded reaper pass: up to max (<= 16) detached entries that ended and have not failed a join are handed to
 * join(thread, ctx). The join's return value is not trusted: an entry that is gone from the registry afterwards was
 * reaped; one still there is marked reap_failed (never retried) and left(thread, ctx) is told once. Returns how many
 * left the registry. No loop: stuck entries cannot spin the caller. */
int nx_thread_reg_reap_pass(nx_thread_reg *r, int (*ended)(const nx_thread_rec *), void (*join)(void *, void *),
                            void (*left)(void *, void *), void *ctx);
/* Copies up to max detached entries (their Thread pointers) whose thread has ended, as ended(rec) says (it runs with
 * the lock held: a quick kernel query, no allocation). The caller joins them, which closes the handle and removes the
 * entry. Returns how many were copied. */
int nx_thread_reg_reapable(nx_thread_reg *r, void **out, int max, int (*ended)(const nx_thread_rec *));
/* How many threads are registered now (made and not yet closed). */
int nx_thread_reg_count(nx_thread_reg *r);
/* Copies up to max entries in registration order; *overflow is 1 when entries were left out or the registry ever
 * overflowed. Returns how many were copied. */
int nx_thread_reg_snapshot(nx_thread_reg *r, nx_thread_rec *out, int max, int *overflow);

/* The game NRO's registry (nx_exit.c), as nx_thread_reg_snapshot gives it: for the freeze watcher (nx_freeze.c). */
int nx_exit_threads(nx_thread_rec *out, int max, int *overflow);

/* Copies up to max kinds in first-made order; *other_made / *other_closed count the threads of kinds that did not
 * fit. Returns how many were copied. */
int nx_thread_reg_kinds(nx_thread_reg *r, nx_thread_kind *out, int max, uint32_t *other_made, uint32_t *other_closed);

/* What the kernel says of a snapshot entry (nx_exit.c measures it): still running, ended (its handle signalled),
 * parked (alive, but it leaves when the main thread says so), gone (its handle no longer names that thread). */
enum { NX_THR_LIVE, NX_THR_ENDED, NX_THR_PARKED, NX_THR_GONE };
typedef struct { int live, ended, parked, gone; } nx_thread_tally;

/* How the process ends once exit's handlers have run (M2-R34): back to the loader (hbmenu) only when no thread
 * other than main still runs, apart from the parked ones the way out ends, and the registry never overflowed. The
 * loader reuses the memory, so a thread left running would crash on its next wakeup. Otherwise svcExitProcess. */
enum { NX_EXIT_TO_LOADER = 1, NX_EXIT_END_PROCESS = 2 };
int nx_exit_decision(const int *states, int n, int overflow, nx_thread_tally *tally);

/* The way back to the loader (final review I1, M-a). The loader gets its memory back only whole: the guest window
 * released (its physical memory unmapped), then the loader's heap restored. Both run only for a decision of
 * NX_EXIT_TO_LOADER: while a thread still runs lifted code neither is touched (it would fault in the unmapped window,
 * a crash report instead of the logged exit), and the process ends. A step returns 0 when it is done (or there was
 * nothing to do: they are idempotent), -1 on failure; a failed release skips the restore (the kernel refuses to take
 * back a heap whose memory the window still maps). Returns NX_EXIT_TO_LOADER only when the decision allows it and
 * both steps succeeded, else NX_EXIT_END_PROCESS (svcExitProcess). */
typedef struct {
    int (*release_window)(void *ctx);
    int (*restore_heap)(void *ctx);
    void *ctx;
} nx_exit_steps;
int nx_exit_finish(int decision, const nx_exit_steps *steps);

#ifdef __cplusplus
}
#endif
#endif
