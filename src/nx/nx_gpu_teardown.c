#include "nx_gpu_teardown.h"
#include "nx_log.h"
#include "nx_pure.h"
#include <switch.h>

#ifndef __SWITCH2__
#define WALK_LINES_MAX 24   /* odd blocks logged one per line; the rest only counted */
#define NV_EXIT_MAX 16      /* nvExit calls at most: a refcount above this is a leak of another kind (logged) */

/* The heap region's mapped blocks that are not plain heap, one line each (capped), then a summary. */
static void walk_heap(const char *who, const char *when)
{
    uint64_t base = 0, size = 0;
    const Result r1 = svcGetInfo(&base, InfoType_HeapRegionAddress, CUR_PROCESS_HANDLE, 0);
    const Result r2 = svcGetInfo(&size, InfoType_HeapRegionSize, CUR_PROCESS_HANDLE, 0);
    if (R_FAILED(r1) || R_FAILED(r2) || size == 0) {
        nx_logf("nx: gpu teardown (%s): heap walk %s: svcGetInfo(heap region) rc 0x%x/0x%x size 0x%llx: not walked", who,
                when, (unsigned)r1, (unsigned)r2, (unsigned long long)size);
        return;
    }
    const uint64_t end = base + size;
    uint64_t a = base, plain = 0, odd_bytes = 0;
    unsigned blocks = 0, odd = 0;
    while (a < end) {
        MemoryInfo mi;
        u32 pi = 0;
        const Result rc = svcQueryMemory(&mi, &pi, a);
        if (R_FAILED(rc) || mi.size == 0) {
            nx_logf("nx: gpu teardown (%s): heap walk %s: svcQueryMemory(0x%llx) rc 0x%x: stopped", who, when,
                    (unsigned long long)a, (unsigned)rc);
            break;
        }
        const uint64_t lo = mi.addr < a ? a : mi.addr, bend = mi.addr + mi.size, hi = bend < end ? bend : end;
        blocks++;
        if (nx_mem_block_odd(mi.type & 0xff, mi.attr, mi.perm)) {
            odd++;
            odd_bytes += hi - lo;
            if (odd <= WALK_LINES_MAX) {
                char at[96];
                nx_logf("nx: gpu teardown (%s): heap walk %s: [0x%llx, +0x%llx) type 0x%x attr %s perm %u ipc %u "
                        "device %u%s",
                        who, when, (unsigned long long)mi.addr, (unsigned long long)mi.size, (unsigned)(mi.type & 0xff),
                        nx_mem_attr_text(mi.attr, at, sizeof at), (unsigned)mi.perm, (unsigned)mi.ipc_refcount,
                        (unsigned)mi.device_refcount, odd == WALK_LINES_MAX ? " (the last one logged)" : "");
            }
        } else if ((mi.type & 0xff) != 0) {
            plain += hi - lo;
        }
        if (bend <= a) break;
        a = bend;
    }
    nx_logf("nx: gpu teardown (%s): heap walk %s: region [0x%llx, +0x%llx), %u block(s): plain heap %llu KB, %u other "
            "mapped block(s) %llu KB",
            who, when, (unsigned long long)base, (unsigned long long)size, blocks, (unsigned long long)(plain >> 10),
            odd, (unsigned long long)(odd_bytes >> 10));
}
#endif

int nx_gpu_teardown(const char *who)
{
#ifdef __SWITCH2__
    nx_logf("nx: gpu teardown (%s): Switch 2: nothing checked (OunceVK's teardown is its own)", who);
    return 0;
#else
    const int nv_open = serviceIsActive(nvGetServiceSession());
    nx_logf("nx: gpu teardown (%s): after the renderer's shutdown: nv service %s; libnx's default window: vi "
            "application display %s, binder relay %s (libnx's exit closes those)",
            who, nv_open ? "STILL OPEN (left by the GPU driver: switch-mesa, or deko3d)" : "closed",
            serviceIsActive(viGetSession_IApplicationDisplayService()) ? "open" : "closed",
            serviceIsActive(viGetSession_IHOSBinderDriverRelay()) ? "open" : "closed");
    walk_heap(who, "before");
    if (!nv_open) return 0;
    nx_logf("nx: gpu teardown (%s): closing the nv service: nvExit until its refcount is 0 (at most %d calls; the "
            "last waits for the transfer memory to come back)", who, NV_EXIT_MAX);
    int calls = 0;
    while (serviceIsActive(nvGetServiceSession()) && calls < NV_EXIT_MAX) {
        nvExit();
        calls++;
    }
    const int still = serviceIsActive(nvGetServiceSession());
    nx_logf("nx: gpu teardown (%s): nvExit x%d: the nv service is %s", who, calls,
            still ? "STILL OPEN (its refcount is above the cap)" : "closed (its transfer memory released)");
    walk_heap(who, "after");
    return still ? -1 : 0;
#endif
}
