#include "nx_heap.h"
#include "nx_log.h"
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>

#include <switch.h>

#define HEAP_ALIGN ((u64)0x200000)   /* svcSetHeapSize takes multiples of 2 MB */
#define FALLBACK_HEAP (128 * NX_MB)  /* no loader heap (applet mode, or run without a loader): enough to say why */

static struct {
    u64 total, used;
    Result total_rc, used_rc;
    int override;
    u64 override_addr, override_size;
    u64 want_host;
    nx_heap_plan plan;
    u64 base;       /* kernel heap region base */
    u64 was;        /* the kernel heap's size as handed over (0: nothing to restore) */
    u64 host;       /* ... and after shrinking it */
    Result shrink_rc;
    int shrunk;
    int restored;
    const char *problem;
} g_ih;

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

/* Runs before main and before anything is logged: what happens is kept in g_ih and logged by nx_heap_log_boot.
 * FF7NX_HOST_HEAP_MB is read from the real environment only (env.txt is not loaded yet, there is no heap to read it with). */
void __libnx_initheap(void)
{
    extern char *fake_heap_start, *fake_heap_end;
    u8 *addr = NULL;
    u64 size = 0;
    g_ih.total_rc = svcGetInfo(&g_ih.total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
    g_ih.used_rc = svcGetInfo(&g_ih.used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);
    u64 want_mb = NX_HEAP_DEFAULT_HOST_MB;
    const char *e = getenv("FF7NX_HOST_HEAP_MB");
    if (e && strtoull(e, NULL, 10) > 0) want_mb = strtoull(e, NULL, 10);
    g_ih.want_host = want_mb * NX_MB;
    if (envHasHeapOverride()) {
        g_ih.override = 1;
        addr = envGetHeapOverrideAddr(), size = envGetHeapOverrideSize();
        g_ih.override_addr = (u64)addr, g_ih.override_size = size;
        g_ih.plan = nx_heap_split(size, g_ih.want_host, HEAP_ALIGN);
        u64 base = 0;
        if (g_ih.plan.host_bytes == 0) {
            g_ih.problem = "Not enough memory for ff7-recomp-nx: the heap the loader gave is too small for the 2 GB guest window. "
                           "Start it with title takeover (hold R while starting a game).";
        } else if (R_SUCCEEDED(svcGetInfo(&base, InfoType_HeapRegionAddress, CUR_PROCESS_HANDLE, 0))) {
            const u64 end = heap_end_from(base);
            const u64 new_size = align_up((u64)addr + g_ih.plan.host_bytes - base, HEAP_ALIGN), new_end = base + new_size;
            g_ih.base = base;
            /* only when the handed heap lies inside the kernel heap and shrinking frees something */
            if ((u64)addr >= base && (u64)addr + size <= end && end > new_end) {
                void *at = NULL;
                g_ih.was = end - base;
                g_ih.shrink_rc = svcSetHeapSize(&at, new_size);
                if (R_SUCCEEDED(g_ih.shrink_rc)) {
                    g_ih.shrunk = 1, g_ih.host = new_size;
                    size = new_end - (u64)addr;
                } else {
                    g_ih.was = 0;
                    g_ih.problem = "The kernel refused to take back the guest window's share of the heap (svcSetHeapSize).";
                }
            } else {
                g_ih.problem = "The loader's heap does not lie where it was expected, so the guest window's share cannot be given back.";
            }
        } else {
            g_ih.problem = "svcGetInfo(HeapRegionAddress) failed: the guest window's share of the heap cannot be given back.";
        }
    } else {
        void *at = NULL;
        Result rc = svcSetHeapSize(&at, FALLBACK_HEAP);
        if (R_FAILED(rc)) diagAbortWithResult(MAKERESULT(Module_Libnx, LibnxError_HeapAllocFailed));
        addr = at, size = FALLBACK_HEAP;
        g_ih.base = (u64)at, g_ih.host = FALLBACK_HEAP;
        g_ih.problem = "No heap came from the loader. Launch ff7-recomp-nx by holding R while starting a game (title takeover).";
    }
    fake_heap_start = (char *)addr, fake_heap_end = (char *)addr + size;
}

static void heap_restore(void)
{
    if (!g_ih.shrunk || g_ih.restored) return;
    g_ih.restored = 1;
    void *p = NULL;
    nx_logf("nx: heap restore: svcSetHeapSize(%" PRIu64 " MB)", g_ih.was / NX_MB);
    const Result rc = svcSetHeapSize(&p, g_ih.was);
    if (R_FAILED(rc)) {
        nx_logf("nx: heap restore FAILED (0x%x): the process ends instead of returning to the loader", (unsigned)rc);
        svcExitProcess();
    }
    nx_logf("nx: heap restored to %" PRIu64 " MB", g_ih.was / NX_MB);
}

void nx_heap_install_restore(void) { atexit(heap_restore); }

const char *nx_heap_problem(void) { return g_ih.problem; }

uint64_t nx_heap_override_size(void) { return g_ih.override ? g_ih.override_size : 0; }

static void info(const char *name, u32 id)
{
    u64 v = 0;
    const Result rc = svcGetInfo(&v, id, CUR_PROCESS_HANDLE, 0);
    if (R_SUCCEEDED(rc))
        nx_logf("nx: info %-28s = 0x%" PRIx64 " (%" PRIu64 " MB)", name, v, v / NX_MB);
    else
        nx_logf("nx: info %-28s failed 0x%x", name, (unsigned)rc);
}

void nx_heap_log_boot(void)
{
    nx_logf("nx: TotalMemorySize at start %" PRIu64 " MB (rc 0x%x), UsedMemorySize %" PRIu64 " MB (rc 0x%x)",
            g_ih.total / NX_MB, (unsigned)g_ih.total_rc, g_ih.used / NX_MB, (unsigned)g_ih.used_rc);
    if (g_ih.override)
        nx_logf("nx: the loader handed a heap: 0x%" PRIx64 ", %" PRIu64 " MB", g_ih.override_addr, g_ih.override_size / NX_MB);
    else
        nx_logf("nx: no heap from the loader: took %" PRIu64 " MB itself at 0x%" PRIx64, g_ih.host / NX_MB, g_ih.base);
    nx_logf("nx: heap plan: want host %" PRIu64 " MB -> host %" PRIu64 " MB, give back %" PRIu64 " MB", g_ih.want_host / NX_MB,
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
    info("ShadowStackRegionAddress", InfoType_ShadowStackRegionAddress);
    info("ShadowStackRegionSize", InfoType_ShadowStackRegionSize);
    info("AddressSpaceSize", InfoType_AddressSpaceSize);
    info("TotalMemorySize", InfoType_TotalMemorySize);
    info("UsedMemorySize", InfoType_UsedMemorySize);
    info("TotalNonSystemMemorySize", InfoType_TotalNonSystemMemorySize);
    info("UsedNonSystemMemorySize", InfoType_UsedNonSystemMemorySize);
    info("SystemResourceSizeTotal", InfoType_SystemResourceSizeTotal);
    info("SystemResourceSizeUsed", InfoType_SystemResourceSizeUsed);
    info("ProgramId", InfoType_ProgramId);
    info("IsApplication", InfoType_IsApplication);
    nx_heap_log_usage();
    nx_logf("nx: armGetSystemTickFreq = %" PRIu64 " Hz", (u64)armGetSystemTickFreq());
}

void nx_heap_log_usage(void)
{
    nx_logf("nx: heap total %" PRIu64 " MB, free %" PRIu64 " MB", (u64)heapGetTotalSize() / NX_MB, (u64)heapGetFreeSize() / NX_MB);
}
