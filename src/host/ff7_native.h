/* ff7_native.h - what the native replacements of lifted functions share (ff7_world_native.c, ff7_field_native.c): the hash of
 * the guest code they were written for, and the Mac's check mode, which runs a call lifted and native from one state. */
#ifndef FF7_NATIVE_H
#define FF7_NATIVE_H
#include <stdint.h>
#include <string.h>
#include "recomp_types.h"

/* The guest's code in [lo, hi) as it is now. operand: up to three 4-byte operands left out, a 0 ends them (NULL: none). */
static inline uint64_t ff7_native_hash(uint32_t lo, uint32_t hi, const uint32_t operand[3])
{
    uint64_t h = 0x9E3779B97F4A7C15ull ^ lo;
    for (uint32_t va = lo; va < hi; va += 8) {
        uint64_t w = 0;
        if (hi - va >= 8) memcpy(&w, G2H(va), 8);   /* one load, no call: it runs over some 6 KB every frame */
        else memcpy(&w, G2H(va), hi - va);
        for (int i = 0; operand && i < 3 && operand[i]; i++)
            if (va < operand[i] + 4u && operand[i] < va + 8u) {   /* its bytes in this word: 0 */
                const int s = ((int)(operand[i] - va)) * 8;
                w &= ~(s < 0 ? 0xFFFFFFFFull >> -s : 0xFFFFFFFFull << s);
            }
        h = (h ^ w) * 0xFF51AFD7ED558CCDull;
        h ^= h >> 32;
    }
    return h;
}

#ifndef __SWITCH__
/* ---- the check mode (ff7_native_check.c; not on the console) ----
 * take() the state, run one version, take() again, put() the first back, run the other version and compare(). */
#define FF7_NATIVE_RANGES 66
typedef struct { uint32_t r[FF7_NATIVE_RANGES][2]; int n; } ff7_native_ranges;   /* guest memory looked at: [lo, hi) each */
typedef struct {
    uint32_t reg[8], flag[4];        /* eax ecx edx ebx esp ebp esi edi; the lazy flags */
    double st[8]; int64_t st64[8]; int top;
    uint8_t *mem; size_t room;       /* the ranges' bytes */
} ff7_native_state;
/* All of the guest's memory that can change: the image's data, the heap's committed part, the VirtualAlloc regions (the
 * game's C library heap). */
void ff7_native_ranges_all(ff7_native_ranges *r);
void ff7_native_take(ff7_native_state *s, const ff7_native_ranges *r);
void ff7_native_put(const ff7_native_state *s, const ff7_native_ranges *r);
/* The heap's free list is host memory: kept (1) with the first take, put back (0) with the put, when a run may allocate. */
void ff7_native_heap_keep(int keep);
/* `lifted` against the state now, the native run's: 1 when anything differs, with a "<tag> check: 0x<va><how> DIFFERENT ..."
 * line per kind if `say`. Only the first `ranges` ranges; bytes in [skip_lo, skip_hi) may differ; x87 0: so may its slots. */
int ff7_native_differs(const ff7_native_state *lifted, const ff7_native_ranges *r, int ranges, uint32_t skip_lo, uint32_t skip_hi,
                       int x87, const char *tag, uint32_t va, const char *how, int say);
#endif
#endif
