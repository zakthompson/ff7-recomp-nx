/* The game executable's main: nx_startup, then the game on its own thread. (Compiled into the game NRO only, Task 15;
 * other NROs bring their own main and use nx_platform without it.) */
#include "nx_exit.h"
#include "nx_files.h"
#include "nx_guest_window.h"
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
    /* atexit order (LIFO, so exit runs them backwards): nx_startup registers nx_log_close, then the heap restore;
     * the guest window's release comes next (below, or ff7_boot_and_run's ff7_platform_guest_window_ready when the
     * window is made there); the game's DirectSoundCreate then opens audren, which registers its close.
     * Exit: audio close -> guest window release -> heap restore -> logs closed. */
    nx_startup();

    /* FFNx's guest static block mapped the window during static initialisation, before main: its release is
     * registered now, so a fatal before the game starts (a missing file) still frees it before the heap restore. */
    if (nx_guest_window_present()) {
        nx_logf("nx: the guest window exists before main (FFNx's guest static block, static initialisation)");
        nx_guest_window_log_blocks("before the game starts");
        nx_guest_window_install_release();
    }

    const char *missing = nx_first_missing(NX_GAME_DIR);
    if (missing) {
        char msg[256];
        snprintf(msg, sizeof msg, "Missing game file: %s/%s. Run the stage step again.", NX_GAME_DIR, missing);
        nx_fatal(msg);
    }
    nx_logf("nx: game files present in %s (ff7_en.exe, kernel, menu, sound, shaders, FFNx.toml)", NX_GAME_DIR);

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
        int code;
        if (nx_exit_pending(&code)) {
            /* another thread called exit, _exit or abort (nx_exit.c logged it and parked it): exit here, so atexit
             * runs on this thread in its usual order (M2-R30) */
            nx_logf("nx: exit(%d) handed over by another thread: exiting on the main thread", code);
            nx_log_sync_game();
            exit(code);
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
