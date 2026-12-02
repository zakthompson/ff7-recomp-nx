#include "nx_guest_window.h"
#include "guest_mem.h"
#include "nx_log.h"
#include "nx_pure.h"
#include <inttypes.h>
#include <stdlib.h>

#include <switch.h>

#define MAX_LOGGED_BLOCKS 40

static int g_installed;

static uint64_t window_base(void) { return (uint64_t)g_mem_base; }

static uint64_t tick_us(uint64_t since)
{
    return (armGetSystemTick() - since) * 1000000 / armGetSystemTickFreq();
}

static void log_used(const char *when)
{
    u64 used = 0, total = 0;
    const Result r1 = svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);
    const Result r2 = svcGetInfo(&total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
    nx_logf("nx: guest window %s: process memory used %" PRIu64 " MB of %" PRIu64 " MB (rc 0x%x, 0x%x)", when,
            used / NX_MB, total / NX_MB, (unsigned)r1, (unsigned)r2);
}

uint64_t nx_guest_window_log_blocks(const char *when)
{
    const uint64_t start = window_base(), end = start + guest_mem_window_size();
    if (!start || end == start) {
        nx_logf("nx: guest window blocks (%s): no window (guest_mem_init has not succeeded)", when);
        return 0;
    }
    uint64_t mapped = 0;
    unsigned n = 0;
    for (uint64_t addr = start; addr < end;) {
        MemoryInfo mi;
        u32 pi = 0;
        const Result rc = svcQueryMemory(&mi, &pi, addr);
        if (R_FAILED(rc)) {
            nx_logf("nx: guest window blocks (%s): svcQueryMemory(0x%" PRIx64 ") failed rc 0x%x", when, addr, (unsigned)rc);
            break;
        }
        const uint64_t bend = mi.addr + mi.size, a = addr, b = bend < end ? bend : end;
        const int is_mapped = (mi.type & 0xFF) != MemType_Unmapped;
        if (is_mapped) mapped += b - a;
        if (n < MAX_LOGGED_BLOCKS)
            nx_logf("nx: guest window blocks (%s): [0x%" PRIx64 ",0x%" PRIx64 ") %" PRIu64 " MB: type 0x%02x (state 0x%x) "
                    "attr 0x%x perm 0x%x%s", when, a, b, (b - a) / NX_MB, mi.type & 0xFF, mi.type, mi.attr, mi.perm,
                    is_mapped ? "" : " (unmapped)");
        n++;
        if (bend <= addr) break;
        addr = bend;
    }
    nx_logf("nx: guest window blocks (%s): %u block(s)%s, %" PRIu64 " MB mapped of the %" PRIu64 " MB window", when, n,
            n > MAX_LOGGED_BLOCKS ? " (the first 40 logged)" : "", mapped / NX_MB, guest_mem_window_size() / NX_MB);
    return mapped;
}

/* atexit (LIFO): after ff7_audio_out_close, before nx_heap's restore and nx_log_close. */
static void guest_window_release(void)
{
    const uint64_t base = window_base(), size = guest_mem_window_size();
    if (!base || !size) {
        nx_logf("[check] FAIL guest window release: no window to release (base 0x%" PRIx64 ", size 0x%" PRIx64 ")", base, size);
        return;
    }
    nx_logf("nx: atexit: guest window release begins (base 0x%" PRIx64 ", window %" PRIu64 " MB; the guard is never "
            "mapped)", base, size / NX_MB);
    log_used("before release");
    const uint64_t before = nx_guest_window_log_blocks("before release");
    const uint64_t t0 = armGetSystemTick();
    /* unmaps every mapped block of the window (failures to stderr: ff7.log), then removes the reservation */
    guest_mem_os_release((void *)base, size);
    nx_logf("nx: guest window release: guest_mem_os_release(0x%" PRIx64 ", %" PRIu64 " MB) returned after %" PRIu64
            " us (its failures, if any, are in ff7.log as [guest_mem/nx])", base, size / NX_MB, tick_us(t0));
    uint64_t left = nx_guest_window_log_blocks("after release");
    if (left) {
        /* logged, not silent: what guest_mem_os_release left mapped would make the heap restore fail */
        nx_logf("nx: guest window release: %" PRIu64 " MB still mapped: unmapping block by block", left / NX_MB);
        for (uint64_t addr = base; addr < base + size;) {
            MemoryInfo mi;
            u32 pi = 0;
            if (R_FAILED(svcQueryMemory(&mi, &pi, addr))) break;
            const uint64_t bend = mi.addr + mi.size, b = bend < base + size ? bend : base + size;
            if ((mi.type & 0xFF) != MemType_Unmapped) {
                /* in 2 MB pieces: one refused piece does not keep the rest of the block mapped */
                for (uint64_t p = addr; p < b;) {
                    const uint64_t q = (p + 0x200000) & ~(uint64_t)0x1FFFFF, e = q < b ? q : b;
                    const Result rc = svcUnmapPhysicalMemory((void *)p, e - p);
                    if (R_FAILED(rc))
                        nx_logf("nx: guest window release: svcUnmapPhysicalMemory(0x%" PRIx64 ", 0x%" PRIx64 ") rc 0x%x", p,
                                e - p, (unsigned)rc);
                    p = e;
                }
            }
            if (bend <= addr) break;
            addr = bend;
        }
        left = nx_guest_window_log_blocks("after the block-by-block unmap");
    }
    log_used("after release");
    nx_logf("[check] %s guest window released: %" PRIu64 " MB mapped before, %" PRIu64 " MB still mapped",
            left ? "FAIL" : "PASS", before / NX_MB, left / NX_MB);
}

void nx_guest_window_install_release(void)
{
    if (g_installed) return;
    g_installed = 1;
    if (atexit(guest_window_release) != 0)
        nx_logf("nx: atexit(guest window release) FAILED: the heap restore will find the window still mapped");
    else
        nx_logf("nx: guest window release registered with atexit (runs before the heap restore)");
}
