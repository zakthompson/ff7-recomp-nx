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

/* KEY=VALUE lines ('#' starts a comment line) -> setenv; returns the number set, -1 if the file can't be opened. */
int nx_env_load(const char *path);

#ifdef __cplusplus
}
#endif
#endif
