#include "nx_guest_window.h"
#include "guest_mem.h"
#include "nx_log.h"
#include "nx_pure.h"
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <switch.h>

#define MAX_LOGGED_BLOCKS 40
#define PIECE_32MB ((uint64_t)0x2000000)   /* one guest_mem_os_commit call's largest mapping (memspike's shape) */
#define PIECE_2MB  ((uint64_t)0x200000)

static int g_installed;
static int g_release;              /* nx_guest_window_release: 0 not run, 1 nothing left mapped, -1 memory still mapped */
static unsigned g_mapped_blocks;   /* mapped blocks the last nx_guest_window_log_blocks walk saw */

static uint64_t window_base(void) { return (uint64_t)g_mem_base; }

/* Bytes of host [a, b) inside none of the window's host holes (host blocks in a heap-backed window, e.g. the main
 * thread's stack: mapped, but never the window's memory). */
static uint64_t outside_holes(uint64_t a, uint64_t b)
{
    gm_hole h[GUEST_MEM_MAX_HOLES];
    size_t n = guest_mem_holes(h, GUEST_MEM_MAX_HOLES);
    if (n > GUEST_MEM_MAX_HOLES) n = GUEST_MEM_MAX_HOLES;
    uint64_t in = 0;
    for (size_t i = 0; i < n; i++) {
        const uint64_t lo = window_base() + h[i].lo, hi = window_base() + h[i].hi;
        const uint64_t x = a > lo ? a : lo, y = b < hi ? b : hi;
        if (y > x) in += y - x;
    }
    return b - a - in;
}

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
    unsigned n = 0, nmapped = 0;
    for (uint64_t addr = start; addr < end;) {
        MemoryInfo mi;
        u32 pi = 0;
        const Result rc = svcQueryMemory(&mi, &pi, addr);
        if (R_FAILED(rc)) {
            nx_logf("nx: guest window blocks (%s): svcQueryMemory(0x%" PRIx64 ") failed rc 0x%x", when, addr, (unsigned)rc);
            break;
        }
        const uint64_t bend = mi.addr + mi.size, a = addr, b = bend < end ? bend : end;
        const uint64_t own = outside_holes(a, b);   /* a host hole's block is not the window's: never counted */
        const int is_mapped = (mi.type & 0xFF) != MemType_Unmapped && own;
        if (is_mapped) mapped += own, nmapped++;
        if (n < MAX_LOGGED_BLOCKS)
            nx_logf("nx: guest window blocks (%s): [0x%" PRIx64 ",0x%" PRIx64 ") %" PRIu64 " MB: type 0x%02x (state 0x%x) "
                    "attr 0x%x perm 0x%x%s", when, a, b, (b - a) / NX_MB, mi.type & 0xFF, mi.type, mi.attr, mi.perm,
                    (mi.type & 0xFF) == MemType_Unmapped ? " (unmapped)" : own < b - a ? " (host hole)" : "");
        n++;
        if (bend <= addr) break;
        addr = bend;
    }
    nx_logf("nx: guest window blocks (%s): %u block(s)%s, %" PRIu64 " MB mapped of the %" PRIu64 " MB window (backend %s, "
            "%zu host hole(s))", when, n, n > MAX_LOGGED_BLOCKS ? " (the first 40 logged)" : "", mapped / NX_MB,
            guest_mem_window_size() / NX_MB, guest_mem_os_backend(), guest_mem_holes(NULL, 0));
    g_mapped_blocks = nmapped;
    return mapped;
}

