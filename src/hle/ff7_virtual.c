/*
 * ff7_virtual.c - VirtualAlloc / VirtualFree / VirtualQuery with Windows' alignment rules.
 *
 * The MSVC CRT's small-block heap reserves regions with VirtualAlloc and indexes pages and
 * paragraphs by address arithmetic, so reservations must be 64 KB aligned and commits
 * page aligned, exactly as on Windows. win32hle's VirtualAlloc returns an ordinary heap
 * block (16 bytes past an alignment boundary), which corrupts that arithmetic.
 *
 * Reservations come from their own guest range, [FF7_VM_LO, FF7_VM_HI).
 * Flat memory: the range is mapped once at startup and always readable/writable (commit is
 * bookkeeping only).
 * Base memory (no RECOMP_FLAT_MEMORY): the range is part of the reserved guest window.
 * MEM_RESERVE only claims guest addresses; MEM_COMMIT commits exactly the pages asked for
 * (guest_mem_commit), as a console backs committed pages with physical memory. Nothing
 * decommits: pages stay committed after a decommit or a release.
 * A released range is zeroed (its committed pages) so a later reservation starts clean, as
 * Windows guarantees.
 */
#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#ifdef RECOMP_FLAT_MEMORY
#include <sys/mman.h>   /* flat maps the range itself; base commits it through guest_mem */
#endif
#include "win32hle.h"
#include "ff7_hle.h"

#if defined(__linux__) && !defined(MAP_FIXED_NOREPLACE)
#define MAP_FIXED_NOREPLACE 0x100000
#endif

#define MEM_COMMIT   0x1000u
#define MEM_RESERVE  0x2000u
#define MEM_DECOMMIT 0x4000u
#define MEM_RELEASE  0x8000u
#define GRAN  0x10000u                 /* allocation granularity */
#define PAGE  0x1000u

#define MAX_REGIONS 1024
static struct { uint32_t base, size; } g_reg[MAX_REGIONS];   /* sorted by base */
static int g_nreg;

static uint32_t g_vm_lo = FF7_VM_LO, g_vm_hi = FF7_VM_HI;

int ff7_virtual_init(uint32_t lo, uint32_t hi) {
#ifdef RECOMP_FLAT_MEMORY
    void *p = mmap(G2H_RAW(lo), hi - lo, PROT_READ | PROT_WRITE,
                   MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_FIXED_NOREPLACE, -1, 0);
    if (p == MAP_FAILED || p != G2H_RAW(lo)) {
        fprintf(stderr, "[virtual] cannot map [0x%08X,0x%08X)\n", lo, hi);
        return -1;
    }
#else
    if (hi <= lo || (uint64_t)hi > guest_mem_window_size()) {
        fprintf(stderr, "[virtual] [0x%08X,0x%08X) is not inside the guest window\n", lo, hi);
        return -1;
    }
    fprintf(stderr, "[virtual] VirtualAlloc range [0x%08X,0x%08X) in the guest window, reserve only, committed per MEM_COMMIT\n", lo, hi);
#endif
    g_vm_lo = lo;
    g_vm_hi = hi;
    return 0;
}

void ff7_virtual_range(uint32_t *lo, uint32_t *hi) { *lo = g_vm_lo; *hi = g_vm_hi; }

/* Zero guest [lo,hi) where it is backed. Flat: all of it. Base: only the committed pages (the
 * rest of a reservation is not mapped and must not be touched). */
static void zero_backed(uint32_t lo, uint32_t hi) {
#ifdef RECOMP_FLAT_MEMORY
    memset(G2H(lo), 0, hi - lo);
#else
    for (uint32_t p = lo & ~(PAGE - 1); p < hi; ) {
        if (!guest_mem_committed(p, p + PAGE)) { p += PAGE; continue; }
        uint32_t q = p + PAGE;
        while (q < hi && guest_mem_committed(q, q + PAGE)) q += PAGE;
        uint32_t a = p < lo ? lo : p, b = q > hi ? hi : q;
        memset(G2H(a), 0, b - a);
        p = q;
    }
#endif
}

