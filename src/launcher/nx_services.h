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
 * then logs "nx: launcher services: closed ...". The lock is released by this file's userAppExit (libnx's hook, run by
 * the process exit after the atexit handlers: the thread count, the logs' close and the clean-exit marker), so a
 * system exit request cannot end the process before its clean exit is written (ruling M4b-R4/R5 as amended). */
void nx_launcher_services_exit(void);

/* M4b fix round 5, launcher mode only: after nx_launcher_services_exit, before nx_launcher_run returns (so before
 * exit()). Walks the malloc arena (the loader's heap override, which the next load of this NRO reuses at the same
 * addresses) with svcQueryMemory and, at most wait_ms, waits while a block is still lent or IPC-mapped (nx_pure.h,
 * nx_lease_kinds): libnx's tmemClose hands the socket service's transfer memory back to malloc before the service has
 * let go of it. Logs what it found ("nx: launcher exit: heap leases: ..."), how long it waited and what was still held.
 * wait_ms 0 only looks. Returns the number of blocks still waited for at the end (0: none). */
unsigned nx_launcher_heap_leases(unsigned wait_ms);

/* libnx's weak userAppExit (called by __appExit, inside __libnx_exit), defined here: the game NRO has no other.
 * appletUnlockExit when nx_launcher_services_init's appletLockExit succeeded, else nothing (game mode). A stub-launcher
 * build does not compile this file, so it has no userAppExit, as in M4a. */
void userAppExit(void);

/* Before nx_launcher_services_init: 0 leaves the exit lock out (FF7NX_L_EXITLOCK=0, a launcher A/B switch). */
void nx_launcher_services_set_exit_lock(int on);

#ifdef __cplusplus
}
#endif
#endif
