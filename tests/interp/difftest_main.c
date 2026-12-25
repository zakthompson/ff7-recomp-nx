/* difftest_main.c - the x86 interpreter against the lift, on real ff7_en code.
 *
 * The exe image is mapped at its VAs (0x400000..) and a scratch region (pointer targets,
 * stack) at 0x01000000..0x03000000, both with write tracking so every page a run writes is
 * found and restored. Each case runs lifted and interpreted from the same random state; a
 * case where either faults is counted apart (an invalid random pointer). See
 * tools/interp_difftest.py and tools/interp_difftest.sh.
 *
 * Windows (flat memory): both regions sit at their own host VAs, with MEM_WRITE_WATCH.
 * POSIX (base mode, macOS/Linux): both regions are committed in the guest window
 * (guest_mem.c, host = g_mem_base + va; FF7_GUEST_BASE picks the base) and kept read-only;
 * the first write to a page faults, the handler records it and makes it writable.
 */
#ifdef _WIN32
#include <windows.h>
#else
#ifdef RECOMP_FLAT_MEMORY
#error "difftest_main.c: flat memory is the Windows build; POSIX hosts run base mode"
#endif
#include <signal.h>
#include <sys/mman.h>
#include <unistd.h>
#endif
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "difftest.h"

/* ---- the runtime the lifted snippets and the interpreter link against ------------------- */
uint32_t g_eax, g_ecx, g_edx, g_esp, g_ebx, g_esi, g_edi, g_ebp;
double g_st[8];
int g_fp_top;
uint16_t g_fpu_cw = 0x027F;
#ifdef _WIN32
ptrdiff_t g_mem_base;          /* flat (0); elsewhere guest_mem.c owns it */
#endif
uint32_t g_fs_base, g_gs_base, g_cur_func;
uint16_t g_seg_cs, g_seg_ds, g_seg_es, g_seg_fs, g_seg_gs, g_seg_ss;
uint64_t g_mm[8];
uint32_t ff7_callsite_bits[(0x007B6000u - 0x00401000u + 31u) / 32u];
uint32_t ff7_callsite_cur;
const recomp_dispatch_entry_t recomp_dispatch_table[1];
const uint32_t recomp_dispatch_count = 0;
/* Two stand-in "lifted functions" for the control-flow tests (each pops its return address,
 * as a lifted function's `ret` does). */
#define NATIVE1 0x01002000u
#define NATIVE2 0x01002100u
static void native1(void) { g_ecx += 100; g_esp += 4; }
static void native2(void) { g_eax = 42; g_esp += 4; }
recomp_func_t recomp_lookup(uint32_t va) { return va == NATIVE1 ? native1 : va == NATIVE2 ? native2 : NULL; }
recomp_func_t recomp_lookup_manual(uint32_t va) { (void)va; return NULL; }
recomp_func_t recomp_lookup_import(uint32_t va) { (void)va; return NULL; }
int ff7_override_install(uint32_t va, uint32_t target) { (void)va; (void)target; return -1; }
int ff7_override_active(uint32_t va) { (void)va; return 0; }
int ff7_override_is_native(uint32_t va) { (void)va; return 0; }
void ff7_run_callsite(void) {}

extern jmp_buf x86_interp_test_jmp;
extern const char *x86_interp_test_why;
void x86_interp_test_range(uint32_t start, uint32_t end);
void x86_interp_test_reset(void);
#include "x86_interp.h"

/* ---- memory -------------------------------------------------------------------------------- */
#define IMG_LO 0x00400000u
#define IMG_SIZE 0x00B6F000u
#define SCR_LO 0x01000000u
#define SCR_SIZE 0x02000000u
#define PAGE_MAX 16384u                                     /* largest host page handled */
#define IMG_SPAN ((IMG_SIZE + PAGE_MAX - 1) & ~(PAGE_MAX - 1))   /* the image, whole pages */
static uint32_t g_pg = 4096;                               /* write-tracking granularity */
static uint8_t *g_img_pristine, *g_scr_pristine;

