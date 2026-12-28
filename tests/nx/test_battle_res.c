/* test_battle_res.c - src/host/ff7_battle_res.h (FF7_BATTLE_RES, FFNx nx-0048): the setting's text; which size a battle is drawn at, by console,
 * docked, Resolution, module, aspect, sizes and free memory; when the target changes; the turns of "alt"; and a scissor's edges at a size that is no
 * whole multiple of the game's. Built and run by tools/test_nx_pure.sh. */
#include <stdio.h>
#include "ff7_battle_res.h"

static int fails;
#define CHECK(c) do { if (!(c)) { fails++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static void test_text(void)
{
    int bad = 1;
    CHECK(ff7_battle_knob(NULL, FF7_BATTLE_SCREEN, &bad) == FF7_BATTLE_SCREEN && !bad);
    CHECK(ff7_battle_knob("", FF7_BATTLE_FULL, &bad) == FF7_BATTLE_FULL && !bad);
    CHECK(ff7_battle_knob("screen", FF7_BATTLE_FULL, &bad) == FF7_BATTLE_SCREEN && !bad);
    CHECK(ff7_battle_knob("full", FF7_BATTLE_SCREEN, &bad) == FF7_BATTLE_FULL && !bad);
    CHECK(ff7_battle_knob("alt", FF7_BATTLE_SCREEN, &bad) == FF7_BATTLE_ALT && !bad);
    static const char *const wrong[] = { "1", "0", "720", "Full", "screen ", "1280x720" };
    for (unsigned i = 0; i < sizeof wrong / sizeof wrong[0]; i++) {
        bad = 0;
        CHECK(ff7_battle_knob(wrong[i], FF7_BATTLE_SCREEN, &bad) == FF7_BATTLE_SCREEN && bad);
        bad = 0;
        CHECK(ff7_battle_knob(wrong[i], FF7_BATTLE_FULL, &bad) == FF7_BATTLE_FULL && bad);
    }
}

/* a Switch 1 in the hand, Resolution on Automatic, 16:9, in a battle; RGB10A2 and 32 bits of depth, plenty of memory */
static ff7_battle_in usual(void)
{
    const ff7_battle_in in = { FF7_BATTLE_SCREEN, 1, 0, 1, 1, 1708, 960, 1280, 8, 1600ll << 20 };
    return in;
}
static ff7_battle_in shape(int full_w, int view_w)
{
    ff7_battle_in in = usual();
    in.full_w = full_w;
    in.view_w = view_w;
    return in;
}

static int why;
static int is(ff7_battle_in in, int w, int h, int reason)
{
    why = -1;
    const ff7_battle_size s = ff7_battle_rule(&in, &why);
    if (s.w != w || s.h != h || why != reason) printf("  %dx%d why %d\n", s.w, s.h, why);
    return s.w == w && s.h == h && why == reason;
}

static void test_rule(void)
{
    ff7_battle_in in = usual();
    CHECK(is(in, 1280, 720, FF7_BATTLE_SMALL));                           /* the screen's own, not 1281 */
    in.knob = FF7_BATTLE_ALT;  CHECK(is(in, 1280, 720, FF7_BATTLE_SMALL));
    /* the other shapes: as wide as the picture is on the screen */
    CHECK(is(shape(1536, 1152), 1152, 720, FF7_BATTLE_SMALL));   /* 16:10 */
    CHECK(is(shape(1280, 960), 960, 720, FF7_BATTLE_SMALL));     /* 4:3 */
    CHECK(is(shape(1280, 1280), 1280, 720, FF7_BATTLE_SMALL));   /* stretched: the same target as 4:3's, shown on every column */
    /* everything else is as before */
    in = usual(); in.knob = FF7_BATTLE_FULL; CHECK(is(in, 1708, 960, FF7_BATTLE_ASKED));
    in = usual(); in.here = 0;               CHECK(is(in, 1708, 960, FF7_BATTLE_ELSEWHERE));
    in = usual(); in.docked = 1;             CHECK(is(in, 1708, 960, FF7_BATTLE_DOCKED));
    in = usual(); in.automatic = 0;          CHECK(is(in, 1708, 960, FF7_BATTLE_CHOSEN));
    in = usual(); in.battle = 0;             CHECK(is(in, 1708, 960, FF7_BATTLE_NOT_NOW));
    /* never larger: 1x, 720 lines exactly */
    in = usual(); in.full_w = 854; in.full_h = 480;  CHECK(is(in, 854, 480, FF7_BATTLE_NO_LARGER));
    in = usual(); in.full_w = 1281; in.full_h = 720; CHECK(is(in, 1281, 720, FF7_BATTLE_NO_LARGER));
    /* a larger Automatic one: still the screen's */
    in = usual(); in.full_w = 2562; in.full_h = 1440; CHECK(is(in, 1280, 720, FF7_BATTLE_SMALL));
    for (int w = 640; w < 6000; w++)   /* even, and never larger than the usual target or the picture on the screen */
        for (int view = 640; view <= 1281; view += 7) {
            in = shape(w, view);
            const ff7_battle_size s = ff7_battle_rule(&in, &why);
            CHECK(s.w % 2 == 0 && s.w <= w && s.w <= view && s.w + 2 > (w < view ? w : view) && s.h == 720);
            if (fails) return;
        }
    CHECK(ff7_battle_docked(1920, 1080) && !ff7_battle_docked(1280, 720));
}

