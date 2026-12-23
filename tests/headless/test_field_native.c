/* test_field_native.c - src/host/ff7_field_native.c (FF7_FIELD_NATIVE) against the lifted functions it replaces, on the
 * game's own image in guest memory (no FFNx attached).
 *
 * Every case runs twice from one state, lifted and native, and everything the game can read afterwards must be the same: the
 * registers, the flags, the x87 stack, the image's data, the page lists, the pages' objects and vertices, the caller's stack and
 * the dead stack below esp. Inputs: the background tiles of every field in the install's own flevel.lgp, and random ones: any
 * coordinates (not-a-numbers too), empty, full and overfull pages, pages the game does not have, missing polygon sets, and
 * vertices or palette bytes laid over what they are made from. Then the code checks, and the knob with its turns.
 *
 * usage: ff7_field_native_test <game dir> [random cases, default 3000]
 * Built with the headless runner (tests/headless/CMakeLists.txt); a step of tools/nx_check.sh. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#include "recomp_types.h"
#include "win32hle.h"
#include "host.h"
#include "guest_alloc.h"
#include "ff7_hle.h"
#include "lzs.h"
#include "ff7_native.h"
#include "ff7_field_native.h"
#include "ff7_matrix_native.h"
#include "../../src/nx/nx_perf.h"

int  ff7_override_install(uint32_t va, uint32_t target);
void ff7_override_remove(uint32_t va);
int  ff7_override_active(uint32_t va);
int  ff7_callsite_install(uint32_t site, uint32_t target, uint32_t orig);
void ff7_callsite_remove(uint32_t site);
uint32_t ff7_override_native(recomp_func_t f);

/* what the runtime wants of its host program: the headless runner's own (its main is not run) */
#define main headless_main
#include "../../src/host/ff7_headless_main.c"
#undef main

static int g_fails;
#define CHECK(c, ...) do { if (!(c)) { if (g_fails++ < 40) { printf("FAIL %s:%d: %s: ", __FILE__, __LINE__, #c); printf(__VA_ARGS__); printf("\n"); } } } while (0)

/* ---- random numbers (fixed seed: the same cases every run) ---- */
static uint64_t g_r = 0x9E3779B97F4A7C15ull;
static uint32_t rnd(void) { g_r ^= g_r << 13; g_r ^= g_r >> 7; g_r ^= g_r << 17; return (uint32_t)(g_r >> 21); }
static int32_t  ri(int32_t lo, int32_t hi) { return lo + (int32_t)(rnd() % (uint32_t)(hi - lo + 1)); }
static float    rf(float lo, float hi) { return lo + (hi - lo) * (float)(rnd() & 0xFFFFFF) / 16777215.0f; }
/* Now and then a value no tile has. One kind of not-a-number a case: of two in one sum the processor keeps the first, and the
 * compilers of the lift and of this file may each turn a sum round. */
static uint32_t g_nan;
static float any(float lo, float hi)
{
    const uint32_t odd[8] = { g_nan, g_nan, 0x7F800000u, 0xFF800000u, 0x00000001u, 0x80000000u, 0x7F7FFFFFu, 0x4B800001u };
    float f = rf(lo, hi);
    if (!(rnd() & 63)) memcpy(&f, &odd[rnd() & 7], 4);
    return f;
}

/* ---- guest memory: the image's data, and a block of our own ---- */
#define PAGES 42u
#define LIST_SIZE 0x1804u
#define OWN_SIZE 0x00500000u
static uint32_t OWN;
#define STACK_TOP (OWN + 0x10000u)
#define GAME     (OWN + 0x10000u)    /* what 0xDB2BB8 points to */
#define HANDLES  (OWN + 0x12000u)    /* 42 pages' objects, 0x40 apart */
#define SETS     (OWN + 0x14000u)    /* their polygon sets, 0x100 apart, each with its group at +0xC0 */
#define FRAME    (OWN + 0x17000u)    /* the sets' frame number */
#define PALS     (OWN + 0x18000u)    /* palette bytes, 0x800 a page */
#define LISTS    (OWN + 0x30000u)    /* what 0xD00050 points to; 20 more pages after it */
#define VERTS    (OWN + 0x100000u)   /* 0x18000 a page: 768 tiles */
#define R32(a) (*G2HT(uint32_t, (a)))
#define R16(a) (*G2HT(uint16_t, (a)))
#define RF(a)  (*G2HT(float, (a)))
#define VERTS_FN 0x006465FBu
#define TILE_FN  0x006464BAu
#define TILES_CALL 0x0063A6D4u

