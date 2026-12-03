/* The game executable's main: nx_startup, then the game on its own thread. (Compiled into the game NRO only, Task 15;
 * other NROs bring their own main and use nx_platform without it.) */
#include "nx_exit.h"
#include "nx_files.h"
#include "nx_frames.h"
#include "nx_guest_window.h"
#include "nx_heap.h"
#include "nx_launch.h"
#include "nx_log.h"
#include "nx_rumble.h"
#include "nx_startup.h"
#include "ff7_boot.h"
#include "ff7_savestate.h"
#include <errno.h>
#include <inttypes.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#include <switch.h>

#define GAME_STACK (64u * 1024 * 1024)
#define GAME_PRIO 0x2C
#define GAME_CORE 1
#define TEARDOWN_LIMIT_S 15   /* ff7_teardown plus a 1 s wait for each thread still running */

_Static_assert(FF7_BOOT_ERR_GAME_DIR == NX_BOOT_ERR_GAME_DIR && FF7_BOOT_ERR_MEMORY == NX_BOOT_ERR_MEMORY &&
               FF7_BOOT_ERR_EXE == NX_BOOT_ERR_EXE && FF7_BOOT_ERR_FFNX == NX_BOOT_ERR_FFNX,
               "nx_pure.h's boot codes are ff7_boot.h's");

static atomic_int g_game_done;
static int g_game_rc;

/* Before FFNx's file-scope statics (default priority, so later in .init_array: libounce's switch.ld sorts by
 * priority; 200 also comes after libounce's own malloc set-up at 101). Those statics map the guest window
 * (src/ffnx_port/ffnx_guest_static.cpp), which a refused launch (applet mode, no SystemResourceSize, a heap split
 * that failed) cannot do; failing there could only end the process with no word. A launch nx_startup would refuse is
 * refused here instead: nx_startup logs it all and shows its message (nx_fatal), and the exit gives the loader its
 * heap back (final review I1). A launch that is fine leaves this at once, and main runs nx_startup as before. */
__attribute__((constructor(200))) static void refuse_early(void)
{
    const char *refusal = nx_launch_refusal_now();
    if (!refusal) return;
    nx_startup();         /* the launch check or the heap-split check ends here, with the message */
    nx_fatal(refusal);    /* not reached: the same refusal, should nx_startup ever let it pass */
}

static atomic_int g_game_started;

/* ff7_teardown's begin hook: the pad goes neutral first (a held rumble would otherwise outlive the process), then the
 * teardown clock starts. */
static void teardown_begin(void)
{
    nx_rumble_neutral("teardown");
    nx_exit_teardown_begin();
}

static void game_thread(void *arg)
{
    (void)arg;
    /* the host stack depth a save state must match is measured from this frame, the same in every launch (M3 Task 6).
     * PROVISIONAL until Q-M3-4: that this frame sits at the same depth in game_thread's stack every launch (libnx
     * threads start at a fixed frame); the console's cross-launch depth lines confirm it. */
    ff7_savestate_set_stack_top(__builtin_frame_address(0));
    nx_logf("nx: game thread: ff7_boot_and_run(\"%s\")", NX_GAME_DIR);
    g_game_rc = ff7_boot_and_run(NX_GAME_DIR);
    atomic_store(&g_game_started, ff7_boot_game_started());
    nx_logf("nx: game thread: ff7_boot_and_run returned %d (%s)", g_game_rc,
            atomic_load(&g_game_started) ? "the game's own exit code" : "a host code: the boot failed before the game ran");
    nx_exit_teardown("the game returned");   /* the engine's threads end on this thread, before main joins it */
    atomic_store(&g_game_done, 1);
}

