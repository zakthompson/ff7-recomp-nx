/* ff7_field_native.c - a field's background tiles in native code (FF7_FIELD_NATIVE, S1c Task 34).
 *
 * 0x640F22, called once a frame by the field's drawing (0x63A60B, at 0x63A6D4), takes the picture's tiles into 42 page
 * lists (FFNx's four layer functions, one call of 0x6464BA a tile) and makes four vertices of each (0x6465FB). Every tile of
 * the picture is taken, on the screen or not: up to a few thousand. The game's two functions work out the place of the tile
 * again for every field they copy, and lifted they take 1,500 to 1,900 instructions a tile. Here they are in native code:
 *   0x6464BA(x, y, z, u, v, palette, page)  a tile into its page's list, for layers 1 and 2 (ff7_field_tile, called by FFNx's
 *                                           own layer functions: patches/ffnx/nx-0034)
 *   0x6465FB()                              the lists into the pages' vertices
 * with the lift's arithmetic (sums in double, a float where the game stores one). They leave what the lifted functions leave:
 * memory, registers, flags, the x87 stack, and the dead stack below esp too (tests/headless/test_field_native.c, and
 * FF7_FIELD_NATIVE_CHECK in the Mac's headless run). They keep nothing between two frames: a save state misses nothing.
 * What they call of the game (0x676578, 0x66E272: a page's room for its vertices) is called as it is.
 *
 * WHERE. The one call of 0x640F22 is hooked; 0x6465FB is replaced, and FFNx's layers are told yes, only while it runs.
 *
 * WHICH CODE. Before each run the guest's bytes of both functions and of 0x640F22 are compared (as hashes) with the game's
 * own. Other bytes (a mod's hext), a hook on a call inside, or a function that someone else has replaced: it runs as without
 * this file, and one line says so.
 *
 * ODD DATA. A tile for a page the game does not have, or the 257th of a page, goes through the game's function (it writes past
 * the list: into the next page's). A page whose vertices or palette bytes overlap something the loop reads is made in the
 * game's own order, every pointer read again each time. One line each, once. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "recomp_types.h"
#include "ff7_native.h"
#include "ff7_knob.h"
#include "ff7_perf.h"
#include "../nx/nx_perf.h"           /* NX_PERF_NATIVE_* */
#include "ff7_field_native.h"
#include "ff7_matrix_native.h"
#ifdef RECOMP_X87_WINDOW
#error "ff7_field_native.c: x87_dead() describes the lift's shifted x87 stack, not the sliding window"
#endif

int ff7_override_install(uint32_t va, uint32_t target);   /* ff7_overrides.c */
void ff7_override_remove(uint32_t va);
int ff7_override_active(uint32_t va);
uint32_t ff7_override_native(recomp_func_t f);
int ff7_callsite_install(uint32_t site, uint32_t target, uint32_t orig);
void ff7_callsite_remove(uint32_t site);
int ff7_callsite_any(uint32_t lo, uint32_t hi);
void ff7_interp_run(uint32_t va);                /* src/interp/x86_interp.c */
int ff7_interp_marked(uint32_t va);

#define U32(va) MEM32(va)            /* any alignment */
#define F32(va) MEMF(va)

#define TILES_FN   0x00640F22u
#define DRAW_FN    0x0063A60Bu       /* the field's drawing */
#define TILES_CALL 0x0063A6D4u       /* in it, the only one */
#define VERTS_FN   0x006465FBu
#define TILE_FN    0x006464BAu
#define VA_PAGES   0x00D00050u       /* points to the page lists: a count, then 0x18 bytes a tile */
#define PAGES      42u
#define LIST_SIZE  0x1804u
#define PAGE_TILES 256u
#define TILE_SIZE  0x18u             /* +4 x, y, z, u, v, palette */
#define VA_ORIGIN_X 0x00CFF204u      /* int32: added to each tile's x and y */
#define VA_ORIGIN_Y 0x00CFF208u
#define VA_HANDLES 0x00CFFC70u       /* a page's graphics object: +8 its polygon set, +0x14 to be drawn, u16 +0x18, +0x1A its kinds */
#define VA_DIFFUSE 0x00906A70u
#define IMAGE_LO   0x00400000u
#define IMAGE_HI   0x00F6F000u

