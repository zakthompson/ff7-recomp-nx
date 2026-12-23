/* test_world_native.c - src/host/ff7_world_native.c (FF7_WORLD_NATIVE) against the lifted functions it replaces, on the
 * game's own image in guest memory (no FFNx attached; FFNx's patches are written here as it writes them).
 *
 * Every case runs twice from one state, lifted and native, and everything the game can read afterwards must be the same:
 * the registers, the flags, the whole x87 stack, the world map's arrays and variables, the polygon buffers, the caller's
 * arguments (all but the dead stack below esp; where the triangles are not built, all but the polygon sets and the x87
 * stack's dead places). Inputs: random vertices, and every block of the install's own three
 * maps (wm0 the overworld, wm2 underwater, wm3 the snow field), under random cameras, block positions, bends and
 * screens. Then the byte checks: each known variant is taken, every single changed byte is refused.
 *
 * usage: ff7_world_native_test <game dir> [cases per function, default 3000]
 * Built with the headless runner (tests/headless/CMakeLists.txt); a step of tools/nx_check.sh. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "recomp_types.h"
#include "win32hle.h"
#include "host.h"
#include "guest_alloc.h"
#include "ff7_hle.h"
#include "lzs.h"
#include "ff7_world_native.h"

int  ff7_override_install(uint32_t va, uint32_t target);
void ff7_override_remove(uint32_t va);
int  ff7_override_active(uint32_t va);
int  ff7_callsite_install(uint32_t site, uint32_t target, uint32_t orig);
void ff7_callsite_remove(uint32_t site);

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

/* ---- guest memory: the image's writable part around the world map's variables, and a block of our own ---- */
#define IMG_LO 0x007B6000u          /* .rdata, .data, .bss */
#define IMG_HI 0x00F6F000u
#define WIN_LO 0x00DE0000u          /* the part every case saves and compares */
#define WIN_HI 0x00E40000u
#define OWN_SIZE 0x00100000u
static uint32_t OWN;                /* our block: the stack, the camera, a block of terrain, polygon sets */
#define STACK_TOP (OWN + 0x10000u)
#define CAM    (OWN + 0x10000u)     /* what 0x90AAF0 points to */
#define LIGHT  (OWN + 0x10400u)     /* what 0xE360F4 points to */
#define GOBJ   (OWN + 0x11000u)     /* what 0xDB2BB8 points to */
#define WIDE   (OWN + 0x12000u)     /* FFNx's wide_viewport_x, wide_viewport_width */
#define FRAME  (OWN + 0x12100u)     /* the polygon sets' frame number */
#define VERTS  (OWN + 0x13000u)     /* 128 vertices, 8 bytes each */
#define NORMS  (OWN + 0x14000u)     /* 256 normals, 8 bytes each */
#define TRIS   (OWN + 0x15000u)     /* triangles, 12 bytes each */
#define MAX_TRIS 1000u
#define SETS   (OWN + 0x19000u)     /* 8 polygon sets and their groups, 0x200 apart */
#define VBUF   (OWN + 0x20000u)     /* and their vertices, 0x18000 each (1,024 triangles) */
#define R32(a) (*G2HT(uint32_t, (a)))
#define RF(a)  (*G2HT(float, (a)))

typedef struct { uint32_t r[8]; uint32_t fk, fa, fb, fc; double st[8]; int64_t st64[8]; int top; uint16_t cw; } regs_t;
typedef struct { regs_t r; uint8_t win[WIN_HI - WIN_LO], own[OWN_SIZE]; } state_t;
static state_t g_s0, g_s1, g_s2;
static uint8_t *g_img;              /* the image at the start, to see writes outside the window */

