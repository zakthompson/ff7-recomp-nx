/* ff7_world_native.c - the world map's terrain transform in native code (FF7_WORLD_NATIVE, S1c Task 22).
 *
 * The PC game transforms, bends, projects and culls the world map's ground on the CPU: 0x751EFC, once a frame, 16 to 25
 * blocks of 122 vertices. That is x87 code in tiny functions, and lifted it is most of the map's frame on Switch 1.
 * Here are the functions it spends its time in, with the lift's own arithmetic (every operation in double, a float where
 * the game stores one), so every result is the same bit for bit:
 *   0x75F0AD(vertices, bend start)  camera space, and the bend from the depth and the distance to the screen's middle
 *   0x75F263()                      projection and the two on-screen flags of each vertex
 *   0x75F68C(first, end, normals,)  per triangle: off the screen or facing away -> next; the others run lifted
 *   0x68DAE1(matrix, normal, ...)   one vertex's light, three for each triangle that is built
 * They leave what the lifted functions leave, the registers, flags and x87 stack included (the comparison is
 * tests/headless/test_world_native.c, and FF7_WORLD_NATIVE_CHECK in the Mac's headless run), and keep nothing of their
 * own between two calls: a save state misses nothing.
 *
 * WHERE. The game's one call of 0x751EFC (at 0x750998) is hooked; the replacements are in place only while it runs. The
 * helpers it shares with the rest of the engine are untouched elsewhere, and FFNx, a mod's hext or the interpreter can
 * take any of these functions between two frames as if this file were not there.
 *
 * WHICH CODE. Before each run the guest's bytes of every function replaced or inlined are compared (as hashes) with the
 * code this was written for: the game's own, and FFNx's external world mesh option in 0x75F0AD (three stores blanked:
 * no bend, the shader does it). The five operands FFNx's wide screen points at its own variables are left out of the
 * hashes and read as they are. Anything else there (a mod's hext), a hook on a call inside, or a function someone else
 * replaced: that function runs as without this file (lifted, or interpreted for a patch), and one line says so.
 *
 * NOT BUILT. With FFNx's external mesh the ground is FFNx's own draw, and FFNx makes the three functions that draw the
 * game's (0x74C179, 0x74C3F0, 0x74C589) jump over the loops over the polygon sets at 0xE2BBD8. Those loops are the only
 * readers of what 0x75F68C builds, so with all three jumps and the blanked bend in place the triangles are not built;
 * 0xE37520 (ground in the middle of the screen: the game reads it for its own logic) is still set. Everything else
 * 0x751EFC does stays: the ground's height under the models comes from the vertices of 0x75F0AD. */
#include <arm_neon.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "recomp_types.h"
#include "ff7_perf.h"
#include "ff7_world_native.h"
#ifdef RECOMP_X87_WINDOW
#error "ff7_world_native.c: x87_dead() describes the lift's shifted x87 stack, not the sliding window"
#endif

int ff7_override_install(uint32_t va, uint32_t target);   /* ff7_overrides.c */
void ff7_override_remove(uint32_t va);
int ff7_override_active(uint32_t va);
uint32_t ff7_override_native(recomp_func_t f);
int ff7_callsite_install(uint32_t site, uint32_t target, uint32_t orig);
int ff7_callsite_any(uint32_t lo, uint32_t hi);

#define U32(va) MEM32(va)            /* any alignment: operands inside the code too */
#define F32(va) (*G2HT(float, (va)))
#define ARG(n)  U32(g_esp + 4u + 4u * (n))
#define RET()   (g_esp += 4u)

/* the world map's variables */
#define VA_XYZ     0x00E38338u   /* 126 vertices, 3 floats: the block's, bent */
#define VA_SCREEN  0x00E38938u   /* 3 floats: x, y on the screen, depth in the camera */
#define VA_CLIP    0x00E38F38u   /* 4 floats: projected */
#define VA_FULL    0x00E39738u   /* the camera's matrix times the projection */
#define VA_VIEW    0x00E39778u   /* the camera's matrix */
#define VA_ONSCR   0x00E397B8u   /* uint32: bit 0 between left and right, bit 8 between top and bottom */
#define VA_SCREEN_W 0x00DE68F8u
#define VA_SCREEN_H 0x00DE67E8u
#define VA_SCREEN_X 0x00E2C424u
#define VA_SCREEN_Y 0x00E2C428u

/* ---- the functions, and the guest code each native one stands for ---------------------------------------------- */
enum { TRANSFORM, PROJECT, CULL, LIGHT, NFN };
static void native_transform(void);
static void native_project(void);
static void native_cull(void);
static void native_light(void);
static const struct { uint32_t va; recomp_func_t native; } g_fn[NFN] = {
    { 0x0075F0ADu, native_transform }, { 0x0075F263u, native_project }, { 0x0075F68Cu, native_cull }, { 0x0068DAE1u, native_light },
};
#define USES(f) (1u << (f))
/* [lo, hi): a function; users: the native functions that replace it or have it inlined. operand: 4-byte operands left
 * out of the hash. hash2: a second known code (0: none). */
