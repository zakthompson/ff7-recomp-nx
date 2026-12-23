/* exit, _exit and abort on the game NRO (M2-R30), the game's threads and the way back to hbmenu (M2-R34): see
 * nx_exit.h. */
#include "nx_exit.h"
#include "nx_freeze.h"
#include "nx_gpu_teardown.h"
#include "nx_exit_handoff.h"
#include "nx_guest_window.h"
#include "nx_heap.h"
#include "nx_launch.h"
#include "nx_log.h"
#include "nx_thread_reg.h"
#include "ff7_boot.h"
#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <switch.h>

_Noreturn void __real_exit(int code);
_Noreturn void __real__exit(int code);
_Noreturn void __real_abort(void);
_Noreturn void __wrap_exit(int code);
_Noreturn void __wrap__exit(int code);
_Noreturn void __wrap_abort(void);
Result __real_threadCreate(Thread *t, ThreadFunc entry, void *arg, void *stack_mem, size_t stack_sz, int prio, int cpuid);
Result __wrap_threadCreate(Thread *t, ThreadFunc entry, void *arg, void *stack_mem, size_t stack_sz, int prio, int cpuid);
Result __real_threadClose(Thread *t);
Result __wrap_threadClose(Thread *t);
int __real_pthread_create(pthread_t *th, const pthread_attr_t *attr, void *(*start)(void *), void *arg);
int __wrap_pthread_create(pthread_t *th, const pthread_attr_t *attr, void *(*start)(void *), void *arg);
void nx_exit_decide_at_log_close(void);
void nx_exit_before_release(void);

#define TAKE_LIMIT_S 3       /* the main thread's pump looks every 10 ms */
#define EXIT_LIMIT_S 10      /* exit on the main thread: atexit (audio, window, heap, logs); static destructors never run */
#define JOIN_MS 1000         /* the teardown's wait for each thread still running */
#define PARKED_MS 300        /* the way out's wait for a parked thread to leave */
#define CREATE_LOG_MAX 32    /* thread creations logged one by one (the inventory at exit counts all of them) */
#define NS_PER_MS 1000000ull

static nx_exit_handoff g_handoff;   /* zero: idle */
static atomic_int g_exiting;        /* the main thread is in exit: its atexit handlers run */
static atomic_int g_decision;       /* NX_EXIT_TO_LOADER or NX_EXIT_END_PROCESS once taken, 0 before */
static atomic_int g_leaving;        /* the main thread is on its way back to the loader: parked threads exit */
static atomic_int g_torn;           /* the teardown ran (once) */
static atomic_ullong g_teardown_since;   /* tick the outermost teardown began, 0 when none runs */
static atomic_int g_teardown_depth;      /* nx_exit_teardown and ff7_teardown nest: the outer one sets the clock */
static atomic_uint g_game_handle;   /* the game thread (nx_main): the engine's and bgfx's API thread */
static nx_thread_reg g_threads;
/* the process mode and the exit's target (M4a): nx_exit_set_mode, nx_exit_request_next */
static atomic_int g_mode;           /* nx_mode; UNSET until main has decided */
static atomic_int g_requested;      /* nx_next; NONE until something asks */
static int g_relaunch_on;           /* FF7NX_RELAUNCH; 0 until main has decided (no next load before that) */
static char g_self[NX_NEXT_LOAD_PATH_MAX] = NX_NRO_PATH;
/* the launcher's focus numbers for nextload.txt (M4b Task 2 round 7): nx_exit_set_nextload_note, main thread */
static nx_nextload_note g_note;
static int g_note_set;

/* The caller's address as an offset into the NRO (its text starts the module, so nm's addresses match). */
static uint64_t module_offset(uintptr_t at)
{
    MemoryInfo mi;
    u32 pi;
    if (!at || R_FAILED(svcQueryMemory(&mi, &pi, at))) return 0;
    return at - mi.addr;
}

