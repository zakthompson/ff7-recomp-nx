/* test_matrix_native.c - src/host/ff7_matrix_native.c (FF7_FIELD_NATIVE) against the lifted functions it replaces, on the
 * game's own image in guest memory (no FFNx attached).
 *
 * Every case runs twice from one state, lifted and native, and everything the game can read afterwards must be the same: the
 * registers, the flags, the x87 stack, the image's data, the matrices, the caller's stack and the function's own dead stack. The only
 * exceptions are the ones ff7_matrix_native_wipe() clears: the clock's readings, and the dead stack of the functions called.
 * Inputs: rotations, any numbers, not-a-numbers, infinities; the result written over the first, the second or both matrices, over
 * parts of them, and over the call's own arguments; with the game's clock functions and with others in their place, as FFNx has
 * them. A bone: any order of its turns, angles of 0, unknown axes, a saved pose. Then the code checks and who else may
 * replace or patch the functions.
 *
 * usage: ff7_matrix_native_test <game dir> [cases of each function, default 100000]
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
#include "ff7_native.h"
#include "ff7_matrix_native.h"
#include "ff7_field_native.h"
#include "../../src/nx/nx_perf.h"
#include "../../src/interp/x86_interp.h"

int  ff7_override_install(uint32_t va, uint32_t target);
void ff7_override_remove(uint32_t va);
int  ff7_override_active(uint32_t va);
int  ff7_override_is_native(uint32_t va);
uint32_t ff7_override_native(recomp_func_t f);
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

#define R32(a) MEM32(a)
#define RF(a)  MEMF(a)
#define FN_4X3   0x0066CC3Bu
#define FN_3X3   0x0066C56Eu
#define FN_LIGHT 0x0067A5AFu
#define FN_BONE  0x00683B33u
#define GET_TIME  0x00660370u
#define DIFF_TIME 0x006603A0u
#define OWN_SIZE 0x4000u
static uint32_t OWN;                 /* a block of our own: matrices, a bone's data, then the stack */
#define M(i)      (OWN + 0x40u + (uint32_t)(i) * 0x80u)
#define ANIM      (OWN + 0x400u)     /* 0x683B33's 5th argument */
#define BONE      (OWN + 0x480u)     /* its 6th */
#define FRAME     (OWN + 0x500u)     /* its 7th */
#define ANGLES    (OWN + 0x580u)
#define POSE      (OWN + 0x600u)     /* a saved pose's matrices */
#define SHIFTS    (OWN + 0x900u)
#define STACK_LO  (OWN + 0x1000u)
#define STACK_TOP (OWN + OWN_SIZE)

static ff7_native_ranges g_ranges;
static ff7_native_state g_s0, g_lift;
static long g_same, g_n[4];
static const uint32_t g_va[4] = { FN_4X3, FN_3X3, FN_LIGHT, FN_BONE };

/* the clock as FFNx has it (qpc_get_time, qpc_diff_time): no guest stack, the result in edx:eax */
static uint64_t g_clock;
static void ffnx_get_time(void) { g_clock += 1234567; MEM64(R32(g_esp + 4)) = g_clock; g_eax = (uint32_t)g_clock; g_edx = (uint32_t)(g_clock >> 32); g_esp += 4; }
static void ffnx_diff_time(void)
{
    const uint64_t d = MEM64(R32(g_esp + 4)) - MEM64(R32(g_esp + 8));
    MEM64(R32(g_esp + 12)) = d; g_eax = (uint32_t)d; g_edx = (uint32_t)(d >> 32); g_esp += 4;
}
static void clock_as_ffnx(int on)
{
    if (on) { ff7_override_install(GET_TIME, ff7_override_native(ffnx_get_time)); ff7_override_install(DIFF_TIME, ff7_override_native(ffnx_diff_time)); }
    else { ff7_override_remove(GET_TIME); ff7_override_remove(DIFF_TIME); }
}

static void machine_random(void)
{
    uint32_t *const r[7] = { &g_eax, &g_ecx, &g_edx, &g_ebx, &g_ebp, &g_esi, &g_edi };
    for (int i = 0; i < 7; i++) *r[i] = rnd();
    g_flag_k = FK_CMP; g_flag_a = rnd(); g_flag_b = rnd(); g_flag_cf = rnd() & 1;
    for (int i = 0; i < 8; i++) { g_st[i] = rf(-9.0f, 9.0f); g_st_i64[i] = rnd(); }
    g_fp_top = ri(0, 2);
    g_esp = STACK_TOP - 0x100u - (rnd() & 0x3Cu);
}