/* The second target needs memory: with too little there is none, and the size said is the usual one */
static void test_memory(void)
{
    /* bytes a pixel: colour and depth, each as often as antialiasing takes a sample, and with it the colour once more, put together */
    CHECK(ff7_battle_pixel(4, 4, 1) == 8 && ff7_battle_pixel(8, 4, 1) == 12 && ff7_battle_pixel(12, 4, 1) == 16);
    CHECK(ff7_battle_pixel(4, 4, 2) == 20 && ff7_battle_pixel(4, 4, 4) == 36 && ff7_battle_pixel(4, 4, 16) == 132);
    const int64_t need = (512ll << 20) + 1280 * 720 * 8;
    ff7_battle_in in = usual();
    in.free_bytes = need;     CHECK(is(in, 1280, 720, FF7_BATTLE_SMALL));
    in.free_bytes = need - 1; CHECK(is(in, 1708, 960, FF7_BATTLE_NO_MEMORY));
    in.free_bytes = 0;        CHECK(is(in, 1708, 960, FF7_BATTLE_NO_MEMORY));
    in.free_bytes = -1;       CHECK(is(in, 1280, 720, FF7_BATTLE_SMALL));   /* the platform cannot tell */
    in = usual(); in.pixel = 36;   /* antialiasing 4x wants more */
    in.free_bytes = need; CHECK(is(in, 1708, 960, FF7_BATTLE_NO_MEMORY));
    in.free_bytes = (512ll << 20) + 1280 * 720 * 36; CHECK(is(in, 1280, 720, FF7_BATTLE_SMALL));
    in = usual(); in.knob = FF7_BATTLE_ALT; in.free_bytes = 1; CHECK(is(in, 1708, 960, FF7_BATTLE_NO_MEMORY));
    /* no second target wanted: its memory is no reason */
    in = usual(); in.free_bytes = 1; in.docked = 1;    CHECK(is(in, 1708, 960, FF7_BATTLE_DOCKED));
    in = usual(); in.free_bytes = 1; in.automatic = 0; CHECK(is(in, 1708, 960, FF7_BATTLE_CHOSEN));
    in = usual(); in.free_bytes = 1; in.here = 0;      CHECK(is(in, 1708, 960, FF7_BATTLE_ELSEWHERE));
}

static void test_changes(void)
{
    ff7_battle b;
    ff7_battle_start(&b, FF7_BATTLE_SCREEN);
    /* can: the second target is there. In a field nothing; at the battle's first free clear the small one; none within the battle; back after it */
    CHECK(!b.small && !ff7_battle_clear(&b, 1, 0, 1));
    CHECK(!ff7_battle_clear(&b, 1, 1, 0) && !b.small);    /* after a draw, in a skipped frame, between a capture and its copy */
    CHECK(ff7_battle_clear(&b, 1, 1, 1) && b.small);
    for (int i = 0; i < 2000; i++) CHECK(!ff7_battle_clear(&b, 1, 1, 1) && !ff7_battle_frame(&b, 16, 1));
    CHECK(!ff7_battle_clear(&b, 1, 0, 0) && b.small);
    CHECK(ff7_battle_clear(&b, 1, 0, 1) && !b.small);
    /* docked in a battle: the targets are made again, one only, and the usual one is in use; undocked: from the next clear */
    CHECK(ff7_battle_clear(&b, 1, 1, 1) && b.small);
    ff7_battle_targets_made(&b);
    CHECK(!b.small && !ff7_battle_clear(&b, 0, 1, 1) && !b.small);
    ff7_battle_targets_made(&b);
    CHECK(ff7_battle_clear(&b, 1, 1, 1) && b.small);
    ff7_battle_start(&b, FF7_BATTLE_FULL);
    CHECK(!ff7_battle_clear(&b, 1, 1, 1) && !ff7_battle_frame(&b, 100, 1));
}

static void test_alt(void)
{
    ff7_battle b;
    ff7_battle_start(&b, FF7_BATTLE_ALT);
    int n = 0;
    CHECK(!ff7_battle_clear(&b, 1, 1, 1));                        /* the usual size first */
    for (int i = 0; i < 1000; i++) CHECK(!ff7_battle_frame(&b, 100, 0));   /* out of battle, or nothing drawn: no turn */
    for (; !ff7_battle_frame(&b, 100, 1); n++) CHECK(!ff7_battle_clear(&b, 1, 1, 1));
    CHECK(n == 99 && !b.small);
    CHECK(ff7_battle_clear(&b, 1, 1, 1) && b.small);
    CHECK(ff7_battle_clear(&b, 1, 0, 1) && !b.small);              /* the battle ends within the small one's turn */
    CHECK(ff7_battle_clear(&b, 1, 1, 1) && b.small);              /* and the next one goes on with it */
    while (!ff7_battle_frame(&b, 100, 1)) { }
    CHECK(ff7_battle_clear(&b, 1, 1, 1) && !b.small);
}