char *nx_window_region_summary(char *buf, unsigned long n)
{
    if (!buf || !n) return buf;
    u64 sys_total = 0, sys_used = 0, base = 0, size = 0, extra = 0, used = 0, total = 0;
    const Result r1 = svcGetInfo(&sys_total, InfoType_SystemResourceSizeTotal, CUR_PROCESS_HANDLE, 0);
    const Result r2 = svcGetInfo(&sys_used, InfoType_SystemResourceSizeUsed, CUR_PROCESS_HANDLE, 0);
    const int heap = R_SUCCEEDED(r1) && !sys_total;   /* guest_mem_horizon.c's choice: the heap backend's window is in the stack region */
    const Result r3 = svcGetInfo(&base, heap ? InfoType_StackRegionAddress : InfoType_AliasRegionAddress, CUR_PROCESS_HANDLE, 0);
    const Result r4 = svcGetInfo(&size, heap ? InfoType_StackRegionSize : InfoType_AliasRegionSize, CUR_PROCESS_HANDLE, 0);
    if (heap || R_FAILED(svcGetInfo(&extra, InfoType_AliasRegionExtraSize, CUR_PROCESS_HANDLE, 0)) || extra > size) extra = 0;
    svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);
    svcGetInfo(&total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
    const uint64_t end = base + size - extra;
    uint64_t largest = 0, largest_at = 0, mapped = 0;
    unsigned blocks = 0, free_blocks = 0;
    Result walk_rc = 0;
    if (R_SUCCEEDED(r3) && R_SUCCEEDED(r4))
        for (uint64_t addr = base; addr < end;) {
            MemoryInfo mi;
            u32 pi = 0;
            walk_rc = svcQueryMemory(&mi, &pi, addr);
            if (R_FAILED(walk_rc)) break;
            const uint64_t bend = mi.addr + mi.size, a = mi.addr > addr ? mi.addr : addr, b = bend < end ? bend : end;
            blocks++;
            if ((mi.type & 0xFF) == MemType_Unmapped) {
                free_blocks++;
                if (b - a > largest) largest = b - a, largest_at = a;
            } else {
                mapped += b - a;
            }
            if (bend <= addr) break;
            addr = bend;
        }
    snprintf(buf, n, "SystemResourceSize %" PRIu64 " MB, %" PRIu64 " KB used (rc 0x%x, 0x%x); process memory %" PRIu64 " of %" PRIu64 " MB; %s region "
             "[0x%" PRIx64 ",0x%" PRIx64 ") %" PRIu64 " MB (rc 0x%x, 0x%x): %u block(s), %u free, the largest free "
             "%" PRIu64 " MB at 0x%" PRIx64 ", %" PRIu64 " MB mapped%s",
             sys_total / NX_MB, sys_used / 1024, (unsigned)r1, (unsigned)r2, used / NX_MB, total / NX_MB,
             heap ? "stack" : "alias", base, end, (end - base) / NX_MB,
             (unsigned)r3, (unsigned)r4, blocks, free_blocks, largest / NX_MB, largest_at, mapped / NX_MB,
             R_FAILED(walk_rc) ? " (the walk stopped: svcQueryMemory failed)" : "");
    return buf;
}

/* The game NRO's exit (src/nx/nx_exit.c): before anything is given back at exit, the threads are counted, and with one
 * still running the process ends there instead (final review M-a). A weak reference: the other NROs have none. */
extern void nx_exit_before_release(void) __attribute__((weak));

static void guest_window_release(void);

int nx_guest_window_release(void)
{
    if (!g_release) guest_window_release();
    return g_release > 0 ? 0 : -1;
}

/* atexit (LIFO): after ff7_audio_out_close, before nx_heap's restore and nx_log_close. */
static void release_at_exit(void)
{
    if (nx_exit_before_release) nx_exit_before_release();
    (void)nx_guest_window_release();   /* a window left mapped fails the heap restore next, which ends the process */
}