/* ---- the functions, and the guest code each native one stands for ---------------------------------------------- */
static const struct { uint32_t lo, hi; unsigned users; uint64_t hash; } g_code[] = {
    { VERTS_FN, 0x006470D4u, FF7_FN_VERTS, 0x292674402A71FD5Dull },
    { TILE_FN, VERTS_FN, FF7_FN_TILE, 0x7DBC16EC22F8BFCAull },
    { TILES_FN, 0x00640F95u, FF7_FN_VERTS | FF7_FN_TILE, 0x87568950BD5C10B6ull },   /* the caller of both */
};
#define NCODE (sizeof g_code / sizeof g_code[0])
static const uint32_t g_fn[2] = { VERTS_FN, TILE_FN };   /* 1 << index: FF7_FN_* */

#define ALL_FN (FF7_FN_VERTS | FF7_FN_TILE)

static int g_knob = FF7_KNOB_ON;     /* FF7_KNOB_* */
static ff7_turn g_turn = { 0, 1 };   /* "alt": the native code first (.on: its turn) */
static unsigned g_armed;             /* FF7_FN_*: native now */
static unsigned g_refused;           /* FF7_FN_*: ran lifted when they were last wanted native (patched, hooked, no room) */
static uint32_t g_target;            /* ff7_override_native's number of 0x6465FB */
static recomp_func_t g_lifted;       /* 0x6465FB */
static unsigned g_said;              /* lines said once a run */
enum { SAID_CODE = 1, SAID_HOOK = 4, SAID_TAKEN = 16, SAID_ELSEWHERE = 64, SAID_OUTSIDE = 128, SAID_OVERLAP = 256, SAID_ON = 512, SAID_FULL = 1024 };

static int say_once(unsigned bit)
{
    if (g_said & bit) return 0;
    g_said |= bit;
    return 1;
}

/* one line per function of `users` */
static void refuse(unsigned users, unsigned said, uint32_t at, const char *why)
{
    for (unsigned f = 0; f < 2; f++)
        if ((users >> f & 1u) && say_once(said << f))
            fprintf(stderr, "[field] 0x%08X is not native: 0x%08X %s\n", g_fn[f], at, why);
}

int ff7_field_native_on(void) { return g_knob == FF7_KNOB_ON || (g_knob == FF7_KNOB_ALT && g_turn.on); }

#define NFN 6                         /* the two here and the four of ff7_matrix_native.c */
static int kept_lifted(void) { return __builtin_popcount(g_refused) + __builtin_popcount(ff7_matrix_native_refused()); }
int ff7_field_native_state(void)
{
    const int n = kept_lifted();
    return !ff7_field_native_on() ? NX_PERF_NATIVE_OFF : !n ? NX_PERF_NATIVE_ON : n == NFN ? NX_PERF_NATIVE_NONE : NX_PERF_NATIVE_PART;
}

static void native_verts(void);

unsigned ff7_field_native_arm(void)
{
    const unsigned want = ff7_field_native_on() ? ALL_FN : 0;
    unsigned ok = want;
    for (size_t i = 0; ok && i < NCODE; i++) {
        const uint64_t h = ff7_native_hash(g_code[i].lo, g_code[i].hi, NULL);
        if (h != g_code[i].hash) {
            char why[80];
            snprintf(why, sizeof why, "holds code this does not know (a mod's patch? hash %016llX)", (unsigned long long)h);
            refuse(g_code[i].users, SAID_CODE, g_code[i].lo, why);
            ok &= ~g_code[i].users;
        } else if (ff7_callsite_any(g_code[i].lo, g_code[i].hi)) {
            refuse(g_code[i].users, SAID_HOOK, g_code[i].lo, "has a hooked call in it");
            ok &= ~g_code[i].users;
        } else if (ff7_override_active(g_code[i].lo)) {   /* FFNx's, or interpreted for a mod's patch: theirs */
            refuse(g_code[i].users, SAID_TAKEN, g_code[i].lo, "is already replaced or interpreted (FFNx, a mod's patch): left alone");
            ok &= ~g_code[i].users;
        }
    }
    if (ok & FF7_FN_VERTS) {
        if (!g_target) { g_lifted = recomp_lookup(VERTS_FN); g_target = ff7_override_native(native_verts); }
        if (!g_target || ff7_override_install(VERTS_FN, g_target) != 0) {
            refuse(FF7_FN_VERTS, SAID_FULL, VERTS_FN, "could not be replaced: a table is full (src/host/ff7_overrides.c)");
            ok &= ~(unsigned)FF7_FN_VERTS;
        }
    }
    g_armed = ok;
    if (want) g_refused = want & ~ok;
    if (ok && say_once(SAID_ON))
        fprintf(stderr, "[field] background tiles: %d of 2 functions native, the game's own code\n", __builtin_popcount(ok));
    return ok;
}