int main(int argc, char **argv)
{
    (void)argc, (void)argv;
    /* atexit order (LIFO, so exit runs them backwards): nx_startup registers nx_log_close, the heap restore, then the
     * guest window's release; the game's DirectSoundCreate then opens audren, which registers its close.
     * Exit: audio close -> the threads counted (nx_exit_before_release) -> guest window release -> heap restore ->
     * logs closed. */
    nx_startup();
    nx_launch_set_main_started();   /* a static_fatal from here on is a runtime one (M2-R39) */

    /* FFNx's guest static block mapped the window during static initialisation, before main; nx_startup registered
     * its release, so a fatal before the game starts (a missing file) frees it before the heap restore. */
    if (nx_guest_window_present()) {
        nx_logf("nx: the guest window exists before main (FFNx's guest static block, static initialisation)");
        nx_guest_window_log_blocks("before the game starts");
    }

    const char *missing = nx_first_missing(NX_GAME_DIR);
    if (missing) {
        char msg[256];
        snprintf(msg, sizeof msg, "Missing game file: %s/%s. Run the stage step again.", NX_GAME_DIR, missing);
        nx_fatal(msg);
    }
    nx_logf("nx: game files present in %s (ff7_en.exe, kernel, menu, sound, shaders, FFNx.toml)", NX_GAME_DIR);
    /* the game's save folder (C:\FF7\save): FFNx changes into it at the menu. The stage step makes it, but an FTP sync
     * sends files only, so an empty one may never reach the card. */
    {
        struct stat st;
        const char *save = NX_GAME_DIR "/save";
        if (stat(save, &st) != 0) {
            if (mkdir(save, 0777) == 0) nx_logf("nx: %s was missing: made", save);
            else nx_logf("nx: %s is missing and could not be made (errno %d): the game cannot save", save, errno);
        }
    }

    Thread th;
    Result rc = threadCreate(&th, game_thread, NULL, NULL, GAME_STACK, GAME_PRIO, GAME_CORE);
    if (R_FAILED(rc)) {
        char msg[96];
        snprintf(msg, sizeof msg, "Could not create the game thread (0x%x).", (unsigned)rc);
        nx_fatal(msg);
    }
    nx_exit_set_game_thread(th.handle);
    ff7_teardown_set_watch(teardown_begin, nx_exit_teardown_end);   /* every path into the teardown is watched */
    rc = threadStart(&th);
    if (R_FAILED(rc)) {
        char msg[96];
        snprintf(msg, sizeof msg, "Could not start the game thread (0x%x).", (unsigned)rc);
        nx_fatal(msg);
    }
    nx_logf("nx: game thread started (stack %u MB, priority 0x%x, core %d); main loop", GAME_STACK >> 20, GAME_PRIO, GAME_CORE);

    const u64 freq = armGetSystemTickFreq();
    u64 last_heap = armGetSystemTick(), last_sync = last_heap, last_reap_log = last_heap;
    unsigned pump_n = 0, reaped = 0;
    int logged_reap = 0;
    while (!atomic_load(&g_game_done)) {
        if (!appletMainLoop()) {
            /* The game thread still runs: no exit() (atexit handlers and static destructors under a live engine).
             * Everything durable is flushed, the marker removed, and the process ends (M2-R22). */
            nx_logf("nx: the system asked the program to exit while the game runs: ending the process");
            nx_rumble_neutral("system exit request");
            nx_log_sync_game();
            nx_log_close();
            svcExitProcess();
        }
        if (nx_exit_teardown_overdue(TEARDOWN_LIMIT_S)) {
            /* the game thread's teardown (bgfx::shutdown, a join) is stuck: nothing else will end the process */
            nx_logf("nx: the teardown on the game thread has not finished after %d s: ending the process", TEARDOWN_LIMIT_S);
            nx_log_sync_game();
            nx_log_close();
            svcExitProcess();
        }
        if (pump_n % 10 == 0) nx_rumble_tick();   /* every 100 ms: stops a rumble whose deadline passed while the game thread is parked */
        if (pump_n % 10 == 0) nx_frames_drain();   /* every 100 ms: the frame log's lines, queued by the game thread */
        if (++pump_n % 10 == 0) reaped += (unsigned)nx_exit_reap_detached();   /* every 100 ms, before the exit checks */
        int code;
        if (nx_exit_pending(&code)) {
            /* another thread called exit, _exit or abort (nx_exit.c logged it and parked it): exit here, so atexit
             * runs on this thread in its usual order (M2-R30) */
            nx_logf("nx: exit(%d) handed over by another thread: exiting on the main thread", code);
            nx_frames_drain();   /* the frame log's last queued lines (the quick menu's Quit comes this way), as the normal end does */
            nx_log_sync_game();
            const char *fatal = nx_fatal_handoff_message();   /* a static_fatal on the game thread: say so first */
            if (fatal) nx_fatal(fatal);
            exit(code);
        }
        const u64 now = armGetSystemTick();
        if (reaped && (!logged_reap || now - last_reap_log >= freq)) {   /* the first at once, then once a second */
            nx_logf("nx: reaped %u detached thread(s)", reaped);
            reaped = 0;
            last_reap_log = now;
            logged_reap = 1;
        }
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
    if (reaped) nx_logf("nx: reaped %u detached thread(s)", reaped);   /* the count the rate limit still held */
    threadWaitForExit(&th);
    nx_frames_drain();   /* the last window the game thread queued */
    threadClose(&th);
    if (!atomic_load(&g_game_started)) {
        /* ff7_boot_and_run failed before the game's entry ran (a wrong ff7_en.exe passes nx_first_missing, which only
         * sees that it exists): said here, on the main thread, with what failed and what to do (final review I2).
         * The game thread's teardown already ran; nx_fatal's exit takes the usual way out. */
        char msg[512];
        nx_boot_failure_message(g_game_rc, msg, sizeof msg);
        nx_logf("nx: the game did not start: boot error %d (%s)", g_game_rc, nx_boot_failure_name(g_game_rc));
        nx_fatal(msg);
    }
    nx_logf("nx: game exited with %d", g_game_rc);
    return g_game_rc;
}