static uint64_t g_rng;
static uint32_t rnd(void) { g_rng ^= g_rng << 13; g_rng ^= g_rng >> 7; g_rng ^= g_rng << 17; return (uint32_t)(g_rng >> 11); }

typedef struct { uint32_t addr; uint8_t data[PAGE_MAX]; } page_t;
#define MAX_PAGES 64
typedef struct {
    uint32_t r[8];
    uint32_t k, a, b, cf;
    double st[8];
    int top;
    uint16_t cw;
    int npages;
    page_t pages[MAX_PAGES];
    int faulted;
    const char *why;
} snap_t;

static const uint8_t *page_of(const snap_t *s, uint32_t a);

#ifndef _WIN32
/* Write watch without the OS. Both regions are read-only between runs; the first write to a
 * page faults, on_fault records the page and makes it writable, and collect_pages restores it
 * and protects it again. Any other fault is the run's own (an invalid random pointer): inside
 * a guarded run it unwinds to run_lifted/run_interp_seh, outside one it crashes. */
#define DIRTY_MAX ((IMG_SPAN + SCR_SIZE) / 4096u)
static uint32_t g_dirty[DIRTY_MAX];
static volatile unsigned g_ndirty;
static uint8_t g_is_dirty[(SCR_LO + SCR_SIZE) >> 12];
static sigjmp_buf g_fault_jmp;
static volatile sig_atomic_t g_guarded;

static int track_page(uint32_t va) {                       /* 1 if newly made writable */
    va &= ~(g_pg - 1);
    if (!((va >= IMG_LO && va < IMG_LO + IMG_SPAN) || (va >= SCR_LO && va < SCR_LO + SCR_SIZE))) return 0;
    if (g_is_dirty[va >> 12] || g_ndirty >= DIRTY_MAX) return 0;
    if (mprotect(G2H_RAW(va), g_pg, PROT_READ | PROT_WRITE)) return 0;
    g_is_dirty[va >> 12] = 1;
    g_dirty[g_ndirty++] = va;
    return 1;
}

static void on_fault(int sig, siginfo_t *si, void *uc) {
    (void)uc;
    uintptr_t h = (uintptr_t)si->si_addr, b = (uintptr_t)g_mem_base;
    if (h >= b && h - b < 0x100000000ull) {
        uint32_t va = (uint32_t)(h - b);
        /* the page, and the next one for an access that straddles it (a CPU may report the
         * access's first byte when only its tail faults) */
        int n = track_page(va);
        if (va <= 0xFFFFFFFFu - 64u) n += track_page(va + 64u);
        if (n) return;                                     /* retry the access */
    }
    if (g_guarded) { g_guarded = 0; siglongjmp(g_fault_jmp, 1); }
    char m[64] = "difftest: harness fault at 0x";          /* the harness's own fault: crash */
    int n = 29;
    for (int s = 60; s >= 0; s -= 4) m[n++] = "0123456789abcdef"[(h >> s) & 15];
    m[n++] = '\n';
    (void)!write(2, m, (size_t)n);
    signal(sig, SIG_DFL);
}

static void collect_pages(snap_t *s) {
    s->npages = 0;
    for (unsigned i = 0; i < g_ndirty; i++) {
        uint32_t a = g_dirty[i];
        uint8_t *h = G2H_RAW(a);
        if (s->npages < MAX_PAGES) {
            s->pages[s->npages].addr = a;
            memcpy(s->pages[s->npages].data, h, g_pg);
            s->npages++;
        }
        memcpy(h, page_of(NULL, a), g_pg);                 /* restore */
        mprotect(h, g_pg, PROT_READ);
        g_is_dirty[a >> 12] = 0;
    }
    g_ndirty = 0;
}
#else
static void collect_pages(snap_t *s) {
    s->npages = 0;
    const uint32_t lo[2] = { IMG_LO, SCR_LO }, size[2] = { IMG_SIZE, SCR_SIZE };
    const uint8_t *pristine[2] = { g_img_pristine, g_scr_pristine };
    static PVOID all[16384];
    for (int ri = 0; ri < 2; ri++) {
        ULONG_PTR n = 0;
        for (;;) {                                       /* every page written since the last reset */
            ULONG_PTR count = 16384 - n;
            ULONG gran;
            if (!count || GetWriteWatch(WRITE_WATCH_FLAG_RESET, (PVOID)(uintptr_t)lo[ri], size[ri], all + n, &count, &gran) != 0 || !count) break;
            n += count;
        }
        for (ULONG_PTR i = 0; i < n; i++) {
            uint32_t a = (uint32_t)(uintptr_t)all[i];
            if (s->npages < MAX_PAGES) {
                s->pages[s->npages].addr = a;
                memcpy(s->pages[s->npages].data, (void *)(uintptr_t)a, 4096);
                s->npages++;
            }
            memcpy((void *)(uintptr_t)a, pristine[ri] + (a - lo[ri]), 4096);   /* restore */
        }
        ResetWriteWatch((PVOID)(uintptr_t)lo[ri], size[ri]);           /* forget the restores */
    }
}
#endif

