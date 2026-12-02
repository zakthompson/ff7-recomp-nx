/* nx launch: the launch check (title takeover, memory), env.txt and the fatal path. The pure parts are nx_pure.h. */
#ifndef NX_LAUNCH_H
#define NX_LAUNCH_H
#include "nx_pure.h"
#ifdef __cplusplus
extern "C" {
#endif

/* Gathers applet type, SystemResourceSizeTotal and the heap override, logs them and returns nx_launch_problem's answer. */
const char *nx_launch_check(void);

/* Logs msg to nx.log, shows it (the error applet when running as an application; otherwise on the console from the
 * main thread, the log alone from another), then exit(1): atexit restores the heap. On the game NRO an exit from
 * another thread goes to the main thread (nx_exit.h, M2-R30), so a fatal on the game thread ends the same way. */
_Noreturn void nx_fatal(const char *msg);

/* 1 on the process's main thread (the one main() and the applet pump run on). */
int nx_on_main_thread(void);

#ifdef __cplusplus
}
#endif
#endif