/* One kind of not-a-number a case: of two in one sum the processor keeps the first, and the compilers of the lift and of the native
 * code may each turn a sum round. With it no infinities, and nothing that overflows to one: their products with 0 make another kind. */
static uint32_t g_nan;
static int g_inf;
static void matrix(uint32_t at)
{
    /* 4: 0 and powers of two far apart, whose sums keep or lose the small ones by their order; 5: any size, so that results overflow */
    const int kind = ri(0, g_inf ? 5 : 4);
    for (int i = 0; i < 16; i++) {
        float f = kind < 3 ? rf(-1.0f, 1.0f) : kind == 3 ? rf(-30000.0f, 30000.0f) : (float)ri(-1, 1) * ldexpf(1.0f, 25 * ri(-1, 1));
        if (kind == 5) { uint32_t u = rnd() ^ rnd() << 11; if ((u >> 23 & 0xFF) == 0xFF) u &= 0x807FFFFFu; memcpy(&f, &u, 4); }
        if (i >= 12 && kind < 5) f *= 500.0f;
        if (!(rnd() & 127)) memcpy(&f, g_inf ? &(uint32_t){ 0x7F800000u | (rnd() & 1) << 31 } : &g_nan, 4);
        RF(at + 4u * (uint32_t)i) = f;
    }
}
static void fresh(void)
{
    g_inf = rnd() & 1;
    g_nan = 0x7F800000u | (rnd() & 1) << 31 | 0x400000u | (rnd() & 0x3FFFFFu);
    for (uint32_t a = STACK_LO; a < STACK_TOP; a += 4) R32(a) = 0xA5A50000u | (a & 0xFFFF);
    memset(G2H(OWN), 0, 0x400);
    for (int i = 0; i < 6; i++) matrix(M(i));
}

static void both(int f, const char *what)   /* the arguments are pushed */
{
    const recomp_func_t fn = recomp_lookup(g_va[f]);
    g_esp -= 4u; R32(g_esp) = RECOMP_RETADDR;
    const uint32_t esp = g_esp;
    const uint16_t cw = g_fpu_cw;
    ff7_native_take(&g_s0, &g_ranges);
    fn();
    CHECK(g_fpu_cw == cw, "%s: the lifted function changes the control word", what);
    ff7_matrix_native_wipe(1u << f, esp);
    ff7_native_take(&g_lift, &g_ranges);
    ff7_native_put(&g_s0, &g_ranges);
    const unsigned in = ff7_matrix_native_arm(1);
    CHECK(in == FF7_MX_ALL && ff7_override_active(g_va[f]), "%s: not replaced (%X)", what, in);
    fn();
    CHECK(g_fpu_cw == cw, "%s: the control word", what);
    CHECK(ff7_override_active(g_va[f]), "%s: not replaced any more", what);
    ff7_matrix_native_arm(0);
    CHECK(!ff7_override_active(g_va[f]), "%s: still replaced", what);
    ff7_matrix_native_wipe(1u << f, esp);
    CHECK(g_esp == esp + 4u, "%s: esp", what);
    const int d = ff7_native_differs(&g_lift, &g_ranges, g_ranges.n, 0, 0, 1, "[test]", g_va[f], "", g_fails < 20);
    CHECK(!d, "%s: 0x%08X", what, g_va[f]);
    g_same += !d;
    g_n[f]++;
}
static void push(uint32_t v) { g_esp -= 4u; R32(g_esp) = v; }
static void ranges(int all) { g_ranges = all ? (ff7_native_ranges){ { { 0x007B6000u, 0x00F6F000u }, { OWN, OWN + OWN_SIZE } }, 2 } : (ff7_native_ranges){ { { OWN, OWN + OWN_SIZE } }, 1 }; }

