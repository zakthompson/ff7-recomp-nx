/* nx heap: the __libnx_initheap override (splits the loader's heap, gives the guest window's share back to the
 * kernel) and the restore on every exit (atexit, ruling M2-R6). */
#ifndef NX_HEAP_H
#define NX_HEAP_H
#include "nx_pure.h"
#ifdef __cplusplus
extern "C" {
#endif

/* Registers the atexit handler that makes the loader's heap whole again (nx_heap_restore; on failure the process ends
 * with svcExitProcess). Call once, AFTER nx_log_init: atexit runs last-in first-out, so the restore then runs (and
 * logs) while nx.log is still open. */
void nx_heap_install_restore(void);

/* 1 while the loader's heap is still short of the guest window's share (given back by __libnx_initheap, not yet
 * restored, or its restore failed), else 0. */
int nx_heap_needs_restore(void);

/* Makes the loader's heap whole again (svcSetHeapSize back to its size as handed over), logged. 0 when it is whole
 * (restored now or before, or never shrunk), -1 when the kernel refused (also on later calls: it is tried once). The
 * guest window must be released first. The atexit handler and the game NRO's _exit (nx_exit.c) both call it. */
int nx_heap_restore(void);

/* NULL when the heap was split as planned, else why the launch is refused (main passes it to nx_fatal). */
const char *nx_heap_problem(void);

/* Logs the boot-time heap facts: the plan, every svcGetInfo value, heapGetTotalSize/FreeSize, the tick rate. */
void nx_heap_log_boot(void);

/* The host heap's total and free bytes: Switch 2 from heapGetTotalSize/FreeSize, Switch 1 (libnx has neither) from
 * newlib's fake heap bounds and mallinfo(). Both nx_heap_log_usage and ff7_platform_stats read it here. */
void nx_heap_stats(uint64_t *total, uint64_t *free_);

/* Free bytes of the host heap, cheaply: at least `enough`, or (Switch 1) at most what is free. Asked in play, by the game and the render
 * thread. Switch 1's mallinfo looks at every free chunk under malloc's lock; here the part the heap never grew into comes
 * first, then the chunk malloc last cut from and the largest others, 400 in all (nx_pure.h, nx_newlib_look). What lies beyond them
 * is missing: little while the holes are few, more when there are many large ones. */
uint64_t nx_heap_free_at_least(uint64_t enough);

/* The host heap [*lo, *hi): what malloc got at the start (both 0 in a program without nx_entry). Not newlib's
 * fake_heap_start and fake_heap_end: libounce's malloc (Switch 2) takes the whole range at its first use and leaves the
 * two equal; on Switch 1 they stay. */
void nx_heap_own(uint64_t *lo, uint64_t *hi);

/* The heap's total and free bytes, one line. Switch 1: from mallinfo, with the number of free chunks and the time the look took;
 * in play (nx_log_in_play), without FF7_PERF, only "at least", from nx_heap_free_at_least. */
void nx_heap_log_usage(void);

/* the loader's heap override size, 0 if none */
uint64_t nx_heap_override_size(void);

#ifdef __cplusplus
}
#endif
#endif
