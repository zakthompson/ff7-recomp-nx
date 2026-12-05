/* nx_boot_stage: logs/boot_stage.txt, the stages each load and each exit of the game NRO reached (M4b fix round 4).
 * A load that dies before main (Q-M4b-3: launcher -> Play, intermittently) writes nothing to nx.log; its last line
 * here says how far it got, and the next start logs the file (nx_boot_trail_log) and clears it.
 *
 * What runs, in order (libounce's crt0 and init_malloc.o, read from the linked ELF):
 *   old NRO's exit: the atexit handlers (nx.log closes) -> __libnx_exit -> __appExit: userAppExit, __nx_gpu_exit (Mesa
 *   NVK's native GPU device), __nx_win_exit (the default window, vi2 layer), fsdevUnmountAll, fsExit, timeExit, hidExit,
 *   appletExit, smExit -> _serviceGuardCloseAll -> _gsvSyncExit -> _threadReleaseExited -> __nx_exit (back to hbloader)
 *   hbloader: unmaps the old NRO, reads the next one into its heap, maps it, jumps to it
 *   new NRO: _start -> __nx_dynamic (relocations, .bss cleared) -> __libnx_init: envSetup, newlibSetup, virtmemSetup,
 *   __libnx_initheap (nx_initheap.c: this load's first moment), threads, argv, malloc -> __appInit: sm, applet, hid,
 *   time, fs, sdmc mounted, cwd, __nx_win_init, userAppInit -> __libc_init_array (static initialisers) -> main
 * Every stage line is appended and flushed as it happens. From userAppExit on, the SD card is written through a file
 * this module opens itself (its own fs session), so the stages after fsdevUnmountAll and fsExit are kept too; it is
 * closed at the last one. Game NRO only: the exit stages hook libounce through the link's --wrap (src/nx/CMakeLists.txt). */
#ifndef NX_BOOT_STAGE_H
#define NX_BOOT_STAGE_H
#ifdef __cplusplus
extern "C" {
#endif

#define NX_BOOT_STAGE_FILE "boot_stage.txt"   /* in NX_LOG_DIR */

/* Appends "t=<ms since the console's boot> <stage>" to logs/boot_stage.txt, flushed. Never fails loudly. */
void nx_boot_stage(const char *stage);

/* main's first line: the stage "load: main" with the arguments. */
void nx_boot_stage_main(int argc, char **argv);

/* After nx_startup_ex (nx.log open): logs the file's lines ("nx: boot trail: ..."), remembers the last line from
 * before this load's first moment (nx_boot_trail_before_this_load), then empties the file. */
void nx_boot_trail_log(void);
const char *nx_boot_trail_before_this_load(void);   /* "" when none */

/* Launcher A/B (nx_launcher_brls.cpp, launcher mode only): runs __nx_gpu_exit and __nx_win_exit now, with nx.log open
 * (logged before and after), so the process exit's own calls do nothing (FF7NX_L_GPUEXIT=early). */
void nx_boot_gpu_exit_early(void);

/* Launcher A/B: a pause of ms milliseconds at the very end of the exit, after everything is closed and before the
 * return to hbloader (FF7NX_L_SETTLE_MS). 0: none (the default). */
void nx_boot_set_exit_settle_ms(unsigned ms);

#ifdef __cplusplus
}
#endif
#endif
