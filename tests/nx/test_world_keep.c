/* src/host/ff7_world_keep.h: may a kept external world mesh be used again, and is there room to keep it (FF7_WORLDMESH_KEEP,
 * patches/ffnx/nx-0031). */
#include "ff7_world_keep.h"
#include <limits.h>
#include <stdio.h>
#include <string.h>

static int g_checks;
#define CHECK(c, ...) do { g_checks++; if (!(c)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); return 1; } } while (0)
#define MB(n) ((uint64_t)(n) << 20)

/* ---- the key ---- */
static int files_are(int type, int progress, const char *want)
{
    ff7_wk_key k;
    char got[200] = "";
    ff7_wk_ask(&k, type, progress, 0);
    for (int i = 0; i < k.files; i++) { strcat(got, i ? " " : ""); strcat(got, k.file[i]); }
    if (strcmp(got, want)) printf("type %d progress %d: '%s'\n", type, progress, got);
    return !strcmp(got, want);
}
static int test_key(void)
{
    /* the names FFNx builds: the map's, and on the overworld one of two files for each of four story steps */
    CHECK(files_are(0, 0, "wm0 wm0_0_0 wm0_1_0 wm0_2_0 wm0_3_0"), "the start");
    CHECK(files_are(0, 1, "wm0 wm0_0_1 wm0_1_0 wm0_2_0 wm0_3_0"), "step 1");
    CHECK(files_are(0, 2, "wm0 wm0_0_1 wm0_1_1 wm0_2_0 wm0_3_0"), "step 2");
    CHECK(files_are(0, 3, "wm0 wm0_0_1 wm0_1_1 wm0_2_1 wm0_3_0"), "step 3");
    CHECK(files_are(0, 4, "wm0 wm0_0_1 wm0_1_1 wm0_2_1 wm0_3_1"), "step 4");
    CHECK(files_are(2, 4, "wm2") && files_are(3, 0, "wm3"), "the other maps have one file");
    CHECK(files_are(INT_MIN, 0, "wm-2147483648"), "any number fits");

    /* every pair of maps, steps and settings: the same exactly when the files and the settings are */
    for (int a = 0; a < 4 * 8 * 4; a++)
        for (int b = 0; b < 4 * 8 * 4; b++) {
            const int ta = a / 32, tb = b / 32, pa = a / 4 % 8 - 1, pb = b / 4 % 8 - 1, ra = a % 4, rb = b % 4;
            ff7_wk_key x, y;
            memset(&x, 0x55, sizeof x);
            memset(&y, 0xAA, sizeof y);          /* what a key does not say must not count */
            ff7_wk_ask(&x, ta, pa, ra);
            ff7_wk_ask(&y, tb, pb, rb);
            const int ca = pa < 0 ? 0 : pa > 4 ? 4 : pa, cb = pb < 0 ? 0 : pb > 4 ? 4 : pb;
            const int want = ta != tb ? FF7_WK_MAP : ta == 0 && ca != cb ? FF7_WK_STORY : ra != rb ? FF7_WK_SETTINGS : FF7_WK_SAME;
            CHECK(ff7_wk_change(&x, &y) == want, "map %d step %d settings %d -> map %d step %d settings %d: %d, not %d", ta, pa, ra, tb, pb, rb, ff7_wk_change(&x, &y), want);
        }
    ff7_wk_key none = {0}, now;
    ff7_wk_ask(&now, 0, 0, 0);
    CHECK(ff7_wk_change(&none, &now) != FF7_WK_SAME, "a key never made is no mesh's");
    for (int i = 0; i <= FF7_WK_SOURCE; i++)
        for (int j = 0; j < i; j++) CHECK(strcmp(ff7_wk_change_name(i), ff7_wk_change_name(j)), "%d and %d are said with the same words", i, j);
    return 0;
}

