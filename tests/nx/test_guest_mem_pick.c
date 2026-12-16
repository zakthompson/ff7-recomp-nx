/* gm_pick_base and gm_pick_stack_window (pcrecomp guest_mem_pick.c): the pure address pickers behind
 * guest_mem_horizon.c. Built by tools/test_guest_mem.sh. */
#include "guest_mem_pick.h"
#include <stdio.h>

#define GB 0x40000000ull
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); return 1; } } while (0)
#define LO 0x296c200000ull
#define HI (LO + 128 * GB)
#define RES 0x100000000ull      /* 2 GB window + 2 GB guard */
#define LOW32 0x80000000ull

static int pick_first_fit_low32(void)
{
    gm_region m[] = { { LO, 128 * GB, 1 } };
    uint64_t a = gm_pick_base(m, 1, LO, HI, RES, LOW32);
    /* the first address >= LO whose low 32 bits are 0x80000000 (M2-R3: 0x2980000000 already is one) */
    CHECK(a == 0x2980000000ull);
    CHECK(a >= LO && (a & 0xFFFFFFFFull) == LOW32);
    return 0;
}

static int pick_skips_used(void)
{
    gm_region m[] = { { LO, 0x2980000000ull + 0x1000 - LO, 1 },   /* free up to just past the first candidate */
                      { 0x2980001000ull, 0x1000, 0 },             /* used page inside the first candidate */
                      { 0x2980002000ull, HI - 0x2980002000ull, 1 } };
    uint64_t a = gm_pick_base(m, 3, LO, HI, RES, LOW32);
    CHECK(a == 0x2a80000000ull);
    return 0;
}

static int pick_none(void)
{
    gm_region m[] = { { LO, 3 * GB, 1 } };
    CHECK(gm_pick_base(m, 1, LO, LO + 3 * GB, RES, LOW32) == 0);
    gm_region big[] = { { LO, 128 * GB, 1 } };
    CHECK(gm_pick_base(big, 1, LO, 0x2980000000ull + RES - 1, RES, LOW32) == 0);   /* hi one byte short */
    CHECK(gm_pick_base(big, 0, LO, HI, RES, LOW32) == 0);                           /* empty map */
    return 0;
}

static int pick_straddle(void)
{
    gm_region m[] = { { LO, 0x2a00000000ull - LO, 1 }, { 0x2a00000000ull, 128 * GB, 1 } };
    CHECK(gm_pick_base(m, 2, LO, 0x2a00000000ull + 4 * GB, RES, LOW32) == 0x2980000000ull);
    return 0;
}

/* gm_pick_stack_window: the Switch 1's heap-backed window in its 2048 MB stack region (Q-S1-1's region start),
 * with the main thread's 1 MB stack somewhere in it. */
#define MB 0x100000ull
#define SR 0x273be00000ull          /* stack region start (Q-S1-1) */
#define SR_SIZE (2048 * MB)
#define WIN 0x6C000000ull           /* guest [0, 0x6C000000): exe, gap, arena, VirtualAlloc, FFNx's block */
#define GAP_LO 0x01000000u
#define GAP_HI 0x33000000u
#define MIN_HOLE 0x01000000u
static const gm_hole k_avoid[] = { { 0x00400000u, 0x00B6F000u },     /* the exe */
                                   { 0x6B000000u, 0x6B010000u } };   /* FFNx's static block */

/* the region: free, with 1 MB used blocks at the given offsets (MB, ascending) */
static size_t stack_map(gm_region *m, const unsigned *used_mb, size_t n_used, uint64_t region_size)
{
    size_t k = 0;
    uint64_t at = SR;
    for (size_t i = 0; i < n_used; i++) {
        uint64_t u = SR + used_mb[i] * MB;
        if (u > at) m[k++] = (gm_region){ at, u - at, 1 };
        m[k++] = (gm_region){ u, MB, 0 };
        at = u + MB;
    }
    if (SR + region_size > at) m[k++] = (gm_region){ at, SR + region_size - at, 1 };
    return k;
}

static uint64_t pick_stack(const gm_region *m, size_t n, uint64_t region_size, gm_hole *h, size_t max_h, size_t *nh)
{
    return gm_pick_stack_window(m, n, SR, SR + region_size, WIN, GAP_LO, GAP_HI, MIN_HOLE,
                                k_avoid, sizeof k_avoid / sizeof k_avoid[0], h, max_h, nh);
}

static int stack_common(uint64_t base, uint64_t region_size)
{
    CHECK(base != 0);
    CHECK(base % (2 * MB) == 0);
    CHECK(base >= SR && base + WIN <= SR + region_size);
    return 0;
}

