/* ff7_field_native.c - a field's background tiles (S1c Task 34).
 *
 * 0x640F22, called once a frame by the field's drawing (0x63A60B, at 0x63A6D4), takes the picture's tiles into 42 page
 * lists (FFNx's four layer functions, through 0x6464BA) and makes four vertices of each (0x6465FB). With FF7_PERF its time and
 * the tiles it took go to the log. */
#include <stdint.h>
#include <stdio.h>
#include "recomp_types.h"
#include "ff7_perf.h"
#include "ff7_field_native.h"

uint32_t ff7_override_native(recomp_func_t f);   /* ff7_overrides.c */
int ff7_callsite_install(uint32_t site, uint32_t target, uint32_t orig);
void ff7_callsite_remove(uint32_t site);
int ff7_callsite_any(uint32_t lo, uint32_t hi);
void ff7_interp_run(uint32_t va);                /* src/interp/x86_interp.c */

#define U32(va) MEM32(va)

#define TILES_FN   0x00640F22u
#define TILES_CALL 0x0063A6D4u       /* in 0x63A60B, the only one */
#define VA_PAGES   0x00D00050u       /* points to the page lists: a count, then 0x18 bytes a tile */
#define PAGES      42u
#define PAGE_SIZE  0x1804u

/* The tiles taken this frame. The game empties the lists after the picture is drawn. */
static uint32_t tiles_taken(void)
{
    uint32_t n = 0;
    const uint32_t lists = U32(VA_PAGES);
    for (uint32_t p = 0; lists && p < PAGES; p++) n += U32(lists + p * PAGE_SIZE);
    return n;
}

static uint32_t called(void) { return TILES_CALL + 5u + U32(TILES_CALL + 1u); }

/* Runs as the call at 0x63A6D4 would (its return address is pushed). */
static void tiles(void)
{
    const recomp_func_t f = recomp_lookup(called());
    if (called() != TILES_FN) {   /* a patch since the start: what it calls, without us from now on */
        fprintf(stderr, "[field] the call at 0x%08X was changed to 0x%08X: the tiles are no longer looked at\n", TILES_CALL, called());
        ff7_callsite_remove(TILES_CALL);
        if (f) f(); else ff7_interp_run(called());
        return;
    }
    FF7R_PERF_T0(t0);
    f();
    FF7R_PERF(ff7r_perf_field_tiles(t0, tiles_taken()));
}

void ff7_field_native_install(void)
{
    if (!ff7r_perf_requested()) return;
    const uint32_t t = ff7_override_native(tiles);
    if (*G2HT(uint8_t, TILES_CALL) != 0xE8 || called() != TILES_FN || ff7_callsite_any(TILES_CALL, TILES_CALL + 1u) ||
        !t || ff7_callsite_install(TILES_CALL, t, TILES_FN) != 0)
        fprintf(stderr, "[field] the call of the tile function at 0x%08X is patched or hooked: its tiles are not counted\n", TILES_CALL);
}
