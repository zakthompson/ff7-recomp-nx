/* The nx entry point: logging, launch check, env.txt, crash readback, then the game on its own thread. */
#include "nx_erpt.h"
#include "nx_heap.h"
#include "nx_launch.h"
#include "nx_log.h"
#include "ff7_boot.h"
#include <inttypes.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#include <switch.h>

#define GAME_STACK (64u * 1024 * 1024)
#define GAME_PRIO 0x2C
#define GAME_CORE 1

static atomic_int g_game_done;
static int g_game_rc;

/* Faults never reach this on Switch 2; it exists to log if one ever does (pc, lr, far, esr), and does nothing else. */
void __libnx_exception_handler(ThreadExceptionDump *ctx)
{
    nx_logf("nx: EXCEPTION desc 0x%x pc 0x%" PRIx64 " lr 0x%" PRIx64 " far 0x%" PRIx64 " esr 0x%x", ctx->error_desc,
            (uint64_t)ctx->pc.x, (uint64_t)ctx->lr.x, (uint64_t)ctx->far.x, ctx->esr);
}

static void game_thread(void *arg)
{
    (void)arg;
    nx_logf("nx: game thread: ff7_boot_and_run(\"%s\")", NX_GAME_DIR);
    g_game_rc = ff7_boot_and_run(NX_GAME_DIR);
    nx_logf("nx: game thread: ff7_boot_and_run returned %d", g_game_rc);
    atomic_store(&g_game_done, 1);
}

static void report_previous_crash(void)
{
    char what[256];
    const int r = nx_erpt_last_crash(what, sizeof what);
    if (r == 1) {
        nx_logf("nx: the previous run was ended by the system: %s", what);
        FILE *f = fopen(NX_LOG_DIR "/crash.txt", "w");
        if (f) {
            fprintf(f, "%s\n", what);
            fflush(f);
            fsync(fileno(f));
            fclose(f);
        }
    } else if (r == 0) {
        nx_logf("nx: the previous run did not exit cleanly, but the error reports hold no program fault");
    } else {
        nx_logf("nx: the previous run did not exit cleanly; the error-report service (erpt:r) could not be asked");
    }
}

int main(int argc, char **argv)
{
    (void)argc, (void)argv;
    nx_heap_install_restore();   /* first, so it runs last: after the logs are closed */
    const int stale = nx_log_init();
    nx_heap_log_boot();

    const char *problem = nx_launch_check();
    if (problem) nx_fatal(problem);
    if ((problem = nx_heap_problem()) != NULL) nx_fatal(problem);

    const int n = nx_env_load(NX_ENV_PATH);
    nx_logf("nx: env.txt (%s): %d variable(s) set%s", NX_ENV_PATH, n, n < 0 ? " (no file)" : "");

    if (stale) report_previous_crash();

    Thread th;
    Result rc = threadCreate(&th, game_thread, NULL, NULL, GAME_STACK, GAME_PRIO, GAME_CORE);
    if (R_FAILED(rc)) {
        char msg[96];
        snprintf(msg, sizeof msg, "Could not create the game thread (0x%x).", (unsigned)rc);
        nx_fatal(msg);
    }
    rc = threadStart(&th);
    if (R_FAILED(rc)) {
        char msg[96];
        snprintf(msg, sizeof msg, "Could not start the game thread (0x%x).", (unsigned)rc);
        nx_fatal(msg);
    }
    nx_logf("nx: game thread started (stack %u MB, priority 0x%x, core %d); main loop", GAME_STACK >> 20, GAME_PRIO, GAME_CORE);

    const u64 freq = armGetSystemTickFreq();
    u64 last_heap = armGetSystemTick(), last_sync = last_heap;
    while (!atomic_load(&g_game_done)) {
        if (!appletMainLoop()) {
            nx_logf("nx: the system asked the program to exit");
            exit(0);
        }
        const u64 now = armGetSystemTick();
        if (now - last_sync >= freq) {
            nx_log_sync_game();
            last_sync = now;
        }
        if (now - last_heap >= 10 * freq) {
            nx_heap_log_usage();
            last_heap = now;
        }
        svcSleepThread(10 * 1000 * 1000);
    }
    threadWaitForExit(&th);
    threadClose(&th);
    nx_logf("nx: game exited with %d", g_game_rc);
    return g_game_rc;
}
