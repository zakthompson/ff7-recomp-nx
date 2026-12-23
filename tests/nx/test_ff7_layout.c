/* ff7_layout_pick (src/host/ff7_layout.h): where the guest heap arena and the VirtualAlloc region go, given the
 * guest ranges something else holds (Android: /proc/self/maps; a heap-backed Switch 1 window: its host holes).
 * Built by tools/test_guest_mem.sh. */
#include "ff7_layout.h"
#include <stdio.h>
#include <stdlib.h>

#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); return 1; } } while (0)
#define WIN 0x6C000000u            /* a heap-backed Switch 1 window: guest [0, 0x6C000000) */
#define FFNX 0x6B000000u           /* FFNx's static block, 64 KB */

static int usual(const ff7_layout *l)
{
    return l->arena_lo == FF7_ARENA_LO && l->arena_hi == FF7_ARENA_HI && l->vm_lo == FF7_VM_LO && l->vm_hi == FF7_VM_HI;
}

static int overlaps(uint32_t a, uint32_t b, uint32_t c, uint32_t d) { return a < d && c < b; }

/* a moved layout: arena then VirtualAlloc, adjacent, in [FF7_LAYOUT_MIN, top), clear of every range and of FFNx's
 * block, the arena at least FF7_ARENA_NEED */
static int moved_ok(const ff7_layout *l, const ff7_range *occ, size_t n, uint32_t top)
{
    CHECK(!usual(l));
    CHECK(l->arena_lo >= FF7_LAYOUT_MIN && l->vm_hi <= top);
    CHECK(l->arena_hi - l->arena_lo >= FF7_ARENA_NEED);
    CHECK(l->arena_hi - l->arena_lo <= FF7_ARENA_HI - FF7_ARENA_LO);
    CHECK(l->vm_lo == l->arena_hi && l->vm_hi - l->vm_lo == FF7_VM_MOVED);
    for (size_t i = 0; i < n; i++) CHECK(!overlaps(l->arena_lo, l->vm_hi, occ[i].lo, occ[i].hi));
    CHECK(!overlaps(l->arena_lo, l->vm_hi, FFNX, FFNX + FF7_FFNX_STATIC_SIZE));
    return 0;
}

static int no_hole(void)
{
    ff7_layout l;
    CHECK(ff7_layout_pick(NULL, 0, WIN, FFNX, &l) == 0 && usual(&l));
    return 0;
}

static int hole_in_gap(void)   /* the main thread's stack in the unused gap [0x01000000, 0x33000000) */
{
    const ff7_range h[] = { { 0x2BC00000u, 0x2BD00000u } };
    ff7_layout l;
    CHECK(ff7_layout_pick(h, 1, WIN, FFNX, &l) == 0 && usual(&l));
    return 0;
}

static int hole_in_arena(void)
{
    const ff7_range h[] = { { 0x5DC00000u, 0x5DD00000u } };   /* S = 1500 MB at base 0 */
    ff7_layout l;
    CHECK(ff7_layout_pick(h, 1, WIN, FFNX, &l) == 1);
    if (moved_ok(&l, h, 1, WIN)) return 1;
    CHECK(l.arena_lo == FF7_LAYOUT_MIN);   /* the largest gap: [0x01000000, 0x5DC00000) */
    const ff7_range h2[] = { { 0x40000000u, 0x40001000u } };
    CHECK(ff7_layout_pick(h2, 1, WIN, FFNX, &l) == 1);
    if (moved_ok(&l, h2, 1, WIN)) return 1;
    return 0;
}

static int hole_touches_vm_end(void)   /* [FF7_ARENA_LO, FF7_VM_HI) is half-open: a hole at FF7_VM_HI keeps it */
{
    const ff7_range at_end[] = { { FF7_VM_HI, FF7_VM_HI + 0x1000u } };
    ff7_layout l;
    CHECK(ff7_layout_pick(at_end, 1, WIN, FFNX, &l) == 0 && usual(&l));
    const ff7_range in_vm[] = { { FF7_VM_HI - 0x1000u, FF7_VM_HI } };
    CHECK(ff7_layout_pick(in_vm, 1, WIN, FFNX, &l) == 1);
    if (moved_ok(&l, in_vm, 1, WIN)) return 1;
    return 0;
}

static int clear_of_ffnx(void)   /* the largest gap holds FFNx's block: the moved range stays below it */
{
    const ff7_range h[] = { { FF7_LAYOUT_MIN, 0x50000000u } };
    ff7_layout l;
    CHECK(ff7_layout_pick(h, 1, WIN, FFNX, &l) == 1);
    if (moved_ok(&l, h, 1, WIN)) return 1;
    CHECK(l.arena_lo == 0x50000000u && l.vm_hi == FFNX);
    return 0;
}

