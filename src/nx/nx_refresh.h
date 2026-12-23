/* nx_refresh - Switch 1: when the display refreshes (S1c Task 37), for FF7_PERF's refresh count and FF7_PACE. The console's side of
 * src/host/ff7_refresh.h: nx_main's pump waits for the system's refresh signal now and then. The game NRO only. */
#ifndef NX_REFRESH_H
#define NX_REFRESH_H
#ifdef __cplusplus
extern "C" {
#endif

/* nx_main, before the game thread starts. FF7_PACE=0|1|alt (src/host/ff7_pace.h; 0, unset, empty or not understood: off; one line
 * says what it decided). With FF7_PACE on or FF7_PERF=1 bgfx stamps each queue call (patches/bgfx/nx-0011); with neither nothing
 * more of this file runs. Switch 2: FF7_PACE is ignored, with a line when it is set (its own screen follows the frames). */
void nx_refresh_setup(void);
/* nx_main's pump, every 10 ms, on the main thread: from the first drawn frame on, a wait for one refresh when one is due (20 ms at
 * most, under 0.1 s in 5 s; no other thread waits for it). After HOME, sleep, a dock change or a second without the pump it
 * begins anew. exiting (the game's teardown has begun): nx_refresh_close. */
void nx_refresh_pump(int exiting);
/* nx_main, on every way out (before exit() and nx_fatal, before main returns, before svcExitProcess): the event and the vi session it
 * came through are closed, if the pump did not see the teardown. Once; nothing is opened after it. */
void nx_refresh_close(void);

#ifdef __cplusplus
}
#endif
#endif
