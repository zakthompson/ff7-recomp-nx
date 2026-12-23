/* The host's ranges inside the game's memory (guest_alloc_hold, ff7_virtual_hold; Switch 1: the main thread's stack lies in the
 * guest window, elsewhere in each new process): the arena's allocator and VirtualAlloc against plain models that place by
 * looking at every block, with no, one or more such ranges, over many seeds. After each step: the block is where the model says,
 * committed, never on a held range; nothing was ever committed there; every live block still holds what was written into it;
 * the list a save state gets is the free memory with the held ranges counted as free; and set again in a session that holds
 * others, it gives the same list back, or is refused exactly when a live block lies over one.
 * Both sources are included, so that each seed starts from nothing. Built by tools/test_guest_mem.sh. */
#include "../../external/pcrecomp/runtime/win32hle/guest_alloc.c"
#define g_held g_vm_held   /* both files have one */
#include "../../src/hle/ff7_virtual.c"
#undef PAGE
#include <sys/mman.h>
#include <unistd.h>

#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s (seed %u, step %d)\n", __FILE__, __LINE__, #c, g_seed, g_step); exit(1); } } while (0)
static unsigned g_seed;
static int g_step;

/* ---- the window ---- */
ptrdiff_t g_mem_base;
uint32_t g_eax, g_ecx, g_edx, g_ebx, g_esp, g_esi, g_edi, g_ebp;
#define PG 4096u
static uint8_t g_page[0x80000000u / PG];   /* 1: committed */
static struct { uint32_t lo, hi; } g_hole[8];
static int g_nhole;
uint64_t guest_mem_window_size(void) { return 0x80000000ull; }
int guest_mem_in_window(const void *p) { return (uintptr_t)p - (uintptr_t)g_mem_base < 0x80000000ull; }
void guest_mem_bad_ptr(const void *p) { (void)p; CHECK(!"a pointer outside the window"); }
static int g_refuse;   /* the process has no memory left */
int guest_mem_commit(uint32_t lo, uint32_t hi)
{
    if (g_refuse) return -1;
    for (int i = 0; i < g_nhole; i++) CHECK(!(lo < g_hole[i].hi && hi > g_hole[i].lo));
    for (uint32_t p = lo / PG; p < (hi + PG - 1) / PG; p++) g_page[p] = 1;
    return 0;
}
int guest_mem_committed(uint32_t lo, uint32_t hi)
{
    for (uint32_t p = lo / PG; p < (hi + PG - 1) / PG; p++) if (!g_page[p]) return 0;
    return 1;
}

static uint32_t g_rnd;
static uint32_t rnd(uint32_t n) { g_rnd = g_rnd * 1664525u + 1013904223u; return (uint32_t)(((uint64_t)(g_rnd >> 4) * n) >> 28); }

/* ---- the arena ---- */
#define LO 0x33000000u
#define SIZE 0x0A000000u        /* 160 MB: five steps of the commit */
#define HI (LO + SIZE)
typedef struct { uint32_t a, n; uint32_t mark; } block;   /* with its header */
#define MAXB 512
static block g_b[MAXB];
static int g_nb;