void ff7_field_native_disarm(void)
{
    if (g_armed & FF7_FN_VERTS) ff7_override_remove(VERTS_FN);
    g_armed = 0;
}

/* ---- the lift's x87 stack ---------------------------------------------------------------------------------------- */
/* A push moves the stack one place up, a pop back down with a zero at the end. Both functions use one place. */
static void x87_dead(void) { g_st[7] = 0.0; g_st_i64[7] = 0; }

/* ---- 0x6464BA(x, y, z, u, v, palette, page), from FFNx's layer functions --------------------------------------------- */
#ifndef __SWITCH__
static int g_check;                  /* FF7_FIELD_NATIVE_CHECK=<n> */
static void check_begin(void);
static void check_tile(const uint32_t arg[7]);
static void check_end(void);
#endif

int ff7_field_tiles_begin(ff7_tile_run *r, uint32_t add_page_tile)
{
    r->last_native = 0;
    if (!(g_armed & FF7_FN_TILE)) return 0;
    if (add_page_tile != TILE_FN) {
        g_refused |= FF7_FN_TILE;
        if (say_once(SAID_ELSEWHERE)) fprintf(stderr, "[field] 0x%08X is not native: the layers call 0x%08X for it\n", TILE_FN, add_page_tile);
        return 0;
    }
#ifndef __SWITCH__
    if (g_check) check_begin();
#endif
    return 1;
}

int ff7_field_tile(ff7_tile_run *r, float x, float y, float z, float u, float v, uint32_t palette, uint32_t page)
{
    const float f[5] = { x, y, z, u, v };
    memcpy(r->arg, f, sizeof f);
    r->arg[5] = palette;
    r->arg[6] = page;
#ifndef __SWITCH__
    if (g_check) check_tile(r->arg);
#endif
    r->last_native = 0;
    const uint32_t list = U32(VA_PAGES) + page * LIST_SIZE;
    const uint32_t n = page < PAGES ? U32(list) : PAGE_TILES;
    if (n >= PAGE_TILES) {
        if (say_once(SAID_OUTSIDE))
            fprintf(stderr, "[field] a tile outside of the page lists (page %u, place %u): the game's function takes it\n", page, page < PAGES ? n : 0);
        return 0;
    }
    uint8_t *t = G2HT(uint8_t, list + 4u + n * TILE_SIZE);
    const float at[2] = { (float)((double)(int32_t)U32(VA_ORIGIN_X) + (double)x), (float)((double)(int32_t)U32(VA_ORIGIN_Y) + (double)y) };
    memcpy(t, at, 8);
    memcpy(t + 8, r->arg + 2, 16);   /* z, u, v, palette */
    U32(list) = n + 1u;
    r->place = n;
    r->last_native = 1;
    return 1;
}

/* FFNx calls the game with every register and the x87 stack kept; what a call leaves is its flags, a zero in the last
 * place of the x87 stack's integers, and its arguments, return address and ebp below esp. */
void ff7_field_tiles_end(ff7_tile_run *r)
{
    if (r->last_native) {
        uint32_t *below = G2HT(uint32_t, g_esp - 36u);
        const uint32_t frame[2] = { g_ebp, RECOMP_RETADDR };
        memcpy(below, frame, 8);
        memcpy(below + 2, r->arg, 28);
        g_flag_k = FK_ADD; g_flag_a = r->place; g_flag_b = 1; g_flag_cf = 0;
        g_st_i64[7] = 0;
    }
#ifndef __SWITCH__
    if (g_check) check_end();
#endif
}

/* ---- 0x6465FB() -------------------------------------------------------------------------------------------------------- */
#define LOCAL(o) U32(fp - (o))       /* the lifted function's own locals, at the lifted places */
/* 4: a page's width in the texture coordinates of a tile (1/16 or 1/8), 8: a tile's size on the screen, 0xC: the game
 * object, 0x10: the page, 0x14: the tile, 0x18..0x34: a tile's four corners, for the two kinds of page */