/* ---- the three products ---- */
static void test_products(int cases)
{
    for (int f = 0; f < 3; f++)
        for (int c = 0; c < cases && g_fails < 20; c++) {
            char what[96];
            ranges(c % 512 == 0);
            fresh();
            machine_random();
            const int how = ri(0, 11);
            uint32_t a = M(1), b = M(3), o = M(5);
            const uint32_t off = (uint32_t)ri(-0x44, 0x44);
            switch (how) {
            case 0: case 1: o = a; break;
            case 2: case 3: o = b; break;
            case 4: b = a; break;
            case 5: o = a = b; break;
            case 6: o = a + (off & ~3u); break;
            case 7: o = b + (off & ~3u); break;
            case 8:                                        /* not aligned: whole numbers, whose bytes read askew are numbers too */
                for (uint32_t m = OWN; m < OWN + 0x400u; m += 4) RF(m) = (float)ri(-1, 1);
                o = b + off; a += rnd() & 3;
                break;
            case 9: b = a + (off & ~3u); o = b + (uint32_t)ri(-0x11, 0x11) * 4u; break;
            case 10:                                       /* over the call's frame, and its arguments (which 0x67A5AF reads again) */
                if (!(rnd() & 7)) o = g_esp - 0x90u + (uint32_t)ri(0, f == 2 ? 0x15 : 0x20) * 4u;
                break;
            default: break;
            }
            push(o); push(b); push(a);
            snprintf(what, sizeof what, "0x%08X case %d (way %d, a %X b %X out %X)", g_va[f], c, how, a - OWN, b - OWN, o - OWN);
            both(f, what);
        }
}

/* ---- a bone ---- */
static void test_bones(int cases)
{
    long turns[4] = { 0 }, posed = 0, shifted = 0, endless = 0;
    for (int c = 0; c < cases && g_fails < 20; c++) {
        char what[96];
        ranges(c % 512 == 0);
        fresh();
        for (uint32_t a = ANIM; a < SHIFTS + 0x400u; a += 4) R32(a) = rnd() & 0xFFu;
        for (int i = 0; i < 8; i++) matrix(POSE + 0x40u * (uint32_t)i);
        for (int i = 0; i < 3; i++) RF(ANGLES + 4u * (uint32_t)i) = rf(-360.0f, 360.0f);
        for (int i = 0; i < 3; i++) {
            const uint32_t odd[8] = { 0, 0x80000000u, g_nan, 0x00000001u, 0x42B40000u, 0x43340000u, 0x7F7FFFFFu, 0x7F800000u };
            if (!(rnd() & 3)) R32(ANGLES + 4u * (uint32_t)i) = odd[rnd() & (rnd() & 7 ? 1 : 7)];
        }
        static const uint8_t order[6][3] = { { 1, 0, 2 }, { 0, 1, 2 }, { 2, 1, 0 }, { 1, 2, 0 }, { 0, 2, 1 }, { 2, 0, 1 } };
        memcpy(G2H(ANIM + 0xCu), order[rnd() % 6], 3);
        if (!(rnd() & 7)) for (int i = 0; i < 3; i++) MEM8(ANIM + 0xCu + (uint32_t)i) = (uint8_t)ri(-1, 4);
        R32(ANIM + 0x18) = !(rnd() & 7);
        R32(ANIM + 0x20) = POSE - 0x40u;
        R32(BONE + 8) = (uint32_t)(rnd() & 1 ? ri(0, 9) : -ri(1, 9));
        R32(FRAME + 0x14) = SHIFTS;
        for (uint32_t i = 0; i < 0x180; i += 4) RF(SHIFTS + i) = rf(-500.0f, 500.0f);
        machine_random();
        uint32_t out = M(ri(0, 5));
        const int odd = c & 63;
        if (odd == 1) out = ANGLES + (uint32_t)ri(-8, 2) * 4u;       /* over the angles, */
        if (odd == 2) out = SHIFTS + (uint32_t)ri(-8, 60) * 4u;      /* the shift that is added at the end, */
        if (odd == 3) out = BONE + 8u - 0xCu - (uint32_t)ri(0, 2) * 0x10u;   /* its number (with a 0 of the matrix), */
        if (odd == 4) out = g_esp - 0x64u - (uint32_t)ri(0, 0x39) * 4u;      /* the function's own frame */
        g_fpu_cw = rnd() & 15 ? 0x27F : 0x37F;
        /* the C library's error switch, read by its sine: with it off, the sine of an infinity needs the library started */
        R32(0x009A0758) = !(rnd() & 63);
        for (int i = 0; i < 3; i++)
            if (R32(ANGLES + 4u * (uint32_t)i) == 0x7F800000u) {     /* the only turn: its matrix has two kinds of not-a-number */
                for (int k = 0; k < 3; k++) if (k != i) R32(ANGLES + 4u * (uint32_t)k) = 0;
                MEM8(ANIM + 0xCu) = (uint8_t)i; MEM8(ANIM + 0xDu) = MEM8(ANIM + 0xEu) = 3;
                R32(0x009A0758) = 1;
                endless++;
            }
        const int saved = R32(ANIM + 0x18) != 0;
        int n = 0;
        for (int i = 0; i < 3; i++) { const uint8_t k = MEM8(ANIM + 0xCu + (uint32_t)i); n += k < 3 && RF(ANGLES + 4u * k) != 0 && RF(ANGLES + 4u * k) == RF(ANGLES + 4u * k); }
        if (saved) posed++; else { turns[n]++; shifted += (int32_t)R32(BONE + 8) >= 0; }
        push(FRAME); push(BONE); push(ANIM); push(rnd()); push(ANGLES); push(out); push((uint32_t)ri(0, 6));
        snprintf(what, sizeof what, "bone %d (%d turns%s, out %X)", c, n, saved ? ", posed" : "", out - OWN);
        both(3, what);
        R32(0x009A0758) = 0;
        g_fpu_cw = 0x27F;
    }
    printf("bones: %ld posed, with 0 to 3 turns %ld %ld %ld %ld, %ld shifted, %ld infinite angles\n", posed, turns[0], turns[1], turns[2], turns[3], shifted, endless);
    CHECK(cases < 1000 || (posed && turns[0] && turns[1] && turns[2] && turns[3] && shifted && endless), "a way through the function did not come up");
}