static const struct { uint32_t lo, hi; unsigned users; uint32_t operand[3]; uint64_t hash, hash2; } g_code[] = {
    { 0x0075F0ADu, 0x0075F263u, USES(TRANSFORM), { 0 }, 0x23584E28D56838A3ull, 0x93A4BCB41E861D30ull },   /* the second: FFNx's external mesh */
    { 0x0075F263u, 0x0075F68Cu, USES(PROJECT), { 0x0075F271u, 0x0075F283u, 0x0075F289u }, 0x4222A08681C1FB1Eull, 0 },
    { 0x0075F68Cu, 0x0076085Fu, USES(CULL), { 0x0075F73Au, 0x0075F742u }, 0x791F7CAA8A53DE36ull, 0 },
    { 0x0066CE40u, 0x0066CED8u, USES(TRANSFORM) | USES(PROJECT), { 0 }, 0x264D938A5E9B0FA9ull, 0 },             /* 4x4 matrix, point */
    { 0x0066CF4Du, 0x0066CF7Eu, USES(TRANSFORM), { 0 }, 0x3BB568AAB1E2419Dull, 0 },                             /* its third row */
    { 0x0075F090u, 0x0075F0ADu, USES(TRANSFORM) | USES(PROJECT) | USES(CULL), { 0 }, 0xA781ED5EAE0DB443ull, 0 },   /* float to int */
    { 0x00760CC4u, 0x00760D1Bu, USES(CULL), { 0 }, 0x4C4740441F011FD6ull, 0 },                                  /* a triangle's area */
    { 0x0068DAE1u, 0x0068DBF4u, USES(LIGHT), { 0 }, 0xC3F3312D6BE831ECull, 0 },
    { 0x0066CFE8u, 0x0066D05Du, USES(LIGHT), { 0 }, 0xCFCD66B40C691C43ull, 0 },                                 /* 3x4 matrix, point */
};
#define NCODE (sizeof g_code / sizeof g_code[0])
/* The draw functions' jumps over the terrain's polygon sets as FFNx's external mesh option writes them: the
 * instructions from the end of the frame set-up to the jump's operand. */
static const struct { uint32_t lo, hi; uint64_t hash; } g_nodraw[3] = {
    { 0x0074C1A3u, 0x0074C1ACu, 0xBC3405ED328D6D0Eull },
    { 0x0074C41Au, 0x0074C423u, 0x66EB0580524921C9ull },
    { 0x0074C5B3u, 0x0074C5BCu, 0x4E30E28926C8AB5Bull },
};

static uint32_t g_target[NFN];       /* ff7_override_native's number of each */
static recomp_func_t g_lifted[NFN];
static unsigned g_armed;             /* 1 << function: in place now (counted, native or not) */
static unsigned g_known;             /* 1 << function: its code is known; the others run as without this file */
static int g_on = 1, g_mesh, g_noemit;
static uint32_t g_blocks;            /* this frame's */
static unsigned g_said;              /* lines said once a run */
enum { SAID_CODE = 1, SAID_HOOK = 1 << NFN, SAID_TAKEN = 1 << 2 * NFN, SAID_NEGATIVE = 1 << 3 * NFN, SAID_MARKED = 2 << 3 * NFN, SAID_ON = 4 << 3 * NFN };   /* SAID_ON: three, one per variant */

static int say_once(unsigned bit)
{
    if (g_said & bit) return 0;
    g_said |= bit;
    return 1;
}

static uint64_t code_hash(uint32_t lo, uint32_t hi, const uint32_t operand[3])
{
    uint64_t h = 0x9E3779B97F4A7C15ull ^ lo;
    for (uint32_t va = lo; va < hi; va += 8) {
        uint64_t w = 0;
        memcpy(&w, G2H(va), hi - va < 8 ? hi - va : 8);
        for (int i = 0; operand && i < 3 && operand[i]; i++)
            if (va < operand[i] + 4u && operand[i] < va + 8u) {   /* its bytes in this word: 0 */
                const int s = ((int)(operand[i] - va)) * 8;
                w &= ~(s < 0 ? 0xFFFFFFFFull >> -s : 0xFFFFFFFFull << s);
            }
        h = (h ^ w) * 0xFF51AFD7ED558CCDull;
        h ^= h >> 32;
    }
    return h;
}

