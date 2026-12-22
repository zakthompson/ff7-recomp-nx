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
/* nx_main's pump, every 10 ms: the CPU boost, then the battle clock (whether FF7_PERF is on or not); with FF7_PERF on,
 * samples the main thread once a second and reads the clocks, the apm configuration and the operation mode every 5 s;
 * exiting (a teardown or an exit has begun): no reads. */
void nx_perf_sys_pump(int exiting);

/* FF7_PERF_APM_ALT=<hex apm configuration> (S1c, the battle GPU clock experiment; independent of FF7_PERF): handheld,
 * every second battle of the run (2nd, 4th, ...) runs at that configuration, the others at the stock one; docked,
 * nothing is set. nx_main, before the game thread starts: reads the variable, refuses a value off the allow-list
 * (nx_perf.h), reads the stock configuration. Logs what it decided. */
void nx_perf_apm_setup(void);
/* FF7_GL_NOFINISH=0|1|alt (S1c, Switch 1; independent of FF7_PERF): bgfx's flip() skips its glFinish after the swap:
 * never (0), always (1), or in battles 2, 4, 6, ... (alt, counted as FF7_PERF_APM_ALT counts them; when that experiment
 * is armed, alt does not run: one experiment per run). Unset, empty, not understood or a refused alt: Switch 1's
 * default 1 (nx_perf.h NX_PERF_NOFINISH_DEFAULT, S1c Task 9). nx_main, after nx_perf_apm_setup, before the game
 * thread starts. Logs what it decided; Switch 2 (Vulkan) logs that it is ignored when set. */
void nx_perf_nofinish_setup(void);
/* FF7_GL_BUFRING=0|1 (S1c Task 9, Switch 1; independent of FF7_PERF): bgfx's OpenGL renderer writes each dynamic
 * vertex/index buffer update through a ring of 3 GL buffers (1, Switch 1's default) or into the one GL buffer, as stock
 * (0). FF7_GL_NOFINISH defaults to 1 on Switch 1 with it. nx_main, before the game thread starts (a buffer reads it at
 * its first update). Logs what it decided; Switch 2 (Vulkan) logs that it is ignored. */
void nx_perf_bufring_setup(void);
/* FF7_BATTLE_CLOCK=0|1|2 (S1c Task 14, Switch 1; independent of FF7_PERF): the battle clock policy (nx_perf.h
 * nx_bclk): handheld battles run at GPU 384 MHz (apm 0x00020004), boosted to 460.8 MHz (0x92220008) while frames run
 * late (2, Switch 1's default), or without the boost (1), or stock everywhere (0); stock outside battles and on every exit
 * path; docked, nothing is set. Off when FF7_PERF_APM_ALT is set (the experiment wins). nx_main, after
 * nx_perf_apm_setup, before the game thread starts: reads the variable and the stock configuration. Logs what it
 * decided; Switch 2 logs that it is ignored when set. */
void nx_perf_bclk_setup(void);
/* FF7_LOAD_BOOST=0|1|alt (S1c Task 21, Switch 1; independent of FF7_PERF): the applet's CPU boost (CPU 1785 MHz, GPU
 * 76.8 MHz) while a frame is stalled on the game thread's own work, on a load usually (nx_perf.h nx_boost): never (0,
 * Switch 1's default), on every stall (1), or on every second one (alt). Unset, empty or not understood: the default.
 * Off when FF7_PERF_APM_ALT is armed or before system version 7.0.0. nx_main, after nx_perf_apm_setup, before the game
 * thread starts. Logs what it decided; Switch 2 logs that it is ignored when set. */
void nx_perf_boost_setup(void);
/* The game thread, for FF7_LOAD_BOOST (nothing when it is off, or on Switch 2); now: the system tick. work: its own work
 * starts (on: bgfx::frame returned, nx_frames_bgfx_done; the frame limiter's wait ended, boosters.cpp) or stops (the
 * limiter's wait begins, patch_recomp.cpp step_code). undrawn: a game frame the catch-up left undrawn ended
 * (boosters.cpp). The drawn frame's tick is nx_perf_sys_mode's. */
void nx_perf_boost_work(int on, uint64_t now);
void nx_perf_boost_undrawn(uint64_t now);
/* The game thread, every drawn frame (nx_frames_tick; now: its tick, armGetSystemTick, taken just before bgfx::frame;
 * bgfx_end: when the previous drawn frame's bgfx::frame returned, 0 not seen): the battle count from the mode
 * (FF7_GL_NOFINISH=alt switches at a battle's entry and end here), the CPU boost's tick, and the battle clock's
 * decision for this frame.
 * Returns the apm configuration in effect for the perf windows' tag (0: neither the experiment nor the battle clock
 * runs, or docked); *finish: FF7_GL_NOFINISH's state for the "finish" tag (nx_perf.h NX_PERF_FINISH_*; 0: not set). */
uint32_t nx_perf_sys_mode(int mode, uint64_t now, uint64_t bgfx_end, int *finish);
/* The main thread, before exit() or svcExitProcess and before main returns: the CPU boost off if it is on
 * (FF7_LOAD_BOOST, with the run's line), then the stock configuration back if the
 * experiment or the battle clock still has another one in place (why: for the log), and the apm reference released.
 * No call when nothing is changed. */
void nx_perf_apm_restore(const char *why);

#ifdef __cplusplus
}
#endif
#endif
