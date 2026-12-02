/* nx exit hand-off (M2-R30): exit, _exit and abort from a thread other than the main one are handed to the main
 * thread, which runs exit there (atexit in its usual order: audio close, guest window release, heap restore, logs).
 * The calling thread posts its code and parks; nx_main's pump takes the code. Pure: C11 atomics and tick counts the
 * caller passes in, no libounce headers (tools/test_nx_pure.sh builds it on the Mac). src/nx/nx_exit.c is the
 * Horizon side (the --wrap functions). */
#ifndef NX_EXIT_HANDOFF_H
#define NX_EXIT_HANDOFF_H
#include <stdatomic.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

#define NX_EXIT_ABORT_CODE 134   /* abort() handed over: 128 + SIGABRT, as a shell reports it */

typedef struct {
    atomic_int state;            /* idle, claimed (a poster is writing), posted, taken */
    int code;
    uint64_t posted_at, taken_at;
} nx_exit_handoff;

void nx_exit_handoff_init(nx_exit_handoff *h);

/* Another thread's exit(code) at tick now: 1 if this call posted it (the caller then runs the watchdog), 0 if an
 * exit was already posted or taken (the first code wins; the caller just parks). */
int nx_exit_handoff_post(nx_exit_handoff *h, int code, uint64_t now);

/* The main thread's pump: 1 and *code when a posted exit is there (taken once, at tick now), else 0. */
int nx_exit_handoff_take(nx_exit_handoff *h, uint64_t now, int *code);

/* The parked poster's watchdog at tick now: NX_EXIT_NOT_TAKEN when the main thread has not taken the exit within
 * take_limit ticks of the post, NX_EXIT_EXIT_HUNG when it took it exit_limit ticks ago and the process still runs
 * (an atexit handler stuck, perhaps on a lock the parked thread holds); either way the poster ends the process. */
enum { NX_EXIT_WAIT, NX_EXIT_NOT_TAKEN, NX_EXIT_EXIT_HUNG };
int nx_exit_handoff_watch(const nx_exit_handoff *h, uint64_t now, uint64_t take_limit, uint64_t exit_limit);

/* How the process ends once exit's handlers have run (M2-R32). threads: this process's live threads as
 * svcGetThreadList counts them, the main thread included, or < 0 when they could not be counted. Back to the loader
 * (hbmenu) only when the main thread is alone: the loader reuses the memory, and a thread left alive (a parked one,
 * bgfx's render thread, a timer) would crash on its next wakeup. Otherwise svcExitProcess (the HOME menu). */
enum { NX_EXIT_TO_LOADER = 1, NX_EXIT_END_PROCESS = 2 };
int nx_exit_decision(int32_t threads);

#ifdef __cplusplus
}
#endif
#endif