/* ---- the room ---- */
static int test_room(void)
{
    ff7_wk_memory m = { (int64_t)MB(1434), MB(90), 360, 4096 - 900 };
    CHECK(ff7_wk_room(&m, 0) == FF7_WK_ROOM, "the console's usual memory");
    m.free_bytes = (int64_t)(FF7_WK_RESERVE + MB(90));
    CHECK(ff7_wk_room(&m, 0) == FF7_WK_ROOM, "the reserve and a second mesh, to the byte");
    CHECK(ff7_wk_room(&m, 1) == FF7_WK_SHORT_MEMORY, "one byte more is coming");
    m.free_bytes--;
    CHECK(ff7_wk_room(&m, 0) == FF7_WK_SHORT_MEMORY, "one byte less is free");
    m.free_bytes = 0;
    CHECK(ff7_wk_room(&m, 0) == FF7_WK_SHORT_MEMORY && ff7_wk_room(&m, UINT64_MAX) == FF7_WK_SHORT_MEMORY, "nothing free; sizes that overflow");
    m.free_bytes = -1;
    CHECK(ff7_wk_room(&m, MB(4000)) == FF7_WK_ROOM, "a platform that cannot tell");
    m.free_bytes = (int64_t)MB(1434);
    m.handles_left = 360 + FF7_WK_HANDLES;
    CHECK(ff7_wk_room(&m, 0) == FF7_WK_ROOM, "texture numbers for a second mesh and the reserve");
    m.handles_left--;
    CHECK(ff7_wk_room(&m, 0) == FF7_WK_SHORT_HANDLES, "one fewer");
    m.free_bytes = -1;
    CHECK(ff7_wk_room(&m, 0) == FF7_WK_SHORT_HANDLES, "they are counted on every platform");
    m.kept = UINT64_MAX;
    m.free_bytes = INT64_MAX;
    CHECK(ff7_wk_room(&m, 0) == FF7_WK_SHORT_MEMORY, "a mesh of any size");

    /* as the memory runs out, the kept textures go first, by exactly their size, whatever else is there */
    static const uint64_t meshes[] = { 0, MB(39), MB(200) }, sizes[] = { 1, MB(5), MB(64) }, comings[] = { 0, MB(20) };
    for (int a = 0; a < 3; a++) for (int b = 0; b < 3; b++) for (int c = 0; c < 2; c++) {
        const uint64_t mesh_goes = FF7_WK_RESERVE + meshes[a] + comings[c], textures_go = mesh_goes + sizes[b];
        CHECK(!ff7_wk_textures_go((int64_t)textures_go, meshes[a], sizes[b], comings[c]), "room for all");
        CHECK(ff7_wk_textures_go((int64_t)textures_go - 1, meshes[a], sizes[b], comings[c]), "a byte less: the textures go");
        const ff7_wk_memory then = { (int64_t)textures_go - 1, meshes[a], 0, UINT32_MAX };
        CHECK(ff7_wk_room(&then, comings[c]) == FF7_WK_ROOM, "and the mesh stays");
    }
    CHECK(!ff7_wk_textures_go(0, MB(39), 0, 0), "none kept: nothing to give");
    CHECK(!ff7_wk_textures_go(-1, 0, MB(64), MB(20)), "a platform that cannot tell");
    CHECK(ff7_wk_enough(MB(90), MB(16)) == (int64_t)(FF7_WK_RESERVE + MB(106)) && ff7_wk_enough(UINT64_MAX, 5) == INT64_MAX, "what is asked for");
    /* the answer is the same whether the platform tells all that is free or stops at `enough` */
    for (uint64_t f = 0; f < MB(2048); f += MB(7)) {
        ff7_wk_memory a = { (int64_t)f, MB(33), 10, 4000 }, b = a;
        const int64_t enough = ff7_wk_enough(a.kept, MB(5));
        if (b.free_bytes > enough) b.free_bytes = enough;
        CHECK(ff7_wk_room(&a, MB(5)) == ff7_wk_room(&b, MB(5)), "%llu MB free", (unsigned long long)(f >> 20));
    }

    CHECK(ff7_wk_pages(0) == 0 && ff7_wk_pages(1) == 4096 && ff7_wk_pages(4096) == 4096 && ff7_wk_pages(4097) == 8192, "whole pages");
    return 0;
}

/* ---- when it is looked at again ---- */
static int test_due(void)
{
    ff7_wk_watch w = {0};
    int asked = 0, last = -1;
    for (int frame = 0; frame < 300; frame++)
        if (ff7_wk_due(&w, 0, 1)) {
            CHECK(last < 0 || frame - last == FF7_WK_FRAMES, "%d frames apart", frame - last);
            last = frame;
            asked++;
        }
    CHECK(asked == 300 / FF7_WK_FRAMES, "%d times in 300 frames", asked);
    /* many textures in one frame: never more than FF7_WK_BYTES made without a look */
    memset(&w, 0, sizeof w);
    uint64_t since = 0;
    for (int i = 0; i < 5000; i++) {
        const uint64_t size = (uint64_t)(i * 7919 % 900) << 10;
        if (ff7_wk_due(&w, size, 0)) since = 0;
        else since += size;
        CHECK(since < FF7_WK_BYTES, "%llu bytes unseen", (unsigned long long)since);
    }
    memset(&w, 0, sizeof w);
    CHECK(!ff7_wk_due(&w, FF7_WK_BYTES - 1, 0) && ff7_wk_due(&w, 1, 0), "at that many, to the byte");
    CHECK(!ff7_wk_due(&w, 1, 0), "then it counts anew");
    for (int i = 0; i < 1000; i++) CHECK(!ff7_wk_due(&w, 1, 0), "small textures are no frames");
    CHECK(ff7_wk_due(&w, FF7_WK_BYTES, 0), "a big one is looked at before it is made");
    CHECK(ff7_wk_due(&w, UINT64_MAX, 0) && ff7_wk_due(&w, UINT64_MAX, 0), "of any size");
    return 0;
}

int main(void)
{
    if (test_key() || test_room() || test_due()) return 1;
    printf("test_world_keep: ok (%d checks)\n", g_checks);
    return 0;
}