static int on_hole(uint32_t a, uint32_t n) { for (int i = 0; i < g_nhole; i++) if (a < g_hole[i].hi && a + n > g_hole[i].lo) return 1; return 0; }
static int room(uint32_t a, uint32_t n)
{
    if (a < LO || (uint64_t)a + n > HI || on_hole(a, n)) return 0;
    for (int i = 0; i < g_nb; i++) if (a < g_b[i].a + g_b[i].n && a + n > g_b[i].a) return 0;
    return 1;
}
/* the lowest place: at the start, or right after a block or a held range */
static uint32_t place(uint32_t n)
{
    uint32_t best = 0;
    if (room(LO, n)) return LO;
    for (int i = 0; i < g_nb; i++) { const uint32_t a = g_b[i].a + g_b[i].n; if ((!best || a < best) && room(a, n)) best = a; }
    for (int i = 0; i < g_nhole; i++) if ((!best || g_hole[i].hi < best) && room(g_hole[i].hi, n)) best = g_hole[i].hi;
    return best;
}
static int by_addr(const void *x, const void *y) { const block *a = x, *b = y; return a->a < b->a ? -1 : a->a > b->a; }
static uint32_t g_want[2 * MAXB + 2], g_got[2 * MAXB + 64];
static void check_list(void)
{
    static block s[MAXB];
    uint32_t n = 0, at = LO;
    uint64_t live = 0;
    memcpy(s, g_b, sizeof *s * (size_t)g_nb);
    qsort(s, (size_t)g_nb, sizeof *s, by_addr);
    for (int i = 0; i < g_nb; i++) {
        if (s[i].a > at) { g_want[2 * n] = at; g_want[2 * n++ + 1] = s[i].a - at; }
        at = s[i].a + s[i].n;
        live += s[i].n;
    }
    if (at < HI) { g_want[2 * n] = at; g_want[2 * n++ + 1] = HI - at; }
    CHECK(guest_alloc_free_ranges(NULL, 0) == n);
    CHECK(guest_alloc_free_ranges(g_got, MAXB) == n && !memcmp(g_got, g_want, 8 * n));
    CHECK(guest_alloc_live_bytes() == live);
}
static void mark(block *b)
{
    b->mark = ++g_rnd;
    CHECK(guest_mem_committed(b->a, b->a + b->n) && !on_hole(b->a, b->n));
    MEM32(b->a + 16) = b->mark; MEM32(b->a + b->n - 4) = b->mark;
}
static void check_block(const block *b) { CHECK(MEM32(b->a + 16) == b->mark && (b->n < 24 || MEM32(b->a + b->n - 4) == b->mark)); }
static uint32_t need(uint32_t n) { return (n + 16 + 15) & ~15u; }

