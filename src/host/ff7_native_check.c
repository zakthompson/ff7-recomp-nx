/* ff7_native_check.c - the check mode the native replacements share (ff7_native.h): the guest's machine and memory taken,
 * put back and compared. Not on the console. */
#ifndef __SWITCH__
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ff7_native.h"
#include "guest_alloc.h"

int ff7_virtual_regions(uint32_t *pairs, int max);   /* ff7_virtual.c */

void ff7_native_ranges_all(ff7_native_ranges *r)
{
    static uint32_t heap[2];
    if (!heap[0]) { guest_alloc_arena(&heap[0], &heap[1]); heap[1] = heap[0]; }
    while (guest_mem_committed(heap[0], heap[1] + 0x100000u)) heap[1] += 0x100000u;
    r->r[0][0] = 0x007B6000u; r->r[0][1] = 0x00F6F000u;
    r->r[1][0] = heap[0]; r->r[1][1] = heap[1];
    r->n = 2;
    uint32_t v[2 * FF7_NATIVE_RANGES];
    const int n = ff7_virtual_regions(v, FF7_NATIVE_RANGES);
    for (int i = 0; i < n && r->n < FF7_NATIVE_RANGES; i++) {   /* their committed start */
        uint32_t end = v[2 * i];
        while (end < v[2 * i] + v[2 * i + 1] && guest_mem_committed(end, end + 0x1000u)) end += 0x1000u;
        if (end > v[2 * i]) { r->r[r->n][0] = v[2 * i]; r->r[r->n++][1] = end; }
    }
}

static void machine_get(ff7_native_state *s)
{
    const uint32_t r[8] = { g_eax, g_ecx, g_edx, g_ebx, g_esp, g_ebp, g_esi, g_edi }, f[4] = { g_flag_k, g_flag_a, g_flag_b, g_flag_cf };
    memcpy(s->reg, r, sizeof r); memcpy(s->flag, f, sizeof f);
    memcpy(s->st, g_st, sizeof s->st); memcpy(s->st64, g_st_i64, sizeof s->st64);
    s->top = g_fp_top;
}

void ff7_native_take(ff7_native_state *s, const ff7_native_ranges *r)
{
    size_t need = 0, at = 0;
    for (int i = 0; i < r->n; i++) need += r->r[i][1] - r->r[i][0];
    if (need > s->room) {
        if (!(s->mem = realloc(s->mem, need))) { fprintf(stderr, "native code check: no memory\n"); abort(); }
        s->room = need;
    }
    machine_get(s);
    for (int i = 0; i < r->n; i++) { memcpy(s->mem + at, G2H(r->r[i][0]), r->r[i][1] - r->r[i][0]); at += r->r[i][1] - r->r[i][0]; }
}

void ff7_native_put(const ff7_native_state *s, const ff7_native_ranges *r)
{
    g_eax = s->reg[0]; g_ecx = s->reg[1]; g_edx = s->reg[2]; g_ebx = s->reg[3];
    g_esp = s->reg[4]; g_ebp = s->reg[5]; g_esi = s->reg[6]; g_edi = s->reg[7];
    g_flag_k = s->flag[0]; g_flag_a = s->flag[1]; g_flag_b = s->flag[2]; g_flag_cf = s->flag[3];
    memcpy(g_st, s->st, sizeof s->st); memcpy(g_st_i64, s->st64, sizeof s->st64);
    g_fp_top = s->top;
    size_t at = 0;
    for (int i = 0; i < r->n; i++) { memcpy(G2H(r->r[i][0]), s->mem + at, r->r[i][1] - r->r[i][0]); at += r->r[i][1] - r->r[i][0]; }
}

void ff7_native_heap_keep(int keep)
{
    static uint32_t *pairs, n;
    static uint64_t live;
    enum { MAX = 1 << 18 };
    if (!pairs && !(pairs = malloc(2 * MAX * sizeof *pairs))) abort();
    guest_alloc_lock();
    if (keep) { n = guest_alloc_free_ranges(pairs, MAX); live = guest_alloc_live_bytes(); }
    else if (n < MAX) guest_alloc_set_free_ranges(pairs, n, live);
    guest_alloc_unlock();
}

int ff7_native_differs(const ff7_native_state *lifted, const ff7_native_ranges *r, int ranges, uint32_t skip_lo, uint32_t skip_hi,
                       int x87, const char *tag, uint32_t va, const char *how, int say)
{
    ff7_native_state now;
    machine_get(&now);
    int bad = memcmp(now.reg, lifted->reg, sizeof now.reg) || memcmp(now.flag, lifted->flag, sizeof now.flag) || now.top != lifted->top ||
              (x87 && (memcmp(now.st, lifted->st, sizeof now.st) || memcmp(now.st64, lifted->st64, sizeof now.st64)));
    if (bad && say)
        fprintf(stderr, "%s check: 0x%08X%s DIFFERENT: registers %08X %08X %08X %08X %08X, native %08X %08X %08X %08X %08X (or flags, x87)\n", tag, va, how,
                lifted->reg[0], lifted->reg[1], lifted->reg[2], lifted->reg[3], lifted->reg[6], now.reg[0], now.reg[1], now.reg[2], now.reg[3], now.reg[6]);
    size_t at = 0;
    for (int i = 0; i < ranges; i++) {
        const uint32_t lo = r->r[i][0], n = r->r[i][1] - lo;
        if (memcmp(lifted->mem + at, G2H(lo), n))
            for (uint32_t k = 0; k < n; k += 4)
                if (memcmp(lifted->mem + at + k, G2HT(uint8_t, lo + k), 4) && !(lo + k >= skip_lo && lo + k < skip_hi)) {
                    uint32_t was;
                    memcpy(&was, lifted->mem + at + k, 4);
                    if (say) fprintf(stderr, "%s check: 0x%08X%s DIFFERENT at 0x%08X: %08X, native %08X\n", tag, va, how, lo + k, was, MEM32(lo + k));
                    bad = 1;
                    break;
                }
        at += n;
    }
    return bad;
}
#else
typedef int ff7_native_check_not_on_the_console;
#endif