/* Return addresses up the frame-record chain from fp (NRO offsets), as far as it stays inside fp's stack mapping. */
static void callers(uintptr_t fp, uint64_t out[NX_THREAD_CALLERS])
{
    memset(out, 0, sizeof(uint64_t) * NX_THREAD_CALLERS);
    MemoryInfo mi;
    u32 pi;
    if (!fp || R_FAILED(svcQueryMemory(&mi, &pi, fp))) return;
    const uintptr_t lo = mi.addr, hi = mi.addr + mi.size;
    for (int i = 0; i < NX_THREAD_CALLERS; i++) {
        if (fp < lo || fp + 16 > hi || (fp & 15)) return;
        const uintptr_t next = ((const uintptr_t *)fp)[0], lr = ((const uintptr_t *)fp)[1];
        out[i] = module_offset(lr);
        if (next <= fp) return;
        fp = next;
    }
}

static const char *kind_text(char *buf, size_t n, uint64_t entry, const uint64_t c[NX_THREAD_CALLERS])
{
    snprintf(buf, n, "entry +0x%llx, made from +0x%llx < +0x%llx < +0x%llx < +0x%llx", (unsigned long long)entry,
             (unsigned long long)c[0], (unsigned long long)c[1], (unsigned long long)c[2], (unsigned long long)c[3]);
    return buf;
}

/* ---- the thread registry: every threadCreate / threadClose of the game NRO (M2-R34) ---- */

/* pthread_create (pthreads, std::thread, bx::Thread) is threadCreate underneath (libounce's newlib glue): its start
 * routine and caller chain are kept here for the threadCreate it then makes on this thread. */
static __thread void *t_pending_start;
static __thread uint64_t t_pending_callers[NX_THREAD_CALLERS];
static __thread int t_pending;

int __wrap_pthread_create(pthread_t *th, const pthread_attr_t *attr, void *(*start)(void *), void *arg)
{
    t_pending_start = (void *)start;
    callers((uintptr_t)__builtin_frame_address(0), t_pending_callers);
    t_pending = 1;
    const int rc = __real_pthread_create(th, attr, start, arg);
    t_pending = 0;
    return rc;
}

Result __wrap_threadCreate(Thread *t, ThreadFunc entry, void *arg, void *stack_mem, size_t stack_sz, int prio, int cpuid)
{
    nx_thread_rec r;
    memset(&r, 0, sizeof r);
    if (t_pending) {
        r.entry = module_offset((uintptr_t)t_pending_start);
        memcpy(r.creator, t_pending_callers, sizeof r.creator);
        t_pending = 0;
    } else {
        r.entry = module_offset((uintptr_t)entry);
        callers((uintptr_t)__builtin_frame_address(0), r.creator);
    }
    const Result rc = __real_threadCreate(t, entry, arg, stack_mem, stack_sz, prio, cpuid);
    if (R_FAILED(rc)) return rc;
    r.thread = t;
    r.handle = t->handle;
    r.stack = (uint64_t)(uintptr_t)t->stack_mem;
    r.stack_mirror = (uint64_t)(uintptr_t)t->stack_mirror;
    r.stack_sz = t->stack_sz;
    if (R_FAILED(svcGetThreadId(&r.tid, t->handle))) r.tid = 0;
    const int full = nx_thread_reg_add(&g_threads, &r);
    const uint32_t made = g_threads.created;
    if (made <= CREATE_LOG_MAX || full) {
        char k[160];
        nx_logf("nx: thread %u made: id %llu, %s, stack %zu KB, priority 0x%x, core %d%s%s", (unsigned)made,
                (unsigned long long)r.tid, kind_text(k, sizeof k, r.entry, r.creator), stack_sz >> 10, prio, cpuid,
                full ? " (registry FULL: this one is not tracked)" : "",
                made == CREATE_LOG_MAX ? " (the last one logged; the inventory at exit counts the rest)" : "");
    }
    return rc;
}

int nx_exit_threads(nx_thread_rec *out, int max, int *overflow) { return nx_thread_reg_snapshot(&g_threads, out, max, overflow); }

int nx_exit_thread_count(void) { return nx_thread_reg_count(&g_threads); }

int nx_exit_thread_stacks(nx_thread_stack *out, int max, int *more)
{
    static nx_thread_rec snap[NX_THREAD_REG_MAX];   /* the main thread only (the launcher's scans): not decide()'s */
    int overflow = 0;
    const int n = nx_thread_reg_snapshot(&g_threads, snap, NX_THREAD_REG_MAX, &overflow);
    int k = 0;
    for (int i = 0; i < n && k < max; i++) {
        out[k].mem = snap[i].stack;
        out[k].mirror = snap[i].stack_mirror;
        out[k].size = snap[i].stack_sz;
        k++;
    }
    if (more) *more = overflow || n > max;
    return k;
}

