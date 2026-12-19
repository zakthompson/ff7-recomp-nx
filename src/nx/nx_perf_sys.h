/* nx_perf_sys - the console's side of FF7_PERF=1: the sys line's samplers and the pump's reads (nx_perf_sys.c). The game
 * NRO only; nx_frames.c reaches these through weak references (the bring-up NRO has none). */
#ifndef NX_PERF_SYS_H
#define NX_PERF_SYS_H
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif

/* The game thread, once FF7_PERF is on (nx_frames_tick's first call): installs the thread sampler, samples itself. */
void nx_perf_sys_start(void);
/* The game thread, at the window's end: appends the sys line (and once, a failed svcGetInfo's rc) to the queue slot t
 * (cap bytes, a string). */
void nx_perf_sys_put(char *t, size_t cap);
/* nx_main's pump, every 10 ms: with FF7_PERF on, samples the main thread once a second and reads the clocks, the apm
 * configuration and the operation mode every 5 s; exiting (a teardown or an exit has begun): no reads. */
void nx_perf_sys_pump(int exiting);

/* FF7_PERF_APM_ALT=<hex apm configuration> (S1c, the battle GPU clock experiment; independent of FF7_PERF): handheld,
 * every second battle of the run (2nd, 4th, ...) runs at that configuration, the others at the stock one; docked,
 * nothing is set. nx_main, before the game thread starts: reads the variable, refuses a value off the allow-list
 * (nx_perf.h), reads the stock configuration. Logs what it decided. */
void nx_perf_apm_setup(void);
/* The game thread, every drawn frame (nx_frames_tick): the battle count from the mode. Returns the apm configuration
 * in effect for the perf windows' tag (0: the experiment is off, or docked). */
uint32_t nx_perf_sys_mode(int mode);
/* The main thread, before exit() or svcExitProcess and before main returns: the stock configuration back if a battle
 * still runs at the alt one (why: for the log). Nothing when the experiment is off or stock is in effect. */
void nx_perf_apm_restore(const char *why);

#ifdef __cplusplus
}
#endif
#endif
