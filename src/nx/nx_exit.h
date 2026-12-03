/* nx exit routing (M2-R30), the game NRO only: it links with -Wl,--wrap=exit,--wrap=_exit,--wrap=abort
 * (src/nx/CMakeLists.txt), so every call to them, the engine's, FFNx's and libc's own, reaches nx_exit.c first. On the
 * main thread they pass straight through. On any other thread the call is logged, the logs synced, the code handed
 * to the main thread (nx_exit_handoff.h) and the thread parked; nx_main's pump takes the code and calls exit there.
 * The link also wraps threadCreate, threadClose and pthread_create: every thread the NRO makes is registered
 * (nx_thread_reg.h) with its creator. An exit or _exit on the game thread, and the game's return, first run the
 * teardown there (ff7_teardown: the audio output, FFNx's timers and renderer; then every other thread awaited, 1 s
 * each). At the end of the main thread's exit (nx_log_close, the last atexit handler) the parked threads leave and are
 * closed, the inventory and the decision are logged, and __wrap__exit returns to hbloader only when no registered
 * thread still runs; otherwise svcExitProcess (M2-R32, M2-R34). */
#ifndef NX_EXIT_H
#define NX_EXIT_H
#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>

/* The pump (main thread): 1 and *code when another thread asked to exit. */
int nx_exit_pending(int *code);

/* nx_main: the game thread's handle (the engine's and bgfx's API thread, where the teardown may run). */
void nx_exit_set_game_thread(uint32_t handle);

/* On the game thread: the teardown, once (later calls return at once). why goes to the log. */
void nx_exit_teardown(const char *why);

/* The teardown clock: begin/end nest (nx_exit_teardown and ff7_teardown, which nx_main hooks to them). */
void nx_exit_teardown_begin(void);
void nx_exit_teardown_end(void);

/* The pump: 1 when a teardown has run for seconds or more (it is stuck: the process is ended instead). */
int nx_exit_teardown_overdue(unsigned seconds);

#ifdef __cplusplus
}
#endif
#endif
