/* nx_boot_stage: logs/boot_stage.txt, the stage "load: main" written at main's first line of each load, read back
 * (nx_boot_trail_log) and cleared by the next start. A start whose logs/nextload.txt names a load that has no
 * "load: main" line died before main (nx_main.c's FAILED RELAUNCH check).
 *
 * M4b fix round 5: nothing of this module runs inside libnx's start-up (__libnx_init, __appInit, userAppInit, the
 * static initialisers) or after the atexit handlers (userAppExit, __appExit, __libnx_exit): the try-4 build that wrote
 * stages there (--wrap on libounce's exit calls, a raw fsp-srv session held through __appExit) crashed every Play and
 * left KaiHEN unable to open hbmenu until a reboot. tests/nx/test_exit_path_guard.py keeps it out. */
#ifndef NX_BOOT_STAGE_H
#define NX_BOOT_STAGE_H
#ifdef __cplusplus
extern "C" {
#endif

#define NX_BOOT_STAGE_FILE "boot_stage.txt"   /* in NX_LOG_DIR */

/* Appends "t=<ms since the console's boot> <stage>" to logs/boot_stage.txt, flushed. Never fails loudly. From main
 * (or later) only. */
void nx_boot_stage(const char *stage);

/* main's first line: the stage "load: main" with the arguments. */
void nx_boot_stage_main(int argc, char **argv);

/* After nx_startup_ex (nx.log open): logs the file's lines ("nx: boot trail: ..."), remembers the last line from
 * before this load's first moment (nx_boot_trail_before_this_load), then empties it. */
void nx_boot_trail_log(void);
const char *nx_boot_trail_before_this_load(void);   /* "" when none */

#ifdef __cplusplus
}
#endif
#endif