static void regs_get(regs_t *s)
{
    memset(s, 0, sizeof *s);
    const uint32_t r[8] = { g_eax, g_ecx, g_edx, g_ebx, g_esp, g_ebp, g_esi, g_edi };
    memcpy(s->r, r, sizeof r);
    s->fk = g_flag_k; s->fa = g_flag_a; s->fb = g_flag_b; s->fc = g_flag_cf;
    memcpy(s->st, g_st, sizeof s->st); memcpy(s->st64, g_st_i64, sizeof s->st64);
    s->top = g_fp_top; s->cw = g_fpu_cw;
}
static void regs_set(const regs_t *s)
{
    g_eax = s->r[0]; g_ecx = s->r[1]; g_edx = s->r[2]; g_ebx = s->r[3];
    g_esp = s->r[4]; g_ebp = s->r[5]; g_esi = s->r[6]; g_edi = s->r[7];
    g_flag_k = s->fk; g_flag_a = s->fa; g_flag_b = s->fb; g_flag_cf = s->fc;
    memcpy(g_st, s->st, sizeof s->st); memcpy(g_st_i64, s->st64, sizeof s->st64);
    g_fp_top = s->top; g_fpu_cw = s->cw;
}
static void save(state_t *s) { regs_get(&s->r); memcpy(s->win, G2H(WIN_LO), sizeof s->win); memcpy(s->own, G2H(OWN), sizeof s->own); }
static void load(const state_t *s) { regs_set(&s->r); memcpy(G2H(WIN_LO), s->win, sizeof s->win); memcpy(G2H(OWN), s->own, sizeof s->own); }

/* The first difference of two states, as text, or NULL. esp0: the caller's esp (the dead stack below it is left out).
 * own: 0 leaves our block out (the polygon sets, for the emission left out). */
static const char *diff(const state_t *a, const state_t *b, uint32_t esp0, int own, int x87)
{
    static char t[160];
    static const char *const n[8] = { "eax", "ecx", "edx", "ebx", "esp", "ebp", "esi", "edi" };
    for (int i = 0; i < 8; i++)
        if (a->r.r[i] != b->r.r[i]) { snprintf(t, sizeof t, "%s %08X, native %08X", n[i], a->r.r[i], b->r.r[i]); return t; }
    if (a->r.fk != b->r.fk || a->r.fa != b->r.fa || a->r.fb != b->r.fb || a->r.fc != b->r.fc) {
        snprintf(t, sizeof t, "flags %X %X %X %X, native %X %X %X %X", a->r.fk, a->r.fa, a->r.fb, a->r.fc, b->r.fk, b->r.fa, b->r.fb, b->r.fc);
        return t;
    }
    if (a->r.top != b->r.top || a->r.cw != b->r.cw) return "x87 top or control word";
    if (x87)
        for (int i = 0; i < 8; i++)
            if (memcmp(&a->r.st[i], &b->r.st[i], 8) || a->r.st64[i] != b->r.st64[i]) { snprintf(t, sizeof t, "x87 st(%d) %g, native %g", i, a->r.st[i], b->r.st[i]); return t; }
    if (memcmp(a->win, b->win, sizeof a->win))
        for (uint32_t i = 0; i < sizeof a->win; i += 4)
            if (memcmp(a->win + i, b->win + i, 4)) {
                snprintf(t, sizeof t, "0x%08X: %08X, native %08X", WIN_LO + i, *(const uint32_t *)(a->win + i), *(const uint32_t *)(b->win + i));
                return t;
            }
    const uint32_t from = esp0 - OWN, to = own ? OWN_SIZE : SETS - OWN;
    if (memcmp(a->own + from, b->own + from, to - from))
        for (uint32_t i = from; i < to; i += 4)
            if (memcmp(a->own + i, b->own + i, 4)) {
                snprintf(t, sizeof t, "own block +0x%X: %08X, native %08X", i, *(const uint32_t *)(a->own + i), *(const uint32_t *)(b->own + i));
                return t;
            }
    return NULL;
}

/* ---- the game's own blocks ---- */
typedef struct { uint16_t nt, nv; uint8_t d[MAX_TRIS * 12 + 256 * 16]; } block_t;
static block_t *g_blk;
static int g_nblk, g_map_from[4];   /* wm0 from 0, wm2, wm3, the end */
typedef struct { uint8_t b[0x10000]; size_t n; } sink_t;
static void sink_put(void *ctx, const uint8_t *d, size_t n) { sink_t *s = ctx; if (s->n + n <= sizeof s->b) memcpy(s->b + s->n, d, n); s->n += n; }