static ff7_native_ranges g_ranges;   /* our block (the stack is in it) and the image's data: every 16th time all of it */
static ff7_native_state g_s0, g_lift;
static long g_same, g_tiles, g_quads;

static void differs(const char *what, uint32_t va)
{
    const int d = ff7_native_differs(&g_lift, &g_ranges, g_ranges.n, 0, 0, 1, "[test]", va, "", g_fails < 20);
    CHECK(!d, "%s: 0x%08X", what, va);
    g_same += !d;
}

static void machine_random(void)
{
    uint32_t *const r[7] = { &g_eax, &g_ecx, &g_edx, &g_ebx, &g_ebp, &g_esi, &g_edi };
    for (int i = 0; i < 7; i++) *r[i] = rnd();
    g_flag_k = FK_CMP; g_flag_a = rnd(); g_flag_b = rnd(); g_flag_cf = rnd() & 1;
    for (int i = 0; i < 8; i++) { g_st[i] = rf(-9.0f, 9.0f); g_st_i64[i] = rnd(); }
    g_fp_top = ri(0, 2);
    g_esp = STACK_TOP - 0x400u - (rnd() & 0x3Cu);
}

static void ranges(int all)
{
    g_ranges = all ? (ff7_native_ranges){ { { 0x007B6000u, 0x00F6F000u }, { OWN, OWN + OWN_SIZE } }, 2 }
                   : (ff7_native_ranges){ { { 0x00CFF000u, 0x00D01000u }, { OWN, OWN + OWN_SIZE } }, 2 };
}

/* the pages' objects as the field's loading leaves them */
static void pages_ready(int odd)
{
    for (uint32_t a = OWN; a < STACK_TOP; a += 4) R32(a) = 0xA5A5A5A5u;
    R32(0x00DB2BB8) = GAME;
    R32(GAME + 0xA90) = rnd() & 1; R32(GAME + 0xA98) = (rnd() & 3) == 0;
    R32(0x00D00050) = LISTS;
    R32(0x00CFF204) = (uint32_t)(odd && !(rnd() & 7) ? (int32_t)rnd() : ri(-200, 200)); R32(0x00CFF208) = (uint32_t)ri(-200, 200);
    RF(0x00CFF21C) = odd ? rf(-64.0f, 64.0f) : rnd() & 1 ? 32.0f : 16.0f;
    R32(0x00906A70) = odd ? rnd() & ~0x40000000u : 0xFFFFFFFFu;   /* the vertices' colour: a number too, where it lands on a nudge */
    R32(FRAME) = 7;
    for (uint32_t p = 0; p < PAGES; p++) {
        const uint32_t h = HANDLES + p * 0x40u, s = SETS + p * 0x100u, g = s + 0xC0u;
        memset(G2H(h), 0, 0x40); memset(G2H(s), 0, 0x100);
        R32(0x00CFFC70 + 4 * p) = h;
        R32(h + 8) = odd && !(rnd() & 31) ? 0 : s;
        R16(h + 0x18) = (uint16_t)(rnd() & 1); R16(h + 0x1A) = (uint16_t)ri(0, 3);
        R32(s + 0x30) = FRAME; R32(s + 0x38) = 4; R32(s + 0x3C) = 6; R32(s + 0x40) = 0x80; R32(s + 0x44) = 12;
        R32(s + 0x50) = 1024; R32(s + 0x54) = 7; R32(s + 0x80) = VERTS + p * 0x18000u; R32(s + 0x84) = 0; R32(s + 0x88) = PALS + p * 0x800u; R32(s + 0x8C) = g;
    }
}

/* ---- the tile function, as FFNx's layer functions call it, both ways ---- */
typedef struct { float f[5]; uint32_t palette, page; } tile_t;
static tile_t *g_t;
static uint32_t g_nt;

/* src/ffnx_bridge/guest_abi.h call_va: every register and the x87 stack's values are kept */
static void lifted_tile(const tile_t *t)
{
    const uint32_t s[8] = { g_eax, g_ecx, g_edx, g_esp, g_ebx, g_esi, g_edi, g_ebp };
    double st[8];
    const int top = g_fp_top;
    memcpy(st, g_st, sizeof st);
    g_esp -= 28u; memcpy(G2H(g_esp), t, 28);
    g_esp -= 4u; R32(g_esp) = RECOMP_RETADDR;
    recomp_lookup(TILE_FN)();
    g_eax = s[0]; g_ecx = s[1]; g_edx = s[2]; g_esp = s[3]; g_ebx = s[4]; g_esi = s[5]; g_edi = s[6]; g_ebp = s[7];
    memcpy(g_st, st, sizeof st); g_fp_top = top;
}

