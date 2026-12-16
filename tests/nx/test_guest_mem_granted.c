/* guest_mem.c over a platform layer that grants less than it is asked for, with no guard and a host hole: the shape of
 * the heap-backed window (guest_mem_horizon.c on a title with no system resource memory, the Switch 1).
 *   - guest_mem_window_size() is the granted size; guest_mem_init's idempotence compares the requested size
 *   - the missing guard is logged
 *   - guest_mem_holes lists the backend's holes; a commit over one returns -1, logs, and commits nothing
 *   - a commit past the granted size returns -1
 * Built by tools/test_guest_mem.sh with guest_mem.c and the fake platform layer below (not guest_mem_posix.c). */
#include "guest_mem.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); return 1; } } while (0)
#define GRANT   0x6C000000ull   /* what the heap backend grants of the 2 GB asked for */
#define HOLE_LO 0x02000000u     /* a host block inside the window (the main thread's stack) */
#define HOLE_HI 0x02100000u

/* ---- the fake platform layer ---------------------------------------------------------------------------------- */
static int g_reserves, g_guard_asked, g_commits;
static uint64_t g_asked;

uint64_t guest_mem_os_page_size(void) { return (uint64_t)sysconf(_SC_PAGESIZE); }

void *guest_mem_os_reserve(uint64_t size, uint64_t want_base, uint64_t *granted, int *guard_ok)
{
    (void)want_base;
    g_reserves++, g_asked = size, g_guard_asked = *guard_ok;
    void *p = mmap(NULL, (size_t)GRANT, PROT_NONE, MAP_PRIVATE | MAP_ANON | MAP_NORESERVE, -1, 0);
    if (p == MAP_FAILED) return NULL;
    *granted = size < GRANT ? size : GRANT;
    *guard_ok = 0;
    return p;
}

size_t guest_mem_os_holes(gm_hole *out, size_t max)
{
    if (!max) return 0;
    out[0].lo = HOLE_LO, out[0].hi = HOLE_HI;
    return 1;
}

int guest_mem_os_commit(void *host, uint64_t size)
{
    g_commits++;
    return mprotect(host, (size_t)size, PROT_READ | PROT_WRITE);
}

void guest_mem_os_release(void *host, uint64_t size) { munmap(host, (size_t)size); }

const char *guest_mem_os_backend(void) { return "test"; }

/* ---- stderr capture ---------------------------------------------------------------------------------------------- */
static char g_log[4096];
static int g_saved_fd = -1;
static FILE *g_tmp;

static void capture(void)
{
    fflush(stderr);
    g_tmp = tmpfile();
    g_saved_fd = dup(2);
    dup2(fileno(g_tmp), 2);
}

static const char *captured(void)
{
    fflush(stderr);
    dup2(g_saved_fd, 2);
    close(g_saved_fd);
    rewind(g_tmp);
    size_t n = fread(g_log, 1, sizeof g_log - 1, g_tmp);
    g_log[n] = 0;
    fclose(g_tmp);
    fputs(g_log, stderr);   /* shown as well */
    return g_log;
}

int main(void)
{
    CHECK(guest_mem_window_size() == 0);
    capture();
    int rc = guest_mem_init(GUEST_WINDOW_SIZE, 0);
    const char *log = captured();
    CHECK(rc == 0);
    CHECK(g_reserves == 1 && g_asked == GUEST_WINDOW_SIZE && g_guard_asked == 1);   /* asked: 2 GB and its guard */
    CHECK(guest_mem_window_size() == GRANT);                                         /* granted: less, no guard */
    CHECK(strstr(log, "no guard") != NULL);
    /* idempotence compares the requested size: the same request is a no-op, the granted size is another request */
    CHECK(guest_mem_init(GUEST_WINDOW_SIZE, 0) == 0 && g_reserves == 1);
    CHECK(guest_mem_init(GRANT, 0) == -1 && g_reserves == 1);
    CHECK(guest_mem_window_size() == GRANT);
    CHECK(guest_mem_in_window((char *)g_mem_base + GRANT - 1));
    CHECK(!guest_mem_in_window((char *)g_mem_base + GRANT));

    gm_hole h[4];
    memset(h, 0, sizeof h);
    CHECK(guest_mem_holes(h, 4) == 1);
    CHECK(h[0].lo == HOLE_LO && h[0].hi == HOLE_HI);
    CHECK(guest_mem_holes(NULL, 0) == 1);   /* the count, whatever fits */

    /* a commit over the hole: refused, logged, nothing committed (a host page may be 16 KB: the edges are 64 KB off) */
    g_commits = 0;
    capture();
    rc = guest_mem_commit(HOLE_LO - 0x10000u, HOLE_LO + 0x10000u);
    log = captured();
    CHECK(rc == -1);
    CHECK(strstr(log, "overlaps the host hole [0x02000000,0x02100000)") != NULL);
    CHECK(guest_mem_commit(HOLE_LO + 0x10000u, HOLE_LO + 0x20000u) == -1);   /* inside it */
    CHECK(guest_mem_commit(HOLE_HI - 1u, HOLE_HI + 1u) == -1);               /* across its end */
    CHECK(guest_mem_commit(0x01000000u, 0x30000000u) == -1);                 /* around it */
    CHECK(g_commits == 0);
    CHECK(!guest_mem_committed(HOLE_LO - 0x10000u, HOLE_LO));
    /* right up to it, and from its end: fine */
    CHECK(guest_mem_commit(HOLE_LO - 0x10000u, HOLE_LO) == 0);
    CHECK(guest_mem_commit(HOLE_HI, HOLE_HI + 0x10000u) == 0);
    CHECK(g_commits == 2);
    *(volatile uint32_t *)G2H(HOLE_LO - 4u) = 0x12345678u;
    *(volatile uint32_t *)G2H(HOLE_HI) = 0x9ABCDEF0u;
    CHECK(*(volatile uint32_t *)G2H(HOLE_LO - 4u) == 0x12345678u);
    CHECK(guest_mem_committed(HOLE_HI, HOLE_HI + 0x10000u) == 1);

    /* the granted window's end bounds commits */
    CHECK(guest_mem_commit((uint32_t)GRANT - 0x10000u, (uint32_t)GRANT) == 0);
    CHECK(guest_mem_commit((uint32_t)GRANT - 0x10000u, (uint32_t)GRANT + 0x10000u) == -1);
    CHECK(guest_mem_committed((uint32_t)GRANT - 0x10000u, (uint32_t)GRANT + 0x10000u) == 0);
    printf("guest_mem granted-window tests ok\n");
    return 0;
}
