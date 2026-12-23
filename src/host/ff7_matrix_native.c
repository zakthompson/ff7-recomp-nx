/* ff7_matrix_native.c - the engine's matrix functions in native code (FF7_FIELD_NATIVE, S1c Task 35).
 *
 * A model is a tree of bones. For each bone the game makes a rotation from three angles, up to three 3x3 products of it, and
 * a 4x3 product with its parent's matrix; for each part more 4x3 products and a light matrix. That is a few hundred calls a
 * frame in a town, all x87 code, and lifted each takes 1,400 to 2,000 instructions. Here, in native code:
 *   0x66CC3B(a, b, out)      out = a x b, 4x3: three columns of four rows, 16 bytes a row, the fourth column neither read nor written
 *   0x66C56E(a, b, out)      the same for the 3x3 part
 *   0x67A5AF(a, b, out)      out = a x (b transposed), 3x3: the lights' directions as a model's part sees them
 *   0x683B33(number, out, angles, -, animation, bone, frame)   a bone's matrix from its angles; returns out
 * with the lift's arithmetic: products and sums in double, in the game's order, a float where the game stores one, no fused
 * multiply-add. They leave what the lifted functions leave: memory (a result laid over an input too), registers, flags, the
 * x87 stack, their own dead stack below esp (tests/headless/test_matrix_native.c, and FF7_FIELD_NATIVE_CHECK in the Mac's
 * headless run). They keep nothing between two calls: a save state misses nothing.
 *
 * THE CLOCK. 0x66C56E reads the clock before and after its work (0x660370) and takes the difference (0x6603A0): the game's
 * own profiling. The readings go into its own stack frame, the difference there and into edx:eax, and nothing reads any of
 * them: no caller, and no caller's caller, uses eax or edx after it (all 65 calls and the ways on from them were followed in the
 * lifted code). So the clock is not read here; eax and edx are left 0, as if no time had passed. FFNx's 0x660370 also keeps the last
 * reading for a line of its debug overlay ("Timer"), which its other callers keep up to date.
 *
 * WHERE. The engine is the same in fields, battles, the map and the menus, so the entry overrides stay in place in every mode;
 * ff7_field_native_frame() looks at them once a game frame.
 *
 * WHICH CODE. Then the guest's bytes of the functions, and of those that are inlined here, are compared (as a hash) with the
 * game's own. Other bytes (a mod's hext), a hooked call inside, or a function that someone else has replaced, before or since:
 * it runs as without this file, and one line says so. A patch that comes later takes the function over at once
 * (ff7_interp_mark), so it runs patched from then on; one in an inlined function counts from the next frame. */
#include <arm_neon.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "recomp_types.h"
#include "ff7_native.h"
#include "ff7_matrix_native.h"
#ifdef RECOMP_X87_WINDOW
#error "ff7_matrix_native.c: x87_dead() describes the lift's shifted x87 stack, not the sliding window"
#endif

int ff7_override_install(uint32_t va, uint32_t target);   /* ff7_overrides.c */
void ff7_override_remove(uint32_t va);
int ff7_override_active(uint32_t va);
uint32_t ff7_override_target(uint32_t va);
uint32_t ff7_override_native(recomp_func_t f);
int ff7_callsite_any(uint32_t lo, uint32_t hi);

#define U32(va) MEM32(va)            /* any alignment */
#define ARG(s, n) (*(const recomp_u32_una *)((s) + 4 + 4 * (n)))
#define F32(va) MEMF(va)

#define GET_TIME  0x00660370u
#define DIFF_TIME 0x006603A0u