static int apart(uint32_t a, uint64_t an, uint32_t b, uint64_t bn) { return a + an <= b || b + bn <= a; }

/* the fraction of a pixel the texture coordinates are moved by, 16 floats from 0xD00010 */
#define NUDGE(o) ((double)F32(0x00D00000u + (o)))
#define ONE 0x3F800000u
#define SPECULAR 0xFF000000u

typedef struct { float x, y; uint32_t z, w, diffuse, specular; float u, v; } corner;

/* The n tiles of a page. Nothing written is read again in here (roomy()). kind2: the page's kind is 2 (an 8 bit one with its
 * palette in the texture): no palette byte per tile, other nudges, and the sums in another order. */
static inline __attribute__((always_inline)) void quads(uint32_t fp, uint32_t list, uint32_t n, uint32_t set, const int kind2)
{
    const double page = F32(fp - 4u), size = F32(fp - 8u);
    const uint32_t diffuse = U32(VA_DIFFUSE), stride = U32(set + 0x40u), vert = U32(set + 0x70u), pal = U32(set + 0x78u);
    const double u0 = NUDGE(kind2 ? 0x20 : 0x10), u1 = NUDGE(kind2 ? 0x24 : 0x14), u2 = NUDGE(kind2 ? 0x28 : 0x18), u3 = NUDGE(kind2 ? 0x2C : 0x1C);
    const double v0 = NUDGE(kind2 ? 0x40 : 0x34), v1 = NUDGE(kind2 ? 0x48 : 0x30), v2 = NUDGE(kind2 ? 0x44 : 0x3C), v3 = NUDGE(kind2 ? 0x4C : 0x38);
    const uint8_t *t = G2HT(const uint8_t, list + 4u);
    uint8_t *out = G2HT(uint8_t, vert), *bytes = kind2 ? NULL : G2HT(uint8_t, pal);
    uint32_t palette = 0;
    for (uint32_t i = 0; i < n; i++, t += TILE_SIZE, out += stride) {
        float f[5];
        uint32_t z;
        memcpy(f, t, sizeof f); memcpy(&z, t + 8, 4);
        const float right = (float)((double)f[0] + size), below = (float)((double)f[1] + size);
        const double u = f[3], v = f[4];
        const corner c[4] = {
            { f[0], f[1], z, ONE, diffuse, SPECULAR, (float)(u + u0), (float)(v + v0) },
            { f[0], below, z, ONE, diffuse, SPECULAR, (float)(u + u1), kind2 ? (float)((v + page) + v1) : (float)((v + v1) + page) },
            { right, f[1], z, ONE, diffuse, SPECULAR, (float)((u + page) + u2), (float)(v + v2) },
            { right, below, z, ONE, diffuse, SPECULAR, kind2 ? (float)((u + page) + u3) : (float)((u + u3) + page), kind2 ? (float)((v + page) + v3) : (float)((v + v3) + page) },
        };
        memcpy(out, c, sizeof c);
        if (!kind2) { memcpy(&palette, t + 20, 4); bytes[i] = (uint8_t)palette; }
    }
    const uint32_t last = vert + (n - 1u) * stride, first = kind2 ? 0x28u : 0x18u;
    for (uint32_t k = 0; k < 4; k++) LOCAL(first + 4u * k) = last + 0x20u * k;
    U32(set + 0x70u) = vert + n * stride;
    if (!kind2) { U32(set + 0x78u) = pal + n; U32(set + 0x7Cu) = palette; }
    LOCAL(0x14) = n;
}

/* The same in the lifted function's order, with every pointer and value read again where it reads them. */
#define LIST   (U32(VA_PAGES) + LOCAL(0x10) * LIST_SIZE)
#define TILE(o) (LIST + LOCAL(0x14) * TILE_SIZE + (o))
#define TF(o)  ((double)F32(TILE(o)))
#define SET    (U32(U32(VA_HANDLES + 4u * LOCAL(0x10)) + 8u))
#define PAGE_W ((double)F32(fp - 4u))
#define SIZE   ((double)F32(fp - 8u))
#define COPY(l, to, from) (U32(LOCAL(l) + (to)) = U32(TILE(from)))
#define PLUS(l, to, from) (F32(LOCAL(l) + (to)) = (float)(TF(from) + SIZE))
#define CORNER(l, k, X, Y, U, V) do { \
    LOCAL(l) = U32(SET + 0x70u) + 0x20u * (k); X; Y; COPY(l, 8u, 0xCu); \
    U32(LOCAL(l) + 0xCu) = ONE; U32(LOCAL(l) + 0x10u) = U32(VA_DIFFUSE); U32(LOCAL(l) + 0x14u) = SPECULAR; \
    F32(LOCAL(l) + 0x18u) = (float)(U); F32(LOCAL(l) + 0x1Cu) = (float)(V); } while (0)