static void read_map(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) { printf("%s: not here: its blocks are not tested\n", path); g_fails++; return; }
    static uint8_t sec[0xB800];
    static sink_t s;
    while (fread(sec, 1, sizeof sec, f) == sizeof sec)
        for (int i = 0; i < 16; i++) {
            uint32_t at, n;
            memcpy(&at, sec + 4 * i, 4);
            if (at + 4 > sizeof sec) continue;
            memcpy(&n, sec + at, 4);
            if (at + 4 + n > sizeof sec) continue;
            s.n = 0;
            lzs_decode(sec + at + 4, n, sink_put, &s);
            block_t *b = &g_blk[g_nblk];
            memcpy(&b->nt, s.b, 2); memcpy(&b->nv, s.b + 2, 2);
            const size_t want = 4 + (size_t)b->nt * 12 + (size_t)b->nv * 16;
            if (!b->nt || b->nt > MAX_TRIS || b->nv > 256 || s.n < want) { printf("%s: a block of %u triangles, %u vertices, %zu bytes: left out\n", path, b->nt, b->nv, s.n); continue; }
            memcpy(b->d, s.b + 4, want - 4);
            g_nblk++;
        }
    fclose(f);
}

/* ---- a case's state ---- */
static void rot(float m[9], int wild)
{
    const float a = rf(-3.2f, 3.2f), b = rf(-3.2f, 3.2f), c = rf(-0.4f, 0.4f);
    const float ca = cosf(a), sa = sinf(a), cb = cosf(b), sb = sinf(b), cc = cosf(c), sc = sinf(c);
    const float r[9] = { ca * cc, sc, -sa * cc, sa * sb - ca * sc * cb, cc * cb, sa * sc * cb + ca * sb, ca * sc * sb + sa * cb, -cc * sb, ca * cb - sa * sc * sb };
    for (int i = 0; i < 9; i++) m[i] = wild ? rf(-9.0f, 9.0f) : r[i];
}

