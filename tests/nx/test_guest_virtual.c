/* Guest-window behaviours that need no console, base-offset memory only (host build, no flat run):
 *   - guest_mem_init is idempotent for the same size and refuses another size
 *   - guest_alloc_init refuses an arena that reaches past the window
 *   - VirtualAlloc(MEM_RESERVE) reserves without committing; MEM_COMMIT commits exactly its pages
 * Built by tools/test_guest_mem.sh with guest_mem.c, guest_mem_posix.c, guest_alloc.c, ff7_virtual.c. */
#include "guest_mem.h"
#include "guest_alloc.h"
#include "win32hle.h"
#include "ff7_hle.h"
#include <stdio.h>
#include <string.h>

#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); return 1; } } while (0)
#define GM_BASE 0x10000000000ull
#define STACK_LO 0x00400000u
#define MB 0x100000u

uint32_t g_eax, g_ecx, g_edx, g_ebx, g_esp, g_esi, g_edi, g_ebp;   /* the shims' register file */

/* Call shim `name` (stdcall, argc args) on a guest stack at STACK_LO+0x1000. Returns eax. */
static uint32_t call(const char *name, int argc, uint32_t a0, uint32_t a1, uint32_t a2)
{
    for (const win32hle_shim *s = ff7_virtual; s->name; s++) {
        if (strcmp(s->name, name)) continue;
        uint32_t sp = STACK_LO + 0x1000, a[3] = { a0, a1, a2 };
        MEM32(sp) = 0;
        for (int i = 0; i < argc; i++) MEM32(sp + 4 + 4 * i) = a[i];
        g_esp = sp;
        s->fn();
        return g_eax;
    }
    fprintf(stderr, "no shim %s\n", name);
    return 0xdeadbeef;
}

static int init_idempotent(void)
{
    CHECK(guest_mem_init(GUEST_WINDOW_SIZE, GM_BASE) == 0);
    ptrdiff_t base = g_mem_base;
    CHECK(base == (ptrdiff_t)GM_BASE);
    CHECK(guest_mem_init(GUEST_WINDOW_SIZE, GM_BASE) == 0);       /* same size: no-op */
    CHECK(guest_mem_init(GUEST_WINDOW_SIZE, 0) == 0);             /* same size, another want_base: still a no-op */
    CHECK(g_mem_base == base);
    CHECK(guest_mem_init(GUEST_WINDOW_SIZE / 2, GM_BASE) == -1);  /* another size: refused, and logged */
    CHECK(g_mem_base == base);
    return 0;
}

static int alloc_init_hi_bound(void)
{
    CHECK(guest_alloc_init(0x33000000u, (uint32_t)(GUEST_WINDOW_SIZE + 1)) == -1);
    CHECK(guest_alloc_init(0x33000000u, 0xFFFFFFFFu) == -1);
    return 0;
}

#define VM_MEM_COMMIT 0x1000u
#define VM_MEM_RESERVE 0x2000u
#define VM_MEM_RELEASE 0x8000u

static int virtual_tests(void)
{
    CHECK(guest_mem_commit(STACK_LO, STACK_LO + MB) == 0);
    CHECK(ff7_virtual_init(FF7_VM_LO, FF7_VM_HI) == 0);
    const uint32_t sz = 64 * MB;
    uint32_t b = call("VirtualAlloc", 4, 0, sz, VM_MEM_RESERVE);
    CHECK(b >= FF7_VM_LO && b + sz <= FF7_VM_HI && (b & 0xFFFF) == 0);
    /* virtual_reserve_does_not_commit */
    CHECK(!guest_mem_committed(b, b + 0x1000));
    CHECK(!guest_mem_committed(b + sz - 0x1000, b + sz));
    for (uint32_t p = b; p < b + sz; p += 0x10000) CHECK(!guest_mem_committed(p, p + 1));
    /* virtual_commit_commits_pages */
    uint32_t c = b + 4 * MB;
    CHECK(call("VirtualAlloc", 4, c, MB, VM_MEM_COMMIT) == c);
    CHECK(guest_mem_committed(c, c + MB));
    CHECK(!guest_mem_committed(c - 0x1000, c));
    CHECK(!guest_mem_committed(c + MB, c + MB + 0x1000));
    CHECK(!guest_mem_committed(b, b + 0x1000));
    memset(G2H(c), 0x5A, MB);
    /* a commit that is not page aligned takes the pages it touches, and only those (the host page
     * may be larger than 4 KB: macOS arm64 commits 16 KB, so the neighbours checked are 64 KB away) */
    const uint32_t e = c + MB + 0x30000;
    CHECK(call("VirtualAlloc", 4, e + 5, 10, VM_MEM_COMMIT) == e);
    CHECK(guest_mem_committed(e, e + 0x1000));
    CHECK(!guest_mem_committed(e - 0x10000, e - 0x10000 + 1) && !guest_mem_committed(e + 0x10000, e + 0x10000 + 1));
    /* outside the reservation, or leaving it: refused, nothing committed */
    CHECK(call("VirtualAlloc", 4, b + sz + 0x20000, 0x1000, VM_MEM_COMMIT) == 0);
    CHECK(call("VirtualAlloc", 4, b + sz - 0x1000, 0x2000, VM_MEM_COMMIT) == 0);
    CHECK(!guest_mem_committed(b + sz - 0x1000, b + sz));
    /* VirtualQuery: MBI at STACK_LO+0x2000 */
    uint32_t mbi = STACK_LO + 0x2000;
    CHECK(call("VirtualQuery", 3, c, mbi, 28) == 28);
    CHECK(MEM32(mbi + 0x10) == VM_MEM_COMMIT && MEM32(mbi + 0xC) == MB);
    CHECK(call("VirtualQuery", 3, b, mbi, 28) == 28);
    CHECK(MEM32(mbi + 0x10) == VM_MEM_RESERVE && MEM32(mbi + 0xC) == 4 * MB);
    /* release zeroes what was committed, and does not touch the rest */
    CHECK(call("VirtualFree", 3, b, 0, VM_MEM_RELEASE) == 1);
    CHECK(MEM8(c) == 0 && MEM8(c + MB - 1) == 0);
    /* commit with addr 0 still reserves and commits */
    uint32_t d = call("VirtualAlloc", 4, 0, 2 * MB, VM_MEM_COMMIT);
    CHECK(d && guest_mem_committed(d, d + 2 * MB));
    /* MEM_RESERVE|MEM_COMMIT (0x3000) reserves and commits all of it */
    uint32_t f = call("VirtualAlloc", 4, 0, 2 * MB, VM_MEM_RESERVE | VM_MEM_COMMIT);
    CHECK(f && guest_mem_committed(f, f + 2 * MB));
    /* set_regions: a page committed and dirtied after a state was taken is zero after the load */
    uint32_t pairs[2] = { f, 2 * MB };
    memset(G2H(f + MB), 0xA5, 0x1000);
    ff7_virtual_set_regions(pairs, 1);
    CHECK(MEM8(f + MB) == 0 && MEM8(f + MB + 0xFFF) == 0);
    return 0;
}

int main(void)
{
    int rc = 0;
#ifdef RECOMP_FLAT_MEMORY
    puts("guest_virtual tests: base-offset memory only, skipped");
    return 0;
#endif
    rc |= init_idempotent();
    if (!rc) rc |= alloc_init_hi_bound();
    if (!rc) rc |= virtual_tests();
    if (!rc) puts("guest_virtual tests ok");
    return rc;
}