static void quads_in_order(uint32_t fp, int kind2)
{
    for (LOCAL(0x14) = 0; (int32_t)LOCAL(0x14) < (int32_t)U32(LIST); LOCAL(0x14) = LOCAL(0x14) + 1u) {
        if (kind2) {
            CORNER(0x28, 0, COPY(0x28, 0, 4u), COPY(0x28, 4u, 8u), TF(0x10) + NUDGE(0x20), TF(0x14) + NUDGE(0x40));
            CORNER(0x2C, 1, COPY(0x2C, 0, 4u), PLUS(0x2C, 4u, 8u), TF(0x10) + NUDGE(0x24), (TF(0x14) + PAGE_W) + NUDGE(0x48));
            CORNER(0x30, 2, PLUS(0x30, 0, 4u), COPY(0x30, 4u, 8u), (TF(0x10) + PAGE_W) + NUDGE(0x28), TF(0x14) + NUDGE(0x44));
            CORNER(0x34, 3, PLUS(0x34, 0, 4u), PLUS(0x34, 4u, 8u), (TF(0x10) + PAGE_W) + NUDGE(0x2C), (TF(0x14) + PAGE_W) + NUDGE(0x4C));
        } else {
            *G2HT(uint8_t, U32(SET + 0x78u)) = (uint8_t)U32(TILE(0x18));
            U32(SET + 0x7Cu) = U32(TILE(0x18));
            CORNER(0x18, 0, COPY(0x18, 0, 4u), COPY(0x18, 4u, 8u), TF(0x10) + NUDGE(0x10), TF(0x14) + NUDGE(0x34));
            CORNER(0x1C, 1, COPY(0x1C, 0, 4u), PLUS(0x1C, 4u, 8u), TF(0x10) + NUDGE(0x14), (TF(0x14) + NUDGE(0x30)) + PAGE_W);
            CORNER(0x20, 2, PLUS(0x20, 0, 4u), COPY(0x20, 4u, 8u), (TF(0x10) + PAGE_W) + NUDGE(0x18), TF(0x14) + NUDGE(0x3C));
            CORNER(0x24, 3, PLUS(0x24, 0, 4u), PLUS(0x24, 4u, 8u), (TF(0x10) + NUDGE(0x1C)) + PAGE_W, (TF(0x14) + NUDGE(0x38)) + PAGE_W);
        }
        U32(SET + 0x70u) = U32(SET + 0x70u) + U32(SET + 0x40u);
        if (!kind2) U32(SET + 0x78u) = U32(SET + 0x78u) + 1u;
    }
}

/* What quads() writes for the page is apart from all it reads, and the vertices, the set and the palette bytes from each other.
 * (Tiles closer together than their four corners are fine: quads() writes them in the game's order.) */
static int roomy(uint32_t fp, uint32_t list, uint32_t n, uint32_t handle, uint32_t set, int kind2)
{
    const uint32_t stride = U32(set + 0x40u);
    if (n > 0x10000u || stride > 0x10000u) return 0;
    const struct { uint32_t at; uint64_t n; } b[] = {
        { U32(set + 0x70u), (uint64_t)(n - 1u) * stride + 0x80u }, { set, 0x90u }, { U32(set + 0x78u), n },   /* written; the last: not by kind 2 */
        { list, 4u + (uint64_t)n * TILE_SIZE }, { handle, 0x20u }, { fp - 0x34u, 0x38u }, { IMAGE_LO, IMAGE_HI - IMAGE_LO },
    };
    for (int i = 0; i < 3; i++)
        for (int j = i + 1; j < 7; j++)
            if (!(kind2 && (i == 2 || j == 2)) && !apart(b[i].at, b[i].n, b[j].at, b[j].n)) return 0;
    return 1;
}

static void call(uint32_t va)        /* a function of the game, its arguments pushed */
{
    g_esp -= 4u; U32(g_esp) = RECOMP_RETADDR;
    recomp_lookup(va)();
}

