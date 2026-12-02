/* The game executable's main: nx_startup, then the game on its own thread. (Compiled into the game NRO only, Task 15;
 * other NROs bring their own main and use nx_platform without it.) */
#include "nx_heap.h"
#include "nx_launch.h"
#include "nx_log.h"
#include "nx_startup.h"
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

static void game_thread(void *arg)
{
    (void)arg;
    nx_logf("nx: game thread: ff7_boot_and_run(\"%s\")", NX_GAME_DIR);
    g_game_rc = ff7_boot_and_run(NX_GAME_DIR);
    nx_logf("nx: game thread: ff7_boot_and_run returned %d", g_game_rc);
    atomic_store(&g_game_done, 1);
}

int main(int argc, char **argv)
{
    (void)argc, (void)argv;
    nx_startup();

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
            /* The game thread still runs: no exit() (atexit handlers and static destructors under a live engine).
             * Everything durable is flushed, the marker removed, and the process ends (M2-R22). */
            nx_logf("nx: the system asked the program to exit while the game runs: ending the process");
            nx_log_sync_game();
            nx_log_close();
            svcExitProcess();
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
