/* nx exit routing (M2-R30), the game NRO only: it links with -Wl,--wrap=exit,--wrap=_exit,--wrap=abort
 * (src/nx/CMakeLists.txt), so every call to them, the engine's, FFNx's and libc's own, reaches nx_exit.c first. On the
 * main thread they pass straight through. On any other thread the call is logged, the logs synced, the code handed
 * to the main thread (nx_exit_handoff.h) and the thread parked; nx_main's pump takes the code and calls exit there.
 * At the end of the main thread's exit, __wrap__exit returns to hbloader only when the main thread is the process's
 * last live thread; otherwise svcExitProcess (M2-R32). nx_log_close logs that decision before the log closes. */
#ifndef NX_EXIT_H
#define NX_EXIT_H
#ifdef __cplusplus
extern "C" {
#endif

/* The pump (main thread): 1 and *code when another thread asked to exit. */
int nx_exit_pending(int *code);

#ifdef __cplusplus
}
#endif
#endif