static void verts(void)
{
    const uint32_t sp = g_esp, fp = sp - 4u;
    U32(fp) = g_ebp;
    g_ebp = fp; g_esp = fp - 0x34u;
    call(0x00676578u);
    const uint32_t game = LOCAL(0xC) = g_eax;
    const uint32_t nudge = U32(game + 0xA90u) && !U32(game + 0xA98u) ? 0xBAE00000u : 0;   /* -7/4096 */
    static const uint8_t moved[8] = { 0x10, 0x14, 0x34, 0x30, 0x20, 0x24, 0x40, 0x48 }, not_moved[8] = { 0x18, 0x1C, 0x3C, 0x38, 0x28, 0x2C, 0x44, 0x4C };
    for (int i = 0; i < 8; i++) { U32(0x00D00000u + moved[i]) = nudge; U32(0x00D00000u + not_moved[i]) = 0; }
    for (LOCAL(0x10) = 0; (int32_t)LOCAL(0x10) < (int32_t)PAGES; LOCAL(0x10) = LOCAL(0x10) + 1u) {
        const uint32_t p = LOCAL(0x10), list = U32(VA_PAGES) + p * LIST_SIZE;
        g_eax = p * LIST_SIZE; g_ecx = U32(VA_PAGES);
        if ((int32_t)U32(list) <= 0) continue;
        if (!MEM16(U32(VA_HANDLES + 4u * p) + 0x18u)) {
            LOCAL(4) = 0x3D800000u;
            LOCAL(8) = U32(0x00CFF21Cu);
        } else {
            LOCAL(4) = 0x3E000000u;
            F32(fp - 8u) = (float)((double)F32(0x00CFF21Cu) * (double)F32(0x007B7918u));
            x87_dead();
        }
        g_edx = U32(list);
        g_esp -= 8u; U32(g_esp + 4u) = U32(U32(VA_HANDLES + 4u * p) + 8u); U32(g_esp) = g_edx;
        call(0x0066E272u);           /* room for the tiles' vertices in the page's polygon set */
        g_esp += 8u;
        if (g_eax) {
            const uint32_t handle = U32(VA_HANDLES + 4u * p), set = U32(handle + 8u), now = U32(VA_PAGES) + p * LIST_SIZE;
            const int32_t n = (int32_t)U32(now);
            const int kind2 = MEM16(handle + 0x1Au) == 2;
            if (n > 0) {
                x87_dead();
                if (roomy(fp, now, (uint32_t)n, handle, set, kind2)) {
                    if (kind2) quads(fp, now, (uint32_t)n, set, 1); else quads(fp, now, (uint32_t)n, set, 0);
                } else {
                    if (say_once(SAID_OVERLAP)) fprintf(stderr, "[field] page %u: its vertices overlap what they are made from: made in the game's order\n", p);
                    quads_in_order(fp, kind2);
                }
            } else {
                LOCAL(0x14) = 0;
            }
            g_ecx = kind2 ? LOCAL(0x14) : LOCAL(0x10) * LIST_SIZE;
        }
        g_eax = U32(VA_HANDLES + 4u * LOCAL(0x10));
        U32(g_eax + 0x14u) = 1;
    }
    g_edx = LOCAL(0x10);
    g_flag_k = FK_CMP; g_flag_a = LOCAL(0x10); g_flag_b = PAGES; g_flag_cf = 0;
    g_ebp = U32(fp);
    g_esp = sp + 4u;
}

#ifndef __SWITCH__
/* ---- FF7_FIELD_NATIVE_CHECK=<n> (the Mac's headless run) ----
 * Every n-th 0x6465FB, and every n-th layer's tiles, run lifted and native from one state. 0x6465FB: all of the guest's memory
 * is compared; a layer: the page lists and the stack around esp. The registers, flags and the x87 stack each time. */
static struct { ff7_native_ranges r; ff7_native_state before, lifted, native; uint32_t (*arg)[7]; uint32_t n, room; int on; } g_ck;
static unsigned long g_checked[3], g_different;   /* 0x6465FB, layers, their tiles */

