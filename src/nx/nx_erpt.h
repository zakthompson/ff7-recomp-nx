/* The console's error-report service (erpt:r): the newest program-fault report, in words. Ported from nx2-flow's erpt.c. */
#ifndef NX_ERPT_H
#define NX_ERPT_H
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif

/* Writes "error 2168-xxxx: <meaning>" for the newest report with a 2168- code into out.
 * 1: found; 0: none among the newest reports; -1: the service can't be asked. */
int nx_erpt_last_crash(char *out, size_t n);

#ifdef __cplusplus
}
#endif
#endif