static void guest_window_release(void)
{
    const uint64_t base = window_base(), size = guest_mem_window_size();
    if (!base || !size) {
        g_release = 1;
        nx_logf("nx: guest window release: there is no window (guest_mem_init never succeeded): nothing to release");
        return;
    }
    const int heap = strcmp(guest_mem_os_backend(), "heap") == 0;
    nx_logf("nx: atexit: guest window release begins (backend %s, base 0x%" PRIx64 ", window %" PRIu64 " MB; %s)",
            guest_mem_os_backend(), base, size / NX_MB, heap ? "no guard" : "the guard is never mapped");
    log_used("before release");
    const uint64_t before = nx_guest_window_log_blocks("before release");
    const uint64_t t0 = armGetSystemTick();
    /* unmaps every mapped block of the window (failures to stderr: ff7.log), then removes the reservation */
    guest_mem_os_release((void *)base, size);
    nx_logf("nx: guest window release: guest_mem_os_release(0x%" PRIx64 ", %" PRIu64 " MB) returned after %" PRIu64
            " us (its failures, if any, are in ff7.log as [guest_mem/nx])", base, size / NX_MB, tick_us(t0));
    const unsigned blocks_before = g_mapped_blocks;
    uint64_t left = nx_guest_window_log_blocks("after release");
    if (!left) {
        if (heap)
            nx_logf("nx: guest window release: unmap shape that worked: whole range (guest_mem_os_release, svcUnmapMemory "
                    "per mapped 2 MB granule, then the heap shrunk back, ff7.log says: %u block(s) for %" PRIu64 " MB)",
                    blocks_before, before / NX_MB);
        else
            nx_logf("nx: guest window release: unmap shape that worked: whole range (guest_mem_os_release, one "
                    "svcUnmapPhysicalMemory per mapped block: %u block(s) for %" PRIu64 " MB, each spanning one or more "
                    "32 MB map calls)", blocks_before, before / NX_MB);
    } else if (heap) {
        /* svcUnmapMemory needs each granule's heap address, which only the backend keeps: it has tried them all
         * (its refusals are in ff7.log as [guest_mem/nx]); the physical-memory pieces below are the alias backend's */
        nx_logf("nx: guest window release: the heap backend left %" PRIu64 " MB mapped (%u block(s)); no other unmap "
                "shape applies to it", left / NX_MB, blocks_before);
    } else {
        /* logged, not silent: what guest_mem_os_release left mapped would make the heap restore fail. First the shape
         * the memory spike proved, exactly one map call's range (32 MB at base + k * 32 MB), then 2 MB pieces for any
         * remainder. */
        nx_logf("nx: guest window release: unmap shape whole range (guest_mem_os_release, %u block(s)) left %" PRIu64
                " MB mapped: trying 32 MB pieces at base + k * 32 MB", blocks_before, left / NX_MB);
        unsigned ok32 = 0, bad32 = 0, ok2 = 0, bad2 = 0;
        for (uint64_t p = base; p + PIECE_32MB <= base + size; p += PIECE_32MB) {
            MemoryInfo mi;
            u32 pi = 0;
            /* only a piece wholly inside one mapped block */
            if (R_FAILED(svcQueryMemory(&mi, &pi, p)) || (mi.type & 0xFF) == MemType_Unmapped ||
                mi.addr + mi.size < p + PIECE_32MB)
                continue;
            const Result rc = svcUnmapPhysicalMemory((void *)p, PIECE_32MB);
            if (R_SUCCEEDED(rc)) {
                ok32++;
            } else {
                bad32++;
                nx_logf("nx: guest window release: 32 MB piece svcUnmapPhysicalMemory(0x%" PRIx64 ", 32 MB) rc 0x%x", p,
                        (unsigned)rc);
            }
        }
        nx_logf("nx: guest window release: 32 MB pieces: %u unmapped, %u refused", ok32, bad32);
        left = nx_guest_window_log_blocks("after the 32 MB pieces");
        if (left) {
            nx_logf("nx: guest window release: %" PRIu64 " MB still mapped: trying 2 MB pieces", left / NX_MB);
            for (uint64_t addr = base; addr < base + size;) {
                MemoryInfo mi;
                u32 pi = 0;
                if (R_FAILED(svcQueryMemory(&mi, &pi, addr))) break;
                const uint64_t bend = mi.addr + mi.size, b = bend < base + size ? bend : base + size;
                if ((mi.type & 0xFF) != MemType_Unmapped) {
                    /* one refused piece does not keep the rest of the block mapped */
                    for (uint64_t p = addr; p < b;) {
                        const uint64_t q = (p + PIECE_2MB) & ~(PIECE_2MB - 1), e = q < b ? q : b;
                        const Result rc = svcUnmapPhysicalMemory((void *)p, e - p);
                        if (R_SUCCEEDED(rc)) {
                            ok2++;
                        } else {
                            bad2++;
                            if (bad2 <= 16)
                                nx_logf("nx: guest window release: 2 MB piece svcUnmapPhysicalMemory(0x%" PRIx64 ", 0x%" PRIx64
                                        ") rc 0x%x", p, e - p, (unsigned)rc);
                        }
                        p = e;
                    }
                }
                if (bend <= addr) break;
                addr = bend;
            }
            nx_logf("nx: guest window release: 2 MB pieces: %u unmapped, %u refused (the first 16 refusals logged)", ok2,
                    bad2);
            left = nx_guest_window_log_blocks("after the 2 MB pieces");
        }
        nx_logf("nx: guest window release: unmap shape that worked: %s (whole range: no; 32 MB pieces %u ok / %u "
                "refused; 2 MB pieces %u ok / %u refused)",
                left ? "none (memory is still mapped)" : !ok2 && ok32 ? "32 MB pieces (one map call each)"
                : !ok32 && ok2 ? "2 MB pieces" : "32 MB pieces, then 2 MB pieces for the rest",
                ok32, bad32, ok2, bad2);
    }
    log_used("after release");
    g_release = left ? -1 : 1;
    nx_logf("[check] %s guest window released: %" PRIu64 " MB mapped before, %" PRIu64 " MB still mapped",
            left ? "FAIL" : "PASS", before / NX_MB, left / NX_MB);
}

int nx_guest_window_present(void) { return window_base() != 0 && guest_mem_window_size() != 0; }

void nx_guest_window_install_release(void)
{
    if (g_installed) return;
    g_installed = 1;
    if (atexit(release_at_exit) != 0)
        nx_logf("nx: atexit(guest window release) FAILED: the heap restore will find the window still mapped");
    else
        nx_logf("nx: guest window release registered with atexit (runs before the heap restore)");
}
