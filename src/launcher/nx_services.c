/* nx_services.c - the launcher's system services (nx_services.h, ruling M4b-R4 as amended): borealis' switch_wrapper.c
 * userAppInit/userAppExit, opened in launcher mode only. The socket set-up is the wrapper's Application branch without
 * its Switch 2 UDP receive-buffer probe (that is for Moonlight's video stream). Only what opened is closed. The exit
 * lock is released last of all, by userAppExit (below), as switch_wrapper.c does. */
#include "nx_services.h"
#include "nx_heap_priv.h"
#include "nx_log.h"
#include "nx_pure.h"

#include <stdatomic.h>

#include <switch.h>

/* 1 once appletLockExit succeeded (launcher mode only); userAppExit releases the lock then */
static atomic_int g_exit_locked;
/* FF7NX_L_EXITLOCK=0 (env.txt, M4b fix round 4's A/B): no exit lock at all */
static int g_exit_lock_wanted = 1;

void nx_launcher_services_set_exit_lock(int on) { g_exit_lock_wanted = on; }

static Result open_exit_lock(void)
{
    if (!g_exit_lock_wanted) return 0;   /* not taken: g_exit_locked stays 0, so nothing is released either */
    const Result rc = appletLockExit();
    if (R_SUCCEEDED(rc)) atomic_store(&g_exit_locked, 1);
    return rc;
}
/* not released here: userAppExit does it, after the clean exit's logging (ruling M4b-R4/R5 as amended) */
static void close_exit_lock(void) {}
static Result open_sockets(void)
{
    SocketInitConfig cfg = *socketGetDefaultInitConfig();
    cfg.num_bsd_sessions = 12;   /* the default is 3 */
    cfg.sb_efficiency = 8;       /* the default is 4 */
    return socketInitialize(&cfg);
}
static Result open_romfs(void) { return romfsInit(); }
static void close_romfs(void) { romfsExit(); }
static Result open_pl(void) { return plInitialize(PlServiceType_User); }
static Result open_nifm(void) { return nifmInitialize(NifmServiceType_User); }

typedef struct {
    const char *name;
    Result (*open)(void);
    void (*close)(void);
} service;

/* userAppInit's order; closed in reverse (the exit lock is released later still, by userAppExit) */
static const service k_services[] = {
    { "appletLockExit", open_exit_lock, close_exit_lock },
    { "socket", open_sockets, socketExit },
    { "romfs", open_romfs, close_romfs },
    { "hidsys", hidsysInitialize, hidsysExit },
    { "inss", inssInitialize, inssExit },
    { "pl", open_pl, plExit },
    { "setsys", setsysInitialize, setsysExit },
    { "set", setInitialize, setExit },
    { "psm", psmInitialize, psmExit },
    { "nifm", open_nifm, nifmExit },
    { "lbl", lblInitialize, lblExit },
};
#define N_SERVICES (sizeof k_services / sizeof k_services[0])

static int g_opened[N_SERVICES];

void nx_launcher_services_init(void)
{
    int failed = 0;
    for (unsigned i = 0; i < N_SERVICES; i++) {
        const Result rc = k_services[i].open();
        g_opened[i] = R_SUCCEEDED(rc);
        if (!g_opened[i]) {
            failed++;
            nx_logf("nx: launcher services: %s failed (rc 0x%x)", k_services[i].name, (unsigned)rc);
        }
    }
    nx_logf("nx: launcher services: opened (%d failed)", failed);
}

void nx_launcher_services_exit(void)
{
    for (unsigned i = N_SERVICES; i-- > 0;) {
        if (!g_opened[i]) continue;
        k_services[i].close();
        g_opened[i] = 0;
    }
    nx_logf("nx: launcher services: closed (the exit lock is released at the process exit)");
}

typedef struct {
    unsigned blocks;    /* blocks of any lease kind */
    unsigned waiting;   /* ... of them lent or IPC-mapped */
    u64 bytes_waiting;
} lease_scan;

