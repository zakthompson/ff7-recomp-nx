/* The game executable's main: nx_startup, then the launcher or the game (M4a: one NRO, two modes, decided from the
 * arguments; Play and Quit to launcher restart the NRO through the loader's next load, nx_exit.c). The game runs on its
 * own thread. (Compiled into the game NRO only, Task 15; other NROs bring their own main and use nx_platform without
 * it.) */
#include "nx_boot_stage.h"
#include "nx_display.h"
#include "nx_exit.h"
#include "nx_files.h"
#include "nx_frames.h"
#include "nx_freeze.h"
#include "nx_guest_window.h"
#include "nx_heap.h"
#include "nx_launch.h"
#include "nx_launcher.h"
#include "nx_log.h"
#include "nx_perf_sys.h"
#include "nx_refresh.h"
#include "nx_rumble.h"
#include "nx_startup.h"
#include "ff7_boot.h"
#include "ff7_savestate.h"
#include <errno.h>
#include <inttypes.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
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

/* src/ffnx_port/ffnx_guest_static.cpp: what guest_mem_init printed while the guest static block made the window
 * (nothing reads stderr before main). A weak reference: the bring-up NRO has no FFNx. */
extern const char *ffnx_guest_static_init_note(void) __attribute__((weak));
extern const char *ffnx_guest_static_commit_note(void) __attribute__((weak));   /* and guest_mem_commit */

/* Before FFNx's file-scope statics (default priority, so later in .init_array: libounce's switch.ld sorts by
 * priority; 200 also comes after libounce's own malloc set-up at 101). Those statics map the guest window
 * (src/ffnx_port/ffnx_guest_static.cpp), which a refused launch (applet mode, a heap split that failed) cannot do;
 * failing there could only end the process with no word. A launch nx_startup would refuse is refused here instead:
 * nx_startup logs it all and shows its message (nx_fatal), and the exit gives the loader its heap back (final review
 * I1). A launch that is fine leaves this at once, and main runs nx_startup as before. */
__attribute__((constructor(200))) static void refuse_early(void)
{
    const char *refusal = nx_launch_refusal_now();
    if (!refusal) return;
    nx_startup();         /* the launch check or the heap-split check ends here, with the message */
    nx_fatal(refusal);    /* not reached: the same refusal, should nx_startup ever let it pass */
}

static atomic_int g_game_started;

/* config/test_crash_once.txt (S1c, Q-S1c-1: the Quick Launch failsafe's check): the game mode reads it, removes it, and
 * only then arms the crash (nx_frames.h), so it fires once. A file that cannot be removed arms nothing (it would fire
 * on every start). Its text is the delay in seconds after the first drawn frame (nx_test_crash_seconds). */
static void test_crash_check(void)
{
    FILE *f = fopen(NX_TEST_CRASH_PATH, "rb");
    if (!f) return;
    char text[32];
    const size_t n = fread(text, 1, sizeof text, f);
    fclose(f);
    if (remove(NX_TEST_CRASH_PATH) != 0) {
        nx_logf("nx: test crash: %s could not be removed (errno %d): not armed", NX_TEST_CRASH_PATH, errno);
        return;
    }
    const unsigned s = nx_test_crash_seconds(text, n);
    nx_frames_test_crash_arm(s);
    nx_logf("nx: test crash: armed, %u s after the first drawn frame (test_crash_once.txt removed)", s);
}
static atomic_int g_teardown_begun;   /* S1c: the pump's service reads stop once the game's teardown has begun */

/* ff7_teardown's begin hook: the pad goes neutral first (a held rumble would otherwise outlive the process), then the
 * teardown clock starts. */