/* ---- the code checks ---- */
static unsigned armed_now(void) { const unsigned m = ff7_matrix_native_arm(1); ff7_matrix_native_arm(0); return m; }
static void test_code(void)
{
    enum { L = FF7_MX_LIGHT, B = FF7_MX_BONE, P3 = FF7_MX_3X3, P4 = FF7_MX_4X3 };
    static const struct { uint32_t lo, hi; unsigned users; } r[] = {
        { FN_4X3, 0x0066CDD6u, P4 }, { FN_3X3, 0x0066C6CDu, P3 | B }, { FN_LIGHT, 0x0067A74Bu, L }, { FN_BONE, 0x00683DC4u, B },
        { GET_TIME, 0x00660385u, P3 | B }, { DIFF_TIME, 0x006603C3u, P3 | B },
        { 0x0066C4F0u, 0x0066C56Eu, B }, { 0x0067A254u, 0x0067A268u, B }, { 0x0067BE13u, 0x0067BF2Bu, B },
        { 0x007AFE00u, 0x007AFE14u, B }, { 0x007AFE1Du, 0x007AFEAEu, B }, { 0x007AFEB0u, 0x007AFEC4u, B }, { 0x007AFECDu, 0x007AFF5Eu, B }, { 0x007B2758u, 0x007B27A5u, B },
    };
    CHECK(armed_now() == FF7_MX_ALL && ff7_matrix_native_refused() == 0, "the game's own code: %X", armed_now());
    long flips = 0;
    for (size_t i = 0; i < sizeof r / sizeof r[0]; i++)
        for (uint32_t va = r[i].lo; va < r[i].hi; va++, flips++) {
            uint8_t *p = G2HT(uint8_t, va); const uint8_t old = *p;
            *p = (uint8_t)(old ^ (1u << (rnd() & 7)));
            const unsigned got = armed_now();
            CHECK(got == (FF7_MX_ALL & ~r[i].users) && ff7_matrix_native_refused() == r[i].users, "0x%08X changed: %X", va, got);
            *p = old;
        }
    CHECK(armed_now() == FF7_MX_ALL && !ff7_matrix_native_refused(), "all bytes back: %X", armed_now());
    /* hooks leave no bytes */
    ff7_callsite_install(0x0066C57Bu, 0x00676578u, 0); CHECK(armed_now() == (L | P4), "a hooked call in 0x66C56E: %X", armed_now()); ff7_callsite_remove(0x0066C57Bu);
    ff7_callsite_install(0x00683D64u, 0x00676578u, 0); CHECK(armed_now() == (L | P4 | P3), "a hooked call in 0x683B33: %X", armed_now()); ff7_callsite_remove(0x00683D64u);
    static const uint32_t helper[] = { 0x0066C4F0u, 0x0066C53Cu, 0x0067A254u, 0x0067BE13u, 0x0067BE71u, 0x0067BECEu, 0x007AFE00u, 0x007AFE1Du, 0x007AFEB0u, 0x007AFECDu, 0x007B2758u };
    for (size_t i = 0; i < sizeof helper / 4; i++) {
        ff7_override_install(helper[i], 0x00676578u);
        CHECK(armed_now() == (L | P4 | P3), "0x%08X replaced: %X", helper[i], armed_now());
        ff7_override_remove(helper[i]);
    }
    clock_as_ffnx(1); CHECK(armed_now() == FF7_MX_ALL, "FFNx's clock: %X", armed_now()); clock_as_ffnx(0);
    /* someone else's replacement, there before: left alone */
    for (int f = 0; f < 4; f++) {
        const unsigned users = 1u << f | (f == 1 ? B : 0);
        ff7_override_install(g_va[f], 0x00676578u);
        CHECK(armed_now() == (FF7_MX_ALL & ~users) && ff7_override_active(g_va[f]) && !ff7_override_is_native(g_va[f]), "0x%08X replaced: %X", g_va[f], armed_now());
        ff7_override_remove(g_va[f]);
        /* and one that comes while the native code is in place, as FFNx's replace_function would */
        CHECK(ff7_matrix_native_arm(1) == FF7_MX_ALL && ff7_override_is_native(g_va[f]), "0x%08X", g_va[f]);
        ff7_override_install(g_va[f], 0x00676578u);
        CHECK(ff7_matrix_native_arm(1) == (FF7_MX_ALL & ~users) && ff7_override_active(g_va[f]) && !ff7_override_is_native(g_va[f]), "0x%08X taken over: %X", g_va[f], ff7_matrix_native_arm(1));
        ff7_matrix_native_arm(0);
        CHECK(ff7_override_active(g_va[f]), "0x%08X: their replacement was taken away", g_va[f]);
        ff7_override_remove(g_va[f]);   /* unreplace_function */
        CHECK(ff7_matrix_native_arm(1) == FF7_MX_ALL, "0x%08X: free again: %X", g_va[f], ff7_matrix_native_arm(1));
        ff7_matrix_native_arm(0);
    }
    printf("code checks: %ld changed bytes refused\n", flips);
}

