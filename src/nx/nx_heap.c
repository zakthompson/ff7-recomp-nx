#include "nx_heap.h"
#include "nx_heap_priv.h"
#include "nx_log.h"
#include <inttypes.h>
#include <malloc.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <switch.h>


nx_ih g_nx_ih;
#define g_ih g_nx_ih

/* The game NRO's exit (src/nx/nx_exit.c): before anything is given back at exit, the threads are counted, and with one
 * still running the process ends here instead (final review M-a). A weak reference: the other NROs have none. */
extern void nx_exit_before_release(void) __attribute__((weak));

/* nx_guest_window.c: the release result (0 released, nonzero failed), cached after the first run; a weak reference,
 * the NROs without a window have none (M2-R40). */
extern int nx_guest_window_release(void) __attribute__((weak));

int nx_heap_needs_restore(void) { return g_ih.shrunk && g_ih.restored != 1; }

int nx_heap_restore(void)
{
    if (!g_ih.shrunk) return 0;
    if (g_ih.restored) return g_ih.restored > 0 ? 0 : -1;
    void *p = NULL;
    nx_logf("nx: heap restore: svcSetHeapSize(%" PRIu64 " MB)", g_ih.was / NX_MB);
    const Result rc = svcSetHeapSize(&p, g_ih.was);
    if (R_FAILED(rc)) {
        g_ih.restored = -1;
        nx_logf("nx: heap restore FAILED (0x%x)", (unsigned)rc);
        return -1;
    }
    g_ih.restored = 1;
    nx_logf("nx: heap restored to %" PRIu64 " MB", g_ih.was / NX_MB);
    return 0;
}

/* atexit: after the guest window's release (registered after this one), before nx_log_close */
static void heap_restore_at_exit(void)
{
    if (nx_exit_before_release) nx_exit_before_release();
    /* the same rule as nx_exit_finish: a window left mapped means the restore is not tried (M2-R40) */
    if (!nx_heap_restore_allowed(nx_guest_window_release ? nx_guest_window_release() : 0)) {
        nx_logf("nx: the guest window release failed: the heap is not restored; ending the process");
        nx_log_close();
        svcExitProcess();
    }
    if (nx_heap_restore() != 0) {
        nx_logf("nx: the loader's heap could not be restored: the process ends instead of returning to the loader");
        nx_log_close();
        svcExitProcess();
    }
}

void nx_heap_install_restore(void) { atexit(heap_restore_at_exit); }

const char *nx_heap_problem(void) { return g_ih.problem; }

void nx_heap_own(uint64_t *lo, uint64_t *hi) { *lo = g_ih.own_lo, *hi = g_ih.own_hi; }

uint64_t nx_heap_override_size(void) { return envHasHeapOverride() ? envGetHeapOverrideSize() : 0; }

static void info(const char *name, u32 id)
{
    u64 v = 0;
    const Result rc = svcGetInfo(&v, id, CUR_PROCESS_HANDLE, 0);
    if (R_SUCCEEDED(rc))
        nx_logf("nx: info %-28s = 0x%" PRIx64 " (%" PRIu64 " MB)", name, v, v / NX_MB);
    else
        nx_logf("nx: info %-28s failed 0x%x", name, (unsigned)rc);
}

#ifndef __SWITCH2__
static void bins_check(void);
#endif