/* Untracked only once the close succeeded: a thread whose close failed still has its handle (and may still run). The
 * Thread struct is the caller's and is not freed by the close, so its address still names the entry afterwards. */
Result __wrap_threadClose(Thread *t)
{
    const Result rc = __real_threadClose(t);
    if (R_SUCCEEDED(rc)) nx_thread_reg_remove(&g_threads, t);
    return rc;
}

/* pthread_detach's hook (nx_thread_detach.c): the thread is joined by the pump once it has ended. */
int nx_exit_mark_detached(void *thread)
{
    const int found = nx_thread_reg_mark_detached(&g_threads, thread);
    if (!found) nx_logf("nx: pthread_detach on a thread the registry does not hold (%p): it is not reaped", thread);
    return found;
}

/* What the kernel says of r now. */
static int thread_state(const nx_thread_rec *r)
{
    if (r->parked) return NX_THR_PARKED;
    u64 tid = 0;
    if (R_FAILED(svcGetThreadId(&tid, r->handle)) || (r->tid && tid != r->tid)) return NX_THR_GONE;
    return R_SUCCEEDED(svcWaitSynchronizationSingle(r->handle, 0)) ? NX_THR_ENDED : NX_THR_LIVE;
}

static void log_inventory(void)
{
    static nx_thread_kind kinds[NX_THREAD_KINDS];
    uint32_t om, oc;
    const int n = nx_thread_reg_kinds(&g_threads, kinds, NX_THREAD_KINDS, &om, &oc);
    nx_logf("nx: threads: %u made in all, %d kind(s) by creator (offsets: aarch64-none-elf-addr2line -f -e ff7-recomp-nx.elf)",
            (unsigned)g_threads.created, n);
    for (int i = 0; i < n; i++) {
        char k[160];
        nx_logf("nx: threads:   %u made, %u closed: %s", (unsigned)kinds[i].made, (unsigned)kinds[i].closed,
                kind_text(k, sizeof k, kinds[i].entry, kinds[i].creator));
    }
    if (om) nx_logf("nx: threads:   %u made, %u closed: other kinds (past the table)", (unsigned)om, (unsigned)oc);
}

/* The pump's reaper: joins each detached thread that has ended. pthread_join (libsysbase, not wrapped) reaches
 * __syscall_thread_join, which waits (at once, the thread has ended), threadCloses (the wrapped one removes the registry
 * entry) and frees the Thread. Returns how many were reaped. */
static int ended_now(const nx_thread_rec *r)
{
    return thread_state(r) == NX_THR_ENDED;
}

static void join_one(void *thread, void *ctx)
{
    (void)ctx;
    pthread_join((pthread_t)thread, NULL);   /* its return is not trusted: the registry says whether the entry left */
}

static void join_left(void *thread, void *ctx)
{
    (void)ctx;
    nx_logf("nx: join left the detached thread %p registered: not retried", thread);
}

int nx_exit_reap_detached(void)
{
    return nx_thread_reg_reap_pass(&g_threads, ended_now, join_one, join_left, NULL);   /* one pass, at most 16 */
}

/* ---- the teardown on the game thread (M2-R34) ---- */

void nx_exit_set_game_thread(uint32_t handle)
{
    atomic_store(&g_game_handle, handle);
}

static int on_game_thread(void)
{
    const uint32_t g = atomic_load(&g_game_handle);
    return g && g == threadGetCurHandle();
}

/* The teardown clock nx_main's pump watches (nx_exit_teardown_overdue). ff7_teardown calls these too (registered by
 * nx_main through ff7_teardown_set_watch), so test_title's direct call is watched as well (M2-R34). */
void nx_exit_teardown_begin(void)
{
    if (atomic_fetch_add(&g_teardown_depth, 1) == 0) atomic_store(&g_teardown_since, armGetSystemTick() | 1);
}

void nx_exit_teardown_end(void)
{
    if (atomic_fetch_sub(&g_teardown_depth, 1) == 1) atomic_store(&g_teardown_since, 0);
}