static int region_of(uint32_t a) {
    for (int i = 0; i < g_nreg; i++)
        if (a >= g_reg[i].base && a - g_reg[i].base < g_reg[i].size) return i;
    return -1;
}

/* Reserve `size` bytes at `want` (0 = anywhere). Returns base or 0. */
static uint32_t reserve(uint32_t want, uint32_t size) {
    size = (size + GRAN - 1) & ~(GRAN - 1);
    uint32_t base = 0;
    if (want) {
        want &= ~(GRAN - 1);
        if (want < g_vm_lo || (uint64_t)want + size > g_vm_hi) return 0;
        for (int i = 0; i < g_nreg; i++)
            if (want < g_reg[i].base + g_reg[i].size && g_reg[i].base < want + size) return 0;
        base = want;
    } else {
        uint32_t cur = g_vm_lo;
        for (int i = 0; i <= g_nreg; i++) {
            uint32_t next = i < g_nreg ? g_reg[i].base : g_vm_hi;
            if (next - cur >= size) { base = cur; break; }
            if (i < g_nreg) cur = (g_reg[i].base + g_reg[i].size + GRAN - 1) & ~(GRAN - 1);
        }
        if (!base) return 0;
    }
    if (g_nreg == MAX_REGIONS) return 0;
    int i = 0;
    while (i < g_nreg && g_reg[i].base < base) i++;
    memmove(&g_reg[i + 1], &g_reg[i], sizeof g_reg[0] * (size_t)(g_nreg - i));
    g_reg[i].base = base;
    g_reg[i].size = size;
    g_nreg++;
    return base;
}

static void drop_region(int i) {
    memmove(&g_reg[i], &g_reg[i + 1], sizeof g_reg[0] * (size_t)(g_nreg - i - 1));
    g_nreg--;
}

/* Commit the pages [addr, addr+size) touches, no more. 1 on success. Flat: always backed. */
static int commit_pages(uint32_t addr, uint32_t size) {
#ifdef RECOMP_FLAT_MEMORY
    (void)addr; (void)size;
    return 1;
#else
    uint32_t lo = addr & ~(PAGE - 1);
    uint64_t hi = ((uint64_t)addr + size + PAGE - 1) & ~(uint64_t)(PAGE - 1);
    if (guest_mem_commit(lo, (uint32_t)hi) != 0) {
        fprintf(stderr, "[virtual] cannot commit [0x%08X,0x%08llX)\n", lo, (unsigned long long)hi);
        return 0;
    }
    return 1;
#endif
}

/* VirtualAlloc(addr, size, type, protect) */
static void k_VirtualAlloc(void) {
    uint32_t addr = A32(0), size = A32(1), type = A32(2);
    if (!size) RET(0, 4);
    if (type & MEM_RESERVE) {
        uint32_t b = reserve(addr, size);
        if (b && (type & MEM_COMMIT)) {                   /* MEM_RESERVE|MEM_COMMIT: reserve and commit it all */
            if (!commit_pages(b, size)) { drop_region(region_of(b)); RET(0, 4); }
        }
        RET(b, 4);
    }
    if (type & MEM_COMMIT) {
        if (!addr) {                                      /* commit without reserve: both */
            uint32_t b = reserve(0, size);
            if (!b) RET(0, 4);
            if (!commit_pages(b, size)) { drop_region(region_of(b)); RET(0, 4); }
            RET(b, 4);
        }
        int i = region_of(addr);
        if (i < 0 || (uint64_t)addr + size > (uint64_t)g_reg[i].base + g_reg[i].size) RET(0, 4);  /* outside / leaving the reservation */
        if (!commit_pages(addr, size)) RET(0, 4);
        RET(addr & ~(PAGE - 1), 4);
    }
    RET(0, 4);
}