void nx_heap_log_boot(void)
{
    const nx_heap_limits lim = nx_heap_limits_current();
#ifdef __SWITCH2__
    nx_logf("nx: heap limits (switch2): host %u MB, guest keep %u MB, min host %u MB", lim.default_host_mb, lim.keep_mb, lim.min_host_mb);
#else
    nx_logf("nx: heap limits (switch1): host %u MB, guest keep %u MB, min host %u MB", lim.default_host_mb, lim.keep_mb, lim.min_host_mb);
#endif
    nx_logf("nx: TotalMemorySize at start %" PRIu64 " MB (rc 0x%x), UsedMemorySize %" PRIu64 " MB (rc 0x%x)",
            g_ih.total / NX_MB, (unsigned)g_ih.total_rc, g_ih.used / NX_MB, (unsigned)g_ih.used_rc);
    if (g_ih.override)
        nx_logf("nx: the loader handed a heap: 0x%" PRIx64 ", %" PRIu64 " MB", g_ih.override_addr, g_ih.override_size / NX_MB);
    else
        nx_logf("nx: no heap from the loader: took %" PRIu64 " MB itself at 0x%" PRIx64, g_ih.host / NX_MB, g_ih.base);
    nx_logf("nx: heap plan: want host %" PRIu64 " MB%s -> host %" PRIu64 " MB, give back %" PRIu64 " MB", g_ih.want_host / NX_MB,
            g_ih.want_host / NX_MB == lim.default_host_mb ? "" : " (FF7NX_HOST_HEAP_MB build override; console default differs)",
            g_ih.plan.host_bytes / NX_MB, g_ih.plan.give_back_bytes / NX_MB);
    if (g_ih.shrunk)
        nx_logf("nx: kernel heap at 0x%" PRIx64 " made %" PRIu64 " MB (was %" PRIu64 " MB): %" PRIu64 " MB given back",
                g_ih.base, g_ih.host / NX_MB, g_ih.was / NX_MB, (g_ih.was - g_ih.host) / NX_MB);
    else if (g_ih.override)
        nx_logf("nx: the kernel heap was not made smaller (rc 0x%x, heap region 0x%" PRIx64 ")", (unsigned)g_ih.shrink_rc, g_ih.base);
    if (g_ih.problem) nx_logf("nx: heap problem: %s", g_ih.problem);

    info("AslrRegionAddress", InfoType_AslrRegionAddress);
    info("AslrRegionSize", InfoType_AslrRegionSize);
    info("AliasRegionAddress", InfoType_AliasRegionAddress);
    info("AliasRegionSize", InfoType_AliasRegionSize);
    info("AliasRegionExtraSize", InfoType_AliasRegionExtraSize);
    info("HeapRegionAddress", InfoType_HeapRegionAddress);
    info("HeapRegionSize", InfoType_HeapRegionSize);
    info("StackRegionAddress", InfoType_StackRegionAddress);
    info("StackRegionSize", InfoType_StackRegionSize);
#ifdef __SWITCH2__   /* libounce's info types (23.0.0+); libnx does not name them */
    info("ShadowStackRegionAddress", InfoType_ShadowStackRegionAddress);
    info("ShadowStackRegionSize", InfoType_ShadowStackRegionSize);
    info("AddressSpaceSize", InfoType_AddressSpaceSize);
#endif
    info("TotalMemorySize", InfoType_TotalMemorySize);
    info("UsedMemorySize", InfoType_UsedMemorySize);
    info("TotalNonSystemMemorySize", InfoType_TotalNonSystemMemorySize);
    info("UsedNonSystemMemorySize", InfoType_UsedNonSystemMemorySize);
    info("SystemResourceSizeTotal", InfoType_SystemResourceSizeTotal);
    info("SystemResourceSizeUsed", InfoType_SystemResourceSizeUsed);
    info("ProgramId", InfoType_ProgramId);
    info("IsApplication", InfoType_IsApplication);
#ifndef __SWITCH2__
    bins_check();
#endif
    nx_heap_log_usage();
    nx_logf("nx: armGetSystemTickFreq = %" PRIu64 " Hz", (u64)armGetSystemTickFreq());
}

void nx_heap_stats(uint64_t *total, uint64_t *free_)
{
#ifdef __SWITCH2__
    *total = heapGetTotalSize(), *free_ = heapGetFreeSize();
#else
    /* Switch 1: libnx has no heapGetTotalSize/heapGetFreeSize. The total is the fake heap newlib's malloc grows in
     * (fake_heap_start/end, set by __libnx_initheap), the in-use part is newlib's mallinfo().uordblks. */
    extern char *fake_heap_start, *fake_heap_end;
    const uint64_t t = (uint64_t)(fake_heap_end - fake_heap_start);
    const uint64_t used = (uint64_t)mallinfo().uordblks;
    *total = t, *free_ = t > used ? t - used : 0;
#endif
}

