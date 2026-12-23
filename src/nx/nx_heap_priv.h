/* The heap state __libnx_initheap (nx_initheap.c, part of nx_entry) leaves for nx_heap.c to log and restore. */
#ifndef NX_HEAP_PRIV_H
#define NX_HEAP_PRIV_H
#include <switch.h>
#include "nx_pure.h"

#define NX_HEAP_ALIGN ((u64)0x200000)   /* svcSetHeapSize takes multiples of 2 MB */
#define NX_FALLBACK_HEAP (128 * NX_MB)  /* no loader heap (applet mode, or run without a loader): enough to say why */

typedef struct {
    u64 total, used;
    Result total_rc, used_rc;
    int override;
    u64 override_addr, override_size;
    u64 want_host;
    nx_heap_plan plan;
    u64 base;       /* kernel heap region base */
    u64 was;        /* the kernel heap's size as handed over (0: nothing to restore) */
    u64 host;       /* ... and after shrinking it */
    u64 own_lo, own_hi;   /* what malloc got: newlib's fake heap at the start (nx_heap_own) */
    Result shrink_rc;
    int shrunk;
    int restored;   /* nx_heap_restore: 0 not tried, 1 done, -1 refused */
    const char *problem;
    char problem_buf[320];   /* problem's text when it names numbers (built by hand: no printf before the heap exists) */
    u64 start_tick;   /* armGetSystemTick() at __libnx_initheap's start: this load's first moment (nx_boot_stage.c) */
} nx_ih;


extern nx_ih g_nx_ih;   /* all zero when a program does not link nx_entry */
#endif