void nx_exit_teardown(const char *why)
{
    if (atomic_exchange(&g_torn, 1)) return;
    const u64 t0 = armGetSystemTick(), freq = armGetSystemTickFreq();
    nx_exit_teardown_begin();
    nx_log_play(0);   /* every line synced at once from here on */
    nx_freeze_stop("teardown");
    nx_logf("nx: teardown on the game thread (%s): the engine's threads stop here (src/host/ff7_boot.c ff7_teardown)", why);
    nx_log_sync_game();
    ff7_teardown(why);
    /* the renderer is down (bgfx::shutdown joined its render thread, EGL terminated): what switch-mesa left open, the nv
     * service with its transfer memory, is logged and closed here, before any exit step (S1a, Q-S1-2 run 2) */
    nx_gpu_teardown("game");
    /* then every other thread still running, each awaited at most JOIN_MS (the main thread is not registered) */
    static nx_thread_rec snap[NX_THREAD_REG_MAX];
    int overflow;
    const int n = nx_thread_reg_snapshot(&g_threads, snap, NX_THREAD_REG_MAX, &overflow);
    const Handle self = threadGetCurHandle();
    int waited = 0, left = 0;
    for (int i = 0; i < n; i++) {
        if (snap[i].handle == self || snap[i].detached || thread_state(&snap[i]) != NX_THR_LIVE) continue;   /* detached: the reaper's */
        waited++;
        if (R_SUCCEEDED(svcWaitSynchronizationSingle(snap[i].handle, JOIN_MS * NS_PER_MS))) continue;
        left++;
        char k[160];
        nx_logf("nx: teardown: thread id %llu still runs after %d ms (%s): left running",
                (unsigned long long)snap[i].tid, JOIN_MS, kind_text(k, sizeof k, snap[i].entry, snap[i].creator));
    }
    nx_exit_teardown_end();
    nx_logf("nx: teardown done after %llu ms: %d other thread(s) awaited, %d still running",
            (unsigned long long)((armGetSystemTick() - t0) * 1000 / freq), waited, left);
    nx_log_sync_game();
}

int nx_exit_teardown_overdue(unsigned seconds)
{
    const u64 since = atomic_load(&g_teardown_since);
    return since && armGetSystemTick() - since >= (u64)seconds * armGetSystemTickFreq();
}

/* ---- the hand-off of an exit to the main thread (M2-R30) ---- */

int nx_exit_pending(int *code)
{
    return nx_exit_handoff_take(&g_handoff, armGetSystemTick(), code);
}

void nx_exit_hold_watchdog(int on)
{
    nx_exit_handoff_hold(&g_handoff, on, armGetSystemTick());
}

static _Noreturn void park(const char *what, int code, void *lr)
{
    const uintptr_t at = (uintptr_t)lr;
    nx_log_play(0);
    nx_freeze_stop("an exit from another thread");
    nx_logf("nx: %s(%d) on thread 0x%x, not the main thread, from %p (NRO +0x%llx): handing the exit to the main thread",
            what, code, (unsigned)threadGetCurHandle(), lr, (unsigned long long)module_offset(at));
    nx_log_sync_game();
    nx_thread_reg_mark_parked(&g_threads, threadGetCurHandle());
    const int poster = nx_exit_handoff_post(&g_handoff, code, armGetSystemTick());
    if (!poster) nx_logf("nx: an exit is already handed to the main thread: this thread parks");
    const u64 freq = armGetSystemTickFreq();
    for (;;) {
        svcSleepThread(10 * NS_PER_MS);
        if (atomic_load(&g_leaving)) threadExit();   /* the main thread awaits it and closes its handle */
        if (!poster) continue;
        const int w = nx_exit_handoff_watch(&g_handoff, armGetSystemTick(), TAKE_LIMIT_S * freq, EXIT_LIMIT_S * freq);
        if (w == NX_EXIT_WAIT) continue;
        nx_logf(w == NX_EXIT_NOT_TAKEN ? "nx: the main thread did not take the exit within %d s: ending the process"
                                       : "nx: exit on the main thread has not finished after %d s: ending the process",
                w == NX_EXIT_NOT_TAKEN ? TAKE_LIMIT_S : EXIT_LIMIT_S);
        nx_log_sync_game();
        nx_log_close();
        /* nx_perf_apm_restore is not called here: the clock's state is the main thread's, and that thread is stuck. After "has
         * not finished" it has put the stock clock back already. After "did not take the exit", in a handheld battle, the
         * raised clock may stay behind: the next start sees it and sets the stock one (nx_perf_sys.c, apm_read_normal). */
        svcExitProcess();
    }
}