static void check_begin(void)
{
    static unsigned long calls;
    g_ck.on = ++calls % (unsigned long)g_check == 0;
    if (!g_ck.on) return;
    g_ck.n = 0;
    g_ck.r = (ff7_native_ranges){ { { U32(VA_PAGES), U32(VA_PAGES) + PAGES * LIST_SIZE }, { g_esp - 0x100u, g_esp + 0x100u } }, 2 };
    ff7_native_take(&g_ck.before, &g_ck.r);
}
static void check_tile(const uint32_t arg[7])
{
    if (!g_ck.on) return;
    if (arg[6] >= PAGES) { g_ck.on = 0; return; }   /* it writes outside of what is compared */
    if (g_ck.n == g_ck.room && !(g_ck.arg = realloc(g_ck.arg, (g_ck.room += 4096) * sizeof *g_ck.arg))) abort();
    memcpy(g_ck.arg[g_ck.n++], arg, 28);
}
static void check_end(void)
{
    if (!g_ck.on) return;
    ff7_native_take(&g_ck.native, &g_ck.r);
    ff7_native_put(&g_ck.before, &g_ck.r);
    const recomp_func_t f = recomp_lookup(TILE_FN);
    for (uint32_t i = 0; i < g_ck.n; i++) {   /* as FFNx's bridge calls it (src/ffnx_bridge/guest_abi.h call_va) */
        const uint32_t s[8] = { g_eax, g_ecx, g_edx, g_esp, g_ebx, g_esi, g_edi, g_ebp };
        double st[8];
        const int top = g_fp_top;
        memcpy(st, g_st, sizeof st);
        g_esp -= 28u; memcpy(G2H(g_esp), g_ck.arg[i], 28);
        g_esp -= 4u; U32(g_esp) = RECOMP_RETADDR;
        f();
        g_eax = s[0]; g_ecx = s[1]; g_edx = s[2]; g_esp = s[3]; g_ebx = s[4]; g_esi = s[5]; g_edi = s[6]; g_ebp = s[7];
        memcpy(g_st, st, sizeof st); g_fp_top = top;
    }
    ff7_native_take(&g_ck.lifted, &g_ck.r);
    ff7_native_put(&g_ck.native, &g_ck.r);
    g_different += (unsigned long)ff7_native_differs(&g_ck.lifted, &g_ck.r, g_ck.r.n, 0, 0, 1, "[field]", TILE_FN, "", g_different < 10);
    g_checked[1]++; g_checked[2] += g_ck.n;
}
static void check_verts(void)
{
    static unsigned long calls;
    static ff7_native_ranges r;
    static ff7_native_state before, lifted;
    if (++calls % (unsigned long)g_check) { verts(); return; }
    ff7_native_ranges_all(&r);
    ff7_native_take(&before, &r);
    ff7_native_heap_keep(1);         /* 0x66E272 may allocate */
    ff7_override_remove(VERTS_FN);
    g_lifted();
    ff7_override_install(VERTS_FN, g_target);
    ff7_native_take(&lifted, &r);
    ff7_native_put(&before, &r);
    ff7_native_heap_keep(0);
    verts();
    g_different += (unsigned long)ff7_native_differs(&lifted, &r, r.n, 0, 0, 1, "[field]", VERTS_FN, "", g_different < 10);
    if (++g_checked[0] % 10 == 1)
        fprintf(stderr, "[field] check: calls compared: 0x6465FB %lu, layers %lu (0x6464BA %lu): %lu different\n", g_checked[0], g_checked[1], g_checked[2], g_different);
}
static void native_verts(void) { if (__builtin_expect(g_check, 0)) check_verts(); else verts(); }
#else
static void native_verts(void) { verts(); }
#endif

/* ---- the hook ------------------------------------------------------------------------------------------------------- */
/* The tiles taken this frame. The game empties the lists after the picture is drawn. */
static uint32_t tiles_taken(void)
{
    uint32_t n = 0;
    const uint32_t lists = U32(VA_PAGES);
    for (uint32_t p = 0; lists && p < PAGES; p++) n += U32(lists + p * LIST_SIZE);
    return n;
}

static uint32_t called(void) { return TILES_CALL + 5u + U32(TILES_CALL + 1u); }

/* Runs as the call at 0x63A6D4 would (its return address is pushed). */
static void tiles(void)
{
    const recomp_func_t f = recomp_lookup(called());
    if (called() != TILES_FN) {   /* a patch since the start: what it calls, without us from now on */
        fprintf(stderr, "[field] the call at 0x%08X was changed to 0x%08X: the native tiles are out\n", TILES_CALL, called());
        ff7_callsite_remove(TILES_CALL);
        g_refused = ALL_FN;
        if (f) f(); else ff7_interp_run(called());
        return;
    }
    FF7R_PERF_T0(t0);
    ff7_field_native_arm();
    f();
    ff7_field_native_disarm();
    FF7R_PERF(ff7r_perf_field_tiles(t0, tiles_taken()));
}