/* ---- the functions, and the guest code each native one stands for ---------------------------------------------- */
enum { M4X3, M3X3, LIGHT, BONE, NFN };   /* 1 << these: FF7_MX_* */
static void native_4x3(void);
static void native_3x3(void);
static void native_light(void);
static void native_bone(void);
static void check_frame(void);
static const struct { uint32_t va; recomp_func_t native; } g_fn[NFN] = {
    { 0x0066CC3Bu, native_4x3 }, { 0x0066C56Eu, native_3x3 }, { 0x0067A5AFu, native_light }, { 0x00683B33u, native_bone },
};
#define USERS_3X3 (FF7_MX_3X3 | FF7_MX_BONE)
/* [lo, hi): one function. any: it may be replaced (FFNx's clock) */
static const struct { uint32_t lo, hi; unsigned users; int any; uint64_t hash; } g_code[] = {
    { 0x0066CC3Bu, 0x0066CDD6u, FF7_MX_4X3, 0, 0x8126186837A40CF8ull },
    { 0x0066C56Eu, 0x0066C6CDu, USERS_3X3, 0, 0x0BC209C306F86CFFull },
    { 0x0067A5AFu, 0x0067A74Bu, FF7_MX_LIGHT, 0, 0xAC0492BA03A8C845ull },
    { 0x00683B33u, 0x00683DC4u, FF7_MX_BONE, 0, 0xC7595BCAAB4C9BAFull },     /* with its jump table */
    { GET_TIME, 0x00660385u, USERS_3X3, 1, 0xBEB058ED4000B02Eull },
    { DIFF_TIME, 0x006603C3u, USERS_3X3, 1, 0x44496D94955141B6ull },
    { 0x0066C4F0u, 0x0066C53Cu, FF7_MX_BONE, 0, 0x1CFEE3F5554F6695ull },     /* the unit matrix */
    { 0x0066C53Cu, 0x0066C56Eu, FF7_MX_BONE, 0, 0x0934B621B8093363ull },     /* its fourth row and column */
    { 0x0067A254u, 0x0067A268u, FF7_MX_BONE, 0, 0xA3A7FA198D13E81Aull },     /* degrees to radians */
    { 0x0067BE13u, 0x0067BE71u, FF7_MX_BONE, 0, 0xCAB971283C4656F2ull },     /* a turn about x, */
    { 0x0067BE71u, 0x0067BECEu, FF7_MX_BONE, 0, 0x9D69EE25FBB665F4ull },     /* y, */
    { 0x0067BECEu, 0x0067BF2Bu, FF7_MX_BONE, 0, 0x5DB207BCE52D223Full },     /* z */
    { 0x007AFE00u, 0x007AFE14u, FF7_MX_BONE, 0, 0x898E7A0471048189ull },     /* the C library's cosine */
    { 0x007AFE1Du, 0x007AFEAEu, FF7_MX_BONE, 0, 0x1B78C2027C4BF617ull },
    { 0x007AFEB0u, 0x007AFEC4u, FF7_MX_BONE, 0, 0xF43057A91274CFE3ull },     /* and sine */
    { 0x007AFECDu, 0x007AFF5Eu, FF7_MX_BONE, 0, 0x76C4DD2DCB4F9205ull },
    { 0x007B2758u, 0x007B27A5u, FF7_MX_BONE, 0, 0x3FB829246D07478Dull },
};
#define NCODE (sizeof g_code / sizeof g_code[0])

static uint32_t g_target[NFN];       /* ff7_override_native's number of each */
static recomp_func_t g_lifted[NFN];
static unsigned g_refused;           /* FF7_MX_* */
static uint32_t g_diff_ecx = 0x14u;  /* 0x66C56E leaves its esp less this in ecx: by whose DIFF_TIME runs */
static unsigned g_said;              /* lines said once a run */
enum { SAID_CODE = 1, SAID_HOOK = 1 << NFN, SAID_TAKEN = 1 << 2 * NFN, SAID_FULL = 1 << 3 * NFN, SAID_LIFTED = 1 << 4 * NFN, SAID_ON = 1 << 5 * NFN, SAID_ANGLE = 2 << 5 * NFN };

static int say_once(unsigned bit)
{
    if (g_said & bit) return 0;
    g_said |= bit;
    return 1;
}

static void refuse(unsigned users, unsigned said, uint32_t at, const char *why)   /* one line per function of `users` */
{
    for (unsigned f = 0; f < NFN; f++)
        if ((users >> f & 1u) && say_once(said << f)) fprintf(stderr, "[engine] 0x%08X is not native: 0x%08X %s\n", g_fn[f].va, at, why);
}

unsigned ff7_matrix_native_refused(void) { return g_refused; }

static int ours(int f) { const uint32_t t = ff7_override_target(g_fn[f].va); return t && t == g_target[f]; }