static void arena_start(void)
{
    free(g_free);
    g_free = NULL; g_free_n = g_free_cap = 0; g_arena_lo = g_arena_hi = g_commit_hi = 0; g_live = 0; g_held_n = 0; g_top = g_largest = 0;
    memset(g_page, 0, sizeof g_page);
    g_nhole = 0;
    CHECK(guest_alloc_init(LO, HI) == 0);
}
/* holes beyond the first commit step; `beside`: some right beside each other or at the arena's end */
static void holes(int n)
{
    for (int tries = 0; g_nhole < n && tries < 50; tries++) {
        uint32_t len = PG * (1 + rnd(rnd(2) ? 4 : 700)), lo = LO + 0x02000000u + PG * rnd((SIZE - 0x02000000u - len) / PG);
        if (rnd(5) == 0) lo = HI - len;
        if (g_nhole && rnd(4) == 0) lo = g_hole[g_nhole - 1].hi;
        if (lo + len > HI || on_hole(lo, len)) continue;
        CHECK(guest_alloc_hold(lo, lo + len) == 0);
        g_hole[g_nhole].lo = lo; g_hole[g_nhole++].hi = lo + len;
    }
}
static uint32_t some_size(void)
{
    const uint32_t k = rnd(12);
    if (k == 0 && g_nhole) {   /* right up to a held range, or 16 bytes too many for it */
        const uint32_t lo = g_hole[rnd((uint32_t)g_nhole)].lo;
        uint32_t at = LO;
        for (int i = 0; i < g_nb; i++) if (g_b[i].a < lo && g_b[i].a + g_b[i].n > at) at = g_b[i].a + g_b[i].n;
        for (int i = 0; i < g_nhole; i++) if (g_hole[i].hi <= lo && g_hole[i].hi > at) at = g_hole[i].hi;
        if (lo > at + 64) return lo - at - 16 + 16 * rnd(2);
    }
    return 1 + rnd(k < 5 ? 200 : k < 10 ? 0x40000u : 0x900000u);
}
static int g_full, g_cut, g_loaded, g_refused, g_over;
static void arena_seed(int with)
{
    arena_start();
    holes(with);
    g_nb = 0;
    const int steps = 700;
    for (g_step = 0; g_step < steps; g_step++) {
        const uint32_t what = rnd(100);
        if (what < 55 && g_nb < MAXB) {
            const uint32_t n = some_size(), want = place(need(n));
            uint8_t *p = rnd(8) || n > 0x40000 ? guest_malloc(n) : guest_calloc(1, n);
            CHECK((p ? H2G(p) - 16 : 0) == want);
            if (!want) { g_full++; continue; }
            for (int i = 0; i < g_nhole; i++) g_cut += want + need(n) == g_hole[i].lo || want == g_hole[i].hi;
            g_b[g_nb] = (block){ want, need(n), 0 };
            mark(&g_b[g_nb++]);
        } else if (what < 85 && g_nb) {
            const int i = (int)rnd((uint32_t)g_nb);
            check_block(&g_b[i]);
            guest_free(G2H(g_b[i].a + 16));
            g_b[i] = g_b[--g_nb];
        } else if (what < 95 && g_nb) {
            const int i = (int)rnd((uint32_t)g_nb);
            const uint32_t n = some_size();
            check_block(&g_b[i]);
            const uint32_t want = n <= g_b[i].n - 16 ? g_b[i].a : place(need(n));   /* the old block stays until the copy is made */
            uint8_t *p = guest_realloc(G2H(g_b[i].a + 16), n);
            CHECK((p ? H2G(p) - 16 : 0) == want);
            if (!want) { check_block(&g_b[i]); continue; }
            CHECK(MEM32(want + 16) == g_b[i].mark);
            if (want != g_b[i].a) g_b[i] = (block){ want, need(n), 0 };
            mark(&g_b[i]);
        } else if (what >= 98) {   /* a state, loaded in a session that holds other ranges, or none */
            check_list();
            static uint32_t was[2 * MAXB + 64];
            const uint32_t n = guest_alloc_free_ranges(was, MAXB);
            const uint64_t live = guest_alloc_live_bytes();
            static uint8_t pages[sizeof g_page];
            memcpy(pages, g_page, sizeof pages);
            arena_start();
            holes((int)rnd(4));
            int over = 0;
            for (int i = 0; i < g_nb; i++) over |= on_hole(g_b[i].a, g_b[i].n);
            CHECK(guest_alloc_fits(was, n) == !over);
            if (over) {   /* this session refuses it; back to one without held ranges, which never does */
                g_refused++;
                arena_start();
                CHECK(guest_alloc_fits(was, n));
            }
            for (int i = 0; i < g_nb; i++) CHECK(guest_mem_commit(g_b[i].a, g_b[i].a + g_b[i].n) == 0);   /* its records */
            guest_alloc_set_free_ranges(was, n, live);
            CHECK(guest_alloc_free_ranges(g_got, MAXB) == n && !memcmp(g_got, was, 8 * n) && guest_alloc_live_bytes() == live);
            for (int i = 0; i < g_nb; i++) { check_block(&g_b[i]); CHECK(guest_mem_committed(g_b[i].a, g_b[i].a + g_b[i].n)); }
            g_loaded++;
        }
        check_list();
    }
    for (int i = 0; i < g_nb; i++) for (int k = 0; k < g_nhole; k++) g_over += g_b[i].a > g_hole[k].lo;
    while (g_nb) { check_block(&g_b[--g_nb]); guest_free(G2H(g_b[g_nb].a + 16)); check_list(); }
    CHECK(g_free_n >= 1 && g_want[0] == LO && g_want[1] == SIZE);   /* one free range again, the held ones in it */
}

