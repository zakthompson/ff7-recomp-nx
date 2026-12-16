/*
 * ff7_layout.h - where the guest heap arena and the VirtualAlloc region go (pure, header-only: ff7_boot.c and
 * tests/nx/test_ff7_layout.c include it).
 *
 * Their usual places are [FF7_ARENA_LO, FF7_ARENA_HI) and [FF7_VM_LO, FF7_VM_HI) (ff7_hle.h), kept whenever nothing
 * else holds a byte of [FF7_ARENA_LO, FF7_VM_HI), so save states keep their addresses. What else can hold guest
 * ranges: on Android (flat memory) whatever /proc/self/maps shows, e.g. ART's Java heap on a phone with a large one
 * (1-1.5 GB); in a heap-backed guest window (the Switch 1) the host blocks inside it (holes; guest_mem_pick.h).
 * Otherwise both go into the largest free gap in [FF7_LAYOUT_MIN, top): the arena (at most its usual size), then a
 * 32 MB VirtualAlloc region at its end. The game uses a few tens of MB of heap and 4 MB of VirtualAlloc (the CRT's
 * heap). FFNx's static block [ffnx_lo, +64 KB) counts as held: on Android it is mapped (and listed) already; in a
 * guest window it is guest memory no host map shows.
 */
#ifndef FF7_LAYOUT_H
#define FF7_LAYOUT_H
#include <stddef.h>
#include <stdint.h>
#include "ff7_hle.h"

#define FF7_LAYOUT_MIN 0x01000000u   /* above the exe image (mapped after this) */
#define FF7_LAYOUT_MAX 0x80000000u   /* guest pointers stay positive as 32-bit ints */
#define FF7_VM_MOVED   0x02000000u   /* 32 MB */
#define FF7_ARENA_NEED 0x06000000u   /* 96 MB at least */
#define FF7_FFNX_STATIC_SIZE 0x10000u   /* FFNx's static block (src/ffnx_port/ffnx_guest_static.cpp) */

typedef struct { uint32_t lo, hi; } ff7_range;   /* guest [lo, hi) */
typedef struct { uint32_t arena_lo, arena_hi, vm_lo, vm_hi; } ff7_layout;

/* Range i of occ[0..n) and then FFNx's block (i == n). */
static inline ff7_range ff7_layout_held_(const ff7_range *occ, size_t n, size_t i, uint32_t ffnx_lo)
{
    if (i < n) return occ[i];
    return (ff7_range){ ffnx_lo, ffnx_lo + FF7_FFNX_STATIC_SIZE };
}

/* The layout around the held ranges occ[0..n) (any order, may overlap) and FFNx's block at ffnx_lo, below top
 * (FF7_LAYOUT_MAX, or the end of a smaller guest window). Returns 0: the usual layout; 1: moved; -1: no free gap of
 * FF7_ARENA_NEED + FF7_VM_MOVED below top (*out holds the usual layout). Logs nothing: the caller does. */
static inline int ff7_layout_pick(const ff7_range *occ, size_t n, uint32_t top, uint32_t ffnx_lo, ff7_layout *out)
{
    out->arena_lo = FF7_ARENA_LO; out->arena_hi = FF7_ARENA_HI; out->vm_lo = FF7_VM_LO; out->vm_hi = FF7_VM_HI;
    int clash = 0;
    for (size_t i = 0; i <= n; i++) {
        ff7_range r = ff7_layout_held_(occ, n, i, ffnx_lo);
        if (r.lo < FF7_VM_HI && r.hi > FF7_ARENA_LO && r.lo < top) clash = 1;   /* arena and VM are adjacent */
    }
    if (!clash) return 0;
    /* the largest free gap in [FF7_LAYOUT_MIN, top); of equal ones the lowest. A gap starts at FF7_LAYOUT_MIN or at
     * a held range's end that no range holds, and ends at the next held range's start (or top). */
    uint32_t best_lo = 0, best_hi = 0;
    for (size_t s = 0; s <= n + 1; s++) {
        uint32_t at = s == 0 ? FF7_LAYOUT_MIN : ff7_layout_held_(occ, n, s - 1, ffnx_lo).hi;
        if (at < FF7_LAYOUT_MIN || at >= top) continue;
        uint32_t end = top;
        int held = 0;
        for (size_t j = 0; j <= n && !held; j++) {
            ff7_range r = ff7_layout_held_(occ, n, j, ffnx_lo);
            if (r.lo <= at && at < r.hi) held = 1;
            else if (r.lo > at && r.lo < end) end = r.lo;
        }
        if (held) continue;
        if (end - at > best_hi - best_lo || (end - at == best_hi - best_lo && at < best_lo)) { best_lo = at; best_hi = end; }
    }
    best_lo = (best_lo + 0xFFFFFu) & ~0xFFFFFu;   /* 1 MB aligned */
    best_hi &= ~0xFFFFFu;
    if (best_hi <= best_lo || best_hi - best_lo < FF7_ARENA_NEED + FF7_VM_MOVED) return -1;
    uint32_t arena = best_hi - best_lo - FF7_VM_MOVED;
    if (arena > FF7_ARENA_HI - FF7_ARENA_LO) arena = FF7_ARENA_HI - FF7_ARENA_LO;
    out->arena_lo = best_lo; out->arena_hi = best_lo + arena;
    out->vm_lo = out->arena_hi; out->vm_hi = out->arena_hi + FF7_VM_MOVED;
    return 1;
}
#endif
