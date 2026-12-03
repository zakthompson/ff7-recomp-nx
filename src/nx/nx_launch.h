/* nx launch: the launch check (title takeover, memory), env.txt and the fatal path. The pure parts are nx_pure.h. */
#ifndef NX_LAUNCH_H
#define NX_LAUNCH_H
#include "nx_pure.h"
#ifdef __cplusplus
extern "C" {
#endif

/* Gathers applet type, SystemResourceSizeTotal and the heap override, logs them and returns nx_launch_problem's answer. */
const char *nx_launch_check(void);

/* The refusal nx_startup would reach (nx_launch_refusal over the launch facts and nx_heap_problem), without logging:
 * NULL when the launch is fine. */
const char *nx_launch_refusal_now(void);

/* Logs msg to nx.log, shows it (the error applet when running as an application; otherwise on the console from the
 * main thread, the log alone from another), then exit(1): atexit restores the heap. On the game NRO an exit from
 * another thread goes to the main thread (nx_exit.h, M2-R30), so a fatal on the game thread ends the same way. */
_Noreturn void nx_fatal(const char *msg);

/* A failure during static initialisation, before main (FFNx's guest static block, src/ffnx_port/ffnx_guest_static.cpp:
 * nx.log is not open yet). Shows the launch refusal's text when there is one (the likelier cause), else "could not
 * start: <what>", the same way as nx_fatal, then _exit(1): no destructor of the cut-short static initialisation runs,
 * and on the game NRO __wrap__exit gives the guest window and the loader's heap back first. */
_Noreturn void nx_fatal_before_main(const char *what);

/* nx_main: main has started (nx_fatal_static then knows a static_fatal is a runtime one). */
void nx_launch_set_main_started(void);

/* What static_fatal calls (src/ffnx_port/ffnx_guest_static.cpp): before main, nx_fatal_before_main; after main, on the
 * main thread, nx_fatal("ff7-recomp-nx stopped: <what>. ..."); on another thread, the same text is kept for the
 * main thread (nx_fatal_handoff_message) and this thread's exit(1) hands it over (M2-R30). Not "could not start":
 * the game was running. */
_Noreturn void nx_fatal_static(const char *what);

/* The main thread's pump: the text a thread handed over with nx_fatal_static, else NULL. When it is set and an exit
 * is pending, the pump shows it with nx_fatal instead of exiting silently. */
const char *nx_fatal_handoff_message(void);

/* 1 on the process's main thread (the one main() and the applet pump run on). */
int nx_on_main_thread(void);

#ifdef __cplusplus
}
#endif
#endif