/* A mod's patch that comes while the native code is in place (a delayed hext): the function must run interpreted, as it would
 * without the native code. Last of all: a marked function stays marked. */
static void test_interpreted(void)
{
    CHECK(ff7_matrix_native_arm(1) == FF7_MX_ALL, "native before the patch");
    MEM8(0x0066CC4Du) = 0x08;         /* the first product: fmul dword ptr [ebx] -> [eax] */
    CHECK(ff7_interp_mark(FN_4X3) == 0 && ff7_interp_marked(FN_4X3), "the patched function is not interpreted");
    CHECK(ff7_override_active(FN_4X3) && !ff7_override_is_native(FN_4X3), "the native one is still in place");
    CHECK(ff7_matrix_native_arm(1) == (FF7_MX_ALL & ~FF7_MX_4X3) && ff7_override_active(FN_4X3), "and stays out");
    ff7_override_install(FN_LIGHT, 0x00676578u);
    CHECK(ff7_interp_mark(FN_LIGHT) == -2, "FFNx's replacement stays, as before");
    ff7_override_remove(FN_LIGHT);
    ff7_matrix_native_arm(0);
    CHECK(ff7_override_active(FN_4X3), "still interpreted without the native code");
    fresh();
    machine_random();
    for (int i = 0; i < 16; i++) { RF(M(1) + 4u * (uint32_t)i) = (float)(i + 2); RF(M(3) + 4u * (uint32_t)i) = 1.0f; }
    push(M(5)); push(M(3)); push(M(1)); push(RECOMP_RETADDR);
    recomp_lookup(FN_4X3)();
    CHECK(RF(M(5)) == 2 * 2 + 3 + 4 && RF(M(5) + 4u) == 2 + 3 + 4, "the patch has no effect: %g %g", RF(M(5)), RF(M(5) + 4u));
}