static uint32_t g_tris_n;
/* The world map's variables as a frame leaves them, with block k (-1: random vertices and triangles). */
static void scene(int k, int wild)
{
    float m[9];
    /* the block */
    int16_t *v = G2HT(int16_t, VERTS), *nv = G2HT(int16_t, NORMS);
    for (int i = 0; i < 128 * 4; i++) v[i] = (int16_t)(wild ? rnd() : (uint32_t)ri(i % 4 == 1 ? -4000 : 0, i % 4 == 1 ? 4000 : 8192));
    for (int i = 0; i < 256 * 4; i++) nv[i] = (int16_t)ri(-4096, 4096);
    if (k >= 0) {
        const block_t *b = &g_blk[k];
        g_tris_n = b->nt;
        memcpy(G2H(TRIS), b->d, (size_t)b->nt * 12);
        memcpy(v, b->d + b->nt * 12, (size_t)(b->nv < 128 ? b->nv : 128) * 8);
        memcpy(nv, b->d + b->nt * 12 + b->nv * 8, (size_t)b->nv * 8);
    } else {
        g_tris_n = (uint32_t)ri(1, 300);
        uint8_t *t = G2HT(uint8_t, TRIS);
        for (uint32_t i = 0; i < g_tris_n * 12; i++) t[i] = (uint8_t)(i % 12 < 3 ? rnd() % (wild ? 126u : 122u) : rnd());
    }
    /* the camera: a rotation in 1/4096 and a translation (the block's place in front of the camera and its height) */
    R32(0x0090AAF0) = CAM;
    rot(m, 0);
    int16_t *cr = G2HT(int16_t, CAM + 0x10);
    for (int i = 0; i < 9; i++) cr[i] = (int16_t)(m[i] * 4096.0f);
    const int32_t t[3] = { ri(-60000, 60000), ri(-30000, 30000), ri(-20000, 120000) };
    memcpy(G2H(CAM + 0x22), t, sizeof t);
    R32(0x00E360F4) = LIGHT;
    float *l = G2HT(float, LIGHT);
    for (int i = 0; i < 0x200 / 4; i++) l[i] = rf(-1.0f, 1.0f);
    rot(m, wild);
    for (int r = 0; r < 4; r++) for (int c = 0; c < 4; c++) l[0xB8 / 4 + r * 4 + c] = r < 3 && c < 3 ? m[r * 3 + c] : r == 3 && c == 3 ? 1.0f : r == 3 ? rf(-500.0f, 500.0f) : 0.0f;
    rot(m, wild);
    for (int r = 0; r < 3; r++) for (int c = 0; c < 4; c++) l[0xF8 / 4 + r * 4 + c] = c < 3 ? m[r * 3 + c] : rf(0.0f, 0.6f);
    l[0x24 / 4] = rf(-1.0f, 1.0f); l[0x28 / 4] = rf(-1.0f, 1.0f); l[0x2C / 4] = rf(-1.0f, 1.0f);
    R32(0x00DB2BB8) = GOBJ;
    float *p = G2HT(float, GOBJ + 0x8D0);
    memset(p, 0, 64);
    const float zoom = rf(200.0f, 1400.0f);
    p[0] = wild ? rf(-9.0f, 9.0f) : zoom; p[5] = wild ? rf(-9.0f, 9.0f) : zoom; p[8] = rf(200.0f, 460.0f); p[9] = rf(160.0f, 280.0f);
    p[10] = rf(-2.0f, 2.0f); p[11] = 1.0f; p[14] = rf(-20.0f, 20.0f);
    if (wild) for (int i = 0; i < 16; i++) if (!(rnd() & 3)) p[i] = rf(-1e6f, 1e6f);
    /* the screen, and FFNx's wide one */
    R32(0x00DE68F8) = 640; R32(0x00DE67E8) = (uint32_t)ri(200, 480); R32(0x00E2C424) = (uint32_t)ri(0, 4) * 40; R32(0x00E2C428) = (uint32_t)ri(0, 16);
    R32(WIDE) = (uint32_t)-107; R32(WIDE + 4) = 854;
    /* what 0x75F68C reads: depth and fog, the mark on one triangle, the polygon sets */
    R32(0x00E37D28) = 0x157C; R32(0x00E37524) = rnd() & 3 ? 0 : (uint32_t)ri(100, 6000); R32(0x00E37520) = 0; R32(0x00E36110) = 0;
    R32(0x0096994C) = (rnd() & 31) != 0;
    R32(0x00E2D168) = 0x0096A330;
    for (uint32_t i = 0; i < 0x400; i += 4) { R32(0x00E2B758 + i) = rnd(); RF(0x00E28F40 + 4 * i) = rf(0.0f, 255.0f); RF(0x00E28F44 + 4 * i) = rf(0.0f, 255.0f); RF(0x00E28F48 + 4 * i) = rf(0.0f, 255.0f); }
    R32(FRAME) = 7;
    for (uint32_t s = 0; s < 8; s++) {
        const uint32_t o = SETS + s * 0x200u, g = o + 0x100u;
        memset(G2H(o), 0, 0x200);
        RF(o + 0x24) = 1.0f / 256.0f; RF(o + 0x28) = 1.0f / 128.0f;
        R32(o + 0x30) = FRAME; R32(o + 0x38) = 3; R32(o + 0x3C) = 3; R32(o + 0x40) = 0x60; R32(o + 0x44) = 6;
        R32(o + 0x50) = 1024; R32(o + 0x54) = 7; R32(o + 0x80) = VBUF + s * 0x18000u; R32(o + 0x8C) = g;
    }
    for (uint32_t i = 0; i < 512; i++) R32(0x00E2BBD8 + 4 * i) = rnd() & 15 ? SETS + (rnd() & 7) * 0x200u : 0;
    /* the arrays as the block before left them */
    for (uint32_t a = 0x00E38338; a < 0x00E397B8; a += 4) RF(a) = rf(-3000.0f, 3000.0f);
    for (uint32_t a = 0x00E397B8; a < 0x00E39A00; a += 4) R32(a) = rnd() & 0x101u;
    memset(G2H(OWN), 0xA5, STACK_TOP - OWN);
    /* the machine: any registers, any flags, a few live values on the x87 stack */
    uint32_t *const r[7] = { &g_eax, &g_ecx, &g_edx, &g_ebx, &g_ebp, &g_esi, &g_edi };
    for (int i = 0; i < 7; i++) *r[i] = rnd();
    g_flag_k = FK_CMP; g_flag_a = rnd(); g_flag_b = rnd(); g_flag_cf = rnd() & 1;
    for (int i = 0; i < 8; i++) { g_st[i] = rf(-9.0f, 9.0f); g_st_i64[i] = 0; }
    g_fp_top = ri(0, 2);
    g_fpu_cw = (uint16_t)(0x027F | (rnd() & 7 ? 0 : (rnd() & 3) << 10));
    g_esp = STACK_TOP - 0x400u - (rnd() & 0x3Cu);
}