unsigned ff7_matrix_native_arm(int on)
{
    unsigned ok = on ? FF7_MX_ALL : 0;
    check_frame();
    if (on && !g_lifted[0])
        for (int f = 0; f < NFN; f++) { g_lifted[f] = recomp_lookup(g_fn[f].va); g_target[f] = ff7_override_native(g_fn[f].native); }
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
        } else if (!g_code[i].any && ff7_override_active(g_code[i].lo) && !(i < NFN && ours((int)i))) {
            refuse(g_code[i].users, SAID_TAKEN, g_code[i].lo, "is replaced or interpreted (FFNx, a mod's patch): left alone");
            ok &= ~g_code[i].users;
        }
    }
    for (int f = 0; f < NFN; f++) {
        const int in = ours(f);
        if (!(ok >> f & 1u)) { if (in) ff7_override_remove(g_fn[f].va); continue; }
        if (!in && (!g_target[f] || ff7_override_install(g_fn[f].va, g_target[f]) != 0)) {
            refuse(1u << f, SAID_FULL, g_fn[f].va, "could not be replaced: a table is full (src/host/ff7_overrides.c)");
            ok &= ~(1u << f);
        }
    }
    if (!on) return 0;
    g_refused = FF7_MX_ALL & ~ok;
    g_diff_ecx = ff7_override_active(DIFF_TIME) ? 0x14u : 0xCu;
    if (ok && say_once(SAID_ON))
        fprintf(stderr, "[engine] matrix functions: %d of %d native, the game's own code\n", __builtin_popcount(ok), NFN);
    return ok;
}

/* ---- the lift's arithmetic --------------------------------------------------------------------------------------- */
/* A push moves the lift's x87 stack one place up, a pop back down with a zero at the end: a function that had `depth` values
 * of its own on it leaves that many zeros. */
static inline void x87_dead(int depth)
{
    memset(&g_st[8 - depth], 0, (size_t)depth * sizeof g_st[0]);
    memset(&g_st_i64[8 - depth], 0, (size_t)depth * sizeof g_st_i64[0]);
}

/* [a, a + an) and [b, b + bn) have no byte in common */
static inline int apart(uint32_t a, uint32_t an, uint32_t b, uint32_t bn) { return a - b + an - 1u >= an + bn - 1u; }

/* The lifted function itself, from inside its replacement. */
static void lifted(int f)
{
    ff7_override_remove(g_fn[f].va);
    g_lifted[f]();
    ff7_override_install(g_fn[f].va, g_target[f]);
}
static void left_to_lifted(int f, unsigned said, const char *why)   /* each reason a bit of its own */
{
    if (say_once(said)) fprintf(stderr, "[engine] 0x%08X: a call %s: such calls run lifted\n", g_fn[f].va, why);
    lifted(f);
}
#define OVERLAP "writes its result over part of what it reads"

/* The matrices are read and written through host pointers, worked out once a call; any alignment. */
static inline double f_at(const uint8_t *p) { float f; memcpy(&f, p, 4); return f; }
static inline float64x2_t two_at(const uint8_t *p) { return vcvt_f64_f32(vreinterpret_f32_u8(vld1_u8(p))); }
static inline void put32(uint8_t *p, uint32_t v) { memcpy(p, &v, 4); }
static inline void put_row(uint8_t *out, float64x2_t xy, double z)
{
    const float f = (float)z;
    vst1_u8(out, vreinterpret_u8_f32(vcvt_f32_f64(xy)));
    memcpy(out + 8, &f, 4);
}
#define INLINE static inline __attribute__((always_inline))