static void arena_cases(void)
{
    arena_start();
    /* what may not be held: committed already, not page-aligned, empty, past the end, twice; or once a block is out */
    CHECK(guest_alloc_hold(LO + 0x1000000u, LO + 0x1001000u) == -1 && guest_alloc_hold(LO + 0x4000800u, LO + 0x4002000u) == -1);
    CHECK(guest_alloc_hold(LO + 0x4000000u, LO + 0x4000000u) == -1 && guest_alloc_hold(HI - 0x1000u, HI + 0x1000u) == -1);
    CHECK(guest_alloc_hold(LO + 0x4000000u, LO + 0x4100000u) == 0 && guest_alloc_hold(LO + 0x40FF000u, LO + 0x4200000u) == -1);
    g_hole[g_nhole].lo = LO + 0x4000000u; g_hole[g_nhole++].hi = LO + 0x4100000u;
    /* full below it, not above it: the block goes above; full above too: NULL, and the small one below still fits */
    uint8_t *a = guest_malloc(0x4000000u - 0x1000u - 16), *b = guest_malloc(0x2000u);
    CHECK(a && H2G(a) == LO + 16 && b && H2G(b) == LO + 0x4100000u + 16);
    CHECK(guest_malloc(SIZE) == NULL && guest_malloc(HI - H2G(b)) == NULL);
    uint8_t *c = guest_malloc(0x1000u - 16), *d = guest_malloc(16);
    CHECK(c && H2G(c) == LO + 0x4000000u - 0x1000u + 16 && d && H2G(d) > H2G(b));
    uint32_t pairs[8];
    CHECK(guest_alloc_free_ranges(pairs, 4) == 2 && pairs[0] == LO + 0x4000000u && pairs[1] == 0x100000u);   /* the hole alone */
    guest_free(a); guest_free(c); guest_free(b); guest_free(d);
    CHECK(guest_alloc_free_ranges(pairs, 4) == 1 && pairs[0] == LO && pairs[1] == SIZE && g_free_n == 2);
    CHECK(guest_alloc_hold(LO + 0x5000000u, LO + 0x5001000u) == -1);   /* committed since */
    uint32_t top, largest;
    guest_alloc_most(&top, &largest);
    CHECK(top == H2G(d) - LO + 16 && largest == 0x4000000u - 0x1000u);
}

/* stderr's text since the last call (main puts it into a file) */
static const char *said(void)
{
    static char t[4096];
    static long at;
    fflush(stderr);
    fseek(stdin, at, SEEK_SET);
    const size_t n = fread(t, 1, sizeof t - 1, stdin);
    t[n] = 0;
    at += (long)n;
    return t;
}
static void none_said(void)   /* no block: was there no room, or no memory for it? */
{
    arena_start();
    said();
    g_refuse = 1;
    CHECK(guest_malloc(0x3000000u) == NULL);   /* past the first step: committed for it, and refused */
    const char *t = said();
    CHECK(strstr(t, "no memory for 50331648 bytes: the arena has room (0 of 160 MB in use), but the commit above failed") && !strstr(t, "no room"));
    g_refuse = 0;
    uint8_t *a = guest_malloc(SIZE - 0x1000u - 16), *b;   /* 4,096 bytes are left */
    CHECK(a && (b = guest_malloc(0x1000u - 15)) == NULL);
    t = said();
    CHECK(strstr(t, "no room for 4081 bytes: 159 MB of the 160 MB arena in use, the largest free block has 4096 bytes") && !strstr(t, "no memory"));
    CHECK((b = guest_malloc(0x1000u - 16)) != NULL && !strstr(said(), "[guest_alloc] no"));   /* to the byte */
    guest_free(a);
    guest_free(b);
}

