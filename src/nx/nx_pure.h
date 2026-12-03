/* nx pure helpers: no Horizon includes, so tools/test_nx_pure.sh builds them with the Mac's cc. */
#ifndef NX_PURE_H
#define NX_PURE_H
#include <stddef.h>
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

/* ff7_boot_and_run's host codes (src/host/ff7_boot.h FF7_BOOT_ERR_*: the boot failed before the game's entry ran). */
#define NX_BOOT_ERR_GAME_DIR 66   /* chdir to the game folder */
#define NX_BOOT_ERR_MEMORY 70     /* the guest window, the game's arena or its VirtualAlloc region */
#define NX_BOOT_ERR_EXE 71        /* ff7_en.exe could not be mapped */
#define NX_BOOT_ERR_FFNX 72       /* FFNx's DllMain refused the exe (not a version it knows) */

/* The message for a boot that failed with host code `code` (the error applet shows it): what failed, the code, and
 * what to do. Any other code gets a generic text naming it. Writes at most n bytes (always ended); returns the
 * length written. */
int nx_boot_failure_message(int code, char *buf, size_t n);

/* A short name for the log: "the game folder", "the game's memory", "loading the exe", "FFNx refused the exe",
 * else "unknown". */
const char *nx_boot_failure_name(int code);

/* The atexit heap restore (M2-R40), by the rule nx_exit_finish follows: 1 only when the guest window's release
 * (nx_guest_window_release: 0 released, nonzero failed) left nothing mapped. A failed release means the heap
 * restore is skipped and the process ends. */
int nx_heap_restore_allowed(int release_rc);

/* Where a static_fatal (FFNx's guest static block) goes (M2-R39): before main, the static-initialisation path
 * (nx_fatal_before_main); after main on the main thread, nx_fatal at once; after main on another thread, the
 * message is handed to the main thread (an exit handoff) and the thread parks, main shows nx_fatal. */
enum { NX_FATAL_BEFORE_MAIN, NX_FATAL_DIALOG_NOW, NX_FATAL_HANDOFF };
int nx_static_fatal_route(int main_started, int on_main);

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