static int stack_block_below(void)   /* S = 100 MB: the window starts above the block (preference 1) */
{
    gm_region m[4]; gm_hole h[4]; size_t nh = 99;
    const unsigned used[] = { 100 };
    size_t n = stack_map(m, used, 1, SR_SIZE);
    uint64_t base = pick_stack(m, n, SR_SIZE, h, 4, &nh);
    if (stack_common(base, SR_SIZE)) return 1;
    CHECK(base >= SR + 101 * MB);
    CHECK(base == SR + 102 * MB);   /* the lowest 2 MB-aligned base above the block */
    CHECK(nh == 0);
    return 0;
}

static int stack_block_above(void)   /* S = 1900 MB: the window ends below the block */
{
    gm_region m[4]; gm_hole h[4]; size_t nh = 99;
    const unsigned used[] = { 1900 };
    size_t n = stack_map(m, used, 1, SR_SIZE);
    uint64_t base = pick_stack(m, n, SR_SIZE, h, 4, &nh);
    if (stack_common(base, SR_SIZE)) return 1;
    CHECK(base == SR);
    CHECK(nh == 0);
    return 0;
}

static int stack_hole_in_gap(void)   /* S = 700 MB: inside every window; it goes in the unused gap (preference 2) */
{
    gm_region m[4]; gm_hole h[4]; size_t nh = 99;
    const unsigned used[] = { 700 };
    size_t n = stack_map(m, used, 1, SR_SIZE);
    uint64_t base = pick_stack(m, n, SR_SIZE, h, 4, &nh);
    if (stack_common(base, SR_SIZE)) return 1;
    CHECK(nh == 1);
    CHECK(h[0].lo >= GAP_LO && h[0].hi <= GAP_HI);
    CHECK((uint64_t)h[0].lo == SR + 700 * MB - base && h[0].hi - h[0].lo == MB);
    CHECK(base == SR);   /* the lowest base that qualifies */
    return 0;
}

static int stack_hole_high(void)   /* S = 1500 MB: never in the gap; above the arena's start, clear of FFNx's block */
{
    gm_region m[4]; gm_hole h[4]; size_t nh = 99;
    const unsigned used[] = { 1500 };
    size_t n = stack_map(m, used, 1, SR_SIZE);
    uint64_t base = pick_stack(m, n, SR_SIZE, h, 4, &nh);
    if (stack_common(base, SR_SIZE)) return 1;
    CHECK(nh == 1);
    CHECK(h[0].lo >= 0x33000000u);
    CHECK(h[0].hi <= 0x6B000000u || h[0].lo >= 0x6B010000u);
    CHECK((uint64_t)h[0].lo == SR + 1500 * MB - base && h[0].hi - h[0].lo == MB);
    return 0;
}

static int stack_prefers_gap(void)   /* S = 850 MB: at base SR it is above the gap; a higher base puts it in the gap */
{
    gm_region m[4]; gm_hole h[4]; size_t nh = 99;
    const unsigned used[] = { 850 };
    size_t n = stack_map(m, used, 1, SR_SIZE);
    uint64_t base = pick_stack(m, n, SR_SIZE, h, 4, &nh);
    if (stack_common(base, SR_SIZE)) return 1;
    CHECK(base == SR + 36 * MB);   /* the lowest base with the hole's end at or below GAP_HI (850 - 36 + 1 <= 816) */
    CHECK(nh == 1 && h[0].lo == 814 * MB && h[0].hi == 815 * MB && h[0].hi <= GAP_HI);
    return 0;
}

static int stack_region_too_small(void)   /* 1500 MB: no 1728 MB window fits */
{
    gm_region m[1] = { { SR, 1500 * MB, 1 } }; gm_hole h[4]; size_t nh = 99;
    CHECK(pick_stack(m, 1, 1500 * MB, h, 4, &nh) == 0);
    CHECK(nh == 0);
    return 0;
}