static void teardown_begin(void)
{
    nx_log_play(0);   /* every line synced at once from here on */
    atomic_store(&g_teardown_begun, 1);
    nx_freeze_stop("teardown");   /* the freeze watcher's thread ends before anything it looks at goes */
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

/* The arguments as the loader gave them (hbmenu: argv[0] alone; a next load: argv[0] and --play or --launcher). */
static void log_argv(int argc, char **argv)
{
    char line[768];
    int at = snprintf(line, sizeof line, "nx: argv:");
    for (int i = 0; i < argc && argv && at >= 0 && (size_t)at < sizeof line; i++)
        at += snprintf(line + at, sizeof line - at, " [%d] %s", i, argv[i] ? argv[i] : "(null)");
    if (argc <= 0) snprintf(line, sizeof line, "nx: argv: none (argc %d)", argc);
    nx_logf("%s", line);
}

/* logs/nextload.txt (nx_exit.c wrote it as it set the next load): read, deleted and the relaunch's time logged, in
 * either mode, so a later start never logs a stale relaunch. Console-checked by Q-M4a-1 (2026-12-03).
 * A file whose target is not what this start was asked to be (M4b fix round 4) is a relaunch that died before its main
 * (Q-M4b-3: launcher -> Play, before the --play load's first log line): the error reports since the next load was set
 * are read back (crash.txt), with the last boot stage the failed load reached (nx_boot_stage.c). */
/* #118: set once in main, before nx_launcher_run; constant-initialised */
static int g_cold_start = 0;
int nx_launcher_cold_start(void) { return g_cold_start; }

static void consume_nextload(int argc, char **argv)
{
    FILE *f = fopen(NX_NEXTLOAD_PATH, "r");
    if (!f) return;
    char text[192];   /* a launcher's line carries la=, focus_ms=, msgs= (round 7) and fm= (round 8) too */
    const size_t got = fread(text, 1, sizeof text - 1, f);
    text[got] = 0;
    fclose(f);
    if (remove(NX_NEXTLOAD_PATH) != 0)
        nx_logf("nx: %s could not be deleted (errno %d): the next start may log this relaunch again", NX_NEXTLOAD_PATH, errno);
    nx_next target = NX_NEXT_NONE;
    uint64_t ms = 0;
    int64_t set_at = 0;
    const nx_next started_as = nx_start_target(argc, argv);
    const u64 now = armGetSystemTick();
    switch (nx_relaunch_check(text, started_as, now, armGetSystemTickFreq(), (int64_t)time(NULL), &target, &ms, &set_at)) {
    case NX_RELAUNCH_BAD:
        text[strcspn(text, "\r\n")] = 0;
        nx_logf("nx: %s not understood (\"%.48s\"): deleted, no relaunch time", NX_NEXTLOAD_PATH, text);
        break;
    case NX_RELAUNCH_STALE:
        nx_logf("nx: %s is from before the console's last boot (now tick %" PRIu64 "): deleted, no relaunch time",
                NX_NEXTLOAD_PATH, (uint64_t)now);
        break;
    case NX_RELAUNCH_OK:
        nx_logf("nx: relaunched in %" PRIu64 " ms (next load: %s)", ms, nx_next_name(target));
        break;
    case NX_RELAUNCH_FAILED: {
        /* the launcher's focus numbers before the load that died (M4b Task 2 round 7), when its line has them */
        nx_nextload_note note;
        char seen[128] = "";
        if (nx_nextload_parse_note(text, &note) == 1) {
            snprintf(seen, sizeof seen, "; the launcher before it: la=%u focus_ms=%" PRIu64 " msgs=%u", note.la,
                     note.focus_ms, note.msgs);
            if (note.fm[0]) {   /* round 8: the launcher's FF7NX_L_FOCUSMODE arm */
                const size_t at = strlen(seen);
                snprintf(seen + at, sizeof seen - at, " fm=%s", note.fm);
            }
        }
        char what[256];
        snprintf(what, sizeof what, "FAILED RELAUNCH: the next load (%s) set %" PRIu64 " ms ago never reached its main; "
                 "this start is %s%s", nx_next_name(target), ms, started_as == NX_NEXT_NONE ? "from hbmenu (no argument)" :
                 nx_next_name(started_as), seen);
        nx_logf("nx: %s", what);
        nx_startup_report_failed_relaunch(set_at, what, nx_boot_trail_before_this_load());
        break;
    }
    }
}

int main(int argc, char **argv)
{
    /* atexit order (LIFO, so exit runs them backwards): nx_startup registers nx_log_close, the heap restore, then the
     * guest window's release; the game's DirectSoundCreate then opens audren, which registers its close.
     * Exit: audio close -> the threads counted (nx_exit_before_release) -> guest window release -> heap restore ->
     * logs closed. */
    nx_boot_stage_main(argc, argv);   /* logs/boot_stage.txt: this load reached main (nx_boot_stage.h) */
    nx_startup_ex(0);   /* stdout stays the console: only the game mode sends it to ff7.log (below) */
    nx_launch_set_main_started();   /* a static_fatal from here on is a runtime one (M2-R39) */
    nx_boot_trail_log();   /* the stages since the last start: the previous exit's, a failed load's, this load's */

    /* the mode (M4a-R1..R3): no arguments or --launcher, the launcher; --play, the game. FF7NX_RELAUNCH=0 (env.txt,
     * read by nx_startup_ex) restores M3: no arguments runs the game, and no exit sets a next load. */
    log_argv(argc, argv);
    const char *rl = getenv("FF7NX_RELAUNCH");
    const int relaunch_on = !(rl && !strcmp(rl, "0"));
    if (!relaunch_on)
        nx_logf("nx: relaunch off (FF7NX_RELAUNCH=0): no next load; a start with no arguments runs the game");
    char why[96];
    const nx_mode mode = nx_mode_from_args(argc, argv, relaunch_on, why, sizeof why);
    nx_logf("nx: mode %s (%s)", mode == NX_MODE_GAME ? "game" : "launcher", why);
    if (ffnx_guest_static_init_note)   /* what the reservation said before main (the game NRO's guest static block) */
        nx_logf("nx: guest window reservation (static initialisation): %s",
                ffnx_guest_static_init_note()[0] ? ffnx_guest_static_init_note() : "(no message)");
    if (ffnx_guest_static_commit_note && ffnx_guest_static_commit_note()[0])
        nx_logf("nx: guest static block commit: %s", ffnx_guest_static_commit_note());
    char self_why[NX_NEXT_LOAD_PATH_MAX + 64];
    const char *self = nx_self_path_why(argc, argv, self_why, sizeof self_why);
    nx_logf("nx: self path for a next load: %s (%s)", self, self_why);
    nx_exit_set_mode(mode, self, relaunch_on);
    consume_nextload(argc, argv);

    if (mode == NX_MODE_LAUNCHER) {
        g_cold_start = nx_start_target(argc, argv) == NX_NEXT_NONE;   /* #118: hbmenu passes no argument */
        /* Play: the exit sets the next load (this NRO, --play); Exit: none, back to hbmenu (nx_exit.c) */
        nx_exit_request_next(nx_launcher_run());
        exit(0);
    }
    nx_log_redirect_stdio();   /* the game mode: stdout/stderr -> ff7.log (the previous one kept as ff7.prev.log) */

    /* FFNx's guest static block mapped the window during static initialisation, before main; nx_startup registered
     * its release, so a fatal before the game starts (a missing file) frees it before the heap restore. */
    if (nx_guest_window_present()) {
        nx_logf("nx: the guest window exists before main (FFNx's guest static block, static initialisation)");
        nx_guest_window_log_blocks("before the game starts");
    }

    const char *missing = nx_first_missing(NX_GAME_DIR);
    if (missing) {
        char msg[256];
        snprintf(msg, sizeof msg, "Missing game file: %s/%s. Run the builder again.", NX_GAME_DIR, missing);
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

    nx_perf_apm_setup();   /* FF7_PERF_APM_ALT (S1c): the battle GPU clock experiment, read before the game runs */
    nx_perf_bclk_setup();  /* FF7_BATTLE_CLOCK, FF7_MAP_CLOCK (S1c Tasks 14 and 36, Switch 1), after the experiment */
    nx_perf_nofinish_setup();   /* FF7_GL_NOFINISH (S1c, Switch 1): bgfx's glFinish after the swap, after the apm one */
    nx_perf_bufring_setup();    /* FF7_GL_BUFRING (S1c Task 9, Switch 1): bgfx's dynamic buffers through a ring of 3 */
    nx_perf_tring_setup();      /* FF7_GL_TRANSIENT_RING (S1c Task 31, Switch 1): bgfx's transient buffers through a ring of 3 */
    nx_perf_ldrain_setup();     /* FF7_GL_LOAD_DRAIN (S1c Task 33, Switch 1): a load's texture uploads end inside the load frame */
    nx_perf_bocache_setup();    /* FF7_GL_BOCACHE (S1c Task 32, Switch 1): the OpenGL driver's buffers are used again */
    nx_refresh_setup();         /* S1c Task 37 (Switch 1): when the display refreshes, for FF7_PACE and FF7_PERF's count */
    test_crash_check();
    nx_freeze_setup();          /* S1c Task 27: FF7_PERF's freeze watcher and the timer on the card's calls */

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
    int logged_reap = 0, drawing = 0;
    while (!atomic_load(&g_game_done)) {
        if (!appletMainLoop()) {
            /* The game thread still runs: no exit() (atexit handlers and static destructors under a live engine).
             * Everything durable is flushed, the marker removed, and the process ends (M2-R22). */
            nx_log_play(0);
            nx_freeze_stop("system exit request");
            nx_logf("nx: the system asked the program to exit while the game runs: ending the process");
            nx_rumble_neutral("system exit request");
            nx_perf_apm_restore("system exit request");
            nx_refresh_close();
            nx_log_sync_game();
            nx_log_close();
            svcExitProcess();
        }
        if (nx_exit_teardown_overdue(TEARDOWN_LIMIT_S)) {
            /* the game thread's teardown (bgfx::shutdown, a join) is stuck: nothing else will end the process */
            nx_freeze_stop("teardown overdue");
            nx_logf("nx: the teardown on the game thread has not finished after %d s: ending the process", TEARDOWN_LIMIT_S);
            nx_perf_apm_restore("teardown overdue");
            nx_refresh_close();
            nx_log_sync_game();
            nx_log_close();
            svcExitProcess();
        }
        if (pump_n % 10 == 0) nx_rumble_tick();   /* every 100 ms: stops a rumble whose deadline passed while the game thread is parked */
        if (!drawing && nx_frames_drawing()) {
            drawing = 1;
            nx_log_play(1);   /* nothing if the way out has begun meanwhile, and on Switch 2 */
            if (nx_log_in_play())
                nx_logf("nx: logs: in play: nx.log, ff7.log and FFNx.log are synced to the card every %d s, each only when it has "
                        "something new", NX_LOG_PLAY_S);
        }
        int window = 0;
        if (pump_n % 10 == 0) window = nx_frames_drain();   /* every 100 ms: the frame log's lines, queued by the game thread */
        nx_freeze_pump(window);                             /* FF7_PERF only: the freeze watcher's pictures, with a window */
        if (pump_n % 10 == 0) nx_frames_pump(atomic_load(&g_teardown_begun));   /* the clocks line the first window asks for */
        nx_perf_sys_pump(atomic_load(&g_teardown_begun));   /* FF7_PERF only: the main thread's sample, the 5 s sys read */
        nx_refresh_pump(atomic_load(&g_teardown_begun));    /* Switch 1: a wait for one refresh (20 ms at most) when one is due */
        if (++pump_n % 10 == 0) reaped += (unsigned)nx_exit_reap_detached();   /* every 100 ms, before the exit checks */
        int code;
        if (nx_exit_pending(&code)) {
            /* another thread called exit, _exit or abort (nx_exit.c logged it and parked it): exit here, so atexit
             * runs on this thread in its usual order (M2-R30) */
            nx_freeze_stop("exit");
            nx_logf("nx: exit(%d) handed over by another thread: exiting on the main thread", code);
            nx_frames_drain_all();   /* the frame log's last queued lines (the quick menu's Quit comes this way), as the normal end does */
            nx_freeze_pump(1);
            nx_perf_apm_restore("exit");   /* the stock clocks back before exit() (nothing when none was changed) */
            nx_refresh_close();
            nx_log_sync_game();
            const char *fatal = nx_fatal_handoff_message();   /* a static_fatal on the game thread: say so first */
            if (fatal) nx_fatal(fatal);
            nx_display_withdraw_120hz();   /* before exit(): the window still open, no code after the atexit handlers */
            exit(code);
        }
        const u64 now = armGetSystemTick();
        if (reaped && (!logged_reap || now - last_reap_log >= freq)) {   /* the first at once, then once a second */
            nx_logf("nx: reaped %u detached thread(s)", reaped);
            reaped = 0;
            last_reap_log = now;
            logged_reap = 1;
        }
        nx_log_flush_debug(now, freq);   /* Switch 2 in Debug mode: ff7.log up to 200 ms before a crash */
        if (nx_log_sync_due(now, last_sync, freq, window)) {
            nx_log_sync_all();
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
    nx_frames_drain_all();   /* the last window the game thread queued, and the hitch lines waiting */
    nx_freeze_pump(1);       /* the pictures that wait; the watcher ended with the teardown */
    threadClose(&th);
    nx_refresh_close();   /* before nx_fatal's exit too; nothing if the pump saw the teardown */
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
    nx_perf_apm_restore("the game returned");
    nx_display_withdraw_120hz();   /* before main returns into exit() */
    return g_game_rc;
}