/* The page at a as the snapshot saw it (NULL: the pristine page). */
static const uint8_t *page_of(const snap_t *s, uint32_t a) {
    for (int i = 0; s && i < s->npages; i++) if (s->pages[i].addr == a) return s->pages[i].data;
    return a >= SCR_LO ? g_scr_pristine + (a - SCR_LO) : g_img_pristine + (a - IMG_LO);
}

/* ---- state --------------------------------------------------------------------------------- */
typedef struct {
    uint32_t r[8], k, a, b, cf, fs;
    double st[8];
    int top;
    uint16_t cw;
} state_t;

static uint32_t rval(void) {
    static const uint32_t special[] = { 0, 1, 2, 0xFFFFFFFFu, 0x7FFFFFFFu, 0x80000000u, 0x80, 0xFF, 0x7F, 0x8000, 0xFFFF, 0x10, 31, 32 };
    uint32_t c = rnd() % 10;
    if (c < 6) return SCR_LO + ((rnd() % (SCR_SIZE - 0x20000u)) & ~3u);   /* a pointer into scratch */
    if (c < 8) return special[rnd() % (sizeof special / sizeof special[0])];
    return rnd() ^ (rnd() << 16);
}

static double fval(void) {
    switch (rnd() % 6) {
    case 0: return (double)(int32_t)(rnd() % 2001) - 1000.0;
    case 1: return ((double)(rnd() % 100000) - 50000.0) / 256.0;
    case 2: return (double)(rnd() % 7) * 0.5;
    case 3: return 0.5;   /* not 0.0: the lift guards x87 division by zero (keeps the dividend) */
    case 4: return ((double)rnd() / 4294967296.0) * 6.283185307179586;
    default: return (double)(int32_t)rnd() * 1e-3;
    }
}

static void make_state(state_t *s, int has_rep) {
    for (int i = 0; i < 8; i++) s->r[i] = rval();
    s->r[4] = 0x02FF0000u - (rnd() % 256) * 4;                      /* esp */
    s->r[5] = s->r[4] + (rnd() % 64) * 4;                           /* ebp */
    if (has_rep) {
        s->r[1] = rnd() % 40;
        s->r[6] = SCR_LO + 0x100000u + (rnd() % 0x100000u);
        s->r[7] = SCR_LO + 0x400000u + (rnd() % 0x100000u);
    }
    if (rnd() & 1) { s->k = FK_EFLAGS; s->a = rnd() & 0x8D5u; s->b = 0; s->cf = s->a & 1u; }
    else { s->k = FK_CMP; s->a = rval(); s->b = rval(); s->cf = s->a < s->b; }
    for (int i = 0; i < 8; i++) s->st[i] = fval();
    s->top = (int)(rnd() % 9);
    static const uint16_t cws[] = { 0x027F, 0x037F, 0x0F7F, 0x077F, 0x0B7F, 0x0E7F };
    s->cw = cws[rnd() % 6];
    s->fs = 0x02800000u;
}