typedef struct { float64x2_t xy0, xy1, xy2; double z0, z1, z2; } rows3;   /* three rows: the first two columns, the third */
INLINE rows3 rows(const uint8_t *m)
{
    const rows3 r = { two_at(m), two_at(m + 0x10), two_at(m + 0x20), f_at(m + 8), f_at(m + 0x18), f_at(m + 0x28) };
    return r;
}
/* (a2 b2 + (a1 b1 + a0 b0)) for the three columns; `shift`: + b3, the fourth row */
INLINE void row(uint8_t *out, const uint8_t *a, rows3 b, const uint8_t *shift)
{
    const float64x2_t a01 = two_at(a);
    const double a2 = f_at(a + 8);
    float64x2_t xy = vaddq_f64(vmulq_n_f64(b.xy2, a2), vaddq_f64(vmulq_laneq_f64(b.xy1, a01, 1), vmulq_laneq_f64(b.xy0, a01, 0)));
    double z = a2 * b.z2 + (vgetq_lane_f64(a01, 1) * b.z1 + vgetq_lane_f64(a01, 0) * b.z0);
    if (shift) { xy = vaddq_f64(xy, two_at(shift)); z += f_at(shift + 8); }
    put_row(out, xy, z);
}

/* Row by row, as the game: it reads a row of a, and b for it, after the row before is written, and before its own row is. So the
 * result may be laid exactly over a, or over b (over_b: b is then read again for every row), or both. */
INLINE void by_rows(const uint8_t *a, const uint8_t *b, uint8_t *out, const int n, const int over_b)
{
    rows3 m = rows(b);
    row(out, a, m, NULL);
    if (over_b) m = rows(b);
    row(out + 0x10, a + 0x10, m, NULL);
    if (over_b) m = rows(b);
    row(out + 0x20, a + 0x20, m, NULL);
    if (n < 4) return;
    if (over_b) m = rows(b);
    row(out + 0x30, a + 0x30, m, b + 0x30);
}
static __attribute__((noinline)) void over_b_3(const uint8_t *a, uint8_t *b) { by_rows(a, b, b, 3, 1); }
static __attribute__((noinline)) void over_b_4(const uint8_t *a, uint8_t *b) { by_rows(a, b, b, 4, 1); }
INLINE void product(const uint8_t *a, const uint8_t *b, uint8_t *out, const int n)
{
    if (out != b) by_rows(a, b, out, n, 0);
    else if (n == 4) over_b_4(a, out);
    else over_b_3(a, out);
}
/* out may be written as product() does it, `size` bytes of each matrix being used; and it is no part of the stack in use */
static inline int fits(uint32_t a, uint32_t b, uint32_t out, uint32_t size, uint32_t esp)
{
    return (out == a || apart(out, size, a, size)) && (out == b || apart(out, size, b, size)) && apart(out, size, esp - 0x60u, 0x70u);
}

/* ---- 0x66CC3B(a, b, out) -------------------------------------------------------------------------------------------- */
static void mul_4x3(void)
{
    const uint32_t sp = g_esp;
    uint8_t *const s = G2HT(uint8_t, sp);
    const uint32_t a = ARG(s, 0), b = ARG(s, 1), out = ARG(s, 2);
    if (!fits(a, b, out, 0x3Cu, sp)) { left_to_lifted(M4X3, SAID_LIFTED << M4X3, OVERLAP); return; }
    put32(s - 4, g_ebp); put32(s - 8, g_ebx); put32(s - 12, g_esi); put32(s - 16, g_edi);
    product(G2HT(const uint8_t, a), G2HT(const uint8_t, b), G2HT(uint8_t, out), 4);
    g_eax = a; g_edx = out;
    x87_dead(5);
    g_esp = sp + 4u;
}

/* ---- 0x66C56E(a, b, out) -------------------------------------------------------------------------------------------- */
/* It leaves its frame, without the clock's three readings (at esp - 0x1C to - 4), but with the arguments of its last call, and
 * the flags of taking those off the stack. */
static void mul_3x3(void)
{
    const uint32_t sp = g_esp;
    uint8_t *const s = G2HT(uint8_t, sp);
    const uint32_t a = ARG(s, 0), b = ARG(s, 1), out = ARG(s, 2);
    if (!fits(a, b, out, 0x2Cu, sp)) { left_to_lifted(M3X3, SAID_LIFTED << M3X3, OVERLAP); return; }
    const uint32_t frame[7] = { RECOMP_RETADDR, sp - 0x14u, sp - 0x1Cu, sp - 0xCu, g_edi, g_esi, g_ebx };
    memcpy(s - 0x38, frame, sizeof frame);
    put32(s - 4, g_ebp);
    product(G2HT(const uint8_t, a), G2HT(const uint8_t, b), G2HT(uint8_t, out), 3);
    g_eax = g_edx = 0;
    g_ecx = sp - g_diff_ecx;
    g_flag_k = FK_ADD; g_flag_a = sp - 0x34u; g_flag_b = 0xCu; g_flag_cf = 0;
    x87_dead(5);
    g_esp = sp + 4u;
}

