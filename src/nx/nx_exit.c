/* exit, _exit and abort on the game NRO (M2-R30): see nx_exit.h. */
#include "nx_exit.h"
#include "nx_exit_handoff.h"
#include "nx_launch.h"
#include "nx_log.h"
#include <stdatomic.h>
#include <stdint.h>

#include <switch.h>

_Noreturn void __real_exit(int code);
_Noreturn void __real__exit(int code);
_Noreturn void __real_abort(void);
_Noreturn void __wrap_exit(int code);
_Noreturn void __wrap__exit(int code);
_Noreturn void __wrap_abort(void);
void nx_exit_decide_at_log_close(void);

#define TAKE_LIMIT_S 3    /* the main thread's pump looks every 10 ms */
#define EXIT_LIMIT_S 10   /* exit on the main thread: atexit (audio, window, heap, logs) and static destructors */

static nx_exit_handoff g_handoff;   /* zero: idle */
static atomic_int g_exiting;        /* the main thread is in exit: its atexit handlers run */
static atomic_int g_decision;       /* NX_EXIT_TO_LOADER or NX_EXIT_END_PROCESS once taken, 0 before */

#define SVC_GET_THREAD_LIST 0x66

/* This process's live threads, the caller included; -1 (and why) when they cannot be counted. svcGetThreadList is
 * privileged: it is called only when the loader hints it. */
static int32_t count_threads(const char **why, Result *rc)
{
    *rc = 0;
    if (!envIsSyscallHinted(SVC_GET_THREAD_LIST)) {
        *why = "svcGetThreadList is not available to this program";
        return -1;
    }
    s32 n = 0;
    u64 tids[64];   /* only the count matters: the kernel counts past max_tids */
    *rc = svcGetThreadList(&n, tids, 64, CUR_PROCESS_HANDLE);
    if (R_FAILED(*rc)) {
        *why = "svcGetThreadList failed";
        return -1;
    }
    return n;
}

/* How the process ends (M2-R32): counted now, stored for __wrap__exit, logged when log is set. */
static int decide(int log)
{
    const char *why = "";
    Result rc;
    const int32_t n = count_threads(&why, &rc);
    const int d = nx_exit_decision(n);
    if (log) {
        if (n < 0)
            nx_logf("nx: exit: threads not counted (%s, rc 0x%x) -> svcExitProcess (HOME menu)", why, (unsigned)rc);
        else if (d == NX_EXIT_TO_LOADER)
            nx_logf("nx: exit: the main thread is alone -> return to hbloader");
        else
            nx_logf("nx: exit: %d other thread(s) alive -> svcExitProcess (HOME menu)", (int)(n - 1));
    }
    atomic_store(&g_decision, d);
    return d;
}

/* nx_log_close's hook (nx_log.c, a weak reference): it runs last of the atexit handlers, so this is the end of exit's
 * work on the main thread, and the log is still open. Elsewhere (the watchdog, the applet's exit request, the heap
 * restore's failure: all end in svcExitProcess themselves) it does nothing. */
void nx_exit_decide_at_log_close(void)
{
    if (atomic_load(&g_exiting) && nx_on_main_thread()) decide(1);
}

int nx_exit_pending(int *code)
{
    return nx_exit_handoff_take(&g_handoff, armGetSystemTick(), code);
}

/* The caller's address as an offset into the NRO (its text starts the module, so nm's addresses match). */
static uint64_t module_offset(uintptr_t at)
{
    MemoryInfo mi;
    u32 pi;
    if (R_FAILED(svcQueryMemory(&mi, &pi, at))) return 0;
    return at - mi.addr;
}

static _Noreturn void park(const char *what, int code, void *lr)
{
    const uintptr_t at = (uintptr_t)lr;
    nx_logf("nx: %s(%d) on thread 0x%x, not the main thread, from %p (NRO +0x%llx): handing the exit to the main thread",
            what, code, (unsigned)threadGetCurHandle(), lr, (unsigned long long)module_offset(at));
    nx_log_sync_game();
    if (!nx_exit_handoff_post(&g_handoff, code, armGetSystemTick())) {
        nx_logf("nx: an exit is already handed to the main thread: this thread parks");
        for (;;) svcSleepThread(1000ull * 1000 * 1000);
    }
    const u64 freq = armGetSystemTickFreq();
    for (;;) {
        svcSleepThread(100ull * 1000 * 1000);
        const int w = nx_exit_handoff_watch(&g_handoff, armGetSystemTick(), TAKE_LIMIT_S * freq, EXIT_LIMIT_S * freq);
        if (w == NX_EXIT_WAIT) continue;
        nx_logf(w == NX_EXIT_NOT_TAKEN ? "nx: the main thread did not take the exit within %d s: ending the process"
                                       : "nx: exit on the main thread has not finished after %d s: ending the process",
                w == NX_EXIT_NOT_TAKEN ? TAKE_LIMIT_S : EXIT_LIMIT_S);
        nx_log_sync_game();
        nx_log_close();
        svcExitProcess();
    }
}

_Noreturn void __wrap_exit(int code)
{
    if (nx_on_main_thread()) {
        atomic_store(&g_exiting, 1);
        __real_exit(code);   /* atexit, static destructors, then _exit: __wrap__exit below */
    }
    park("exit", code, __builtin_return_address(0));
}

/* The end of every exit on the main thread: exit's own (the decision already taken and logged at log close), or
 * _exit or abort called straight (atexit skipped: counted here, not logged, since abort may come with stdio's locks
 * held). Another thread still alive means svcExitProcess: returning to hbloader would let the loader reuse memory
 * those threads still run in (M2-R32). Horizon cannot end another thread from here; their orderly stop is M3. */
_Noreturn void __wrap__exit(int code)
{
    if (nx_on_main_thread()) {
        int d = atomic_load(&g_decision);
        if (!d) d = decide(0);
        if (d != NX_EXIT_TO_LOADER) svcExitProcess();
        __real__exit(code);
    }
    park("_exit", code, __builtin_return_address(0));
}

_Noreturn void __wrap_abort(void)
{
    void *lr = __builtin_return_address(0);
    if (nx_on_main_thread()) {
        nx_logf("nx: abort() on the main thread, from %p (NRO +0x%llx)", lr,
                (unsigned long long)module_offset((uintptr_t)lr));
        nx_log_sync_game();
        __real_abort();
    }
    park("abort", NX_EXIT_ABORT_CODE, lr);
}