unsigned ff7_world_native_arm(void)
{
    unsigned ok = g_on ? USES(NFN) - 1u : 0;
    g_mesh = g_noemit = 0;
    for (size_t i = 0; ok && i < NCODE; i++) {
        const uint64_t h = code_hash(g_code[i].lo, g_code[i].hi, g_code[i].operand);
        const int second = g_code[i].hash2 && h == g_code[i].hash2;
        if (i == 0) g_mesh = second;
        int own = 0;   /* one of the four themselves: who has replaced it is looked at below */
        for (int f = 0; f < NFN; f++) own |= g_code[i].lo == g_fn[f].va;
        if (h != g_code[i].hash && !second) {
            for (int f = 0; f < NFN; f++)
                if ((g_code[i].users & USES(f)) && say_once(SAID_CODE << f))
                    fprintf(stderr, "[world] 0x%08X is not native: the code at 0x%08X is not one this knows (a mod's patch? hash %016llX)\n",
                            g_fn[f].va, g_code[i].lo, (unsigned long long)h);
            ok &= ~g_code[i].users;
        } else if (ff7_callsite_any(g_code[i].lo, g_code[i].hi) ||
                   (!own && ff7_override_active(g_code[i].lo))) {
            for (int f = 0; f < NFN; f++)
                if ((g_code[i].users & USES(f)) && say_once(SAID_HOOK << f))
                    fprintf(stderr, "[world] 0x%08X is not native: 0x%08X is replaced or hooked\n", g_fn[f].va, g_code[i].lo);
            ok &= ~g_code[i].users;
        }
    }
    if (g_mesh && (ok & USES(CULL))) {
        g_noemit = 1;
        for (int i = 0; i < 3; i++) g_noemit &= code_hash(g_nodraw[i].lo, g_nodraw[i].hi, NULL) == g_nodraw[i].hash;
    }
    g_known = ok;
    unsigned arm = 0;
    for (int f = 0; f < NFN; f++) {
        if (!g_lifted[f]) { g_lifted[f] = recomp_lookup(g_fn[f].va); g_target[f] = ff7_override_native(g_fn[f].native); }
        const int count = f == TRANSFORM && FF7R_PERF_ON();   /* in place even if not known: it counts the blocks */
        if (!(ok & USES(f)) && !count) continue;
        if (ff7_override_active(g_fn[f].va)) {   /* FFNx's, or interpreted for a mod's patch: theirs */
            if (say_once(SAID_TAKEN << f)) fprintf(stderr, "[world] 0x%08X is not native: it is already replaced or interpreted (FFNx, a mod's patch): left alone\n", g_fn[f].va);
            continue;
        }
        if (g_target[f] && ff7_override_install(g_fn[f].va, g_target[f]) == 0) arm |= USES(f);
    }
    g_armed = arm;
    arm &= ok;
    if (arm && say_once(SAID_ON << (g_mesh + g_noemit)))
        fprintf(stderr, "[world] terrain: %d of %d functions native, %s\n", __builtin_popcount(arm), NFN,
                !g_mesh ? "the game's own code" : g_noemit ? "FFNx's external mesh (no bend; the game's triangles are not built, nothing draws them)"
                                                             : "FFNx's external mesh (no bend; the game's triangles are still built)");
    return arm | (g_noemit && (arm & USES(CULL)) ? FF7_WN_NOEMIT : 0);
}

void ff7_world_native_disarm(void)
{
    for (int f = 0; f < NFN; f++)
        if (g_armed & USES(f)) ff7_override_remove(g_fn[f].va);
    g_armed = 0;
}

/* The lifted function itself, from inside its replacement. */
static void lifted(int f)
{
    ff7_override_remove(g_fn[f].va);
    g_lifted[f]();
    ff7_override_install(g_fn[f].va, g_target[f]);
}

/* ---- the lift's arithmetic --------------------------------------------------------------------------------------- */
/* A push moves the lift's x87 stack one place up, a pop back down with a zero at the end: a function that had `depth`
 * values of its own on it leaves that many zeros. */
static void x87_dead(int depth)
{
    for (int i = 8 - depth; i < 8; i++) { g_st[i] = 0.0; g_st_i64[i] = 0; }
}
static void flags_cmp(uint32_t a, uint32_t b)
{
    g_flag_k = FK_CMP; g_flag_a = a; g_flag_b = b; g_flag_cf = a < b;
}

/* 0x75F090, float to int: fistp qword (out of range or not a number: the "indefinite"), of which the game takes the low
 * half. It stores the quadword over the esi and ebx it had saved, so a call leaves its halves in them: every function
 * here leaves them as its last conversion would. */
static inline int64_t to_quad(float v)
{
    const double r = fp_round_cw((double)v, g_fpu_cw);
    return r >= -9223372036854775808.0 && r < 9223372036854775808.0 ? (int64_t)r : INT64_MIN;
}
static inline int32_t low(int64_t q) { return (int32_t)(uint32_t)(uint64_t)q; }
static inline uint32_t high(int64_t q) { return (uint32_t)((uint64_t)q >> 32); }

/* 0x66CE40: a point through a 4x4 matrix. The product of two floats is exact in a double, so a fused multiply-add gives
 * the bits of the game's multiply and add. */
typedef struct { float64x2_t lo[4], hi[4]; } mat4;
static inline mat4 mat4_load(uint32_t va)
{
    mat4 m;
    for (int i = 0; i < 4; i++) {
        const float32x4_t r = vld1q_f32(G2HT(float, va + 16u * (uint32_t)i));
        m.lo[i] = vcvt_f64_f32(vget_low_f32(r));
        m.hi[i] = vcvt_high_f64_f32(r);
    }
    return m;
}
static inline float32x4_t mat4_point(const mat4 *m, double x, double y, double z)
{
    float64x2_t lo = vmulq_n_f64(m->lo[0], x), hi = vmulq_n_f64(m->hi[0], x);
    lo = vfmaq_n_f64(lo, m->lo[1], y); hi = vfmaq_n_f64(hi, m->hi[1], y);
    lo = vfmaq_n_f64(lo, m->lo[2], z); hi = vfmaq_n_f64(hi, m->hi[2], z);
    return vcvt_high_f32_f64(vcvt_f32_f64(vaddq_f64(lo, m->lo[3])), vaddq_f64(hi, m->hi[3]));
}