/* ---- 0x67A5AF(a, b, out) -------------------------------------------------------------------------------------------- */
static void light(void)
{
    const uint32_t sp = g_esp;
    uint8_t *const s = G2HT(uint8_t, sp);
    const uint32_t a = ARG(s, 0), b = ARG(s, 1), out = ARG(s, 2);
    if (!apart(out, 0x2Cu, a, 0x2Cu) || !apart(out, 0x2Cu, b, 0x2Cu) || !apart(out, 0x2Cu, sp - 0x60u, 0x70u)) { left_to_lifted(LIGHT, SAID_LIFTED << LIGHT, OVERLAP); return; }
    put32(s - 4, g_ebp);
    const rows3 m = rows(G2HT(const uint8_t, b));
    const float64x2_t c0 = vzip1q_f64(m.xy0, m.xy1), c1 = vzip2q_f64(m.xy0, m.xy1), c2 = { m.z0, m.z1 };   /* b's columns, by twos */
    const uint8_t *from = G2HT(const uint8_t, a);
    uint8_t *to = G2HT(uint8_t, out);
#pragma GCC unroll 3
    for (int i = 0; i < 3; i++, from += 16, to += 16) {
        const float64x2_t a01 = two_at(from);
        const double a2 = f_at(from + 8);
        put_row(to, vaddq_f64(vaddq_f64(vmulq_laneq_f64(c0, a01, 0), vmulq_laneq_f64(c1, a01, 1)), vmulq_n_f64(c2, a2)),
                (vgetq_lane_f64(a01, 0) * vgetq_lane_f64(m.xy2, 0) + vgetq_lane_f64(a01, 1) * vgetq_lane_f64(m.xy2, 1)) + a2 * m.z2);
    }
    g_eax = a; g_ecx = b; g_edx = out;
    x87_dead(2);
    g_esp = sp + 4u;
}

/* ---- 0x683B33(number, out, angles, -, animation, bone, frame) --------------------------------------------------------- */
/* The lifted function's own locals, at the lifted places below ebp (fp): 0x40, 0x80, 0xC0 the turns' matrices, 0xC4 the next one's
 * place, 0xC8 how many, 0xCC the angles, 0x10C a product, 0x110 the loop's count, 0x114 and 0x118 its axis, 0x11C how many again */