/* One pass over [from, to): svcQueryMemory block by block (at most 4096). log_blocks: each block of a lease kind is
 * logged (the first 16). */
static lease_scan scan_leases(u64 from, u64 to, int log_blocks)
{
    lease_scan s = {0, 0, 0};
    unsigned logged = 0;
    u64 at = from;
    for (unsigned n = 0; at < to && n < 4096; n++) {
        MemoryInfo mi;
        u32 pi;
        if (R_FAILED(svcQueryMemory(&mi, &pi, at))) break;
        const unsigned k = nx_lease_kinds(mi.type & 0xff, mi.attr, mi.perm);
        if (k) {
            s.blocks++;
            if (nx_lease_must_wait(k)) s.waiting++, s.bytes_waiting += mi.size;
            if (log_blocks && logged < 16) {
                char name[48];
                nx_logf("nx: launcher exit: heap block 0x%llx +0x%llx (%llu KB): %s (type 0x%x attr 0x%x perm 0x%x, "
                        "ipc refs %u, device refs %u)", (unsigned long long)mi.addr, (unsigned long long)mi.size,
                        (unsigned long long)(mi.size >> 10), nx_lease_name(k, name, sizeof name), (unsigned)mi.type,
                        (unsigned)mi.attr, (unsigned)mi.perm, (unsigned)mi.ipc_refcount, (unsigned)mi.device_refcount);
                logged++;
            }
        }
        const u64 next = mi.addr + mi.size;
        if (next <= at) break;
        at = next;
    }
    return s;
}

unsigned nx_launcher_heap_leases(unsigned wait_ms)
{
    if (!g_nx_ih.override || !g_nx_ih.override_size) {
        nx_logf("nx: launcher exit: heap leases not checked (no heap override from the loader)");
        return 0;
    }
    const u64 from = g_nx_ih.override_addr;
    u64 to = from + g_nx_ih.override_size;
    if (g_nx_ih.shrunk && g_nx_ih.base + g_nx_ih.host < to) to = g_nx_ih.base + g_nx_ih.host;   /* the rest is given back */
    const u64 t0 = armGetSystemTick();
    const lease_scan first = scan_leases(from, to, 1);
    lease_scan s = first;
    u64 ms = 0;
    unsigned passes = 1;
    while (s.waiting && ms < wait_ms) {
        svcSleepThread(10 * 1000000ull);
        s = scan_leases(from, to, 0);
        passes++;
        ms = (armGetSystemTick() - t0) * 1000 / armGetSystemTickFreq();
    }
    if (!first.blocks)
        nx_logf("nx: launcher exit: heap leases: none in the arena [0x%llx, 0x%llx)", (unsigned long long)from,
                (unsigned long long)to);
    else if (!s.waiting)
        nx_logf("nx: launcher exit: heap leases: %u block(s) of a lease kind, %u lent or IPC-mapped (%llu KB)%s%llu ms, "
                "%u pass(es)", first.blocks, first.waiting, (unsigned long long)(first.bytes_waiting >> 10),
                first.waiting ? ", all given back after " : ", nothing to wait for; ", (unsigned long long)ms, passes);
    else {
        nx_logf("nx: launcher exit: heap leases: STILL LENT after %llu ms (%u pass(es)): %u block(s), %llu KB; the next "
                "load reuses these addresses", (unsigned long long)ms, passes, s.waiting,
                (unsigned long long)(s.bytes_waiting >> 10));
        scan_leases(from, to, 1);
    }
    return s.waiting;
}

/* libnx's weak hook (__libnx_exit -> __appExit): after the atexit handlers, so after nx_exit.c's thread count,
 * nx_log_close and the clean-exit marker's removal; before libnx closes its own services. Releases the exit lock the
 * launcher took: a pending exit request (HOME -> Close) then proceeds with the process already shut down cleanly. Game
 * mode never takes the lock, so there it does nothing. Never reached on the svcExitProcess paths, which end the
 * process themselves. */
void userAppExit(void)
{
    if (atomic_exchange(&g_exit_locked, 0)) appletUnlockExit();
}