/* VirtualFree(addr, size, type) */
static void k_VirtualFree(void) {
    uint32_t addr = A32(0), size = A32(1), type = A32(2);
    int i = region_of(addr);
    if (i < 0) RET(0, 3);
    if (type & MEM_RELEASE) {
        if (addr != g_reg[i].base || size) RET(0, 3);
        zero_backed(g_reg[i].base, g_reg[i].base + g_reg[i].size);
        drop_region(i);
        RET(1, 3);
    }
    if (type & MEM_DECOMMIT) {
        uint32_t lo = addr & ~(PAGE - 1);
        uint32_t hi = size ? (addr + size + PAGE - 1) & ~(PAGE - 1) : g_reg[i].base + g_reg[i].size;
        zero_backed(lo, hi);
        RET(1, 3);
    }
    RET(0, 3);
}

/* VirtualQuery(addr, MEMORY_BASIC_INFORMATION*, len): BaseAddress +0, AllocationBase +4,
 * AllocationProtect +8, RegionSize +0xC, State +0x10, Protect +0x14, Type +0x18. */
static void k_VirtualQuery(void) {
    uint32_t addr = A32(0), mbi = A32(1), len = A32(2);
    if (len < 28) RET(0, 3);
    uint32_t *m = G2HT(uint32_t, mbi);
    int i = region_of(addr);
    m[0] = addr & ~(PAGE - 1);
    if (i >= 0) {
        const uint32_t end = g_reg[i].base + g_reg[i].size;
        int committed = 1;
        uint32_t run = end;                               /* the run of pages in the same state as addr's */
#ifndef RECOMP_FLAT_MEMORY
        committed = guest_mem_committed(m[0], m[0] + PAGE);
        for (uint32_t p = m[0] + PAGE; p < end; p += PAGE)
            if (guest_mem_committed(p, p + PAGE) != committed) { run = p; break; }
#endif
        m[1] = g_reg[i].base; m[2] = 0x04; m[3] = run - m[0];
        m[4] = committed ? MEM_COMMIT : MEM_RESERVE; m[5] = committed ? 0x04 : 0x01;   /* PAGE_READWRITE / NOACCESS */
        m[6] = 0x20000;                                   /* MEM_PRIVATE */
    } else {
        m[1] = 0; m[2] = 0; m[3] = PAGE; m[4] = 0x10000; m[5] = 0x01; m[6] = 0; /* MEM_FREE, NOACCESS */
    }
    RET(28, 3);
}

const win32hle_shim ff7_virtual[] = {
    { "VirtualAlloc", k_VirtualAlloc },
    { "VirtualFree", k_VirtualFree },
    { "VirtualQuery", k_VirtualQuery },
    { NULL, NULL }
};

/* ---- save states: the region table (the regions' bytes are captured as guest memory) ---- */
int ff7_virtual_regions(uint32_t *pairs, int max) {
    for (int i = 0; i < g_nreg && i < max; i++) { pairs[2 * i] = g_reg[i].base; pairs[2 * i + 1] = g_reg[i].size; }
    return g_nreg;
}
void ff7_virtual_set_regions(const uint32_t *pairs, int n) {
    if (n > MAX_REGIONS) n = MAX_REGIONS;
    /* A state holds only the runs that were committed when it was taken, and its R_MEM records
     * (applied after this) overwrite just those. Zero what is committed now first, so a page the
     * game committed since is not left with stale bytes where Windows gives zeros. */
    for (int i = 0; i < g_nreg; i++) zero_backed(g_reg[i].base, g_reg[i].base + g_reg[i].size);
    for (int i = 0; i < n; i++) { g_reg[i].base = pairs[2 * i]; g_reg[i].size = pairs[2 * i + 1]; }
    g_nreg = n;
    /* Base memory: a reservation is not committed (only MEM_COMMIT pages are); the state's
     * guest memory records are committed before they are copied (ff7_savestate.c). */
}