/* the knob: in place from the start, in every mode; its turns; what the turn says of itself */
static void test_knob(void)
{
    static const struct { const char *t; int in; } k[] = { { NULL, 1 }, { "0", 0 }, { "1", 1 }, { "alt", 1 } };
    for (int i = 0; i < 4; i++) {
        if (k[i].t) setenv("FF7_FIELD_NATIVE", k[i].t, 1); else unsetenv("FF7_FIELD_NATIVE");
        ff7_field_native_install();
        ff7_callsite_remove(0x0063A6D4u);
        for (int f = 0; f < 4; f++) CHECK(ff7_override_active(g_va[f]) == k[i].in, "FF7_FIELD_NATIVE=%s: 0x%08X", k[i].t ? k[i].t : "(unset)", g_va[f]);
        ff7_field_native_frame();
        for (int f = 0; f < 4; f++) CHECK(ff7_override_active(g_va[f]) == k[i].in, "FF7_FIELD_NATIVE=%s, a frame later: 0x%08X", k[i].t ? k[i].t : "(unset)", g_va[f]);
        ff7_matrix_native_arm(0);
    }
    CHECK(!strcmp(ff7_field_native_label(), "Game code: NATIVE"), "%s", ff7_field_native_label());
    MEM8(FN_LIGHT + 9u) ^= 1; ff7_field_native_frame();
    CHECK(ff7_field_native_state() == NX_PERF_NATIVE_PART && !strcmp(ff7_field_native_label(), "Game code: NATIVE, 5 of 6"), "%s", ff7_field_native_label());
    MEM8(FN_LIGHT + 9u) ^= 1; ff7_field_native_frame();
    CHECK(ff7_field_native_state() == NX_PERF_NATIVE_ON, "%s", ff7_field_native_label());
    for (int i = 0; i < 100; i++) ff7_field_native_turn(100);
    ff7_field_native_frame();
    for (int f = 0; f < 4; f++) CHECK(!ff7_override_active(g_va[f]), "the lifted turn: 0x%08X", g_va[f]);
    CHECK(ff7_field_native_state() == NX_PERF_NATIVE_OFF && !strcmp(ff7_field_native_label(), "Game code: LIFTED"), "%s", ff7_field_native_label());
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
    const int cases = argc > 2 ? atoi(argv[2]) : 100000;
    if (guest_mem_init(GUEST_WINDOW_SIZE, 0) || guest_alloc_init(FF7_ARENA_LO, FF7_ARENA_HI) || ff7_virtual_init(FF7_VM_LO, FF7_VM_HI)) return 70;
    ff7_hle_register();
    recomp_host_init();
    if (recomp_host_boot_permissive("ff7_en.exe")) return 71;
    OWN = (H2G(guest_calloc(1, OWN_SIZE + 0x1000u)) + 0xFFFu) & ~0xFFFu;
    g_fpu_cw = 0x27F;
    stderr_begin();
    test_code();
    for (int ffnx = 0; ffnx < 2; ffnx++) {
        clock_as_ffnx(ffnx);
        test_products(cases);
        test_bones(cases);
    }
    clock_as_ffnx(0);
    test_knob();
    test_interpreted();
    const char *said = stderr_end();   /* each reason a call ran lifted for is said, whichever came first */
    CHECK(strstr(said, "0x00683B33: a call writes its result into the stack in use"), "not said: 0x00683B33: a call writes its result into the stack in use");
    CHECK(strstr(said, "0x00683B33: a call has an angle that is no number"), "not said: 0x00683B33: a call has an angle that is no number");
    printf("%s: %d failure(s), %ld comparisons the same: 0x66CC3B %ld, 0x66C56E %ld, 0x67A5AF %ld, 0x683B33 %ld\n", g_fails ? "FAILED" : "ok", g_fails, g_same, g_n[0], g_n[1], g_n[2], g_n[3]);
    return g_fails != 0;
}
