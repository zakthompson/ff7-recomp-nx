/* test_scene_format.c - src/host/ff7_scene_format.h (FF7_SCENE_FORMAT, FFNx nx-0047): the setting's text, the turns of "alt", and when the
 * other target may take over; what a console draws with (its default, the fallback); and FF7_GPU_PASSES' setting (src/host/ff7_perf.h). Built and run by tools/test_nx_pure.sh. */
#include <stdio.h>
#include "ff7_perf.h"
#include "ff7_scene_format.h"

static int fails;
#define CHECK(c) do { if (!(c)) { fails++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static void test_text(void)
{
    int bad = 1;
    CHECK(ff7_scene_format(NULL, &bad) == FF7_SCENE_ASIS && !bad);
    CHECK(ff7_scene_format("", &bad) == FF7_SCENE_ASIS && !bad);
    CHECK(ff7_scene_format("rgba16", &bad) == FF7_SCENE_RGBA16 && !bad);
    CHECK(ff7_scene_format("rgb10a2", &bad) == FF7_SCENE_RGB10A2 && !bad);
    CHECK(ff7_scene_format("alt", &bad) == FF7_SCENE_ALT && !bad);
    static const char *const wrong[] = { "1", "0", "RGB10A2", "rgba16f", "alt ", "rgba8" };
    for (unsigned i = 0; i < sizeof wrong / sizeof wrong[0]; i++) {
        bad = 0;
        CHECK(ff7_scene_format(wrong[i], &bad) == FF7_SCENE_ASIS && bad);   /* as unset, and said */
    }
}

/* The format in use: `def` is the build's own, RGB10A2 on Switch 1 and FFNx's own choice (ASIS) elsewhere */
static int why;   /* the setting's */
static int why_def;   /* the default's, where the setting is refused */
static int choose(const char *e, int def, int here, int hdr, int rgba16, int rgb10a2)
{
    const ff7_scene_gpu g = { here, hdr, rgba16, rgb10a2 };
    why = why_def = -1;
    return ff7_scene_choose(e, def, &g, &why, &why_def);
}

static void test_choose(void)
{
    enum { S1 = FF7_SCENE_RGB10A2, REST = FF7_SCENE_ASIS };
    /* Switch 1: unset or empty is RGB10A2, and the other values as they were */
    CHECK(choose(NULL, S1, 1, 0, 1, 1) == FF7_SCENE_RGB10A2 && why == FF7_SCENE_OK);
    CHECK(choose("", S1, 1, 0, 1, 1) == FF7_SCENE_RGB10A2 && why == FF7_SCENE_OK);
    CHECK(choose("rgba16", S1, 1, 0, 1, 1) == FF7_SCENE_RGBA16 && why == FF7_SCENE_OK);
    CHECK(choose("rgb10a2", S1, 1, 0, 1, 1) == FF7_SCENE_RGB10A2 && why == FF7_SCENE_OK);
    CHECK(choose("alt", S1, 1, 0, 1, 1) == FF7_SCENE_ALT && why == FF7_SCENE_OK);
    CHECK(choose("rgba8", S1, 1, 0, 1, 1) == FF7_SCENE_RGB10A2 && why == FF7_SCENE_BAD);
    /* a GPU that cannot draw into RGB10A2, or HDR: FFNx's own choice, with the reason */
    CHECK(choose(NULL, S1, 1, 0, 1, 0) == FF7_SCENE_ASIS && why == FF7_SCENE_NO_RGB10A2);
    CHECK(choose("rgb10a2", S1, 1, 0, 1, 0) == FF7_SCENE_ASIS && why == FF7_SCENE_NO_RGB10A2);
    CHECK(choose("alt", S1, 1, 0, 1, 0) == FF7_SCENE_ASIS && why == FF7_SCENE_NO_RGB10A2);
    CHECK(choose("rgba8", S1, 1, 0, 1, 0) == FF7_SCENE_ASIS && why == FF7_SCENE_BAD && why_def == FF7_SCENE_NO_RGB10A2);   /* both are said */
    CHECK(choose("rgba8", S1, 1, 1, 1, 1) == FF7_SCENE_ASIS && why == FF7_SCENE_BAD && why_def == FF7_SCENE_HDR);
    CHECK(choose("rgba8", S1, 1, 0, 1, 1) == FF7_SCENE_RGB10A2 && why == FF7_SCENE_BAD && why_def == FF7_SCENE_OK);
    CHECK(choose(NULL, S1, 1, 0, 1, 0) == FF7_SCENE_ASIS && why_def == FF7_SCENE_OK);      /* the reason is the default's own: said once */
    CHECK(choose("rgb10a2", S1, 1, 0, 1, 0) == FF7_SCENE_ASIS && why_def == FF7_SCENE_OK);   /* the same reason twice: once */
    CHECK(choose("rgba16", S1, 1, 0, 1, 0) == FF7_SCENE_RGBA16 && why == FF7_SCENE_OK);
    CHECK(choose(NULL, S1, 1, 1, 1, 1) == FF7_SCENE_ASIS && why == FF7_SCENE_HDR);
    /* no RGBA16: what is left is the default */
    CHECK(choose("rgba16", S1, 1, 0, 0, 1) == FF7_SCENE_RGB10A2 && why == FF7_SCENE_NO_RGBA16);
    CHECK(choose("alt", S1, 1, 0, 0, 1) == FF7_SCENE_RGB10A2 && why == FF7_SCENE_NO_RGBA16);
    CHECK(choose(NULL, S1, 1, 0, 0, 1) == FF7_SCENE_RGB10A2 && why == FF7_SCENE_OK);
    /* every other build: FFNx's own choice, whatever the GPU can do */
    for (int m = 0; m < 16; m++) {
        CHECK(choose(NULL, REST, m & 1, m >> 1 & 1, m >> 2 & 1, m >> 3) == FF7_SCENE_ASIS && why == FF7_SCENE_OK);
        CHECK(choose("rgba8", REST, m & 1, m >> 1 & 1, m >> 2 & 1, m >> 3) == FF7_SCENE_ASIS && why == FF7_SCENE_BAD);
    }
    CHECK(choose("rgb10a2", REST, 0, 0, 1, 1) == FF7_SCENE_ASIS && why == FF7_SCENE_ELSEWHERE);
    CHECK(choose("alt", REST, 0, 0, 1, 1) == FF7_SCENE_ASIS && why == FF7_SCENE_ELSEWHERE);
    CHECK(choose("alt", REST, 1, 0, 1, 1) == FF7_SCENE_ALT && why == FF7_SCENE_OK);   /* the headless tests' */
}

