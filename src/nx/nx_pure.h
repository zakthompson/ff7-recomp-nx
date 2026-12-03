/* nx pure helpers: no Horizon includes, so tools/test_nx_pure.sh builds them with the Mac's cc. */
#ifndef NX_PURE_H
#define NX_PURE_H
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NX_MB ((uint64_t)1 << 20)
#define NX_HEAP_DEFAULT_HOST_MB 3072u   /* the host's share of the loader's heap by default */
#define NX_HEAP_KEEP_MB 2304u           /* what stays for the 2 GB guest window + 48 MB system resource + kernel */
#define NX_HEAP_MIN_HOST_MB 1024u       /* below this the launch is refused */

typedef struct { uint64_t host_bytes, give_back_bytes; } nx_heap_plan;

/* How the loader's heap (override_bytes) is split: the host keeps want_host_bytes (rounded up to granule, capped
 * at the override), the rest goes back to the kernel for the guest window. Under NX_HEAP_KEEP_MB left, the host
 * share shrinks to keep it; if the host would then be under NX_HEAP_MIN_HOST_MB, host_bytes is 0 (refuse). */
nx_heap_plan nx_heap_split(uint64_t override_bytes, uint64_t want_host_bytes, uint64_t granule);

typedef struct { int applet_type; uint64_t sys_resource; uint64_t heap_override; } nx_launch_info;

/* NULL when the launch is fine, else the text to show the user. */
const char *nx_launch_problem(const nx_launch_info *);

/* Why the launch is refused, as nx_startup finds it: nx_launch_problem first (applet mode or no system resource: the
 * heap split may have failed for that reason too), then heap_problem (nx_heap_problem: the split itself), else NULL.
 * nx_main.c asks it before static initialisation, which maps the guest window (final review I1). */
const char *nx_launch_refusal(const nx_launch_info *li, const char *heap_problem);

/* KEY=VALUE lines ('#' starts a comment line) -> setenv; returns the number set, -1 if the file can't be opened. */
int nx_env_load(const char *path);

/* The `running` marker's text is "running <unix time>\n" (the user system clock at boot); returns the time, 0 if absent. */
int64_t nx_marker_time(const char *text);

/* The error-report list (erpt:r, newest first): count at +0, entry k at +8+k*0x70, its time (s64) at +0x40 in the
 * entry. Fills idx with the entries (up to max, and the newest 12) written no earlier than `from` - 5 s (from 0: no
 * bound), stopping at the first older one. Returns how many. */
#define NX_ERPT_ENTRY 0x70u
#define NX_ERPT_WHEN 0x40u
uint32_t nx_erpt_candidates(const uint8_t *list, int64_t from, uint32_t max, uint32_t *idx);

#ifdef __cplusplus
}
#endif
#endif
