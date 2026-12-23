/* nx_entry: the parts of the runtime that must reach the link as object files (libnx also defines them). */
#include "nx_heap_priv.h"
#include "nx_log.h"
#include <stdint.h>
#include <inttypes.h>
#include <stdlib.h>

#include <switch.h>

/* FF7NX_HOST_HEAP_MB (CMake) overrides the console's default host share; 0 or unset means the default. */
#ifndef NX_HOST_HEAP_MB
#define NX_HOST_HEAP_MB 0
#endif

/* Appends s, or v in decimal, at *p (no printf: this runs before the heap exists). */
static char *put_s(char *p, const char *s) { while (*s) *p++ = *s++; return p; }
static char *put_u(char *p, u64 v)
{
    char t[24];
    int n = 0;
    do { t[n++] = (char)('0' + v % 10); v /= 10; } while (v);
    while (n) *p++ = t[--n];
    return p;
}

static u64 align_up(u64 v, u64 a) { return (v + a - 1) & ~(a - 1); }

static u64 heap_end_from(u64 base)
{
    u64 end = base;
    for (;;) {
        MemoryInfo mi;
        u32 pi;
        if (R_FAILED(svcQueryMemory(&mi, &pi, end)) || (mi.type & 0xFF) != MemType_Heap) break;
        end = mi.addr + mi.size;
    }
    return end;
}

/* Runs before main and before anything is logged: what happens is kept in g_nx_ih and logged by nx_heap_log_boot.
 * FF7NX_HOST_HEAP_MB is read from the real environment only (env.txt is not loaded yet, there is no heap to read it with). */
void __libnx_initheap(void)
{
    extern char *fake_heap_start, *fake_heap_end;
    u8 *addr = NULL;
    u64 size = 0;
    g_nx_ih.start_tick = armGetSystemTick();
    g_nx_ih.total_rc = svcGetInfo(&g_nx_ih.total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
    g_nx_ih.used_rc = svcGetInfo(&g_nx_ih.used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);
    const nx_heap_limits lim = nx_heap_limits_current();
    g_nx_ih.want_host = (u64)(NX_HOST_HEAP_MB ? (u32)NX_HOST_HEAP_MB : lim.default_host_mb) * NX_MB;
    if (envHasHeapOverride()) {
        g_nx_ih.override = 1;
        addr = envGetHeapOverrideAddr(), size = envGetHeapOverrideSize();
        g_nx_ih.override_addr = (u64)addr, g_nx_ih.override_size = size;
        g_nx_ih.plan = nx_heap_split(size, g_nx_ih.want_host, NX_HEAP_ALIGN, &lim);
        u64 base = 0;
        if (g_nx_ih.plan.host_bytes == 0) {
            char *p = g_nx_ih.problem_buf;
            p = put_s(p, "Not enough memory for ff7-recomp-nx: the loader's heap ("), p = put_u(p, size / NX_MB);
            p = put_s(p, " MB) is too small (it needs at least "), p = put_u(p, lim.min_host_mb);
            p = put_s(p, " MB for the game and "), p = put_u(p, lim.keep_mb);
            p = put_s(p, " MB for its guest memory). Start it with title takeover (hold R while starting a game).");
            *p = 0;
            g_nx_ih.problem = g_nx_ih.problem_buf;
        } else if (R_SUCCEEDED(svcGetInfo(&base, InfoType_HeapRegionAddress, CUR_PROCESS_HANDLE, 0))) {
            const u64 end = heap_end_from(base);
            const u64 new_size = align_up((u64)addr + g_nx_ih.plan.host_bytes - base, NX_HEAP_ALIGN), new_end = base + new_size;
            g_nx_ih.base = base;
            /* only when the handed heap lies inside the kernel heap and shrinking frees something */
            if ((u64)addr >= base && (u64)addr + size <= end && end > new_end) {
                void *at = NULL;
                g_nx_ih.was = end - base;
                g_nx_ih.shrink_rc = svcSetHeapSize(&at, new_size);
                if (R_SUCCEEDED(g_nx_ih.shrink_rc)) {
                    g_nx_ih.shrunk = 1, g_nx_ih.host = new_size;
                    size = new_end - (u64)addr;
                } else {
                    g_nx_ih.was = 0;
                    g_nx_ih.problem = "The kernel refused to take back the guest window's share of the heap (svcSetHeapSize).";
                }
            } else {
                g_nx_ih.problem = "The loader's heap does not lie where it was expected, so the guest window's share cannot be given back.";
            }
        } else {
            g_nx_ih.problem = "svcGetInfo(HeapRegionAddress) failed: the guest window's share of the heap cannot be given back.";
        }
    } else {
        void *at = NULL;
        Result rc = svcSetHeapSize(&at, NX_FALLBACK_HEAP);
        if (R_FAILED(rc)) diagAbortWithResult(MAKERESULT(Module_Libnx, LibnxError_HeapAllocFailed));
        addr = at, size = NX_FALLBACK_HEAP;
        g_nx_ih.base = (u64)at, g_nx_ih.host = NX_FALLBACK_HEAP;
        g_nx_ih.problem = "No heap came from the loader. Launch ff7-recomp-nx by holding R while starting a game (title takeover).";
    }
    fake_heap_start = (char *)addr, fake_heap_end = (char *)addr + size;
    g_nx_ih.own_lo = (u64)addr, g_nx_ih.own_hi = (u64)addr + size;
}


/* The handler's stack (libnx: the exception entry switches to __nx_exception_stack + __nx_exception_stack_size). libnx's
 * weak default is 1 KB, less than nx_logf's own frame (0x520 bytes) before vsnprintf and the flush below it: the
 * handler wrote below its stack, into __nx_exceptiondump, argv and service state. These strong definitions replace it
 * (tests/nx/test_exception_stack_guard.py checks the size and, in the built ELFs, that these win). */
#define NX_EXCEPTION_STACK_SIZE (16 * 1024)
u8 __nx_exception_stack[NX_EXCEPTION_STACK_SIZE] __attribute__((aligned(16)));
u64 __nx_exception_stack_size = sizeof(__nx_exception_stack);

/* Faults never reach this on Switch 2; on Switch 1 they do (Q-S1-2). It logs the fault (pc, lr, far, esr), then writes
 * ff7.log's and FFNx.log's buffered lines (the main thread syncs them every 5 s in play). That flush skips a
 * stream another thread is inside (no wait on a thread that may never let go). If the fault came from inside stdio on
 * this thread (its lock is recursive, so the try succeeds), the flush may fault again; the nx.log line is written by
 * then, and the process was ending anyway. */
extern void nx_freeze_stop(const char *why) __attribute__((weak));   /* nx_freeze.c, the game NRO only */
void __libnx_exception_handler(ThreadExceptionDump *ctx)
{
    if (nx_freeze_stop) nx_freeze_stop("a crash");   /* first: a thread the watcher had just paused may hold the log's lock */
    nx_log_play(0);   /* a flag: the line below is synced at once, with what play had left */
    nx_logf("nx: EXCEPTION desc 0x%x pc 0x%" PRIx64 " lr 0x%" PRIx64 " far 0x%" PRIx64 " esr 0x%x", ctx->error_desc,
            (uint64_t)ctx->pc.x, (uint64_t)ctx->lr.x, (uint64_t)ctx->far.x, ctx->esr);
    nx_log_flush_stdio_nowait();
}