/* the g_nt tiles into the lists; refused: how many the native one must leave to the game's (-1: any) */
static void both_tiles(const char *what, long refused)
{
    ff7_native_take(&g_s0, &g_ranges);
    for (uint32_t i = 0; i < g_nt; i++) lifted_tile(&g_t[i]);
    ff7_native_take(&g_lift, &g_ranges);
    ff7_native_put(&g_s0, &g_ranges);
    CHECK(ff7_field_native_arm() == (FF7_FN_VERTS | FF7_FN_TILE), "%s: not native", what);
    ff7_tile_run run;
    CHECK(ff7_field_tiles_begin(&run, 0x00646000u) == 0, "%s: tiles for another function taken", what);
    CHECK(ff7_field_tiles_begin(&run, TILE_FN) == 1, "%s: the layer refused", what);
    long left = 0;
    for (uint32_t i = 0; i < g_nt; i++) {
        const tile_t *t = &g_t[i];
        if (!ff7_field_tile(&run, t->f[0], t->f[1], t->f[2], t->f[3], t->f[4], t->palette, t->page)) { lifted_tile(t); left++; }
    }
    ff7_field_tiles_end(&run);
    ff7_field_native_disarm();
    CHECK(ff7_field_tiles_begin(&run, TILE_FN) == 0, "%s: a layer taken outside of the tile function", what);
    CHECK(refused < 0 || left == refused, "%s: %ld tiles left to the game's function, not %ld", what, left, refused);
    differs(what, TILE_FN);
    g_tiles += g_nt;
}

/* the lists into vertices */
static void both_verts(const char *what)
{
    const recomp_func_t f = recomp_lookup(VERTS_FN);
    g_esp -= 4u; R32(g_esp) = RECOMP_RETADDR;
    for (uint32_t p = 0; p < PAGES; p++) { const int32_t n = (int32_t)R32(LISTS + p * LIST_SIZE); if (n > 0) g_quads += n; }
    ff7_native_take(&g_s0, &g_ranges);
    f();
    ff7_native_take(&g_lift, &g_ranges);
    ff7_native_put(&g_s0, &g_ranges);
    ff7_field_native_arm();
    CHECK(ff7_override_active(VERTS_FN), "%s: not replaced", what);
    f();
    ff7_field_native_disarm();
    CHECK(!ff7_override_active(VERTS_FN), "%s: still replaced", what);
    differs(what, VERTS_FN);
}

/* ---- the install's own fields ---- */
typedef struct { uint8_t *b; size_t n, room; } buf_t;
static void put_bytes(void *ctx, const uint8_t *d, size_t n)
{
    buf_t *s = ctx;
    if (s->n + n > s->room && !(s->b = realloc(s->b, s->room = 2 * (s->n + n) + 65536))) abort();
    memcpy(s->b + s->n, d, n); s->n += n;
}
static uint32_t le32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static uint16_t le16(const uint8_t *p) { uint16_t v; memcpy(&v, p, 2); return v; }

/* n tile records of 52 bytes: x, y, source x and y, palette, page */
static uint32_t g_on_page[PAGES];
static void records(const uint8_t *r, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++, r += 52) {
        uint32_t page = r[32] % PAGES;
        while (g_on_page[page] == 256) page = (page + 1) % PAGES;   /* the game puts the second layer's on pages of their own */
        g_on_page[page]++;
        g_t[g_nt++] = (tile_t){ { 2.0f * (float)(640 + (int16_t)le16(r + 2)), 2.0f * (float)(448 + (int16_t)le16(r + 4)), 0.9997f, (float)r[10] / 256.0f, (float)r[12] / 256.0f },
                                r[22], page };
    }
}

