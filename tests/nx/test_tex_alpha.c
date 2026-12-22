/* src/host/ff7_tex_alpha.h: the lowest alpha of a texture, read off its blocks. The blocks here are packed by hand from the
 * formats' own layouts, and the decoder for doubtful blocks is a stand-in (in the game it is bimg's). */
#include "ff7_tex_alpha.h"
#include <stdio.h>

static int g_checks;
#define CHECK(c, ...) do { g_checks++; if (!(c)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); return 1; } } while (0)

static void put(uint8_t *b, unsigned at, unsigned count, unsigned v)
{
    for (unsigned i = 0; i < count; i++) {
        b[(at + i) >> 3] &= (uint8_t)~(1u << ((at + i) & 7));
        b[(at + i) >> 3] |= (uint8_t)((v >> i & 1) << ((at + i) & 7));
    }
}
static int calls;
/* a "decoder": alpha 0 in the texel `*with`, 255 elsewhere */
static void one_hole(void *with, const uint8_t *block, uint8_t rgba[64])
{
    (void)block;
    calls++;
    memset(rgba, 255, 64);
    if (*(int *)with >= 0) rgba[4 * *(int *)with + 3] = 0;
}
#define LOW(f, b, w, h) ff7_tex_alpha_low(f, b, sizeof b, w, h, FF7_TEX_OPAQUE, NULL, NULL)