/* ---- VirtualAlloc ---- */
#define VLO FF7_VM_LO
#define VHI (VLO + 0x02000000u)
static uint32_t shim(void (*fn)(void), uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3)
{
    const uint32_t sp = 0x00401000u, a[4] = { a0, a1, a2, a3 };
    for (int i = 0; i < 4; i++) MEM32(sp + 4 + 4 * (uint32_t)i) = a[i];
    g_esp = sp;
    fn();
    return g_eax;
}
static int g_fixed;
static void virtual_seed(int with)
{
    static struct { uint32_t a, n; } r[256];
    int nr = 0;
    g_nreg = g_nheld = 0; g_vm_top = 0; g_nhole = 0;
    memset(g_page, 0, sizeof g_page);
    CHECK(ff7_virtual_init(VLO, VHI) == 0);
    while (g_nhole < with) {
        const uint32_t lo = VLO + 0x1000u * rnd(0x1E00u), hi = lo + 0x1000u * (1 + rnd(400));
        if (hi > VHI) continue;
        CHECK(ff7_virtual_hold(lo, hi) == 0);
        g_hole[g_nhole].lo = lo & ~0xFFFFu; g_hole[g_nhole++].hi = (hi + 0xFFFFu) & ~0xFFFFu;
    }
    for (g_step = 0; g_step < 600; g_step++) {
        const uint32_t what = rnd(10);
        if (what < 6 && nr < 256) {
            const uint32_t n = 1 + rnd(rnd(3) ? 0x20000u : 0x600000u), size = (n + 0xFFFFu) & ~0xFFFFu;
            uint32_t want = 0, at = 0;
            if (what < 2) at = g_nhole && rnd(2) ? g_hole[rnd((uint32_t)g_nhole)].lo + 0x10000u * rnd(3) - 0x10000u : VLO + 0x10000u * rnd(0x200);
            for (uint32_t a = at ? at : VLO; a >= VLO && !want && (uint64_t)a + size <= VHI; a += 0x10000u) {
                int free_ = !on_hole(a, size);
                for (int i = 0; i < nr; i++) free_ &= !(a < r[i].a + r[i].n && a + size > r[i].a);
                if (free_) want = a;
                if (at) break;
            }
            g_fixed += at && !want && on_hole(at, size);
            const uint32_t got = shim(k_VirtualAlloc, at, n, rnd(2) ? 0x3000u : 0x2000u, 4);
            CHECK(got == want);
            if (got) { r[nr].a = got; r[nr++].n = size; }
        } else if (nr) {
            const int i = (int)rnd((uint32_t)nr);
            CHECK(shim(k_VirtualFree, r[i].a, 0, 0x8000u, 0) == 1);
            r[i] = r[--nr];
        }
        uint32_t pairs[512];
        CHECK(ff7_virtual_regions(pairs, 256) == nr && ff7_virtual_fits(pairs, nr));
        for (int k = 0; k < nr; k++) {
            int found = 0;
            for (int i = 0; i < nr; i++) found |= pairs[2 * k] == r[i].a && pairs[2 * k + 1] == r[i].n;
            CHECK(found && (!k || pairs[2 * k] > pairs[2 * k - 2]));
        }
    }
    for (int i = 0; i < g_nhole; i++) {
        const uint32_t over[2] = { g_hole[i].hi - 0x10000u, 0x20000u }, commit = g_hole[i].lo;
        CHECK(!ff7_virtual_fits(over, 1) && shim(k_VirtualAlloc, commit, 0x1000u, 0x1000u, 4) == 0);   /* a commit there alone, too */
    }
}

int main(void)
{
    void *w = mmap(NULL, 0x80000000u, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON | MAP_NORESERVE, -1, 0);
    if (w == MAP_FAILED) return 2;
    g_mem_base = (ptrdiff_t)(uintptr_t)w;
    char name[] = "/tmp/guest-hold-XXXXXX";
    const int fd = mkstemp(name);
    if (fd < 0 || !freopen(name, "w", stderr) || !freopen(name, "r", stdin)) return 2;
    unlink(name);
    none_said();
    if (!freopen("/dev/null", "w", stderr)) return 2;   /* a line for every full arena */
    arena_cases();
    for (g_seed = 1; g_seed <= 400; g_seed++) { g_rnd = g_seed * 7919u; arena_seed((int)(g_seed % 4)); }
    CHECK(g_full > 100 && g_cut > 100 && g_loaded > 1000 && g_refused > 100 && g_over > 100);   /* the cases it is about came up */
    for (g_seed = 1; g_seed <= 400; g_seed++) { g_rnd = g_seed * 104729u; virtual_seed((int)(g_seed % 4)); }
    CHECK(g_fixed > 100);
    printf("guest hold tests ok (%d times full, %d blocks right at a held range, %d lists loaded, %d refused, %d fixed addresses on one)\n",
           g_full, g_cut, g_loaded, g_refused, g_fixed);
    return 0;
}