static void test_fields(void)
{
    FILE *f = fopen("data/field/flevel.lgp", "rb");
    if (!f) { printf("data/field/flevel.lgp: not here: its fields are not tested\n"); g_fails++; return; }
    fseek(f, 0, SEEK_END); const long size = ftell(f); rewind(f);
    uint8_t *d = malloc((size_t)size);
    if (fread(d, 1, (size_t)size, f) != (size_t)size) abort();
    fclose(f);
    int fields = 0, second = 0;
    long most = 0, tiles = 0;
    static buf_t s;
    for (uint32_t i = 0; i < le32(d + 12) && g_fails < 20; i++) {
        const uint8_t *e = d + 16 + 27 * i;
        const uint32_t at = le32(e + 20);
        const uint32_t n = le32(d + at + 20);
        const uint8_t *file = d + at + 24;
        if (n < 100 || le32(file) + 4 != n) continue;   /* maplist and the like */
        s.n = 0;
        lzs_decode(file + 4, n - 4, put_bytes, &s);
        if (s.n < 46 || le32(s.b + 2) != 9) continue;
        const uint32_t so = le32(s.b + 6 + 4 * 8), sn = le32(s.b + so);
        const uint8_t *b = s.b + so + 4, *end = b + sn;
        while (b + 60 < end && memcmp(b, "BACK", 4)) b++;
        if (b + 60 >= end) continue;
        const uint32_t n1 = le16(b + 8);
        g_nt = 0; memset(g_on_page, 0, sizeof g_on_page);
        records(b + 14, n1);
        const uint8_t *p = b + 14 + 52 * n1 + 2;
        if (p + 25 < end && *p == 1 && p + 25 + 52 * le16(p + 5) <= end && !le16(p + 25)) { records(p + 25, le16(p + 5)); second++; }
        fields++; tiles += g_nt;
        if (g_nt > most) most = g_nt;
        char what[64];
        snprintf(what, sizeof what, "field %.20s, %u tiles", (const char *)e, g_nt);
        ranges(fields % 16 == 0);
        pages_ready(0);
        for (uint32_t q = 0; q < PAGES; q++) R32(LISTS + q * LIST_SIZE) = 0;
        machine_random();
        both_tiles(what, 0);
        both_verts(what);
    }
    free(d);
    printf("the install's fields: %d (%d with a second layer), %ld tiles, up to %ld in one\n", fields, second, tiles, most);
    CHECK(fields > 600 && second > 300 && most > 1000, "too few fields read to say anything");
}

/* ---- random ones ---- */
static void test_random(int cases)
{
    long outside = 0, over = 0;
    for (int c = 0; c < cases && g_fails < 20; c++) {
        char what[64];
        ranges(c % 16 == 0);
        g_nan = 0x7F800000u | (rnd() & 1) << 31 | 0x400000u | (rnd() & 0x3FFFFFu);
        pages_ready(1);
        for (uint32_t a = LISTS; a < LISTS + (PAGES + 20) * LIST_SIZE; a += 4) RF(a) = any(-900.0f, 900.0f);
        for (uint32_t p = 0; p < PAGES + 20; p++) R32(LISTS + p * LIST_SIZE) = (uint32_t)ri(0, 5);
        /* tiles: some for a full page (it writes into the next one's list) or for a page there is not */
        const int wild = c % 4 == 1;   /* their x is 0 in the list: it lands on the next page's count */
        if (wild) R32(0x00CFF204) = (uint32_t)ri(-200, 200);
        if (wild) R32(LISTS + (uint32_t)ri(0, 40) * LIST_SIZE) = (uint32_t)ri(250, 256);
        machine_random();
        g_nt = (uint32_t)ri(0, 400);
        for (uint32_t i = 0; i < g_nt; i++)
            g_t[i] = (tile_t){ { any(-2000.0f, 2000.0f), any(-2000.0f, 2000.0f), any(0.0f, 1.0f), any(0.0f, 1.0f), any(0.0f, 1.0f) }, rnd() & 1 ? rnd() & 31 : rnd(),
                               (uint32_t)(wild && !(rnd() & 31) ? ri(42, 61) : ri(0, 41)) };
        for (uint32_t i = 0; wild && i < g_nt; i++) g_t[i].f[0] = -(float)(int32_t)R32(0x00CFF204);
        for (uint32_t i = 0; i < g_nt; i++) outside += g_t[i].page >= PAGES;
        snprintf(what, sizeof what, "random case %d, %u tiles", c, g_nt);
        both_tiles(what, wild ? -1 : 0);
        /* vertices: any counts, below 0 and more than a page holds too */
        for (uint32_t p = 0; p < PAGES; p++) {
            const uint32_t k = rnd() & 15;
            R32(LISTS + p * LIST_SIZE) = (uint32_t)(k < 6 ? 0 : k == 6 ? -ri(1, 9) : k == 7 ? 256 : k == 8 && !(rnd() & 7) ? ri(257, 700) : ri(1, 120));
        }
        if (c % 3 == 2)      /* made over what they are made from */
            for (uint32_t p = 0; p < PAGES; p++) {
                const uint32_t list = LISTS + p * LIST_SIZE, s = SETS + p * 0x100u;
                const int32_t n = (int32_t)R32(list);
                if (n <= 0 || (rnd() & 3)) continue;
                over++;
                switch (rnd() % 5) {
                case 0: if (n <= 40) R32(s + 0x80) = list + 4u + 4u * (uint32_t)ri(0, 250); break;           /* vertices over the page's own tiles */
                case 1: R32(s + 0x88) = list + 4u + (uint32_t)ri(0, 0x1000); break;                          /* palette bytes there */
                case 2: R32(s + 0x88) = R32(s + 0x80) + (uint32_t)ri(0, 200); break;                         /* palette bytes over the vertices */
                case 3: R32(s + 0x40) = (uint32_t)ri(0, 31) * 4u; break;                                     /* tiles closer than four corners */
                default:                                                                                     /* vertices over the nudges */
                    R32(list) = 1; R32(s + 0x80) = 0x00D00050u - 0x80u;
                    for (uint32_t k = 4; k < 0x18; k += 4) RF(list + k) = rf(-900.0f, 900.0f);               /* numbers: see any() */
                    break;
                }
            }
        machine_random();
        snprintf(what, sizeof what, "random case %d's vertices", c);
        both_verts(what);
    }
    printf("random: %d cases, %ld tiles for a page there is not, %ld pages made over their own input\n", cases, outside, over);
    CHECK(cases < 100 || (outside > 0 && over > cases / 3), "the odd cases did not come up");
}