/* exit or _exit off the main thread: on the game thread the engine's threads are stopped first (the game's own
 * shutdown is skipped on this path), then the hand-off. abort skips the teardown: the state that aborted may be
 * what the teardown would touch. */
static _Noreturn void leave_off_main(const char *what, int code, void *lr)
{
    if (on_game_thread()) {
        char why[48];
        snprintf(why, sizeof why, "%s(%d)", what, code);
        nx_exit_teardown(why);
    }
    park(what, code, lr);
}

/* ---- the process mode and the exit's target (M4a-R1..R3) ---- */

void nx_exit_set_mode(nx_mode mode, const char *self, int relaunch_on)
{
    snprintf(g_self, sizeof g_self, "%s", self ? self : NX_NRO_PATH);   /* nx_self_path: it fits */
    g_relaunch_on = relaunch_on;
    atomic_store(&g_mode, (int)mode);
}

void nx_exit_set_nextload_note(unsigned la, uint64_t focus_ms, unsigned msgs, const char *fm)
{
    g_note.la = la;
    g_note.focus_ms = focus_ms;
    g_note.msgs = msgs;
    snprintf(g_note.fm, sizeof g_note.fm, "%s", fm ? fm : "");
    g_note_set = 1;
}

void nx_exit_request_next(nx_next next)
{
    atomic_store(&g_requested, (int)next);
    nx_logf("nx: exit target requested: %s", nx_next_name(next));
}

/* The next load for target t (PLAY or LAUNCHER), on the main thread at the way out, the log still open:
 * logs/nextload.txt first (the next start logs the relaunch's time from it), then the loader's next load. A next load
 * that could not be set removes the file again, and the exit goes to hbmenu. A launcher exit adds its focus numbers
 * (la=, focus_ms=, msgs=: nx_exit_set_nextload_note) to the same line. Q-M4a-1 (2026-12-03) confirmed that the
 * Switch 2's loader (hbloader under title takeover) honours envSetNextLoad: relaunches in about 3.7 s. */
static void set_next_load(nx_next t)
{
    char argv_text[1024], shown[1100], file[160];
    if (nx_next_load_argv(t, g_self, argv_text, sizeof argv_text) != 0) {
        nx_logf("nx: next load: the argv text for \"%s\" does not fit: exit to hbmenu, no next load", g_self);
        return;
    }
    int wrote = 0;
    /* the launcher's focus numbers ride along when it set them (round 7; fm= round 8): the same write, one longer line.
     * No toggle: a memory-only format change, the one fopen/fputs/fsync below is unchanged */
    if (nx_nextload_format_note(file, sizeof file, armGetSystemTick(), t, (int64_t)time(NULL),
                                g_note_set ? &g_note : NULL) == 0) {
        FILE *f = fopen(NX_NEXTLOAD_PATH, "w");
        if (f) {
            wrote = fputs(file, f) >= 0 && fflush(f) == 0 && fsync(fileno(f)) == 0;
            if (fclose(f) != 0) wrote = 0;
        }
        if (!wrote) nx_logf("nx: next load: %s could not be written (errno %d): the relaunch's time will not be logged",
                            NX_NEXTLOAD_PATH, errno);
    }
    const Result rc = envSetNextLoad(g_self, argv_text);
    /* the argv text quoted for the log: its quotes escaped */
    size_t o = 0;
    for (const char *p = argv_text; *p && o + 2 < sizeof shown; p++) {
        if (*p == '"') shown[o++] = '\\';
        shown[o++] = *p;
    }
    shown[o] = 0;
    nx_logf("nx: next load: envSetNextLoad(\"%s\", \"%s\") rc 0x%x", g_self, shown, (unsigned)rc);
    if (R_FAILED(rc)) {
        if (wrote) remove(NX_NEXTLOAD_PATH);
        nx_logf("nx: next load: not set (envHasNextLoad %d): exit to hbmenu", (int)envHasNextLoad());
    }
}