int main(void)
{
    uint8_t b[16];
    /* BC1: c0 > c1 has no hole whatever the indices; c0 <= c1 has one where an index is 3 */
    uint8_t one[8] = { 1, 0, 0, 0, 255, 255, 255, 255 };
    CHECK(LOW(FF7_TEX_BC1, one, 4, 4) == 255, "BC1 with four colours");
    uint8_t hole[8] = { 0, 0, 1, 0, 0, 0, 0x0C, 0 }, none[8] = { 0, 0, 1, 0, 0x5A, 0xA5, 0x99, 0x66 };
    CHECK(LOW(FF7_TEX_BC1, hole, 4, 4) == 0, "BC1 with a hole");
    CHECK(LOW(FF7_TEX_BC1, none, 4, 4) == 255, "BC1 with three colours, none of them the hole");
    /* BC2 */
    memset(b, 255, 16);
    CHECK(LOW(FF7_TEX_BC2, b, 4, 4) == 255, "BC2 opaque");
    b[5] = 0x7F;
    CHECK(LOW(FF7_TEX_BC2, b, 4, 4) == 7 * 17, "BC2 half");
    /* BC3 */
    memset(b, 0, 16);
    b[0] = 255; b[1] = 251;
    CHECK(LOW(FF7_TEX_BC3, b, 4, 4) == 251, "BC3: the lower endpoint");
    b[0] = 251; b[1] = 255;
    CHECK(LOW(FF7_TEX_BC3, b, 4, 4) == 251, "BC3: six values");
    put(b, 16 + 3 * 15, 3, 7);
    CHECK(LOW(FF7_TEX_BC3, b, 4, 4) == 251, "BC3: the fixed 255");
    put(b, 16 + 3 * 11, 3, 6);
    CHECK(LOW(FF7_TEX_BC3, b, 4, 4) == 0, "BC3: the fixed 0");
    /* BC7, mode by mode: mode bit, then the fields */
    for (unsigned mode = 0; mode < 4; mode++) {
        memset(b, 0, 16);
        put(b, mode, 1, 1);
        CHECK(LOW(FF7_TEX_BC7, b, 4, 4) == 255, "BC7 mode %u has no alpha", mode);
    }
    memset(b, 0, 16);
    CHECK(LOW(FF7_TEX_BC7, b, 4, 4) == 0, "BC7 without a mode reads as 0");
    put(b, 6, 1, 1);                       /* mode 6: alpha at 49 and 56 (7 bits), the shared bits at 63 and 64 */
    put(b, 49, 7, 127); put(b, 56, 7, 127);
    CHECK(LOW(FF7_TEX_BC7, b, 4, 4) == 254, "BC7 mode 6, the shared bit 0");
    put(b, 63, 2, 3);
    CHECK(LOW(FF7_TEX_BC7, b, 4, 4) == 255, "BC7 mode 6 opaque");
    put(b, 56, 7, 60);
    CHECK(LOW(FF7_TEX_BC7, b, 4, 4) == 121, "BC7 mode 6, the second endpoint");
    memset(b, 0, 16);
    put(b, 5, 1, 1);                       /* mode 5: the turn at 6, colours of 7 bits from 8, alpha of 8 at 50 and 58 */
    put(b, 50, 8, 255); put(b, 58, 8, 252);
    CHECK(LOW(FF7_TEX_BC7, b, 4, 4) == 252, "BC7 mode 5");
    for (unsigned turn = 1; turn < 4; turn++) {
        put(b, 6, 2, turn);
        CHECK(LOW(FF7_TEX_BC7, b, 4, 4) == 0, "BC7 mode 5, alpha and colour %u have changed places", turn);
        put(b, 8 + 14 * (turn - 1), 14, 0x3FFF);
        CHECK(LOW(FF7_TEX_BC7, b, 4, 4) == 255, "BC7 mode 5, that colour is full");
        put(b, 8 + 14 * (turn - 1), 14, 0);
    }
    memset(b, 0, 16);
    put(b, 4, 1, 1);                       /* mode 4: the turn at 5, colours of 5 bits from 8, alpha of 6 at 38 and 44 */
    put(b, 38, 12, 0xFFF);
    CHECK(LOW(FF7_TEX_BC7, b, 4, 4) == 255, "BC7 mode 4");
    put(b, 44, 6, 62);
    CHECK(LOW(FF7_TEX_BC7, b, 4, 4) == 251, "BC7 mode 4, 62 of 63");
    put(b, 5, 2, 3); put(b, 28, 10, 0x3FF);
    CHECK(LOW(FF7_TEX_BC7, b, 4, 4) == 255, "BC7 mode 4, alpha in the blue");
    memset(b, 0, 16);
    put(b, 7, 1, 1);                       /* mode 7: four alphas of 5 bits from 74, their shared bits from 94 */
    put(b, 74, 16, 0xFFFF); put(b, 90, 8, 0xFF);
    CHECK(LOW(FF7_TEX_BC7, b, 4, 4) == 255, "BC7 mode 7");
    put(b, 74 + 15, 5, 16);
    CHECK(LOW(FF7_TEX_BC7, b, 4, 4) == 134, "BC7 mode 7, the fourth endpoint");
    /* RGBA8 */
    uint8_t p[2 * 3 * 4];
    memset(p, 255, sizeof p);
    CHECK(LOW(FF7_TEX_RGBA8, p, 2, 3) == 255, "RGBA8 opaque");
    p[4 * 5 + 3] = 250;
    CHECK(LOW(FF7_TEX_RGBA8, p, 2, 3) == 250, "RGBA8, the last texel");
    p[4 * 5 + 2] = 0; p[3] = 9;
    CHECK(LOW(FF7_TEX_RGBA8, p, 2, 3) == 9, "RGBA8, the first texel");
    /* a doubtful block is decoded, and only the level's own texels count */
    uint8_t two[2][16];
    memset(two, 0, sizeof two);
    for (int i = 0; i < 2; i++) { put(two[i], 6, 1, 1); put(two[i], 49, 14, 0x3FFF); put(two[i], 63, 2, 3); }
    int at = 3;
#define DECODED(w, h) ff7_tex_alpha_low(FF7_TEX_BC7, two, sizeof two, w, h, FF7_TEX_OPAQUE, one_hole, &at)
    CHECK(DECODED(8, 4) == 255 && calls == 0, "sure blocks are not decoded");
    put(two[1], 49, 7, 0);                 /* an endpoint at 0 or 1: which texels use it? */
    CHECK(DECODED(8, 4) == 0 && calls == 1, "a texel of the level is a hole");
    CHECK(DECODED(7, 4) == 255, "the hole is past the level's edge");
    at = 13;
    CHECK(DECODED(6, 3) == 255 && DECODED(6, 4) == 0, "or under it");
    at = -1;
    CHECK(DECODED(8, 4) == 255, "no texel uses the low endpoint");
    /* what cannot be read is not opaque */
    CHECK(ff7_tex_alpha_low(FF7_TEX_BC7, two, 16, 8, 4, FF7_TEX_OPAQUE, NULL, NULL) == 0, "too few bytes");
    CHECK(ff7_tex_alpha_low(FF7_TEX_RGBA8, p, 8, 2, 3, FF7_TEX_OPAQUE, NULL, NULL) == 0, "too few bytes, RGBA8");
    CHECK(LOW(FF7_TEX_UNKNOWN, b, 4, 4) == 0, "a format not known");
    CHECK(LOW(FF7_TEX_NO_ALPHA, b, 4, 4) == 255, "a format without alpha");
    CHECK(ff7_tex_alpha_low(FF7_TEX_BC1, NULL, 8, 4, 4, FF7_TEX_OPAQUE, NULL, NULL) == 0, "no data");
    printf("test_tex_alpha: ok (%d checks)\n", g_checks);
    return 0;
}