static void test_fixed(void)
{
    static const int knob[] = { FF7_SCENE_ASIS, FF7_SCENE_RGBA16, FF7_SCENE_RGB10A2 };
    for (int k = 0; k < 3; k++) {
        ff7_scene s;
        ff7_scene_start(&s, knob[k]);
        CHECK(s.format == knob[k]);
        for (int i = 0; i < 2000; i++) {
            CHECK(!ff7_scene_clear(&s, 0, 0));
            CHECK(!ff7_scene_frame(&s, 16, 1));
        }
        CHECK(s.format == knob[k]);
    }
}

static void test_alt(void)
{
    ff7_scene s;
    ff7_scene_start(&s, FF7_SCENE_ALT);
    CHECK(s.format == FF7_SCENE_RGBA16);   /* as today first */
    int n = 0;
    for (; !ff7_scene_frame(&s, 100, 1); n++) CHECK(!ff7_scene_clear(&s, 0, 0));
    CHECK(n == 99);                        /* 10 s of drawn frames */
    CHECK(s.format == FF7_SCENE_RGBA16);   /* due, but this frame's picture is in the old target: the quick menu may show it again */
    CHECK(!ff7_scene_clear(&s, 1, 0));     /* a clear after a draw: what was drawn would be lost */
    CHECK(!ff7_scene_clear(&s, 0, 1));     /* a frame the speed booster does not show */
    ff7_scene_capture_made(&s);            /* a capture's texture has the old target's format until it is filled */
    CHECK(!ff7_scene_clear(&s, 0, 0));
    ff7_scene_capture_made(&s);
    ff7_scene_capture_filled(&s);
    CHECK(!ff7_scene_clear(&s, 0, 0));
    ff7_scene_capture_filled(&s);
    CHECK(ff7_scene_clear(&s, 0, 0) && s.format == FF7_SCENE_RGB10A2);
    CHECK(!ff7_scene_clear(&s, 0, 0));     /* once */
    /* frames without a draw do not count; a held game counts as one frame of 100 ms */
    for (int i = 0; i < 1000; i++) CHECK(!ff7_scene_frame(&s, 100, 0));
    CHECK(!ff7_scene_frame(&s, 60000, 1));
    for (n = 1; !ff7_scene_frame(&s, 100, 1); n++) { }
    CHECK(n == 99 && ff7_scene_clear(&s, 0, 0) && s.format == FF7_SCENE_RGBA16);
    /* a capture made and never filled holds the change back for its own frame only; one filled that was not made is no harm */
    ff7_scene_capture_filled(&s);
    ff7_scene_capture_made(&s);
    while (!ff7_scene_frame(&s, 100, 1)) { }
    CHECK(ff7_scene_clear(&s, 0, 0) && s.format == FF7_SCENE_RGB10A2);
    /* no clear for a whole turn (a screen that never clears): the change is not made up for */
    while (!ff7_scene_frame(&s, 100, 1)) { }
    while (!ff7_scene_frame(&s, 100, 1)) { }
    CHECK(!ff7_scene_clear(&s, 0, 0) && s.format == FF7_SCENE_RGB10A2);
}

static void test_passes(void)
{
    CHECK(ff7r_passes_choose(NULL, 1, 1) == FF7R_PASSES_OFF && ff7r_passes_choose("", 1, 1) == FF7R_PASSES_OFF);
    CHECK(ff7r_passes_choose("0", 0, 0) == FF7R_PASSES_OFF);
    CHECK(ff7r_passes_choose("1", 1, 1) == FF7R_PASSES_ON);
    CHECK(ff7r_passes_choose("1", 0, 1) == FF7R_PASSES_NO_PERF);
    CHECK(ff7r_passes_choose("1", 1, 0) == FF7R_PASSES_NO_TIMERS && ff7r_passes_choose("1", 0, 0) == FF7R_PASSES_NO_TIMERS);
    CHECK(ff7r_passes_choose("alt", 1, 1) == FF7R_PASSES_BAD && ff7r_passes_choose("11", 1, 1) == FF7R_PASSES_BAD);
}

int main(void)
{
    test_text();
    test_choose();
    test_fixed();
    test_alt();
    test_passes();
    if (fails) { printf("test_scene_format: %d failure(s)\n", fails); return 1; }
    printf("test_scene_format: ok\n");
    return 0;
}
