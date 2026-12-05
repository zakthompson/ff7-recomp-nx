/* nx_startup: everything every NRO does first (logging, boot logs, launch check, env.txt, crash readback). */
#ifndef NX_STARTUP_H
#define NX_STARTUP_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

/* Runs the startup in order: nx_log_init, the heap restore handler, the guest window's release handler (when the NRO
 * links nx_guest_window.c), the boot logs, the previous run's crash report, the launch check (nx_fatal on a problem),
 * stdout/stderr -> ff7.log when redirect_stdio, the heap-split check (nx_fatal), env.txt. Returns normally only when
 * the launch is fine. The game NRO passes 0 and redirects later, in its game mode only (its launcher keeps stdout on
 * the console it draws, and ff7.log rotates only for game launches: M4a). */
void nx_startup_ex(int redirect_stdio);

/* nx_startup_ex(1): every other NRO (the bring-up) and a refused launch's early path. */
void nx_startup(void);

/* A relaunch that died before its main (nx_main.c: logs/nextload.txt left behind, M4b fix round 4): the error reports
 * written since `from` (user system clock; 0: any age), logged with `what` and appended to crash.txt with trail_last
 * (the last boot stage reached before this start; may be NULL). */
void nx_startup_report_failed_relaunch(int64_t from, const char *what, const char *trail_last);

#ifdef __cplusplus
}
#endif
#endif
