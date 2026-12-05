/* nx_services: the system services the launcher needs, opened in launcher mode only (ruling M4b-R4). They are what
 * borealis' switch_wrapper.c userAppInit opens, in its order; that file is not compiled (its userAppInit would run in
 * game mode too). Game mode never calls these, so the game is unaffected. */
#ifndef NX_SERVICES_H
#define NX_SERVICES_H
#ifdef __cplusplus
extern "C" {
#endif

/* On the main thread, before borealis starts: appletLockExit (the system's exit request then reaches the main loop:
 * appletMainLoop returns false; the lock is held until userAppExit), sockets (12 BSD sessions, sb_efficiency 8),
 * romfs, hidsys, inss, pl (User), setsys, set, psm, nifm (User), lbl. Each failure is logged with its result code,
 * then "nx: launcher services: opened (<n> failed)". */
void nx_launcher_services_init(void);

/* After borealis has exited: closes what nx_launcher_services_init opened, in reverse order, except the exit lock,
 * then logs "nx: launcher services: closed ...". The lock is released by nx_launcher_libnx_exit (from libnx's userAppExit, run
 * by the process exit after the atexit handlers: the thread count, the logs' close and the clean-exit marker), so a
 * system exit request cannot end the process before its clean exit is written (ruling M4b-R4/R5 as amended). */
void nx_launcher_services_exit(void);

/* Called by libnx's weak userAppExit (src/nx/nx_boot_stage.c, run by __appExit inside __libnx_exit, in both modes):
 * appletUnlockExit when nx_launcher_services_init's appletLockExit succeeded, else nothing (game mode). A stub-launcher
 * build does not compile this file; nx_boot_stage.c's weak reference then finds none. */
void nx_launcher_libnx_exit(void);

/* Before nx_launcher_services_init: 0 leaves the exit lock out (FF7NX_L_EXITLOCK=0, the A/B of M4b fix round 4). */
void nx_launcher_services_set_exit_lock(int on);

#ifdef __cplusplus
}
#endif
#endif