/* At the way out (decide, logged): where the process goes after it. d is the decision. */
static void route_exit(int d)
{
    const nx_next requested = (nx_next)atomic_load(&g_requested);
    const nx_next t = nx_exit_target((nx_mode)atomic_load(&g_mode), requested, g_relaunch_on);
    const int relaunch = t == NX_NEXT_PLAY || t == NX_NEXT_LAUNCHER;
    if (d != NX_EXIT_TO_LOADER) {
        /* M2's last resort (svcExitProcess) is unchanged: no next load can follow it */
        if (relaunch) nx_logf("nx: exit: relaunch impossible (a thread is still running)");
        return;
    }
    if (relaunch) set_next_load(t);
    else if (t == NX_NEXT_HBMENU) nx_logf("nx: exit to hbmenu: Quit to hbmenu, no next load");
    else nx_logf("nx: exit to hbmenu: no next load");
}

/* ---- the way out on the main thread (M2-R32, M2-R34) ---- */

/* Retires the parked threads (they exit once g_leaving is set; each is awaited, then closed, which unmaps its
 * stack), measures the rest and takes the decision. With log set it is all logged (the log is still open). Going
 * back to the loader, the threads that ended are closed too, so no stack stays mapped over memory it reuses.
 * Ownership assumption (final review M-b): the threadClose calls here take the registry's Thread pointers, which is
 * safe only while every Thread a registered thread was made with outlives its handle, that is, whoever made it keeps
 * the struct until it calls threadClose itself. nx_main's th is a local that lives until main returns; the pthread
 * layer (libounce's, under std::thread, bx::Thread and Mesa) is assumed to keep its Thread in the thread's own record
 * until the join that closes it (its source is not in the SDK, so this is not checked here). An owner that freed its
 * Thread without closing it would turn these closes into a use after free; none is known. */
static int decide(int log)
{
    static nx_thread_rec snap[NX_THREAD_REG_MAX];
    static int state[NX_THREAD_REG_MAX];
    if (log) log_inventory();
    atomic_store(&g_leaving, 1);
    int overflow;
    int n = nx_thread_reg_snapshot(&g_threads, snap, NX_THREAD_REG_MAX, &overflow);
    int stuck = 0;
    for (int i = 0; i < n; i++) {
        if (!snap[i].parked) continue;
        if (R_SUCCEEDED(svcWaitSynchronizationSingle(snap[i].handle, PARKED_MS * NS_PER_MS))) {
            threadClose((Thread *)snap[i].thread);
            if (log) nx_logf("nx: exit: parked thread id %llu left and was closed", (unsigned long long)snap[i].tid);
        } else {
            stuck++;
            if (log) nx_logf("nx: exit: parked thread id %llu did not leave within %d ms", (unsigned long long)snap[i].tid, PARKED_MS);
        }
    }
    n = nx_thread_reg_snapshot(&g_threads, snap, NX_THREAD_REG_MAX, &overflow);
    for (int i = 0; i < n; i++) {
        state[i] = thread_state(&snap[i]);
        if (state[i] == NX_THR_PARKED) state[i] = NX_THR_LIVE;   /* still registered after its wait: it did not leave */
    }
    nx_thread_tally t;
    const int d = nx_exit_decision(state, n, overflow, &t);
    if (log) {
        for (int i = 0; i < n; i++) {
            if (state[i] != NX_THR_LIVE) continue;
            char k[160];
            nx_logf("nx: exit: thread id %llu still running: %s", (unsigned long long)snap[i].tid,
                    kind_text(k, sizeof k, snap[i].entry, snap[i].creator));
        }
        if (d == NX_EXIT_TO_LOADER)
            nx_logf("nx: exit: all %u thread(s) made have ended (%d ended unclosed, %d no longer ours) -> return to hbloader",
                    (unsigned)g_threads.created, t.ended, t.gone);
        else
            nx_logf("nx: exit: %d thread(s) still running%s -> svcExitProcess (HOME menu)", t.live,
                    overflow ? ", and threads went untracked (registry full)" : "");
    }
    if (d == NX_EXIT_TO_LOADER) {
        int closed = 0;
        for (int i = 0; i < n; i++)
            if (state[i] == NX_THR_ENDED) {
                threadClose((Thread *)snap[i].thread);
                closed++;
            }
        if (log && closed) nx_logf("nx: exit: %d ended thread(s) closed (their stacks unmapped)", closed);
    }
    (void)stuck;   /* a parked thread that did not leave is still registered, so it counts as running above */
    /* the exit's target (M4a). Only in the logged decision: decide(0) is an _exit or abort straight on the main thread
     * (stdio's locks may be held, so nothing is written): it sets no next load and returns to hbmenu. */
    if (log) route_exit(d);
    atomic_store(&g_decision, d);
    return d;
}

