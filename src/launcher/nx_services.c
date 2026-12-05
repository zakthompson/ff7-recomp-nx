/* nx_services.c - the launcher's system services (nx_services.h, ruling M4b-R4): borealis' switch_wrapper.c
 * userAppInit/userAppExit, opened in launcher mode only. The socket set-up is the wrapper's Application branch without
 * its Switch 2 UDP receive-buffer probe (that is for Moonlight's video stream). Only what opened is closed. */
#include "nx_services.h"
#include "nx_log.h"

#include <switch.h>

static Result open_exit_lock(void) { return appletLockExit(); }
static void close_exit_lock(void) { appletUnlockExit(); }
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

/* userAppInit's order; closed in reverse, so the exit lock is released last */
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
    nx_logf("nx: launcher services: closed");
}