static void load_state(const state_t *s) {
    uint32_t *R[8] = { &g_eax, &g_ecx, &g_edx, &g_ebx, &g_esp, &g_ebp, &g_esi, &g_edi };
    for (int i = 0; i < 8; i++) *R[i] = s->r[i];
    g_flag_k = s->k; g_flag_a = s->a; g_flag_b = s->b; g_flag_cf = s->cf;
    memcpy(g_st, s->st, sizeof g_st);
    for (int i = 0; i < 8; i++) g_st_i64[i] = 0;
    g_fp_top = s->top;
    g_fpu_cw = s->cw;
    g_fs_base = s->fs;
    x86_interp_test_reset();
}

static void save(snap_t *o) {
    uint32_t *R[8] = { &g_eax, &g_ecx, &g_edx, &g_ebx, &g_esp, &g_ebp, &g_esi, &g_edi };
    for (int i = 0; i < 8; i++) o->r[i] = *R[i];
    o->k = g_flag_k; o->a = g_flag_a; o->b = g_flag_b; o->cf = g_flag_cf;
    memcpy(o->st, g_st, sizeof g_st);
    o->top = g_fp_top;
    o->cw = g_fpu_cw;
    collect_pages(o);
}

#ifdef _WIN32
static int run_lifted(void (*fn)(void)) {
    __try { fn(); } __except (EXCEPTION_EXECUTE_HANDLER) { return 1; }
    return 0;
}

static int run_interp_seh(uint32_t a, uint32_t b) {
    __try { x86_interp_test_range(a, b); } __except (EXCEPTION_EXECUTE_HANDLER) { return 1; }
    return 0;
}
#define unguard() ((void)0)
#else
static int run_lifted(void (*fn)(void)) {
    if (sigsetjmp(g_fault_jmp, 1)) return 1;
    g_guarded = 1; fn(); g_guarded = 0;
    return 0;
}

static int run_interp_seh(uint32_t a, uint32_t b) {
    if (sigsetjmp(g_fault_jmp, 1)) return 1;
    g_guarded = 1; x86_interp_test_range(a, b); g_guarded = 0;
    return 0;
}
#define unguard() (g_guarded = 0)                         /* the interpreter refused mid-run */
#endif

static int run_interp(uint32_t a, uint32_t b, const char **why) {
    *why = NULL;
    if (setjmp(x86_interp_test_jmp)) { unguard(); *why = x86_interp_test_why; return 2; }
    return run_interp_seh(a, b);
}

static int same_double(double x, double y) {
    if (x != x && y != y) return 1;
    return memcmp(&x, &y, sizeof x) == 0;
}

static const char *const REG[8] = { "eax", "ecx", "edx", "ebx", "esp", "ebp", "esi", "edi" };
static const char *const CC[16] = { "o", "no", "b", "ae", "e", "ne", "be", "a", "s", "ns", "p", "np", "l", "ge", "le", "g" };

static snap_t g_A, g_B;

int main(int argc, char **argv) {
    const char *image = argc > 1 ? argv[1] : "image.bin";
    int seeds = argc > 2 ? atoi(argv[2]) : 4;
    int verbose_max = argc > 3 ? atoi(argv[3]) : 60;
#ifdef _WIN32
    void *img = VirtualAlloc((LPVOID)(uintptr_t)IMG_LO, IMG_SIZE, MEM_RESERVE | MEM_COMMIT | MEM_WRITE_WATCH, PAGE_EXECUTE_READWRITE);
    void *scr = VirtualAlloc((LPVOID)(uintptr_t)SCR_LO, SCR_SIZE, MEM_RESERVE | MEM_COMMIT | MEM_WRITE_WATCH, PAGE_READWRITE);
    if (img != (void *)(uintptr_t)IMG_LO || scr != (void *)(uintptr_t)SCR_LO) { printf("cannot map guest memory at its VAs\n"); return 2; }
#else
    /* A 4 GB window, not GUEST_WINDOW_SIZE: every 32-bit random pointer then lands in reserved
     * (PROT_NONE) space and faults, never in a host mapping next to a 2 GB window. */
    g_pg = (uint32_t)guest_mem_os_page_size();
    if (g_pg > PAGE_MAX || guest_mem_init(0x100000000ull, 0) ||
        guest_mem_commit(IMG_LO, IMG_LO + IMG_SPAN) || guest_mem_commit(SCR_LO, SCR_LO + SCR_SIZE)) {
        printf("cannot map guest memory in the guest window\n"); return 2;
    }
    printf("guest window at %p (page %u)\n", (void *)g_mem_base, g_pg);
    void *img = G2H_RAW(IMG_LO), *scr = G2H_RAW(SCR_LO);
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_sigaction = on_fault;
    sa.sa_flags = SA_SIGINFO;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGSEGV, &sa, NULL);
    sigaction(SIGBUS, &sa, NULL);