static int stack_two_blocks(void)
{
    gm_region m[8]; gm_hole h[4]; size_t nh = 99;
    /* 100 and 1900 MB: both outside the window at SR + 102 MB */
    const unsigned out[] = { 100, 1900 };
    size_t n = stack_map(m, out, 2, SR_SIZE);
    uint64_t base = pick_stack(m, n, SR_SIZE, h, 4, &nh);
    if (stack_common(base, SR_SIZE)) return 1;
    CHECK(base == SR + 102 * MB && nh == 0);
    /* 300 and 700 MB: both always inside; both land in the gap at base SR */
    const unsigned gap[] = { 300, 700 };
    n = stack_map(m, gap, 2, SR_SIZE);
    base = pick_stack(m, n, SR_SIZE, h, 4, &nh);
    if (stack_common(base, SR_SIZE)) return 1;
    CHECK(nh == 2);
    for (size_t i = 0; i < nh; i++) CHECK(h[i].lo >= GAP_LO && h[i].hi <= GAP_HI);
    /* 100 and 1500 MB: no base keeps both in the gap; each hole is at >= MIN_HOLE and clear of every avoid range */
    const unsigned mixed[] = { 100, 1500 };
    n = stack_map(m, mixed, 2, SR_SIZE);
    base = pick_stack(m, n, SR_SIZE, h, 4, &nh);
    if (stack_common(base, SR_SIZE)) return 1;
    CHECK(nh >= 1 && nh <= 2);
    for (size_t i = 0; i < nh; i++) {
        CHECK(h[i].lo >= MIN_HOLE);
        for (size_t j = 0; j < sizeof k_avoid / sizeof k_avoid[0]; j++)
            CHECK(h[i].hi <= k_avoid[j].lo || h[i].lo >= k_avoid[j].hi);
        CHECK(h[i].hi - h[i].lo == MB);
    }
    /* every used block inside the window is one of the holes */
    for (size_t i = 0; i < 2; i++) {
        uint64_t u = SR + mixed[i] * MB;
        if (u + MB <= base || u >= base + WIN) continue;
        int found = 0;
        for (size_t k = 0; k < nh; k++) found |= (uint64_t)h[k].lo == u - base;
        CHECK(found);
    }
    CHECK(base == SR && nh == 2);   /* the lowest base (preference 3) */
    /* 12 and 1500 MB: at base SR block 12 lands at guest 12 MB, clear of the exe but below MIN_HOLE */
    const unsigned low[] = { 12, 1500 };
    n = stack_map(m, low, 2, SR_SIZE);
    CHECK(pick_stack(m, n, SR_SIZE, h, 4, &nh) == SR + 14 * MB && nh == 1);
    n = stack_map(m, mixed, 2, SR_SIZE);
    /* room for one hole only: SR does not qualify; the lowest base above the first block does (one hole) */
    CHECK(pick_stack(m, n, SR_SIZE, h, 1, &nh) == SR + 102 * MB && nh == 1);
    CHECK((uint64_t)h[0].lo == SR + 1500 * MB - (SR + 102 * MB));
    /* room for none: a block every window holds leaves no base */
    const unsigned one[] = { 700 };
    n = stack_map(m, one, 1, SR_SIZE);
    CHECK(pick_stack(m, n, SR_SIZE, h, 0, &nh) == 0 && nh == 0);
    return 0;
}

static int stack_no_base(void)
{
    gm_region m[8]; gm_hole h[4]; size_t nh = 99;
    gm_region all_used[] = { { SR, SR_SIZE, 0 } };
    CHECK(pick_stack(all_used, 1, SR_SIZE, h, 4, &nh) == 0 && nh == 0);
    /* used from 1712 MB to the region's end: every window that fits holds part of it on FFNx's block */
    gm_region top[] = { { SR, 1712 * MB, 1 }, { SR + 1712 * MB, SR_SIZE - 1712 * MB, 0 } };
    CHECK(pick_stack(top, 2, SR_SIZE, h, 4, &nh) == 0 && nh == 0);
    /* an empty map: nothing is known to be free */
    CHECK(pick_stack(m, 0, SR_SIZE, h, 4, &nh) == 0 && nh == 0);
    /* a block at the region's start: the window starts at the next 2 MB above it */
    const unsigned low[] = { 0, 1900 };
    size_t n = stack_map(m, low, 2, SR_SIZE);
    uint64_t base = pick_stack(m, n, SR_SIZE, h, 4, &nh);
    if (stack_common(base, SR_SIZE)) return 1;
    CHECK(base == SR + 2 * MB && nh == 0);
    return 0;
}

static int stack_hole_rounding(void)   /* a hole is the block's range rounded out to 4 KB pages */
{
    gm_region m[] = { { SR, 700 * MB + 0x800, 1 }, { SR + 700 * MB + 0x800, 0x1000, 0 },
                      { SR + 700 * MB + 0x1800, SR_SIZE - 700 * MB - 0x1800, 1 } };
    gm_hole h[4]; size_t nh = 99;
    uint64_t base = pick_stack(m, 3, SR_SIZE, h, 4, &nh);
    if (stack_common(base, SR_SIZE)) return 1;
    CHECK(base == SR && nh == 1);
    CHECK(h[0].lo == 700 * MB && h[0].hi == 700 * MB + 0x2000);
    return 0;
}

int main(void)
{
    int rc = 0;
    rc |= pick_first_fit_low32();
    rc |= pick_skips_used();
    rc |= pick_none();
    rc |= pick_straddle();
    rc |= stack_block_below();
    rc |= stack_block_above();
    rc |= stack_hole_in_gap();
    rc |= stack_hole_high();
    rc |= stack_prefers_gap();
    rc |= stack_region_too_small();
    rc |= stack_two_blocks();
    rc |= stack_no_base();
    rc |= stack_hole_rounding();
    if (!rc) puts("guest_mem_pick tests ok");
    return rc;
}