/* ---- 0x75F0AD(vertices, bend start) ------------------------------------------------------------------------------- */
#define BLOCK_VERTS 122
static void call(uint32_t va, uint32_t a, uint32_t b, int n)   /* a lifted cdecl function, from a native one */
{
    const uint32_t sp = g_esp;
    if (n > 1) { g_esp -= 4; U32(g_esp) = b; }
    if (n > 0) { g_esp -= 4; U32(g_esp) = a; }
    g_esp -= 4; U32(g_esp) = 0;
    recomp_lookup(va)();
    g_esp = sp;
}

static void transform(void)
{
    const uint32_t src = ARG(0);
    const int32_t start = (int32_t)ARG(1);
    /* the camera's matrix, then times the projection: the game's functions, their frames where the lifted ones are */
    const uint32_t sp = g_esp;
    g_esp -= 4u + 0x34u;
    call(0x0066100Du, 0, 0, 0);
    call(0x006617E9u, g_eax, VA_VIEW, 2);
    call(0x0069C69Fu, VA_VIEW, U32(0x00E360F4u), 2);
    call(0x0067D2BFu, VA_VIEW, VA_FULL, 2);
    g_esp = sp;

    const int32_t middle = (int32_t)((U32(VA_SCREEN_W) >> 1) + U32(VA_SCREEN_X));
    const mat4 full = mat4_load(VA_FULL);
    const float *view = G2HT(const float, VA_VIEW);
    const double v2 = view[2], v6 = view[6], v10 = view[10], v14 = view[14];
    const double by_depth = F32(0x007B7EF0u), by_side = F32(0x007B7EF4u);
    const int16_t *s = G2HT(const int16_t, src);
    float *xyz = G2HT(float, VA_XYZ), *screen = G2HT(float, VA_SCREEN);
    int32_t depth = 0;   /* of the vertex before: its bend is done here, one vertex late, as the game does */
    int64_t side = 0;
    for (int i = 0; i < BLOCK_VERTS; i++, s += 4, xyz += 3, screen += 3) {
        const double x = s[0], y = s[1], z = s[2];
        xyz[0] = (float)x; xyz[1] = (float)y; xyz[2] = (float)z;
        const float32x4_t c = mat4_point(&full, x, y, z);
        const float d = (float)(((v2 * x + v6 * y) + v10 * z) + v14);
        screen[2] = d;
        if (!g_mesh) {
            const int32_t past = (int32_t)((uint32_t)depth - (uint32_t)start);
            if (past > 0) {
                int32_t off = (int32_t)((uint32_t)low(side) - (uint32_t)middle);
                if (off < 0) off = (int32_t)(0u - (uint32_t)off);
                const float a = (float)((double)past * by_depth), b = (float)((double)off * by_side);
                const double sum = (double)a + (double)b;
                const float drop = (float)(sum * (double)(float)sum);
                xyz[-2] = (float)((double)xyz[-2] - (double)drop);
            }
            depth = low(to_quad(d)) >> 2;
        }
        side = to_quad((float)((double)vgetq_lane_f32(c, 0) / (double)vgetq_lane_f32(c, 3)));
    }
    ARG(0) = src + 8u * BLOCK_VERTS;
    g_eax = g_esi = (uint32_t)low(side); g_ebx = high(side); g_ecx = (uint32_t)depth; g_edx = 12u * (BLOCK_VERTS - 1);
    flags_cmp(BLOCK_VERTS, BLOCK_VERTS);
    x87_dead(6);
    RET();
}

/* ---- 0x75F263() ------------------------------------------------------------------------------------------------------ */
static void project(void)
{
    /* FFNx's wide screen changes the operands: read, not assumed */
    const int32_t left = (int32_t)U32(U32(0x0075F271u)), right = (int32_t)(U32(U32(0x0075F283u)) + U32(U32(0x0075F289u)));
    const int32_t top = (int32_t)U32(VA_SCREEN_Y), bottom = (int32_t)(U32(VA_SCREEN_H) + U32(VA_SCREEN_Y));
    const mat4 full = mat4_load(VA_FULL);
    const double one = F32(0x007B7EF8u);
    const float *xyz = G2HT(const float, VA_XYZ);
    float *screen = G2HT(float, VA_SCREEN), *clip = G2HT(float, VA_CLIP);
    uint32_t *on = G2HT(uint32_t, VA_ONSCR);
    int64_t last = 0;
    /* transformed in threes, a three ahead of the projection: the last three are transformed only */
    for (int i = 0; i < 126; i++, xyz += 3, clip += 4) {
        const float32x4_t c = mat4_point(&full, xyz[0], xyz[1], xyz[2]);
        vst1q_f32(clip, c);
        if (i >= 123) continue;
        const float over_w = (float)(one / (double)vgetq_lane_f32(c, 3));
        const float x = (float)((double)vgetq_lane_f32(c, 0) * (double)over_w), y = (float)((double)vgetq_lane_f32(c, 1) * (double)over_w);
        screen[3 * i] = x; screen[3 * i + 1] = y;
        const int32_t ix = low(to_quad(x));
        const int64_t qy = to_quad(y);
        const int32_t iy = low(qy);
        last = qy;
        on[i] = (uint32_t)((ix < right) & (ix >= left)) | (uint32_t)((iy < bottom) & (iy >= top)) << 8;
    }
    g_eax = 123; g_ecx = 0; g_edx = 126; g_esi = (uint32_t)low(last); g_ebx = high(last);
    flags_cmp(0, 0);
    x87_dead(6);
    RET();
}