static void push(uint32_t v) { g_esp -= 4; R32(g_esp) = v; }

/* One call of va with n arguments, lifted and native, from the state now. */
static long g_same, g_emit;
static uint32_t g_call_esp;
static void both(const char *what, uint32_t va, const uint32_t *arg, int n, int full)
{
    const recomp_func_t f = recomp_lookup(va);
    for (int i = n; i-- > 0;) push(arg[i]);
    push(0x00751EFC);
    g_call_esp = g_esp + 4;
    save(&g_s0);
    f();
    save(&g_s1);
    if (full) CHECK(!memcmp(G2H(IMG_LO), g_img, WIN_LO - IMG_LO) && !memcmp(G2H(WIN_HI), g_img + (WIN_HI - IMG_LO), IMG_HI - WIN_HI), "%s: the lifted function writes outside the window", what);
    load(&g_s0);
    const unsigned armed = ff7_world_native_arm();
    f();
    ff7_world_native_disarm();
    save(&g_s2);
    if (full) CHECK(!memcmp(G2H(IMG_LO), g_img, WIN_LO - IMG_LO) && !memcmp(G2H(WIN_HI), g_img + (WIN_HI - IMG_LO), IMG_HI - WIN_HI), "%s: the native function writes outside the window", what);
    uint32_t mark;
    memcpy(&mark, g_s0.win + (0x00E36110 - WIN_LO), 4);   /* marked by the game: the lifted function runs, and builds */
    const int noemit = va == 0x0075F68C && (armed & FF7_WN_NOEMIT) && !mark;
    const char *d = diff(&g_s1, &g_s2, g_call_esp, !noemit, !noemit);
    CHECK(!d, "%s: %s", what, d);
    if (noemit) CHECK(!memcmp(g_s0.own + (SETS - OWN), g_s2.own + (SETS - OWN), OWN_SIZE - (SETS - OWN)), "%s: a polygon was built although nothing draws it", what);
    if (!d) g_same++;
    CHECK(!ff7_override_active(va), "%s: still replaced after the terrain", what);
}

/* the image's saved pointers and constants a scene writes outside the window: part of the reference */
static void refresh_img(void) { memcpy(g_img, G2H(IMG_LO), IMG_HI - IMG_LO); }

