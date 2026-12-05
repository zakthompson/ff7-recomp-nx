/* nx_services: the system services the launcher needs, opened in launcher mode only (ruling M4b-R4). They are what
 * borealis' switch_wrapper.c userAppInit opens, in its order; that file is not compiled (its userAppInit would run in
 * game mode too). Game mode never calls these, so the game is unaffected. */
#ifndef NX_SERVICES_H
#define NX_SERVICES_H
#ifdef __cplusplus
extern "C" {
#endif

/* On the main thread, before borealis starts: appletLockExit (the system's exit request then reaches the main loop:
 * appletMainLoop returns false), sockets (12 BSD sessions, sb_efficiency 8), romfs, hidsys, inss, pl (User), setsys,
 * set, psm, nifm (User), lbl. Each failure is logged with its result code, then
 * "nx: launcher services: opened (<n> failed)". */
void nx_launcher_services_init(void);

/* After borealis has exited: closes what nx_launcher_services_init opened, in reverse order, appletUnlockExit last
 * (it returns only after that). */
void nx_launcher_services_exit(void);

#ifdef __cplusplus
}
#endif
#endif