/* The guest window's and the heap's atexit handlers call this first (nx_guest_window.c, nx_heap.c: weak references);
 * the window's runs first, after the audio close. The threads are counted BEFORE anything is given back: a thread
 * still running lifted code (a handed-off abort skips the teardown; an exit from a thread other than the game thread
 * leaves the game thread running) would fault in the unmapped window, a crash report instead of the logged exit.
 * With one running, the decision is logged and synced and the process ends here, the window and the heap untouched
 * (svcExitProcess, the last resort). When every thread has ended, the release and the restore go ahead (final
 * review M-a). Only on the main thread's exit, once. */
void nx_exit_before_release(void)
{
    if (!atomic_load(&g_exiting) || !nx_on_main_thread() || atomic_load(&g_decision)) return;
    if (decide(1) == NX_EXIT_TO_LOADER) return;
    nx_logf("nx: exit: the guest window and the heap are left as they are (a running thread may still use them): "
            "ending the process");
    nx_log_sync_game();
    nx_log_close();
    svcExitProcess();
}

/* nx_log_close's hook (nx_log.c, a weak reference): it runs last of the atexit handlers, so this is the end of exit's
 * work on the main thread, and the log is still open. The decision is normally taken already (nx_exit_before_release,
 * at the window release); this covers an exit whose release handlers were never registered. Elsewhere (the watchdog,
 * the applet's exit request, the heap restore's failure: all end in svcExitProcess themselves) it does nothing. */
void nx_exit_decide_at_log_close(void)
{
    if (atomic_load(&g_exiting) && nx_on_main_thread() && !atomic_load(&g_decision)) decide(1);
}

static int step_release_window(void *ctx)
{
    (void)ctx;
    return nx_guest_window_release();
}

static int step_restore_heap(void *ctx)
{
    (void)ctx;
    return nx_heap_restore();
}

_Noreturn void __wrap_exit(int code)
{
    if (nx_on_main_thread()) {
        atomic_store(&g_exiting, 1);
        nx_freeze_stop("exit");   /* before the atexit handlers; stopped long ago on nearly every way here */
        __real_exit(code);   /* atexit handlers, then _exit (__wrap__exit below); static destructors never run: __libc_fini_array is discarded by --gc-sections */
    }
    leave_off_main("exit", code, __builtin_return_address(0));
}

/* The end of every exit on the main thread: exit's own (the decision already taken and logged before the window
 * release), or _exit or abort called straight (atexit skipped: decided here, the inventory not logged, since abort
 * may come with stdio's locks held), including one during static initialisation, before main. Any thread still
 * running means svcExitProcess: returning to hbloader would let the loader reuse memory that thread still runs in
 * (M2-R32, M2-R34). Horizon cannot end another thread from here. Going back to the loader, the guest window is
 * released and the loader's heap restored first, whichever path got here (both are idempotent: after exit's own
 * handlers they are done already); if either fails the process ends instead (final review I1). */
_Noreturn void __wrap__exit(int code)
{
    if (nx_on_main_thread()) {
        int d = atomic_load(&g_decision);
        if (!d) {   /* no atexit handler ran before this */
            nx_freeze_stop("_exit");
            d = decide(0);
        }
        static const nx_exit_steps steps = { step_release_window, step_restore_heap, NULL };
        if (nx_exit_finish(d, &steps) != NX_EXIT_TO_LOADER) {
            if (d == NX_EXIT_TO_LOADER)
                nx_logf("nx: exit: the guest window or the loader's heap could not be given back (heap still short: %d): "
                        "ending the process", nx_heap_needs_restore());
            svcExitProcess();
        }
        __real__exit(code);
    }
    leave_off_main("_exit", code, __builtin_return_address(0));
}

_Noreturn void __wrap_abort(void)
{
    void *lr = __builtin_return_address(0);
    if (nx_on_main_thread()) {
        nx_log_play(0);
        nx_freeze_stop("abort");
        nx_logf("nx: abort() on the main thread, from %p (NRO +0x%llx)", lr,
                (unsigned long long)module_offset((uintptr_t)lr));
        nx_log_sync_game();
        __real_abort();
    }
    park("abort", NX_EXIT_ABORT_CODE, lr);
}