/* ---- the code checks ---- */
static unsigned armed_now(void) { const unsigned m = ff7_field_native_arm(); ff7_field_native_disarm(); return m; }

static void test_bytes(void)
{
    const unsigned all = FF7_FN_VERTS | FF7_FN_TILE;
    CHECK(armed_now() == all, "the game's own code: %X", armed_now());
    static const struct { uint32_t lo, hi; unsigned users; } f[] = { { 0x006465FB, 0x006470D4, FF7_FN_VERTS }, { 0x006464BA, 0x006465FB, FF7_FN_TILE }, { 0x00640F22, 0x00640F95, FF7_FN_VERTS | FF7_FN_TILE } };
    long flips = 0;
    for (size_t i = 0; i < sizeof f / sizeof f[0]; i++)
        for (uint32_t va = f[i].lo; va < f[i].hi; va++, flips++) {
            uint8_t *p = G2HT(uint8_t, va); const uint8_t old = *p;
            *p = (uint8_t)(old ^ (1u << (rnd() & 7)));
            const unsigned got = armed_now();
            CHECK(got == (all & ~f[i].users), "0x%08X changed: %X", va, got);
            *p = old;
        }
    CHECK(armed_now() == all, "all bytes back: %X", armed_now());
    /* hooks leave no bytes: a call site inside, a replaced function, the caller of both */
    ff7_callsite_install(0x00646800u, 0x0066E272u, 0); CHECK(armed_now() == FF7_FN_TILE, "a hooked call: %X", armed_now()); ff7_callsite_remove(0x00646800u);
    ff7_callsite_install(0x00640F89u, VERTS_FN, 0); CHECK(armed_now() == 0, "a hooked call in the caller: %X", armed_now()); ff7_callsite_remove(0x00640F89u);
    ff7_override_install(0x00640F22u, 0x00676578u); CHECK(armed_now() == 0, "a replaced caller: %X", armed_now()); ff7_override_remove(0x00640F22u);
    ff7_override_install(TILE_FN, 0x00676578u); CHECK(armed_now() == FF7_FN_VERTS, "a replaced tile function: %X", armed_now()); ff7_override_remove(TILE_FN);
    ff7_override_install(VERTS_FN, 0x00676578u);
    CHECK(armed_now() == FF7_FN_TILE, "a function someone else replaced: %X", armed_now());
    CHECK(ff7_override_active(VERTS_FN), "their replacement was taken away");
    ff7_override_remove(VERTS_FN);
    CHECK(armed_now() == all, "all hooks gone: %X", armed_now());
    printf("code checks: %ld changed bytes refused\n", flips);
}

