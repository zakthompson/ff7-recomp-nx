/* nx_freeze - the freeze watcher of FF7_PERF=1 (S1c Task 27; docs/NX_NOTES.md "The freeze watcher"). A thread of its own looks 20
 * times a second whether the game, the renderer and the mixer still move. When one stands still for 300 ms, and again at 800 ms,
 * each thread of the program is paused in turn for some microseconds and where it is is noted; nx_main's pump writes the lines.
 * nx_freeze_rules.h has the rules. Without FF7_PERF=1 there is no thread, and nothing here does anything. */
#ifndef NX_FREEZE_H
#define NX_FREEZE_H
#ifdef __cplusplus
extern "C" {
#endif

/* nx_main, before the game thread starts: with FF7_PERF=1 the watcher's thread and the timer on the card's calls (nx_cardtime.h).
 * One line says that it runs, or why not. */
void nx_freeze_setup(void);
/* nx_main's pump, every 10 ms, and its ways out after nx_freeze_stop (window 1): writes the pictures that wait, with a window of the
 * frame log (window: one was written now) or 5 s after they were taken; with a window also the card's calls. */
void nx_freeze_pump(int window);
/* Every way out, before anything is torn down, on any thread, the exception handler's included; again is harmless. When it returns the
 * watcher's thread has ended, no thread is paused and none will be, and the card's device is libnx's own again.
 * (Should the thread not end within 2 s, one line says so; the exit then ends the process, as with any thread still running.) */
void nx_freeze_stop(const char *why);

#ifdef __cplusplus
}
#endif
#endif
