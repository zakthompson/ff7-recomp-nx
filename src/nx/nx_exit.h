/* nx exit routing (M2-R30), the game NRO only: it links with -Wl,--wrap=exit,--wrap=_exit,--wrap=abort
 * (src/nx/CMakeLists.txt), so every call to them, the engine's, FFNx's and libc's own, reaches nx_exit.c first. On the
 * main thread they pass straight through. On any other thread the call is logged, the logs synced, the code handed
 * to the main thread (nx_exit_handoff.h) and the thread parked; nx_main's pump takes the code and calls exit there.
 * The link also wraps threadCreate, threadClose and pthread_create: every thread the NRO makes is registered
 * (nx_thread_reg.h) with its creator. An exit or _exit on the game thread, and the game's return, first run the
 * teardown there (ff7_teardown: the audio output, FFNx's timers and renderer; then every other thread awaited, 1 s
 * each). In the main thread's exit, before the guest window's release (nx_exit_before_release, right after the audio
 * close) the parked threads leave and are closed, and the inventory and the decision are logged: with a registered
 * thread still running, the process ends there (svcExitProcess), the window and the heap untouched; otherwise the
 * window is released, the heap restored, and __wrap__exit returns to hbloader, giving back whatever is still held
 * (also on an _exit or abort straight on the main thread, before main included). M2-R32, M2-R34, final review I1/M-a. */
#ifndef NX_EXIT_H
#define NX_EXIT_H
#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include "nx_log.h"
#include "nx_pure.h"

/* Written just before a next load is set, consumed (logged and deleted) by the next start: the relaunch's time. */
#define NX_NEXTLOAD_PATH NX_LOG_DIR "/nextload.txt"

/* nx_main, once the mode is decided (M4a): the mode, the NRO's own path for a next load (nx_self_path) and whether
 * relaunching is on (FF7NX_RELAUNCH). Until then the mode is UNSET and an exit sets no next load. */
void nx_exit_set_mode(nx_mode mode, const char *self, int relaunch_on);

/* Any thread: where the coming exit should go (the launcher's Play, the quick menu's Quit to launcher / Quit to
 * hbmenu); the last request wins. Logs "nx: exit target requested: <name>". At the way out (the main thread's exit,
 * logs still open) nx_exit_target decides: PLAY or LAUNCHER sets the loader's next load (envSetNextLoad: this NRO with
 * --play or --launcher) and writes NX_NEXTLOAD_PATH; HBMENU and NONE set none, and the exit returns to hbmenu. An
 * _exit or abort straight on the main thread (atexit skipped) and the svcExitProcess last resort set none either. */
void nx_exit_request_next(nx_next next);

/* M4b Task 2 round 7 (Q-M4b-3): the launcher's focus numbers (nx_pure.h, nx_nextload_note), set by its finish()
 * before nx_main's exit(). A next load set afterwards writes them into NX_NEXTLOAD_PATH with the rest (the existing
 * write, nothing new on the way out), so the next start's FAILED RELAUNCH line can print them. Memory only. */
void nx_exit_set_nextload_note(unsigned la, uint64_t focus_ms, unsigned msgs, const char *fm);

/* The threads made and not yet closed (the soak's per-minute line). */
int nx_exit_thread_count(void);

/* M4b fix round 6 (the launcher's lease scans, nx_services.c): the stacks of the threads made and not yet closed, as
 * their Thread had them at creation (stack_mem, stack_mirror, stack_sz), up to max into out. Returns how many were
 * copied; *more (may be NULL) is 1 when some were left out or the registry ever overflowed (a thread went untracked). */
typedef struct { uint64_t mem, mirror, size; } nx_thread_stack;
int nx_exit_thread_stacks(nx_thread_stack *out, int max, int *more);

/* The pump (main thread): 1 and *code when another thread asked to exit. */
int nx_exit_pending(int *code);

/* The main thread, around a fatal dialog (nx_fatal): the parked poster's watchdog waits while it is up, and gives the
 * exit that follows its whole limit (a dialog is read for as long as the player likes). */
void nx_exit_hold_watchdog(int on);

/* The pump: joins the detached threads (pthread_detach, nx_thread_detach.c) that have ended; returns how many. */
int nx_exit_reap_detached(void);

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