/* ---- 0x75F68C(first, end, normals, polygons) -------------------------------------------------------------------------- */
/* fcomp's C0: below, or not a number */
static inline int below(float a, float b) { return !((double)a >= (double)b); }

/* What a triangle in view leaves when nothing is built: ground nearer than 0xE37D28 around the middle of the screen sets
 * 0xE37520 (the game compares both x and y with the middle's x). Returns the function's last conversion. */
static int64_t middle_mark(const uint8_t *v, const float *a, const float *b, const float *c, float middle)
{
    float z;
    if (low(to_quad((float)((double)a[2] - (double)b[2]))) < 0) z = low(to_quad((float)((double)b[2] - (double)c[2]))) < 0 ? c[2] : b[2];
    else z = low(to_quad((float)((double)a[2] - (double)c[2]))) < 0 ? c[2] : a[2];
    const int64_t depth = to_quad(z);
    if ((int32_t)((uint32_t)low(depth) - U32(0x00E37D28u)) <= 0) {
        int around = 1;
        for (int i = 0; i < 2; i++)
            around &= (below(a[i], middle) | below(b[i], middle) | below(c[i], middle)) &
                      (below(middle, a[i]) | below(middle, b[i]) | below(middle, c[i]));
        if (around) U32(0x00E37520u) = 1;
    }
    for (int i = 0; i < 3; i++) {   /* behind the camera: the game goes no further */
        const int64_t w = to_quad(F32(VA_CLIP + 12u + 16u * v[i]));
        if (low(w) <= 0 || (i == 2 && !U32(0x00E37524u))) return w;
    }
    return depth;                   /* the fog's */
}

static void cull(void)
{
    const uint32_t first = ARG(0), end = ARG(1), normals = ARG(2);
    uint32_t polys = ARG(3);
    const uint32_t *on = G2HT(const uint32_t, VA_ONSCR);
    const float *screen = G2HT(const float, VA_SCREEN);
    const float middle = (float)(double)((U32(U32(0x0075F73Au)) >> 1) + U32(U32(0x0075F742u)));
    const uint32_t sp = g_esp;
    int built = 0, areas = 0;
    uint32_t edx = 0, ebx = g_ebx;
    for (uint32_t t = first; t != end; t += 12) {
        const uint8_t *v = G2HT(const uint8_t, t);
        const uint32_t any = on[v[0]] | on[v[1]] | on[v[2]];
        if (!(any & 0xFFu) || !(any & 0xFF00u)) { edx = !(any & 0xFF00u); continue; }
        const float *a = screen + 3 * v[0], *b = screen + 3 * v[1], *c = screen + 3 * v[2];
        const double ax = a[0], ay = a[1], bx = b[0], by = b[1], cx = c[0], cy = c[1];
        const int64_t area = to_quad((float)(((((ax * by + bx * cy) + cx * ay) - ax * cy) - bx * ay) - cx * by));   /* 0x760CC4 */
        areas = 1;
        if (low(area) < 0) { ebx = high(area); edx = normals; continue; }
        if (g_noemit) {
            ebx = high(middle_mark(v, a, b, c, middle));
        } else {   /* the game's own function, for this triangle only */
            if (!built) { ff7_override_remove(g_fn[CULL].va); built = 1; }
            g_esp = sp - 20u;
            U32(g_esp) = 0; U32(g_esp + 4) = t; U32(g_esp + 8) = t + 12u; U32(g_esp + 12) = normals; U32(g_esp + 16) = polys;
            g_lifted[CULL]();
            ebx = g_ebx;
        }
        edx = polys += 0x28u;
    }
    if (built) ff7_override_install(g_fn[CULL].va, g_target[CULL]);
    g_esp = sp;
    ARG(3) = polys;
    g_eax = g_ecx = end; g_edx = edx; g_ebx = ebx;
    flags_cmp(end, end);
    x87_dead(areas ? 2 : 1);
    RET();
}