static int stays_below_top(void)   /* a heap-backed window ends at 0x6C000000: nothing goes above it */
{
    /* below the window's end only [0x64000000, 0x6B000000) is left: 112 MB, under the 128 MB needed */
    const ff7_range h[] = { { 0x02000000u, 0x64000000u } };
    ff7_layout l;
    CHECK(ff7_layout_pick(h, 1, WIN, FFNX, &l) == -1);
    /* with a 2 GB window the gap above FFNx's block takes it */
    CHECK(ff7_layout_pick(h, 1, FF7_LAYOUT_MAX, FFNX, &l) == 1);
    if (moved_ok(&l, h, 1, FF7_LAYOUT_MAX)) return 1;
    CHECK(l.arena_lo >= FFNX + FF7_FFNX_STATIC_SIZE);
    return 0;
}

static int equal_gaps(void)   /* two 128 MB gaps: the lower one, as Android's walk in address order took */
{
    const ff7_range h[] = { { 0x3F000000u, FFNX }, { 0x09000000u, 0x37000000u } };   /* any order */
    ff7_layout l;
    CHECK(ff7_layout_pick(h, 2, WIN, FFNX, &l) == 1);
    if (moved_ok(&l, h, 2, WIN)) return 1;
    CHECK(l.arena_lo == FF7_LAYOUT_MIN && l.vm_hi == 0x09000000u);
    return 0;
}

static int keeps(void)   /* the usual layout stays with a hole beyond what the game uses of it */
{
    static const struct { uint32_t lo, hi; int keep; } c[] = {
        { 0x20000000u, 0x20100000u, 1 }, { 0x32F00000u, 0x33000000u, 1 },                                   /* the gap, up to the arena */
        { 0x32FFF000u, 0x33001000u, 0 }, { 0x40000000u, 0x40100000u, 0 }, { 0x45BFF000u, 0x45C01000u, 0 },  /* the arena's first 300 MB */
        { 0x45C00000u, 0x45D00000u, 1 }, { 0x5AF00000u, 0x5B000000u, 1 },                                   /* its rest */
        { 0x5AFFF000u, 0x5B001000u, 0 }, { 0x5CFFF000u, 0x5D001000u, 0 }, { 0x5D000000u, 0x5D100000u, 1 },  /* VirtualAlloc's first 32 MB, its rest */
        { 0x6AF00000u, 0x6B000000u, 1 }, { 0x6AFFF000u, 0x6B001000u, 0 }, { 0x6B010000u, 0x6B110000u, 1 },  /* FFNx's block */
    };
    for (size_t i = 0; i < sizeof c / sizeof c[0]; i++) {
        const ff7_range r[2] = { { 0x10000000u, 0x10001000u }, { c[i].lo, c[i].hi } };
        CHECK(ff7_layout_keeps(r, 2, FFNX) == c[i].keep);
        const ff7_range a = ff7_layout_part(r[1], FF7_ARENA_LO, FF7_ARENA_HI);
        CHECK((a.hi > a.lo) == overlaps(r[1].lo, r[1].hi, FF7_ARENA_LO, FF7_ARENA_HI) && (a.hi == a.lo || (a.lo >= r[1].lo && a.hi <= r[1].hi && a.hi <= FF7_ARENA_HI)));
    }
    CHECK(ff7_layout_keeps(NULL, 0, FFNX) == 1);
    return 0;
}

static int no_room(void)
{
    const ff7_range h[] = { { 0x02000000u, 0x34000000u }, { 0x37000000u, 0x6A000000u } };
    ff7_layout l;
    CHECK(ff7_layout_pick(h, 2, WIN, FFNX, &l) == -1);
    CHECK(usual(&l));   /* untouched on failure: the usual values */
    return 0;
}

/* ff7_boot.c's ff7_pick_layout before ff7_layout.h, on an occupied list as it read /proc/self/maps (sorted, disjoint,
 * clipped to FF7_LAYOUT_MAX). The Android path must give the same answer. */