#ifndef __SWITCH2__
/* newlib's bins of free chunks and malloc's lock (its own names; nx_pure.h, nx_newlib_free) */
extern void *__malloc_av_[];
extern void __malloc_lock(struct _reent *);
extern void __malloc_unlock(struct _reent *);
/* At most this many chunks a look: one costs a read from memory and often one more for its address, 0.3 us at 1020 MHz by
 * estimate (0.18 measured on a Mac), and the game thread may look twice in a frame. */
#define HEAP_LOOK_MOST 400
extern int g_ff7_perf_on __attribute__((weak));   /* FF7_PERF (src/host/ff7_perf.c): the game NRO only */
static int g_bins_known;   /* nx_heap_log_boot: newlib's bins are laid out as nx_newlib_free reads them */

static void malloc_lock(void) { __malloc_lock(_REENT); }
static void malloc_unlock(void) { __malloc_unlock(_REENT); }
static char *heap_end(void) { return (char *)sbrk(0); }   /* nx_newlib_look alone calls it: under malloc's lock */

static void bins_check(void)
{
    unsigned n = 0;
    __malloc_lock(_REENT);
    const uint64_t all = nx_newlib_free(__malloc_av_, UINT64_MAX, ~0u, &n);
    __malloc_unlock(_REENT);
    const struct mallinfo mi = mallinfo();   /* before any thread of ours: nothing is taken in between */
    g_bins_known = all == (uint64_t)mi.fordblks;
    if (!g_bins_known)
        nx_logf("nx: heap: newlib's free chunks add up to %" PRIu64 " bytes, mallinfo says %" PRIu64 ": the free memory is asked of "
                "mallinfo, which looks at all of them", all, (uint64_t)mi.fordblks);
}
#endif

uint64_t nx_heap_free_at_least(uint64_t enough)
{
    uint64_t total, free_;
#ifndef __SWITCH2__
    extern char *fake_heap_end;
    const nx_newlib heap = { malloc_lock, malloc_unlock, heap_end, fake_heap_end, g_bins_known ? __malloc_av_ : NULL };
    free_ = nx_newlib_look(&heap, enough, HEAP_LOOK_MOST);
    if (free_ >= enough || g_bins_known) return free_;
#else
    (void)enough;
#endif
    nx_heap_stats(&total, &free_);
    return free_;
}

void nx_heap_log_usage(void)
{
    uint64_t total, free_;
#ifdef __SWITCH2__
    nx_heap_stats(&total, &free_);
    nx_logf("nx: heap total %" PRIu64 " MB, free %" PRIu64 " MB", total / NX_MB, free_ / NX_MB);
#else
    if (nx_log_in_play() && g_bins_known && !(&g_ff7_perf_on && __atomic_load_n(&g_ff7_perf_on, __ATOMIC_ACQUIRE))) {
        /* in play the short look: mallinfo() keeps every other thread's malloc waiting for milliseconds */
        extern char *fake_heap_start, *fake_heap_end;
        nx_logf("nx: heap total %" PRIu64 " MB, free at least %" PRIu64 " MB", (uint64_t)(fake_heap_end - fake_heap_start) / NX_MB,
                nx_heap_free_at_least(UINT64_MAX) / NX_MB);
        return;
    }
    const u64 t0 = armGetSystemTick();
    nx_heap_stats(&total, &free_);
    const u64 us = armTicksToNs(armGetSystemTick() - t0) / 1000;   /* other threads' mallocs wait that long */
    extern struct mallinfo __malloc_current_mallinfo;              /* newlib's, as nx_heap_stats' mallinfo() has just filled it */
    const uint64_t chunks = __malloc_current_mallinfo.ordblks, look = nx_heap_free_at_least(UINT64_MAX);
    nx_logf("nx: heap total %" PRIu64 " MB, free %" PRIu64 " MB (newlib mallinfo: %" PRIu64 " free chunks in %" PRIu64 " us; the look at "
            "%u of them: at least %" PRIu64 " MB)", total / NX_MB, free_ / NX_MB, chunks, us, HEAP_LOOK_MOST, look / NX_MB);
#endif
}