static void compare_all(const char *variant, int cases, int fallbacks)
{
    char what[96];
    const long same0 = g_same;
    long tris = 0, emitted = 0, center = 0, marked = 0, negative = 0;
    for (int c = 0; c < cases && g_fails < 20; c++) {
        const int wild = !(rnd() & 7), k = c % 4 == 3 ? -1 : (c / 4 * 3 + c % 4) % g_nblk;   /* three in four: the maps' blocks in turn */
        scene(k, wild);
        if (fallbacks && c % 16 == 5) { R32(0x00E36110) = TRIS + (rnd() % g_tris_n) * 12u; marked++; }
        const int full = c % 64 == 0;
        if (full) refresh_img();
        /* 0x75F0AD, then 0x75F263 and 0x75F68C on what it left (the game's order) */
        uint32_t a[4] = { VERTS, (uint32_t)(wild ? ri(0, 100000) : ri(0, 6000)) };
        if (fallbacks && c % 16 == 9) { a[1] = (uint32_t)-ri(1, 5000); negative++; }
        snprintf(what, sizeof what, "%s: 0x75F0AD case %d block %d", variant, c, k);
        both(what, 0x0075F0AD, a, 2, full);
        g_esp = g_call_esp + 8;
        snprintf(what, sizeof what, "%s: 0x75F263 case %d block %d", variant, c, k);
        both(what, 0x0075F263, NULL, 0, full);
        g_esp = g_call_esp;
        if (rnd() & 1) {   /* a screen the block fills: more triangles come through than a random camera gives */
            for (int i = 0; i < 126; i++) { RF(0x00E38938 + 12 * i) = rf(-300.0f, 900.0f); RF(0x00E3893C + 12 * i) = rf(-200.0f, 700.0f); RF(0x00E38940 + 12 * i) = rf(100.0f, 9000.0f); RF(0x00E38F44 + 16 * i) = rf(-50.0f, 9000.0f); }
            for (int i = 0; i < 126; i++) R32(0x00E397B8 + 4 * i) = rnd() & 0x101u;
            for (int i = 0; i < 126; i++) {   /* the depth the middle's mark ends at, and what a point in the camera's plane gives */
                if (!(rnd() & 7)) RF(0x00E38940 + 12 * i) = 5500.0f;
                if (!(rnd() & 63)) RF(0x00E38938 + 12 * i + 4 * (rnd() & 1)) = NAN;
            }
        }
        uint32_t b[4] = { TRIS, TRIS + g_tris_n * 12u, NORMS, 0x00DF0000u };
        snprintf(what, sizeof what, "%s: 0x75F68C case %d block %d", variant, c, k);
        both(what, 0x0075F68C, b, 4, full);
        tris += g_tris_n;
        center += R32(0x00E37520) == 1;
        for (uint32_t s = 0; s < 8; s++) { uint32_t n; memcpy(&n, g_s1.own + (SETS - OWN) + s * 0x200u + 0x4C, 4); emitted += n; }
        /* 0x68DAE1, as 0x75F68C calls it */
        scene(k, wild);
        const uint32_t n3 = VERTS, col = VERTS + 0x20, base = VERTS + 0x30, out = VERTS + 0x34;
        for (int i = 0; i < 3; i++) { RF(n3 + 4 * i) = rf(-1.2f, 1.2f); RF(col + 4 * i) = rnd() & 7 ? rf(0.0f, 300.0f) : 255.0f; }
        const uint32_t d[5] = { LIGHT + 0xF8, n3, col, base, out };
        snprintf(what, sizeof what, "%s: 0x68DAE1 case %d", variant, c);
        both(what, 0x0068DAE1, d, 5, 0);
    }
    printf("%-34s %d cases, %ld calls the same: %ld triangles, %ld built; %ld cases with ground in the middle, %ld with a marked triangle, %ld with a negative bend\n",
           variant, cases, g_same - same0, tris, emitted, center, marked, negative);
    g_emit += emitted;
}

/* ---- FFNx's patches, as it writes them ---- */
static void nop3(uint32_t va, uint8_t *old) { memcpy(old, G2H(va), 3); memset(G2H(va), 0x90, 3); }
static const uint32_t MESH[3] = { 0x0075F1A7, 0x0075F234, 0x0075F252 };
static uint8_t g_mesh_old[3][3];
static void mesh(int on) { for (int i = 0; i < 3; i++) if (on) nop3(MESH[i], g_mesh_old[i]); else memcpy(G2H(MESH[i]), g_mesh_old[i], 3); }
static void wide(int on)
{
    static const uint32_t at[5] = { 0x0075F271, 0x0075F289, 0x0075F742, 0x0075F283, 0x0075F73A };
    static uint32_t old[5];
    for (int i = 0; i < 5; i++) { if (on) old[i] = R32(at[i]); R32(at[i]) = on ? (i < 3 ? WIDE : WIDE + 4) : old[i]; }
}
static void nodraw(int on)   /* the three draw functions jump over the terrain's polygon sets */
{
    static const struct { uint32_t va; uint8_t by; } j[3] = { { 0x0074C1AB, 0x76 }, { 0x0074C422, 0x2D }, { 0x0074C5BB, 0x2D } };
    static uint8_t old[3];
    for (int i = 0; i < 3; i++) { if (on) old[i] = *G2HT(uint8_t, j[i].va); *G2HT(uint8_t, j[i].va) = on ? j[i].by : old[i]; }
}

static unsigned armed_now(void) { const unsigned m = ff7_world_native_arm(); ff7_world_native_disarm(); return m; }