static int old_pick(const uint32_t (*occ)[2], int n, uint32_t *alo, uint32_t *ahi, uint32_t *vlo, uint32_t *vhi)
{
    *alo = FF7_ARENA_LO; *ahi = FF7_ARENA_HI; *vlo = FF7_VM_LO; *vhi = FF7_VM_HI;
    int clash = 0;
    for (int i = 0; i < n; i++)
        if (occ[i][0] < FF7_VM_HI && occ[i][1] > FF7_ARENA_LO) clash = 1;
    if (!clash) return 0;
    uint32_t best_lo = 0, best_hi = 0, at = FF7_LAYOUT_MIN;
    for (int i = 0; i <= n; i++) {
        uint32_t end = i < n ? occ[i][0] : FF7_LAYOUT_MAX;
        if (i < n && occ[i][1] <= at) continue;
        if (end > at && end - at > best_hi - best_lo) { best_lo = at; best_hi = end; }
        if (i < n && occ[i][1] > at) at = occ[i][1];
    }
    best_lo = (best_lo + 0xFFFFFu) & ~0xFFFFFu;
    best_hi &= ~0xFFFFFu;
    if (best_hi <= best_lo || best_hi - best_lo < FF7_ARENA_NEED + FF7_VM_MOVED) return -1;
    uint32_t arena = best_hi - best_lo - FF7_VM_MOVED;
    if (arena > FF7_ARENA_HI - FF7_ARENA_LO) arena = FF7_ARENA_HI - FF7_ARENA_LO;
    *alo = best_lo; *ahi = best_lo + arena;
    *vlo = *ahi; *vhi = *ahi + FF7_VM_MOVED;
    return 1;
}

static uint32_t rnd(uint32_t n) { return (uint32_t)(((uint64_t)rand() << 16 ^ (uint64_t)rand()) % n); }

static int android_same_as_before(void)
{
    /* the Thor's: dalvik-main to 1 GB of Java heap, FFNx's block, the boot image */
    const ff7_range thor[] = { { 0x00400000u, 0x00B6F000u }, { 0x12C00000u, 0x52C00000u },
                               { FFNX, FFNX + FF7_FFNX_STATIC_SIZE }, { 0x6FF00000u, 0x70F00000u } };
    ff7_layout l;
    CHECK(ff7_layout_pick(thor, 4, FF7_LAYOUT_MAX, FFNX, &l) == 1);
    CHECK(l.arena_lo == 0x52C00000u && l.arena_hi == 0x69000000u && l.vm_lo == 0x69000000u && l.vm_hi == FFNX);
    srand(7);
    static uint32_t occ[64][2];
    static ff7_range r[64];
    int moved = 0, refused = 0;
    for (int t = 0; t < 20000; t++) {
        int n = 0;
        uint32_t at = rnd(0x02000000u);
        while (n < 64) {
            at += rnd(t % 3 ? 0x18000000u : 0x04000000u) & ~0xFFFu;
            uint32_t len = 0x10000u + (rnd(t % 2 ? 0x10000000u : 0x00400000u) & ~0xFFFu);
            if (at >= FF7_LAYOUT_MAX || len >= FF7_LAYOUT_MAX - at) break;
            occ[n][0] = at; occ[n][1] = at + len; r[n] = (ff7_range){ at, at + len }; n++;
            at += len;
        }
        /* FFNx's block is mapped, so maps lists it: its base is one occupied range's start (or the usual place) */
        uint32_t ffnx = n ? occ[rnd((uint32_t)n)][0] : FFNX;
        if (!n) { occ[0][0] = FFNX; occ[0][1] = FFNX + FF7_FFNX_STATIC_SIZE; r[0] = (ff7_range){ occ[0][0], occ[0][1] }; n = 1; }
        uint32_t a0, a1, v0, v1;
        int want = old_pick((const uint32_t (*)[2])occ, n, &a0, &a1, &v0, &v1);
        int got = ff7_layout_pick(r, (size_t)n, FF7_LAYOUT_MAX, ffnx, &l);
        if (got != want || (got >= 0 && (l.arena_lo != a0 || l.arena_hi != a1 || l.vm_lo != v0 || l.vm_hi != v1))) {
            fprintf(stderr, "case %d (n %d, ffnx 0x%08X): old %d [0x%08X,0x%08X)+[0x%08X,0x%08X), new %d [0x%08X,0x%08X)+[0x%08X,0x%08X)\n",
                    t, n, ffnx, want, a0, a1, v0, v1, got, l.arena_lo, l.arena_hi, l.vm_lo, l.vm_hi);
            return 1;
        }
        moved += got == 1; refused += got == -1;
    }
    CHECK(moved > 1000 && refused > 100);   /* the random cases reach both outcomes */
    return 0;
}

int main(void)
{
    int rc = 0;
    rc |= no_hole();
    rc |= hole_in_gap();
    rc |= hole_in_arena();
    rc |= hole_touches_vm_end();
    rc |= clear_of_ffnx();
    rc |= stays_below_top();
    rc |= equal_gaps();
    rc |= keeps();
    rc |= no_room();
    rc |= android_same_as_before();
    if (!rc) puts("ff7_layout tests ok");
    return rc;
}