/* A scissor is kept in the game's units and becomes pixels when it is used */
static void test_edges(void)
{
    /* a whole multiple: as FFNx's own v * size / units, for every value a scissor can have (negative ones wrap in 16 bits there) */
    static const int units[] = { 640, 768, 854 };
    for (int u = 0; u < 3; u++)
        for (int k = 1; k <= 8; k++)
            for (int v = -32768; v < 65536; v += 7)
                if (ff7_battle_first(v, units[u] * k, units[u]) != v * k || ff7_battle_end(v, units[u] * k, units[u]) != v * k) { CHECK(!"whole"); return; }
    /* 1.5 and 1280 of 854: every pixel whose centre lies in the rectangle or on its edge is in, no other */
    static const int of[][2] = { { 720, 480 }, { 960, 640 }, { 1152, 768 }, { 1280, 854 } };
    for (int i = 0; i < 4; i++)
        for (int a = -of[i][1]; a < of[i][1]; a++)   /* and from left of the picture, or above it */
            for (int b = a + 1; b <= of[i][1]; b += 3) {
                const int s = of[i][0], u = of[i][1], first = ff7_battle_first(a, s, u), end = ff7_battle_end(b, s, u);
                const int in_first = (2 * first + 1) * u >= 2 * a * s, before = (2 * first - 1) * u < 2 * a * s;
                const int in_last = (2 * end - 1) * u <= 2 * b * s, after = (2 * end + 1) * u > 2 * b * s;
                if (!in_first || !before || !in_last || !after || end <= first) { printf("  %d..%d at %d/%d: %d..%d\n", a, b, s, u, first, end); CHECK(!"edge"); return; }
            }
    /* the 4:3 part of the wide picture: FFNx's own rounding leaves out its last column */
    CHECK(ff7_battle_first(107, 1280, 854) == 160 && ff7_battle_end(747, 1280, 854) == 1120);
    CHECK(107 * 1280 / 854 + 640 * 1280 / 854 == 1119);
}

/* What bgfx makes of a scissor: it keeps the place as int16_t and the length as uint16_t, cuts it to the target, and skips the draw when nothing is left */
static int bgfx_drawn(ff7_battle_span s, int target, int *from)
{
    const int at = (int16_t)(uint16_t)s.at, len = (uint16_t)s.len, end = at + len < target ? at + len : target;
    *from = at > 0 ? at : 0;
    return end > *from ? end - *from : 0;
}

static void test_spans(void)
{
    int from;
    static const int of[][2] = { { 720, 480 }, { 960, 640 }, { 1152, 768 }, { 1280, 854 } };
    for (int i = 0; i < 4; i++) {
        const int s = of[i][0], u = of[i][1];
        /* nothing in the game's units is nothing in pixels, at an odd place and at an even one */
        for (int at = -40; at < u; at++) {
            CHECK(ff7_battle_scissor((uint16_t)at, 0, s, u).len == 0);
            CHECK(bgfx_drawn(ff7_battle_scissor((uint16_t)at, 0, s, u), s, &from) == 0);
            CHECK(ff7_battle_scissor((uint16_t)at, 1, s, u).len > 0);
        }
        /* a place below zero, which the renderer keeps in 16 bits: the part in the picture is drawn, from its edge */
        CHECK(bgfx_drawn(ff7_battle_scissor((uint16_t)-10, 110, s, u), s, &from) == ff7_battle_end(100, s, u) && from == 0);
        CHECK(bgfx_drawn(ff7_battle_scissor((uint16_t)-11, 111, s, u), s, &from) == ff7_battle_end(100, s, u) && from == 0);
        CHECK(bgfx_drawn(ff7_battle_scissor((uint16_t)-10, 10, s, u), s, &from) == 0);   /* it ends where the picture starts */
    }
    /* a whole multiple: what FFNx gave bgfx, v * size / units in 16 bits, for every place and length */
    static const int units[] = { 480, 640, 768, 854 };
    for (int n = 0; n < 4; n++)
        for (int k = 1; k <= 8; k++)
            for (int at = -1000; at < 3000; at += 3)
                for (int len = 0; len < 2000; len += 13) {
                    const ff7_battle_span p = ff7_battle_scissor((uint16_t)at, (uint16_t)len, units[n] * k, units[n]);
                    if ((uint16_t)p.at != (uint16_t)((uint16_t)at * k) || (uint16_t)p.len != (uint16_t)(len * k)) { CHECK(!"as before"); return; }
                }
}

int main(void)
{
    test_text();
    test_rule();
    test_memory();
    test_changes();
    test_alt();
    test_edges();
    test_spans();
    if (fails) { printf("test_battle_res: %d failure(s)\n", fails); return 1; }
    printf("test_battle_res: ok\n");
    return 0;
}
