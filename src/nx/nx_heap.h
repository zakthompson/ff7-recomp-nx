/* nx heap: the __libnx_initheap override (splits the loader's heap, gives the guest window's share back to the
 * kernel) and the restore on every exit (atexit, ruling M2-R6). */
#ifndef NX_HEAP_H
#define NX_HEAP_H
#include "nx_pure.h"
#ifdef __cplusplus
extern "C" {
#endif

/* Registers the atexit handler that makes the loader's heap whole again. Call once, AFTER nx_log_init: atexit runs last-in
 * first-out, so the restore then runs (and logs) while nx.log is still open. */
void nx_heap_install_restore(void);

/* NULL when the heap was split as planned, else why the launch is refused (main passes it to nx_fatal). */
const char *nx_heap_problem(void);

/* Logs the boot-time heap facts: the plan, every svcGetInfo value, heapGetTotalSize/FreeSize, the tick rate. */
void nx_heap_log_boot(void);

/* The heap's total and free bytes, one line. */
void nx_heap_log_usage(void);

/* the loader's heap override size, 0 if none */
uint64_t nx_heap_override_size(void);

#ifdef __cplusplus
}
#endif
#endif
