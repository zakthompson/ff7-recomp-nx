/* nx_services.c - the launcher's system services (nx_services.h, ruling M4b-R4 as amended): borealis' switch_wrapper.c
 * userAppInit/userAppExit, opened in launcher mode only. The socket set-up is the wrapper's Application branch without
 * its Switch 2 UDP receive-buffer probe (that is for Moonlight's video stream). Only what opened is closed. The exit
 * lock is released last of all, from userAppExit (nx_launcher_libnx_exit below), as switch_wrapper.c does. */
#include "nx_services.h"
#include "nx_log.h"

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

/* From libnx's userAppExit (src/nx/nx_boot_stage.c, __libnx_exit -> __appExit): after the atexit handlers, so after
 * nx_exit.c's thread count, nx_log_close and the clean-exit marker's removal; before libnx closes its own services.
 * Releases the exit lock the launcher took: a pending exit request (HOME -> Close) then proceeds with the process
 * already shut down cleanly. Game mode never takes the lock, so there it does nothing. Never reached on the
 * svcExitProcess paths, which end the process themselves. */
void nx_launcher_libnx_exit(void)
{
    if (atomic_exchange(&g_exit_locked, 0)) appletUnlockExit();
}