static inline void fourth(uint8_t *m)   /* 0x66C53C */
{
    static const float last[4] = { 0, 0, 0, 1 };
    put32(m + 0xC, 0); put32(m + 0x1C, 0); put32(m + 0x2C, 0);
    memcpy(m + 0x30, last, sizeof last);
}
static inline void unit(uint8_t *m)     /* 0x66C4F0 */
{
    static const float one[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
    memcpy(m, one, sizeof one);
}
/* 0x67BE13, 0x67BE71, 0x67BECE: a turn about x, y or z, in degrees. 0: an angle that is no number in radians */
static int turn(uint8_t *m, int axis, float degrees)
{
    const double r = (double)degrees * *G2HT(const recomp_f64_una, 0x007B7AD8u);   /* the cosine's angle; the sine's is a float */
    if (!isfinite(r) || !isfinite((float)r)) return 0;
    const float c = (float)cos(r), s = (float)sin((double)(float)r), t = -s;
    unit(m);
    switch (axis) {
    case 0: memcpy(m + 0x14, &c, 4); memcpy(m + 0x18, &s, 4); memcpy(m + 0x24, &t, 4); memcpy(m + 0x28, &c, 4); break;
    case 1: memcpy(m, &c, 4); memcpy(m + 8, &t, 4); memcpy(m + 0x20, &s, 4); memcpy(m + 0x28, &c, 4); break;
    default: memcpy(m, &c, 4); memcpy(m + 4, &s, 4); memcpy(m + 0x10, &t, 4); memcpy(m + 0x14, &c, 4); break;
    }
    return 1;
}

static void bone(void)
{
    const uint32_t sp = g_esp, fp = sp - 4u;
    uint8_t *const s = G2HT(uint8_t, sp), *const f = s - 4;
    const uint32_t out = ARG(s, 1), anim = ARG(s, 4);
    if (!apart(out, 0x40u, sp - 0x400u, 0x420u)) { left_to_lifted(BONE, SAID_LIFTED << BONE, "writes its result into the stack in use"); return; }
    const uint8_t *const an = G2HT(const uint8_t, anim);
    const uint32_t saved[2] = { g_edi, g_esi };
    if (*(const recomp_u32_una *)(an + 0x18)) {   /* a saved pose: its matrix, nothing to work out */
        const uint32_t at = (ARG(s, 0) + 1u) << 6, base = U32(anim + 0x20u);
        put32(f, g_ebp); memcpy(f - 0x124, saved, 8);
        put32(s + 8, base + at);
        g_eax = base + at; g_ecx = at; g_edx = anim;
        g_flag_k = FK_ADD; g_flag_a = base; g_flag_b = at; g_flag_cf = base + at < base;
        g_esp = sp + 4u;
        return;
    }
    const uint32_t angles = ARG(s, 2);
    const float zero = F32(0x007B7B18u);
    uint32_t n = 0, axis = 0;
    int used = 0;                        /* places of the x87 stack */
    for (uint32_t i = 0; i < 3; i++) {
        axis = (uint32_t)(int32_t)(int8_t)an[i + 0xCu];
        if (axis > 2) continue;
        used = 1;
        const float d = F32(angles + 4u * axis);
        if (!(d < zero || d > zero)) continue;   /* 0, or not a number */
        if (!turn(f - 0xC0 + 0x40 * n, (int)axis, d)) { left_to_lifted(BONE, SAID_ANGLE, "has an angle that is no number"); return; }
        n++;
    }
    const uint32_t loop[4] = { n, axis, axis, 3 }, list[3] = { angles, n, fp - 0xC0u + 0x40u * n };
    put32(f, g_ebp); memcpy(f - 0x124, saved, 8); memcpy(f - 0x11C, loop, 16); memcpy(f - 0xCC, list, 12);
    uint32_t ecx = 0, edx = n;
    uint8_t *const to = G2HT(uint8_t, out);
    if (n == 0) {
        unit(to);
        edx = out;
    } else if (n == 1) {
        memcpy(to, f - 0xC0, 0x40);
    } else {
        fourth(to);
        if (n == 3) by_rows(f - 0x80, f - 0xC0, f - 0x10C, 3, 0);
        by_rows(n == 3 ? f - 0x40 : f - 0x80, n == 3 ? f - 0x10C : f - 0xC0, to, 3, 0);
        used = 5;
        ecx = fp - 0x134u - g_diff_ecx;  /* 0x66C56E's, called from here */
        edx = 0;
    }
    const uint32_t number = U32(ARG(s, 5) + 8u);
    if ((int32_t)number >= 0) {          /* the frame's shift along the bone */
        ecx = U32(ARG(s, 6) + 0x14u);
        F32(out + 0x38u) = (float)((double)F32(ecx + number * 0x1Cu + 0xCu) + (double)F32(out + 0x38u));
        edx = out;
        if (!used) used = 1;
    }
    g_eax = out; g_ecx = ecx; g_edx = edx;
    g_flag_k = FK_CMP; g_flag_a = number; g_flag_b = 0; g_flag_cf = 0;
    x87_dead(used);
    g_esp = sp + 4u;
}

/* ---- what the overrides run ------------------------------------------------------------------------------------------ */
#ifndef __SWITCH__
/* FF7_FIELD_NATIVE_CHECK=<n> (the Mac's headless run): every n-th call of each function runs lifted and native from one state.
 * Compared: the registers, the flags, the x87 stack, the result and the stack around esp; at every 4096th comparison all of the
 * guest's memory. */
extern int ff7_current_mode(void) __attribute__((weak));   /* src/ffnx_port/mode_hook.cpp */
static void (*const g_run[NFN])(void) = { mul_4x3, mul_3x3, light, bone };
static int g_check;
#define MODES 32
static struct { uint32_t frames; int said; unsigned long calls[NFN], checked[NFN]; } g_mode[MODES];
static unsigned long g_checked, g_different;

void ff7_matrix_native_check(int n) { g_check = n; }

static int g_now = MODES - 1;        /* the mode at the frame's start */

static void check_line(int m)
{
    fprintf(stderr, "[engine] check: mode %d, %u frames: calls (compared) 0x66CC3B %lu (%lu), 0x66C56E %lu (%lu), 0x67A5AF %lu (%lu), 0x683B33 %lu (%lu); "
            "%lu compared in all modes: %lu different\n", m, g_mode[m].frames, g_mode[m].calls[0], g_mode[m].checked[0], g_mode[m].calls[1], g_mode[m].checked[1],
            g_mode[m].calls[2], g_mode[m].checked[2], g_mode[m].calls[3], g_mode[m].checked[3], g_checked, g_different);
}
static void check_frame(void)
{
    static int started;
    if (!g_check || !started++) return;   /* the first is before the game starts: it has no mode yet */
    int m = ff7_current_mode ? ff7_current_mode() : -1;
    if (m < 0 || m >= MODES) m = MODES - 1;
    if (g_now != m && g_mode[g_now].calls[0]) check_line(g_now);
    g_now = m;
    if (++g_mode[m].frames % 500 == 0 || (!g_mode[m].said && g_mode[m].calls[0])) { g_mode[m].said = 1; check_line(m); }
}

void ff7_matrix_native_wipe(unsigned f, uint32_t esp)
{
    uint32_t dead = 0, n = 0x400;        /* below it: the dead stack of the functions called */
    if (f == FF7_MX_3X3) {
        g_eax = g_edx = 0;
        memset(G2H(esp - 0x1Cu), 0, 0x18);
        dead = esp - 0x38u;
    } else if (f == FF7_MX_BONE) {       /* two turns or more and no shift: edx is 0x66C56E's */
        if (g_flag_k == FK_CMP && (int32_t)g_flag_a < 0 && U32(esp - 4u - 0x11Cu) >= 2) g_edx = 0;
        dead = esp - 0x128u; n = 0x500;  /* and what a checked 0x66C56E in it cleared */
    }
    if (dead) memset(G2H(dead - n), 0, n);
}

static void checked(int f)
{
    static ff7_native_ranges range[NFN];   /* each its own: the lifted 0x683B33 calls 0x66C56E */
    static ff7_native_state state[NFN][2];
    ff7_native_ranges *const r = &range[f];
    ff7_native_state *const before = &state[f][0], *const lift = &state[f][1];
    const int m = g_now;
    if (++g_mode[m].calls[f] % (unsigned long)g_check) { g_run[f](); return; }
    const uint32_t sp = g_esp;
    if (++g_checked % 4096 == 0) ff7_native_ranges_all(r);
    else {
        const uint32_t out = U32(sp + (f == BONE ? 8u : 12u));
        *r = (ff7_native_ranges){ { { sp - 0x600u, sp + 0x200u }, { out - 0x40u, out + 0x80u } }, 2 };
    }
    ff7_native_take(before, r);
    ff7_override_remove(g_fn[f].va);
    g_lifted[f]();
    ff7_override_install(g_fn[f].va, g_target[f]);
    ff7_matrix_native_wipe(1u << f, sp);
    ff7_native_take(lift, r);
    ff7_native_put(before, r);
    g_run[f]();
    ff7_matrix_native_wipe(1u << f, sp);
    g_different += (unsigned long)ff7_native_differs(lift, r, r->n, 0, 0, 1, "[engine]", g_fn[f].va, "", g_different < 10);
    g_mode[m].checked[f]++;
}
#define RUN(f, native) do { if (__builtin_expect(g_check, 0)) checked(f); else native(); } while (0)
#else
#define RUN(f, native) native()
static void check_frame(void) { }
#endif
static void native_4x3(void) { RUN(M4X3, mul_4x3); }
static void native_3x3(void) { RUN(M3X3, mul_3x3); }
static void native_light(void) { RUN(LIGHT, light); }
static void native_bone(void) { RUN(BONE, bone); }