static void test_bytes(void)
{
    const unsigned all = FF7_WN_TRANSFORM | FF7_WN_PROJECT | FF7_WN_CULL | FF7_WN_LIGHT;
    CHECK(armed_now() == all, "the game's own code: %X", armed_now());
    wide(1); CHECK(armed_now() == all, "FFNx's wide screen: %X", armed_now()); wide(0);
    mesh(1); CHECK(armed_now() == all, "the external mesh, its triangles still drawn: %X", armed_now());
    nodraw(1); CHECK(armed_now() == (all | FF7_WN_NOEMIT), "the external mesh as FFNx sets it: %X", armed_now());
    mesh(0); CHECK(armed_now() == all, "the draw loops skipped, the bend still there: %X", armed_now());
    nodraw(0);
    mesh(1); nodraw(1);
    static const uint32_t loop[3] = { 0x0074C1AB, 0x0074C422, 0x0074C5BB };
    for (int i = 0; i < 3; i++) {   /* one draw function that still draws: the polygons are built */
        uint8_t *p = G2HT(uint8_t, loop[i]); const uint8_t o = *p;
        *p = (uint8_t)(o ^ 0x7F); CHECK(armed_now() == all, "draw loop %d still there: %X", i, armed_now()); *p = o;
    }
    nodraw(0); mesh(0);
    for (int i = 1; i < 7; i++) {   /* only some of the three writes: no variant this knows */
        uint8_t o[3];
        for (int b = 0; b < 3; b++) if (i >> b & 1) { nop3(MESH[b], o); memcpy(g_mesh_old[b], o, 3); }
        CHECK(armed_now() == (all & ~FF7_WN_TRANSFORM), "writes %d of the mesh option's three: %X", i, armed_now());
        for (int b = 0; b < 3; b++) if (i >> b & 1) memcpy(G2H(MESH[b]), g_mesh_old[b], 3);
    }
    /* every byte of every function replaced or inlined: a change turns off exactly the functions that use it */
    static const struct { uint32_t lo, hi; unsigned users; } f[] = {
        { 0x0075F0AD, 0x0075F263, FF7_WN_TRANSFORM }, { 0x0075F263, 0x0075F68C, FF7_WN_PROJECT }, { 0x0075F68C, 0x0076085F, FF7_WN_CULL },
        { 0x0066CE40, 0x0066CED8, FF7_WN_TRANSFORM | FF7_WN_PROJECT }, { 0x0066CF4D, 0x0066CF7E, FF7_WN_TRANSFORM },
        { 0x0075F090, 0x0075F0AD, FF7_WN_TRANSFORM | FF7_WN_PROJECT | FF7_WN_CULL }, { 0x00760CC4, 0x00760D1B, FF7_WN_CULL },
        { 0x0068DAE1, 0x0068DBF4, FF7_WN_LIGHT }, { 0x0066CFE8, 0x0066D05D, FF7_WN_LIGHT } };
    static const uint32_t operand[5] = { 0x0075F271, 0x0075F283, 0x0075F289, 0x0075F73A, 0x0075F742 };
    long flips = 0;
    for (size_t i = 0; i < sizeof f / sizeof f[0]; i++)
        for (uint32_t va = f[i].lo; va < f[i].hi; va++) {
            int op = 0;
            for (int o = 0; o < 5; o++) op |= va >= operand[o] && va < operand[o] + 4;
            uint8_t *p = G2HT(uint8_t, va); const uint8_t old = *p;
            *p = (uint8_t)(old ^ (1u << (rnd() & 7)));
            const unsigned want = op ? all : all & ~f[i].users, got = armed_now();
            CHECK(got == want, "0x%08X changed: %X, not %X", va, got, want);
            *p = old;
            flips++;
        }
    CHECK(armed_now() == all, "all bytes back: %X", armed_now());
    /* hooks leave no bytes: a call site inside, a replaced function */
    ff7_callsite_install(0x0075F169, 0x0066CE40, 0); CHECK(armed_now() == (all & ~FF7_WN_TRANSFORM), "a hooked call site: %X", armed_now()); ff7_callsite_remove(0x0075F169);
    ff7_override_install(0x0066CE40, 0x0066CE40); CHECK(armed_now() == (all & ~(FF7_WN_TRANSFORM | FF7_WN_PROJECT)), "a replaced helper: %X", armed_now()); ff7_override_remove(0x0066CE40);
    ff7_override_install(0x0075F263, 0x0066100D);
    CHECK(armed_now() == (all & ~FF7_WN_PROJECT), "a function someone else replaced: %X", armed_now());
    CHECK(ff7_override_active(0x0075F263), "their replacement was taken away");
    ff7_override_remove(0x0075F263);
    CHECK(armed_now() == all, "all hooks gone: %X", armed_now());
    printf("byte checks: %ld changed bytes refused or, in FFNx's five operands, taken\n", flips);
}