/* ---- the hook at start-up: what is wrong with it is said as it is ---- */
static char g_said_text[4096];
static const char *install_says(void)
{
    char path[] = "/tmp/ff7_field_native.XXXXXX";
    const int f = mkstemp(path), keep = dup(2);
    fflush(stderr); dup2(f, 2);
    ff7_field_native_install();
    fflush(stderr); dup2(keep, 2); close(keep);
    const ssize_t n = pread(f, g_said_text, sizeof g_said_text - 1, 0);
    g_said_text[n > 0 ? n : 0] = 0;
    close(f); unlink(path);
    return g_said_text;
}
static void test_install(void)
{
    CHECK(!strstr(install_says(), "lifted"), "a clean start: %s", g_said_text);
    CHECK(ff7_field_native_state() == NX_PERF_NATIVE_ON, "a clean start: %d", ff7_field_native_state());
    ff7_callsite_remove(TILES_CALL);
    uint8_t *call = G2HT(uint8_t, TILES_CALL);
    call[1] ^= 4;
    CHECK(strstr(install_says(), "is patched") && !strstr(g_said_text, "full"), "a patched call: %s", g_said_text);
    CHECK(ff7_field_native_state() == NX_PERF_NATIVE_PART, "no hook, no native tiles: %d", ff7_field_native_state());
    call[1] ^= 4;
    ff7_callsite_install(TILES_CALL, VERTS_FN, 0);
    CHECK(strstr(install_says(), "is hooked by someone else") && !strstr(g_said_text, "full"), "a hooked call: %s", g_said_text);
    ff7_callsite_remove(TILES_CALL);
}
/* No room in a table is not a mod's patch. Each table is filled in a process of its own (nothing empties them again). */
static void full_natives(void)
{
    for (uintptr_t f = 16; ff7_override_native((recomp_func_t)f); f += 16) { }
    CHECK(strstr(install_says(), "the table of native functions is full") && !strstr(g_said_text, "patched") && !strstr(g_said_text, "someone"), "%s", g_said_text);
    CHECK(ff7_field_native_state() == NX_PERF_NATIVE_NONE, "state %d", ff7_field_native_state());
}
static void full_callsites(void)
{
    for (uint32_t s = 0x00401000u; ff7_callsite_install(s, VERTS_FN, 0) == 0; s++) ff7_callsite_remove(s);
    CHECK(strstr(install_says(), "the table of hooked calls is full") && !strstr(g_said_text, "patched") && !strstr(g_said_text, "someone"), "%s", g_said_text);
}
static void test_full_tables(void)
{
    void (*const t[2])(void) = { full_natives, full_callsites };
    for (int i = 0; i < 2; i++) {
        fflush(stdout);
        const pid_t pid = fork();
        if (!pid) { g_fails = 0; t[i](); fflush(stdout); _exit(g_fails != 0); }
        int st = -1;
        waitpid(pid, &st, 0);
        CHECK(pid > 0 && st == 0, "table %d", i);
    }
}

