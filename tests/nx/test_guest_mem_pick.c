/* gm_pick_base (pcrecomp guest_mem_pick.c): the pure address picker behind guest_mem_horizon.c.
 * Built by tools/test_guest_mem.sh. */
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

int main(void)
{
    int rc = 0;
    rc |= pick_first_fit_low32();
    rc |= pick_skips_used();
    rc |= pick_none();
    rc |= pick_straddle();
    if (!rc) puts("guest_mem_pick tests ok");
    return rc;
}
