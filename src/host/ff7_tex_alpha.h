/*
 * ff7_tex_alpha.h - the lowest alpha a texture's texels can have, read off its blocks without decoding them (S1c Tasks 29 and
 * 30: a piece of an external world mesh hides what is behind it, and may be drawn in another order, only when its texture has
 * no holes and nothing half transparent). Pure, header only. Tests: tests/nx/test_tex_alpha.c.
 *
 * Block formats store a block's alpha as endpoints with values between them, so the lower endpoint is a bound for the
 * block: never too high, at times lower than any texel used. The caller looks at every mip level, as a GPU mixes them.
 */
#ifndef FF7_TEX_ALPHA_H
#define FF7_TEX_ALPHA_H
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* Encoders write opaque colours as 251 to 255 (BC7 shares its last bit between colour and alpha). */
#define FF7_TEX_OPAQUE 250

enum { FF7_TEX_BC1, FF7_TEX_BC2, FF7_TEX_BC3, FF7_TEX_BC7, FF7_TEX_RGBA8, FF7_TEX_NO_ALPHA, FF7_TEX_UNKNOWN };

/* `count` bits of a block from bit `at` (up to 16) */
static inline unsigned ff7_tex_bits(const uint8_t *b, unsigned at, unsigned count)
{
    uint32_t v = 0;
    const unsigned first = at >> 3;
    for (unsigned i = 0; i < 3 && first + i < 16; i++) v |= (uint32_t)b[first + i] << (8 * i);
    return (v >> (at & 7)) & ((1u << count) - 1);
}
static inline int ff7_tex_low(int a, int b) { return a < b ? a : b; }

static inline int ff7_tex_bc1(const uint8_t *b)
{
    if ((b[0] | b[1] << 8) > (b[2] | b[3] << 8)) return 255;   /* four colours */
    for (int i = 4; i < 8; i++) if (b[i] & (b[i] >> 1) & 0x55) return 0;   /* an index of 3: a hole */
    return 255;
}
static inline int ff7_tex_bc2(const uint8_t *b)
{
    int low = 15;
    for (int i = 0; i < 8; i++) low = ff7_tex_low(low, ff7_tex_low(b[i] & 15, b[i] >> 4));
    return low * 17;
}
static inline int ff7_tex_bc3(const uint8_t *b)
{
    if (b[0] > b[1]) return b[1];
    for (int i = 0; i < 16; i++) if (ff7_tex_bits(b, 16 + 3 * i, 3) == 6) return 0;   /* the fixed 0 */
    return b[0];
}
static inline int ff7_tex_bc7(const uint8_t *b)
{
    if (b[0] == 0) return 0;                                       /* no mode: reads as 0 */
    int mode = 0;
    while (!(b[0] >> mode & 1)) mode++;
    if (mode < 4) return 255;
    if (mode == 6)
        return ff7_tex_low((int)(ff7_tex_bits(b, 49, 7) << 1 | ff7_tex_bits(b, 63, 1)), (int)(ff7_tex_bits(b, 56, 7) << 1 | ff7_tex_bits(b, 64, 1)));
    if (mode == 7) {
        int low = 255;
        for (unsigned i = 0; i < 4; i++) {
            const int v = (int)(ff7_tex_bits(b, 74 + 5 * i, 5) << 1 | ff7_tex_bits(b, 94 + i, 1));
            low = ff7_tex_low(low, v << 2 | v >> 4);
        }
        return low;
    }
    /* modes 4 and 5: the alpha may have changed places with a colour */
    const unsigned turn = ff7_tex_bits(b, mode == 4 ? 5 : 6, 2), wide = mode == 4 ? 5 : 7;
    if (turn) {
        const int v = (int)ff7_tex_low((int)ff7_tex_bits(b, 8 + 2 * wide * (turn - 1), wide), (int)ff7_tex_bits(b, 8 + 2 * wide * (turn - 1) + wide, wide));
        return v << (8 - wide) | v >> (2 * wide - 8);
    }
    if (mode == 5) return ff7_tex_low((int)ff7_tex_bits(b, 50, 8), (int)ff7_tex_bits(b, 58, 8));
    const int v = ff7_tex_low((int)ff7_tex_bits(b, 38, 6), (int)ff7_tex_bits(b, 44, 6));
    return v << 2 | v >> 4;
}

/* One block's 16 texels as RGBA8, row by row. */
typedef void (*ff7_tex_decode)(void *with, const uint8_t *block, uint8_t rgba[64]);

/* The lowest alpha of one level of width x height texels, or the first one under `enough`. A block whose endpoints go lower
 * than `enough` is decoded, and only the level's own texels count: encoders fill up the blocks at an edge, and the smallest
 * levels, with holes. Without a decoder the endpoints decide. A format not known, or too few bytes: 0. */
static inline int ff7_tex_alpha_low(int format, const void *data, size_t size, unsigned width, unsigned height, int enough, ff7_tex_decode decode, void *with)
{
    const uint8_t *d = (const uint8_t *)data;
    int low = 255;
    if (format == FF7_TEX_NO_ALPHA) return 255;
    if (format == FF7_TEX_UNKNOWN || !d) return 0;
    if (format == FF7_TEX_RGBA8) {
        const size_t n = (size_t)width * height;
        if (size / 4 < n) return 0;
        for (size_t i = 0; i < n && low >= enough; i++) low = ff7_tex_low(low, d[4 * i + 3]);
        return low;
    }
    const size_t step = format == FF7_TEX_BC1 ? 8 : 16;
    const unsigned across = (width + 3) / 4, down = (height + 3) / 4;
    if (size / step < (size_t)across * down) return 0;
    for (unsigned y = 0; y < down; y++)
        for (unsigned x = 0; x < across; x++, d += step) {
            int a = format == FF7_TEX_BC1 ? ff7_tex_bc1(d) : format == FF7_TEX_BC2 ? ff7_tex_bc2(d) : format == FF7_TEX_BC3 ? ff7_tex_bc3(d) : ff7_tex_bc7(d);
            if (a < enough && decode) {
                uint8_t rgba[64];
                decode(with, d, rgba);
                a = 255;
                for (unsigned i = 0; i < 16; i++) if (4 * x + i % 4 < width && 4 * y + i / 4 < height) a = ff7_tex_low(a, rgba[4 * i + 3]);
            }
            low = ff7_tex_low(low, a);
            if (low < enough) return low;
        }
    return low;
}
#endif
