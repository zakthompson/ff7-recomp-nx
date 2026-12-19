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

#ifdef __cplusplus
}
#endif
#endif
