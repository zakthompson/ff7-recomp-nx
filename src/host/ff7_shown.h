/* ff7_shown.h - what the player sees of the frames (S1c Task 38, Switch 1): each picture's queue call and the GPU's end, against the
 * display's refreshes, say whether the old one stayed for a refresh too long. For FF7_PERF's "shown" part and its repeat lines,
 * and FF7_PACE, which steers by the GPU's end. Tests: tests/nx/test_pace.c, tests/nx/test_ff7_perf_hitch.c. */
#ifndef FF7_SHOWN_H
#define FF7_SHOWN_H
#ifdef __cplusplus
extern "C" {
#endif

/* The game thread, before each wait of the frame limiter, with FF7_PERF or FF7_PACE only: the pictures whose GPU times have come since the
 * last call. Each one's time from the queue call to the GPU's end goes to FF7_PACE's lock; with FF7_PERF each is counted, and ff7.log says
 * - for each repeat, where it was: FF7_PACE's turn if there are turns, the game's mode, the seconds into it, the log window;
 *   60 in a run, no more than 20 of them of EDGE turns, which are there to have some;
 * - with FF7_PACE=alt, at the end of each turn, its pictures, repeats and lost ones, and when the GPU was done. */
void ff7r_shown_pictures(void);

#ifdef __cplusplus
}
#endif
#endif