/* ---- 0x68DAE1(matrix, normal, light's colour, base colour, out) ---------------------------------------------------- */
static void light(void)
{
    const float *m = G2HT(const float, ARG(0)), *n = G2HT(const float, ARG(1)), *colour = G2HT(const float, ARG(2));
    const uint8_t *base = G2HT(const uint8_t, ARG(3));
    uint8_t *out = G2HT(uint8_t, ARG(4));
    const double x = n[0], y = n[1], z = n[2], lo = F32(0x007B7B3Cu), hi = F32(0x007B7B44u);
    float r[3];
    for (int i = 0; i < 3; i++, m += 4) r[i] = (float)((((double)m[0] * x + (double)m[1] * y) + (double)m[2] * z) + (double)m[3]);   /* 0x66CFE8 */
    int cmp = 0;                 /* the last comparison: the flags the function leaves */
    uint32_t edx = g_esp - 16u;  /* what edx held last: 0x66CFE8's result, or the pointer a branch below loads */
    for (int i = 0; i < 3; i++) {
        uint8_t w = 0;
        cmp = FPU_CMP((double)r[i], lo);
        const int dark = cmp == -1 || cmp == 2;   /* fcomp's C0 */
        int full = 0;
        if (!dark) {
            const float lit = (float)((double)colour[2 - i] * (double)r[i]);
            cmp = FPU_CMP((double)lit, hi);
            full = cmp != -1 && cmp != 2;
            w = full ? 0xFF : (uint8_t)fp_to_i32_cw((double)lit, g_fpu_cw);
        }
        out[2 - i] = w;
        if (i == 0 ? full : i == 1 && !full) edx = ARG(4);
        if (i == 2 && !dark) edx = ARG(2);
    }
    out[3] = base[3];
    g_edx = (edx & ~0xFFu) | base[3];
    g_eax = ARG(4); g_ecx = ARG(3);
    const uint32_t ah = (cmp == 2 ? 0x45u : cmp < 0 ? 0x01u : cmp == 0 ? 0x40u : 0u) | (((uint32_t)-g_fp_top & 7u) << 3);
    g_flag_k = FK_NARROW(FK_TEST, 24); g_flag_a = ah << 24; g_flag_b = 1u << 24; g_flag_cf = 0;
    x87_dead(5);
    RET();
}

/* ---- what the overrides run --------------------------------------------------------------------------------------- */
/* the function f from the state now: native, or lifted where the native one does not cover the call */
static void run(int f)
{
    switch (f) {
    case TRANSFORM:
        if (!(g_known & USES(TRANSFORM))) { lifted(f); return; }   /* here only to count the blocks (FF7_PERF) */
        if ((int32_t)ARG(1) < 0) {   /* the game then bends the first vertex with a local it never set */
            if (say_once(SAID_NEGATIVE)) fprintf(stderr, "[world] 0x0075F0AD ran lifted: a bend start below 0 (%d)\n", (int)ARG(1));
            lifted(f);
            return;
        }
        transform();
        return;
    case PROJECT:
        project();
        return;
    case CULL:
        if (U32(0x00E36110u) || ARG(0) == ARG(1)) {
            if (say_once(SAID_MARKED)) fprintf(stderr, "[world] 0x0075F68C ran lifted: %s\n", ARG(0) == ARG(1) ? "a block without triangles" : "the game marked a triangle (0xE36110)");
            lifted(f);
            return;
        }
        cull();
        return;
    default:
        light();
    }
}

#ifndef __SWITCH__
/* ---- FF7_WORLD_NATIVE_CHECK=<n> (the Mac's headless run) ----
 * The calls run lifted and native from one state; the registers, flags, x87 stack, the world map's variables and arrays
 * and the caller's stack are compared, and at every n-th call of a function all of the guest's memory (the image's data,
 * the heaps: the polygon sets). 0x75F68C is compared at its n-th calls only: what it builds is in the heaps. Only the
 * dead stack below esp is left out. Where triangles are not built, they are for the comparison, and then once more a
 * run without them must leave the image's data the same. */
#include "guest_alloc.h"
typedef struct { uint32_t reg[8], flag[4]; double st[8]; int64_t st64[8]; int top; } machine;
typedef struct { machine m; uint8_t *mem; } snapshot;
static int g_check, g_checking;
#define MAX_RANGES 66
static uint32_t g_range[MAX_RANGES][2];   /* what is compared: the stack and the variables, or all of the guest's memory */
int ff7_virtual_regions(uint32_t *pairs, int max);   /* ff7_virtual.c */
static int g_nrange;
static unsigned long g_checks[NFN], g_different;

