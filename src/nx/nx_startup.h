/* nx_startup: everything every NRO does first (logging, boot logs, launch check, env.txt, crash readback). */
#ifndef NX_STARTUP_H
#define NX_STARTUP_H
#ifdef __cplusplus
extern "C" {
#endif

/* Runs the startup in order: nx_log_init, the heap restore handler, the guest window's release handler (when the NRO
 * links nx_guest_window.c), the boot logs, the previous run's crash report, the launch check (nx_fatal on a problem),
 * stdout/stderr -> ff7.log, the heap-split check (nx_fatal), env.txt. Returns normally only when the launch is fine. */
void nx_startup(void);

#ifdef __cplusplus
}
#endif
#endif
