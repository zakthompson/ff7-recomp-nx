/* exit, _exit and abort on the game NRO (M2-R30): see nx_exit.h. */
#include "nx_exit.h"
#include "nx_exit_handoff.h"
#include "nx_launch.h"
#include "nx_log.h"
#include <stdint.h>

#include <switch.h>

_Noreturn void __real_exit(int code);
_Noreturn void __real__exit(int code);
_Noreturn void __real_abort(void);
_Noreturn void __wrap_exit(int code);
_Noreturn void __wrap__exit(int code);
_Noreturn void __wrap_abort(void);

#define TAKE_LIMIT_S 3    /* the main thread's pump looks every 10 ms */
#define EXIT_LIMIT_S 10   /* exit on the main thread: atexit (audio, window, heap, logs) and static destructors */

static nx_exit_handoff g_handoff;   /* zero: idle */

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
    if (nx_on_main_thread()) __real_exit(code);
    park("exit", code, __builtin_return_address(0));
}

_Noreturn void __wrap__exit(int code)
{
    if (nx_on_main_thread()) __real__exit(code);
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
