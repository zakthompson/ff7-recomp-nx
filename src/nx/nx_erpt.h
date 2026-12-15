/* The console's error-report service (erpt:r): the reports written since a time, with their error codes and fields.
 * Ported from nx2-flow's erpt.c; M4b fix round 4 reads every report in the window (not only 2168- faults: a libnx or
 * hbloader stop has its own module) and keeps each one's fields for crash.txt. */
#ifndef NX_ERPT_H
#define NX_ERPT_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    char code[32];       /* the body's ErrorCode ("2168-0002"), or "" when it has none */
    int64_t when;        /* the list entry's time (user system clock) */
    uint32_t type;       /* the list entry's report type */
    uint32_t size;       /* bytes of the body read */
    char fields[1024];   /* nx_erpt_fields: "key=value; ..." */
} nx_erpt_report;

/* The reports written no earlier than from - 5 s (user system clock; 0: no bound), newest first, at most max, from the
 * newest 12: those of this process's ProgramId first, then the newest others (nx_erpt_prefer, Task 10 E2). Returns how
 * many were read, -1 when erpt:r can't be asked. */
int nx_erpt_reports_since(int64_t from, nx_erpt_report *out, int max);

#ifdef __cplusplus
}
#endif
#endif