/* ---- the knob ---- */
static void test_knob(void)
{
    static const struct { const char *t; unsigned first; int turns; } k[] = {
        { NULL, 3, 0 }, { "", 3, 0 }, { "1", 3, 0 }, { "0", 0, 0 }, { "00", 3, 0 }, { "no", 3, 0 }, { "alt", 3, 1 },
    };
    for (size_t i = 0; i < sizeof k / sizeof k[0]; i++) {
        if (k[i].t) setenv("FF7_FIELD_NATIVE", k[i].t, 1); else unsetenv("FF7_FIELD_NATIVE");
        ff7_field_native_install();
        ff7_callsite_remove(0x0063A6D4u);
        const char *l = ff7_field_native_label();
        CHECK(armed_now() == k[i].first && ff7_field_native_on() == (k[i].first != 0), "FF7_FIELD_NATIVE=%s: %X", k[i].t ? k[i].t : "(unset)", armed_now());
        CHECK(!l == !k[i].turns && (!l || strstr(l, "NATIVE")), "FF7_FIELD_NATIVE=%s: label %s", k[i].t ? k[i].t : "(unset)", l ? l : "none");
    }
    /* a turn in which a function stays lifted (a mod's patch) does not call itself native */
    {
        uint8_t *tile = G2HT(uint8_t, TILE_FN + 0x20u), *verts = G2HT(uint8_t, VERTS_FN + 0x20u);
        CHECK(ff7_field_native_state() == NX_PERF_NATIVE_ON, "all native: %d", ff7_field_native_state());
        *tile ^= 1; armed_now();
        CHECK(ff7_field_native_state() == NX_PERF_NATIVE_PART && !strcmp(ff7_field_native_label(), "Game code: NATIVE, 5 of 6"), "one patched: %d, %s", ff7_field_native_state(), ff7_field_native_label());
        *verts ^= 1; armed_now();
        CHECK(ff7_field_native_state() == NX_PERF_NATIVE_PART && !strcmp(ff7_field_native_label(), "Game code: NATIVE, 4 of 6"), "both patched: %d, %s", ff7_field_native_state(), ff7_field_native_label());
        static const uint32_t matrix[4] = { 0x0066CC3Bu, 0x0066C56Eu, 0x0067A5AFu, 0x00683B33u };
        for (int i = 0; i < 4; i++) *G2HT(uint8_t, matrix[i] + 9u) ^= 1;
        ff7_matrix_native_arm(1);
        CHECK(ff7_field_native_state() == NX_PERF_NATIVE_NONE && !strcmp(ff7_field_native_label(), "Game code: LIFTED (native refused)"), "all patched: %d, %s", ff7_field_native_state(), ff7_field_native_label());
        for (int i = 0; i < 4; i++) *G2HT(uint8_t, matrix[i] + 9u) ^= 1;
        ff7_matrix_native_arm(1);
        *tile ^= 1; *verts ^= 1; armed_now();
        CHECK(ff7_field_native_state() == NX_PERF_NATIVE_ON && !strcmp(ff7_field_native_label(), "Game code: NATIVE"), "patches gone: %d, %s", ff7_field_native_state(), ff7_field_native_label());
        ff7_tile_run run;
        ff7_field_native_arm(); ff7_field_tiles_begin(&run, 0x00646000u); ff7_field_native_disarm();
        CHECK(ff7_field_native_state() == NX_PERF_NATIVE_PART, "the layers call another tile function: %d", ff7_field_native_state());
        armed_now();
    }
    /* the turns: 10 s of game frames; a long one (a load) counts for a tenth of a second */
    for (int turn = 1; turn <= 4; turn++) {
        const uint32_t ms = turn & 1 ? 20 : 5000, frames = turn & 1 ? 500 : 100;
        for (uint32_t i = 0; i + 1 < frames; i++) ff7_field_native_turn(ms);
        const int on = turn & 1;
        CHECK(ff7_field_native_on() == on, "turn %d is over too soon", turn);
        ff7_field_native_turn(ms);
        CHECK(ff7_field_native_state() == (on ? NX_PERF_NATIVE_OFF : NX_PERF_NATIVE_ON), "after turn %d: state %d", turn, ff7_field_native_state());
        CHECK(ff7_field_native_on() == !on && armed_now() == (on ? 0u : 3u) && !on == !!strstr(ff7_field_native_label(), "NATIVE"), "after turn %d: %s", turn, ff7_field_native_label());
    }
    setenv("FF7_FIELD_NATIVE", "1", 1);
    ff7_field_native_install();
    ff7_callsite_remove(0x0063A6D4u);
}

int main(int argc, char **argv)
{
    if (argc < 2 || chdir(argv[1])) { fprintf(stderr, "usage: %s <game dir> [cases]\n", argv[0]); return 64; }
    const int cases = argc > 2 ? atoi(argv[2]) : 3000;
    if (guest_mem_init(GUEST_WINDOW_SIZE, 0) || guest_alloc_init(FF7_ARENA_LO, FF7_ARENA_HI) || ff7_virtual_init(FF7_VM_LO, FF7_VM_HI)) return 70;
    ff7_hle_register();
    recomp_host_init();
    if (recomp_host_boot_permissive("ff7_en.exe")) return 71;
    OWN = (H2G(guest_calloc(1, OWN_SIZE + 0x1000u)) + 0xFFFu) & ~0xFFFu;
    g_t = malloc(70000 * sizeof *g_t);
    test_full_tables();
    test_bytes();
    test_fields();
    test_random(cases);
    test_install();
    test_knob();
    printf("%s: %d failure(s), %ld comparisons the same: %ld tiles, %ld made into vertices\n", g_fails ? "FAILED" : "ok", g_fails, g_same, g_tiles, g_quads);
    return g_fails != 0;
}