static void machine_get(machine *m)
{
    memset(m, 0, sizeof *m);
    const uint32_t r[8] = { g_eax, g_ecx, g_edx, g_ebx, g_esp, g_ebp, g_esi, g_edi }, f[4] = { g_flag_k, g_flag_a, g_flag_b, g_flag_cf };
    memcpy(m->reg, r, sizeof r); memcpy(m->flag, f, sizeof f);
    memcpy(m->st, g_st, sizeof m->st); memcpy(m->st64, g_st_i64, sizeof m->st64);
    m->top = g_fp_top;
}
static void take(snapshot *s)
{
    machine_get(&s->m);
    size_t at = 0;
    for (int i = 0; i < g_nrange; i++) { memcpy(s->mem + at, G2H(g_range[i][0]), g_range[i][1] - g_range[i][0]); at += g_range[i][1] - g_range[i][0]; }
}
static void put(const snapshot *s)
{
    g_eax = s->m.reg[0]; g_ecx = s->m.reg[1]; g_edx = s->m.reg[2]; g_ebx = s->m.reg[3];
    g_esp = s->m.reg[4]; g_ebp = s->m.reg[5]; g_esi = s->m.reg[6]; g_edi = s->m.reg[7];
    g_flag_k = s->m.flag[0]; g_flag_a = s->m.flag[1]; g_flag_b = s->m.flag[2]; g_flag_cf = s->m.flag[3];
    memcpy(g_st, s->m.st, sizeof s->m.st); memcpy(g_st_i64, s->m.st64, sizeof s->m.st64);
    g_fp_top = s->m.top;
    size_t at = 0;
    for (int i = 0; i < g_nrange; i++) { memcpy(G2H(g_range[i][0]), s->mem + at, g_range[i][1] - g_range[i][0]); at += g_range[i][1] - g_range[i][0]; }
}
/* a: the lifted run's end; the state now is the native one's. ranges: how many of them; [skip_lo, skip_hi) may differ. */
static void compare(int f, const snapshot *a, uint32_t skip_lo, uint32_t skip_hi, int ranges, int x87, const char *how)
{
    machine now;
    machine_get(&now);
    if (!x87) { memcpy(now.st, a->m.st, sizeof now.st); memcpy(now.st64, a->m.st64, sizeof now.st64); }
    int bad = memcmp(&now, &a->m, sizeof now) != 0;
    if (bad && g_different < 10)
        fprintf(stderr, "[world] check: 0x%08X%s DIFFERENT: registers %08X %08X %08X %08X %08X, native %08X %08X %08X %08X %08X (or flags, x87)\n", g_fn[f].va, how,
                a->m.reg[0], a->m.reg[1], a->m.reg[2], a->m.reg[3], a->m.reg[6], now.reg[0], now.reg[1], now.reg[2], now.reg[3], now.reg[6]);
    size_t at = 0;
    for (int i = 0; i < ranges; i++) {
        const uint32_t lo = g_range[i][0], n = g_range[i][1] - lo;
        if (memcmp(a->mem + at, G2H(lo), n))
            for (uint32_t k = 0; k < n; k += 4)
                if (memcmp(a->mem + at + k, G2HT(uint8_t, lo + k), 4) && !(lo + k >= skip_lo && lo + k < skip_hi)) {
                    uint32_t was;
                    memcpy(&was, a->mem + at + k, 4);
                    if (g_different < 10) fprintf(stderr, "[world] check: 0x%08X%s DIFFERENT at 0x%08X: %08X, native %08X\n", g_fn[f].va, how, lo + k, was, U32(lo + k));
                    bad = 1;
                    break;
                }
        at += n;
    }
    g_different += (unsigned long)bad;
}
static void heap_keep(int keep)
{
    static uint32_t *pairs, n;
    static uint64_t live;
    enum { MAX = 1 << 18 };
    if (!pairs && !(pairs = malloc(2 * MAX * sizeof *pairs))) abort();
    guest_alloc_lock();
    if (keep) { n = guest_alloc_free_ranges(pairs, MAX); live = guest_alloc_live_bytes(); }
    else if (n < MAX) guest_alloc_set_free_ranges(pairs, n, live);
    guest_alloc_unlock();
}
static void checked(int f)
{
    static snapshot before, after;
    static size_t room;
    static uint32_t image[2] = { 0x007B6000u, 0x00F6F000u }, heap[2];
    static unsigned long calls[NFN];
    const int whole = f != LIGHT && ++calls[f] % (unsigned long)g_check == 0;
    if (!heap[0]) { guest_alloc_arena(&heap[0], &heap[1]); heap[1] = heap[0]; }
    while (whole && guest_mem_committed(heap[0], heap[1] + 0x100000u)) heap[1] += 0x100000u;
    if (whole) {
        g_range[0][0] = image[0]; g_range[0][1] = image[1];
        g_range[1][0] = heap[0]; g_range[1][1] = heap[1];
        g_nrange = 2;
        uint32_t v[2 * MAX_RANGES];   /* the game's VirtualAlloc regions (its C library's heap): their committed start */
        const int n = ff7_virtual_regions(v, MAX_RANGES);
        for (int i = 0; i < n && g_nrange < MAX_RANGES; i++) {
            uint32_t end = v[2 * i];
            while (end < v[2 * i] + v[2 * i + 1] && guest_mem_committed(end, end + 0x1000u)) end += 0x1000u;
            if (end > v[2 * i]) { g_range[g_nrange][0] = v[2 * i]; g_range[g_nrange++][1] = end; }
        }
    } else {
        g_range[0][0] = g_esp; g_range[0][1] = g_esp + 0x800u;
        g_range[1][0] = 0x00DE0000u; g_range[1][1] = 0x00E40000u;
        g_nrange = f == LIGHT ? 1 : 2;   /* light writes one colour, to the stack */
    }
    size_t need = 0;
    for (int i = 0; i < g_nrange; i++) need += g_range[i][1] - g_range[i][0];
    if (f == CULL && !whole) { run(f); return; }   /* what it builds is in the heap: the n-th calls only */
    if (need > room) {
        before.mem = realloc(before.mem, need); after.mem = realloc(after.mem, need); room = need;
        if (!before.mem || !after.mem) { fprintf(stderr, "[world] check: no memory\n"); abort(); }
    }
    const uint32_t dead_hi = g_esp + 4u, dead_lo = dead_hi - 0x4000u;
    unsigned armed = g_armed;   /* ours, in place now: 0x75F68C is not while it runs a triangle lifted (0x68DAE1 is checked in there) */
    for (int i = 0; i < NFN; i++) if (!ff7_override_active(g_fn[i].va)) armed &= ~USES(i);
    const int noemit = g_noemit;
    g_checking = 1;
    take(&before);
    if (whole) heap_keep(1);   /* the heap's free list is not guest memory: a polygon set that grows allocates twice */
    for (int i = 0; i < NFN; i++) if (armed & USES(i)) ff7_override_remove(g_fn[i].va);
    g_lifted[f]();
    for (int i = 0; i < NFN; i++) if (armed & USES(i)) ff7_override_install(g_fn[i].va, g_target[i]);
    take(&after);
    put(&before);
    if (whole) heap_keep(0);
    g_noemit = 0;
    run(f);
    g_noemit = noemit;
    compare(f, &after, dead_lo, dead_hi, g_nrange, 1, "");
    if (noemit && f == CULL) {
        put(&before);
        heap_keep(0);
        run(f);
        /* but the small block heap's head and page counters: the lifted run may have allocated a polygon group */
        compare(f, &after, 0x007BCFD0u, 0x007BEFF8u, 1, 0, " (not built)");
    }
    g_checking = 0;
    if (++g_checks[f] % 2000 == 0 && f == TRANSFORM)
        fprintf(stderr, "[world] check: calls compared: 0x75F0AD %lu, 0x75F263 %lu, 0x75F68C %lu, 0x68DAE1 %lu: %lu different\n",
                g_checks[TRANSFORM], g_checks[PROJECT], g_checks[CULL], g_checks[LIGHT], g_different);
}
#define RUN(f) do { if (__builtin_expect(g_check && !g_checking && (g_known & USES(f)), 0)) checked(f); else run(f); } while (0)
#else
#define RUN(f) run(f)
#endif