#endif
    FILE *f = fopen(image, "rb");
    if (!f) { printf("cannot read %s\n", image); return 2; }
    size_t got = fread(img, 1, IMG_SIZE, f);
    fclose(f);
    if (got < 0x3B6000u) { printf("short image\n"); return 2; }
    g_img_pristine = calloc(1, IMG_SPAN);
    memcpy(g_img_pristine, img, IMG_SIZE);
    g_scr_pristine = malloc(SCR_SIZE);
    g_rng = 0x9E3779B97F4A7C15ull;
    for (uint32_t i = 0; i < SCR_SIZE; i += 4) {
        uint32_t v = (rnd() % 4 == 0) ? SCR_LO + ((rnd() % (SCR_SIZE - 0x20000u)) & ~3u) : rnd();
        memcpy(g_scr_pristine + i, &v, 4);
    }
    memcpy(scr, g_scr_pristine, SCR_SIZE);
#ifdef _WIN32
    ResetWriteWatch(img, IMG_SIZE);
    ResetWriteWatch(scr, SCR_SIZE);
#else
    if (mprotect(img, IMG_SPAN, PROT_READ) || mprotect(scr, SCR_SIZE, PROT_READ)) { printf("cannot protect guest memory\n"); return 2; }
#endif

    unsigned pass = 0, fail = 0, faults = 0, refused = 0, shown = 0;
    for (unsigned ci = 0; ci < difftest_case_count; ci++) {
        const difftest_case_t *tc = &difftest_cases[ci];
        int case_bad = 0;
        for (int sd = 0; sd < seeds && !case_bad; sd++) {
            g_rng = 0x1234567ull + ci * 7919ull + (uint64_t)sd * 104729ull;
            state_t st;
            make_state(&st, tc->has_rep);
            load_state(&st);
            int fa = run_lifted(tc->lifted);
            save(&g_A);
            load_state(&st);
            const char *why;
            int fb = run_interp(tc->start, tc->end, &why);
            save(&g_B);
            if (fb == 2 && fa && why && !strncmp(why, "divide", 6)) { faults++; continue; }   /* both trap */
            if (fb == 2) {
                refused++;
                if (shown < (unsigned)verbose_max) { printf("REFUSED #%u %s: %s\n", ci, tc->text, why); shown++; }
                case_bad = 1;
                break;
            }
            if (fa || fb) {
                if (fa != fb) {
                    fail++; case_bad = 1;
                    if (shown < (unsigned)verbose_max) { printf("FAULT #%u (lifted %d, interp %d) %s\n", ci, fa, fb, tc->text); shown++; }
                } else faults++;
                continue;
            }
            char diff[512] = "";
            for (int r = 0; r < 8; r++)
                if (g_A.r[r] != g_B.r[r]) snprintf(diff + strlen(diff), sizeof diff - strlen(diff), " %s %08X/%08X", REG[r], g_A.r[r], g_B.r[r]);
            for (int cc = 0; cc < 16; cc++) {
                if (!((tc->ccmask >> cc) & 1)) continue;
                /* x86 condition order -> recomp_cond's CC_* numbering */
                static const int RC[16] = { CC_O, CC_NO, CC_B, CC_AE, CC_E, CC_NE, CC_BE, CC_A,
                                            CC_S, CC_NS, CC_P, CC_NP, CC_L, CC_GE, CC_LE, CC_G };
                int x = recomp_cond(g_A.k, g_A.a, g_A.b, RC[cc]), y = recomp_cond(g_B.k, g_B.a, g_B.b, RC[cc]);
                if (x != y) snprintf(diff + strlen(diff), sizeof diff - strlen(diff), " cc_%s %d/%d", CC[cc], x, y);
            }
            if (g_A.top != g_B.top) snprintf(diff + strlen(diff), sizeof diff - strlen(diff), " fp_top %d/%d", g_A.top, g_B.top);
            if (g_A.cw != g_B.cw) snprintf(diff + strlen(diff), sizeof diff - strlen(diff), " cw %04X/%04X", g_A.cw, g_B.cw);
            for (int i = 0; i < 8; i++)
                if (!same_double(g_A.st[i], g_B.st[i])) { snprintf(diff + strlen(diff), sizeof diff - strlen(diff), " st%d %.17g/%.17g", i, g_A.st[i], g_B.st[i]); break; }
            for (int pass2 = 0; pass2 < 2; pass2++) {
                const snap_t *S = pass2 ? &g_B : &g_A;
                for (int p = 0; p < S->npages; p++) {
                    uint32_t a = S->pages[p].addr;
                    const uint8_t *x = page_of(&g_A, a), *y = page_of(&g_B, a);
                    if (memcmp(x, y, g_pg)) {
                        int o = 0; while (x[o] == y[o]) o++;
                        snprintf(diff + strlen(diff), sizeof diff - strlen(diff), " mem[%08X] %02X/%02X", a + (uint32_t)o, x[o], y[o]);
                        pass2 = 2; break;
                    }
                }
            }
            if (diff[0]) {
                fail++; case_bad = 1;
                if (shown < (unsigned)verbose_max) {
                    printf("DIFF #%u seed %d %s:%s\n", ci, sd, tc->text, diff);
                    printf("     in k=%X a=%08X b=%08X cf=%u | lifted k=%X a=%08X b=%08X cf=%u | interp k=%X a=%08X\n",
                           st.k, st.a, st.b, st.cf, g_A.k, g_A.a, g_A.b, g_A.cf, g_B.k, g_B.a);
                    shown++;
                }
            } else pass++;
        }
    }
    /* ---- control flow: loops, calls into lifted and into uninterpreted code, ret n, tail jumps */
    {
        static const uint8_t fn1[] = {
            0x55, 0x8B, 0xEC, 0x8B, 0x45, 0x08,             /* push ebp; mov ebp, esp; mov eax, [ebp+8] */
            0x33, 0xC9, 0x41, 0x3B, 0xC8, 0x7C, 0xFB,       /* xor ecx, ecx; L: inc ecx; cmp ecx, eax; jl L */
            0xE8, 0, 0, 0, 0,                               /* call NATIVE1 (rel32 patched below) */
            0xE8, 0, 0, 0, 0,                               /* call FN2 (not lifted: interpreted) */
            0x5D, 0xC2, 0x04, 0x00 };                       /* pop ebp; ret 4 */
        static const uint8_t fn2[] = { 0x81, 0xC1, 0xE8, 0x03, 0x00, 0x00, 0xC3 };   /* add ecx, 1000; ret */
        static const uint8_t fn3[] = { 0xB9, 0x05, 0, 0, 0, 0xE2, 0xFE, 0xE9, 0, 0, 0, 0 };   /* mov ecx,5; loop $; jmp NATIVE2 */
        /* upstream 2.0.40 (#134): patch code that pops its return address, pushes more and returns with push + ret */
        static const uint8_t fn4[] = {
            0xE8, 0, 0, 0, 0,                               /* call FN5 */
            0x59, 0x83, 0xC1, 0x01, 0xC3 };                 /* pop ecx (what FN5 left); add ecx, 1; ret */
        static const uint8_t fn5[] = { 0x5B, 0x6A, 0x29, 0x53, 0xC3 };   /* pop ebx; push 41; push ebx; ret */
        /* ... and one that pops it and leaves through the activation's own return slot, which holds that address */
        static const uint8_t fn6[] = {
            0xE8, 0, 0, 0, 0,                               /* call FN7 */
            0xB9, 0x0D, 0, 0, 0, 0xC3 };                    /* mov ecx, 13; ret */
        static const uint8_t fn7[] = { 0x5B, 0xB9, 0x09, 0, 0, 0, 0xC3 };   /* pop ebx; mov ecx, 9; ret */
        const uint32_t F1 = 0x01001000u, F2 = 0x01001100u, F3 = 0x01001200u;
        const uint32_t F4 = 0x01001300u, F5 = 0x01001400u, F6 = 0x01001500u, F7 = 0x01001600u;
        memcpy(G2H_RAW(F1), fn1, sizeof fn1);
        memcpy(G2H_RAW(F2), fn2, sizeof fn2);
        memcpy(G2H_RAW(F3), fn3, sizeof fn3);
        uint32_t r1 = NATIVE1 - (F1 + 18), r2 = F2 - (F1 + 23), r3 = NATIVE2 - (F3 + 12);
        memcpy(G2H_RAW(F1 + 14), &r1, 4);
        memcpy(G2H_RAW(F1 + 19), &r2, 4);
        memcpy(G2H_RAW(F3 + 8), &r3, 4);
        memcpy(G2H_RAW(F4), fn4, sizeof fn4);
        memcpy(G2H_RAW(F5), fn5, sizeof fn5);
        memcpy(G2H_RAW(F6), fn6, sizeof fn6);
        memcpy(G2H_RAW(F7), fn7, sizeof fn7);
        uint32_t r4 = F5 - (F4 + 5), r6 = F7 - (F6 + 5);
        memcpy(G2H_RAW(F4 + 1), &r4, 4);
        memcpy(G2H_RAW(F6 + 1), &r6, 4);
        int ok = 1;
        if (setjmp(x86_interp_test_jmp)) { printf("control flow: interpreter refused: %s\n", x86_interp_test_why); ok = 0; }
        else {
            g_esp = 0x02FF0000u; g_ebp = 0x11111111u;
            g_esp -= 4; MEM32(g_esp) = 7;                   /* the argument */
            g_esp -= 4; MEM32(g_esp) = RECOMP_RETADDR;      /* as a lifted caller pushes */
            ff7_interp_run(F1);
            if (g_ecx != 1107 || g_eax != 7 || g_esp != 0x02FF0000u || g_ebp != 0x11111111u) {
                printf("control flow FAIL: ecx %u (1107) eax %u esp %08X ebp %08X\n", g_ecx, g_eax, g_esp, g_ebp); ok = 0;
            }
            g_esp = 0x02FF0000u - 4; MEM32(g_esp) = RECOMP_RETADDR; g_eax = 0;
            ff7_interp_run(F3);
            if (g_eax != 42 || g_ecx != 0 || g_esp != 0x02FF0000u) {
                printf("tail jump FAIL: eax %u ecx %u esp %08X\n", g_eax, g_ecx, g_esp); ok = 0;
            }
            g_esp = 0x02FF0000u - 4; MEM32(g_esp) = RECOMP_RETADDR; g_ecx = 0;
            ff7_interp_run(F4);
            if (g_ecx != 42 || g_ebx != F4 + 5 || g_esp != 0x02FF0000u) {
                printf("push + ret FAIL: ecx %u (42) ebx %08X esp %08X (02FF0000)\n", g_ecx, g_ebx, g_esp); ok = 0;
            }
            g_esp = 0x02FF0000u - 4; MEM32(g_esp) = F6 + 5; g_ecx = 0;
            ff7_interp_run(F6);
            if (g_ecx != 9 || g_esp != 0x02FF0000u) {
                printf("own return FAIL: ecx %u (9) esp %08X (02FF0000)\n", g_ecx, g_esp); ok = 0;
            }
        }
        { static snap_t tmp; collect_pages(&tmp); }
        printf("control flow: %s\n", ok ? "pass" : "FAIL");
        if (!ok) fail++;
    }
    printf("%u runs x %d states: %u pass, %u differ, %u both faulted, %u refused by the interpreter\n",
           difftest_case_count, seeds, pass, fail, faults, refused);
    return fail || refused ? 1 : 0;
}