/* ---- the knob ------------------------------------------------------------------------------------------------------- */
const char *ff7_field_native_label(void)
{
    static char part[40];
    if (g_knob != FF7_KNOB_ALT) return NULL;
    switch (ff7_field_native_state()) {
    case NX_PERF_NATIVE_ON: return "Game code: NATIVE";
    case NX_PERF_NATIVE_NONE: return "Game code: LIFTED (native refused)";
    case NX_PERF_NATIVE_PART:
        snprintf(part, sizeof part, "Game code: NATIVE, %d of %d", NFN - kept_lifted(), NFN);
        return part;
    default: return "Game code: LIFTED";
    }
}

void ff7_field_native_turn(uint32_t ms)
{
    if (g_knob == FF7_KNOB_ALT && ff7_turn_frame(&g_turn, ms, 1))
        fprintf(stderr, "[field] FF7_FIELD_NATIVE=alt: from here the %s code\n", g_turn.on ? "native" : "lifted");
}

void ff7_field_native_frame(void)
{
    static uint64_t last;
    if (g_knob == FF7_KNOB_ON) ff7_matrix_native_arm(1);
    if (g_knob != FF7_KNOB_ALT) return;
    FF7R_PERF(ff7r_perf_native(ff7_field_native_state()));   /* of the frame that ends here */
    const uint64_t now = ff7r_perf_ticks(), freq = ff7r_perf_freq();
    if (!last) last = now;
    const uint64_t ms = (now - last) * 1000u / freq;
    last += ms * freq / 1000u;
    ff7_field_native_turn(ms > 1000u ? 1000u : (uint32_t)ms);
    ff7_matrix_native_arm(ff7_field_native_on());
}

void ff7_field_native_install(void)
{
    int bad;
    const char *e = getenv("FF7_FIELD_NATIVE");
    g_knob = ff7_knob(e, FF7_KNOB_ON, &bad);
    fprintf(stderr, "[field] FF7_FIELD_NATIVE=%s%s: a field's background tiles and the engine's matrix functions run %s\n", e && *e ? e : "1 (unset: the default)",
            bad ? " not understood (0 off, 1 on, alt in turns): 1" : "",
            g_knob == FF7_KNOB_ALT ? "natively and as lifted, in turns of 10 s, the native code first" : g_knob ? "natively" : "as lifted");
    if (!g_knob && !ff7r_perf_requested()) return;   /* with FF7_PERF the hook stays: the lifted tiles' time and number */
#ifndef __SWITCH__
    const char *c = getenv("FF7_FIELD_NATIVE_CHECK");
    g_check = g_knob && c && atoi(c) > 0 ? atoi(c) : 0;
    ff7_matrix_native_check(g_check);
    if (g_check) fprintf(stderr, "[field] check: every %d-th call lifted and native, compared\n", g_check);
#endif
    uint32_t t = 0;
    const char *why = *G2HT(uint8_t, TILES_CALL) != 0xE8 || called() != TILES_FN ? "is patched (a mod's hext)"
                      : ff7_callsite_any(TILES_CALL, TILES_CALL + 1u) ? "is hooked by someone else"
                      : !(t = ff7_override_native(tiles)) ? "cannot be hooked: the table of native functions is full (MAX_NATIVE, src/host/ff7_overrides.c)"
                      : ff7_callsite_install(TILES_CALL, t, TILES_FN) != 0 ? "cannot be hooked: the table of hooked calls is full (MAX_CALLSITES, src/host/ff7_overrides.c)" : NULL;
    g_refused = why ? ALL_FN : 0;
    if (g_knob) ff7_matrix_native_arm(1);
    if (why)
        fprintf(stderr, "[field] the call of the tile function at 0x%08X %s: the tiles run as lifted\n", TILES_CALL, why);
    else if (ff7_override_active(DRAW_FN) && !ff7_interp_marked(DRAW_FN))   /* interpreted, it still makes the call */
        fprintf(stderr, "[field] the field's drawing (0x%08X) is replaced: the tiles are native only where it makes the call at 0x%08X\n", DRAW_FN, TILES_CALL);
}