static void native_transform(void) { g_blocks++; RUN(TRANSFORM); }
static void native_project(void) { RUN(PROJECT); }
static void native_cull(void) { RUN(CULL); }
static void native_light(void) { RUN(LIGHT); }

/* ---- the hook ------------------------------------------------------------------------------------------------------- */
#define TERRAIN 0x00751EFCu
#define TERRAIN_CALL 0x00750998u     /* in 0x75079D, the only one */
void ff7_interp_run(uint32_t va);
void ff7_callsite_remove(uint32_t site);

int ff7_world_native_knob(const char *text, int *bad)
{
    *bad = text && *text && strcmp(text, "0") && strcmp(text, "1");
    return !(text && !strcmp(text, "0"));
}

static uint32_t called(void) { return TERRAIN_CALL + 5u + U32(TERRAIN_CALL + 1u); }

/* Runs as the call at 0x750998 would (its return address is pushed). */
static void terrain(void)
{
    const recomp_func_t f = recomp_lookup(called());
    if (called() != TERRAIN) {   /* a patch since the start: what it calls, without us from now on */
        fprintf(stderr, "[world] the call at 0x%08X was changed to 0x%08X: the native terrain is out\n", TERRAIN_CALL, called());
        ff7_callsite_remove(TERRAIN_CALL);
        if (f) f(); else ff7_interp_run(called());
        return;
    }
    FF7R_PERF_T0(t0);
    g_blocks = 0;
    ff7_world_native_arm();
    f();
    ff7_world_native_disarm();
    FF7R_PERF(ff7r_perf_terrain(t0, g_blocks));
}

void ff7_world_native_install(void)
{
    int bad;
    const char *e = getenv("FF7_WORLD_NATIVE");
    g_on = ff7_world_native_knob(e, &bad);
    fprintf(stderr, "[world] FF7_WORLD_NATIVE=%s%s: the world map's terrain runs %s\n", e && *e ? e : "1 (unset: the default)",
            bad ? " not understood (0 off, 1 on): 1" : "", g_on ? "natively" : "as lifted");
    if (!g_on && !ff7r_perf_requested()) return;   /* with FF7_PERF the hook stays: the lifted terrain's time and blocks */
#ifndef __SWITCH__
    const char *c = getenv("FF7_WORLD_NATIVE_CHECK");
    g_check = g_on && c ? atoi(c) : 0;
    if (g_check > 0) fprintf(stderr, "[world] check: every call lifted and native, compared; 0x75F68C and all of the guest's memory at every %d-th\n", g_check);
    else g_check = 0;
#endif
    const uint32_t t = ff7_override_native(terrain);
    if (*G2HT(uint8_t, TERRAIN_CALL) != 0xE8 || called() != TERRAIN || ff7_callsite_any(TERRAIN_CALL, TERRAIN_CALL + 1u) ||
        !t || ff7_callsite_install(TERRAIN_CALL, t, TERRAIN) != 0)
        fprintf(stderr, "[world] the call of the terrain at 0x%08X is patched or hooked: the terrain runs as lifted\n", TERRAIN_CALL);
}
