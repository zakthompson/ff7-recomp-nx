/* The console's error-report service (erpt:r): the newest program-fault report, in words. Ported from nx2-flow's erpt.c. */
#ifndef NX_ERPT_H
#define NX_ERPT_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

/* Writes "error 2168-xxxx: <meaning>" for the newest report with a 2168- code written no earlier than from - 5 s
 * (user system clock; 0: no bound) into out, and that report's time into *when_out (may be NULL).
 * 1: found; 0: none in the window; -1: the service can't be asked. */
int nx_erpt_last_crash(char *out, size_t n, int64_t from, int64_t *when_out);

#ifdef __cplusplus
}
#endif
#endif