static void test_knob(void)
{
    static const struct { const char *t; int on, bad; } k[] = { { NULL, 1, 0 }, { "", 1, 0 }, { "1", 1, 0 }, { "0", 0, 0 }, { "00", 1, 1 }, { "no", 1, 1 }, { "2", 1, 1 } };
    for (size_t i = 0; i < sizeof k / sizeof k[0]; i++) {
        int bad = 7;
        const int on = ff7_world_native_knob(k[i].t, &bad);
        CHECK(on == k[i].on && bad == k[i].bad, "FF7_WORLD_NATIVE=%s: on %d, bad %d", k[i].t ? k[i].t : "(unset)", on, bad);
    }
}

/* stderr into a file, for the lines it must hold; stderr_end puts it back, with them. Freed by nobody. */
static int g_err_was = -1, g_err_file = -1;
static void stderr_begin(void)
{
    char name[] = "/tmp/ff7-native-XXXXXX";
    fflush(stderr);
    if ((g_err_file = mkstemp(name)) < 0) return;
    unlink(name);
    g_err_was = dup(2);
    dup2(g_err_file, 2);
}
static const char *stderr_end(void)
{
    fflush(stderr);
    const off_t n = g_err_file >= 0 ? lseek(g_err_file, 0, SEEK_END) : 0;
    char *t = calloc(1, (size_t)n + 1);
    if (g_err_file < 0) return t;
    dup2(g_err_was, 2);
    if (pread(g_err_file, t, (size_t)n, 0) != n) t[0] = 0;
    fputs(t, stderr);
    return t;
}

int main(int argc, char **argv)
{
    if (argc < 2 || chdir(argv[1])) { fprintf(stderr, "usage: %s <game dir> [cases]\n", argv[0]); return 64; }
    const int cases = argc > 2 ? atoi(argv[2]) : 3000;
    if (guest_mem_init(GUEST_WINDOW_SIZE, 0) || guest_alloc_init(FF7_ARENA_LO, FF7_ARENA_HI) || ff7_virtual_init(FF7_VM_LO, FF7_VM_HI)) return 70;
    ff7_hle_register();
    recomp_host_init();
    if (recomp_host_boot_permissive("ff7_en.exe")) return 71;
    void *own = guest_calloc(1, OWN_SIZE + 0x1000u);
    OWN = (H2G(own) + 0xFFFu) & ~0xFFFu;
    g_img = malloc(IMG_HI - IMG_LO);
    g_blk = malloc(sizeof *g_blk * 16 * 128);
    read_map("data/wm/wm0.map"); g_map_from[1] = g_nblk;
    read_map("data/wm/wm2.map"); g_map_from[2] = g_nblk;
    read_map("data/wm/wm3.map"); g_map_from[3] = g_nblk;
    printf("blocks: overworld %d, underwater %d, snow %d\n", g_map_from[1], g_map_from[2] - g_map_from[1], g_nblk - g_map_from[2]);
    if (!g_nblk) { printf("no terrain read\n"); return 1; }
    stderr_begin();
    test_knob();
    test_bytes();
    compare_all("the game's own code", cases, 1);
    wide(1);
    compare_all("FFNx's wide screen", cases, 1);
    mesh(1);
    compare_all("external mesh, triangles built", cases, 1);
    nodraw(1);
    compare_all("external mesh as FFNx sets it", cases, 1);
    CHECK(g_emit > cases, "too few triangles built to say anything: %ld", g_emit);
    const char *said = stderr_end();   /* each reason a call ran lifted for is said, whichever came first */
    CHECK(strstr(said, "0x0075F68C ran lifted: the game marked a triangle"), "not said: 0x0075F68C ran lifted: the game marked a triangle");
    /* "a block without triangles" has a line of its own too, but no case here: the game's loop runs past the block's end then, lifted or not */
    printf("%s: %d failure(s), %ld calls compared\n", g_fails ? "FAILED" : "ok", g_fails, g_same);
    return g_fails != 0;
}
