/* nx guest window: logging the guest window's memory blocks and releasing it at exit (pcrecomp's
 * guest_mem_horizon.c maps it with svcMapPhysicalMemory). Part of nx_game_platform: it needs pcrecomp's guest_mem
 * (ff7_core in the game NRO; the bring-up NRO compiles guest_mem itself). */
#ifndef NX_GUEST_WINDOW_H
#define NX_GUEST_WINDOW_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

/* One nx.log line per memory block of the window [g_mem_base, +window size) (svcQueryMemory: type, attribute,
 * permission), at most 40 blocks, then a total. Returns the bytes in blocks that are not unmapped, less the window's
 * host holes (guest_mem_holes: host blocks inside a heap-backed window, never the window's memory). */
uint64_t nx_guest_window_log_blocks(const char *when);

/* 1 when the guest window exists (guest_mem_init has succeeded), else 0. In the game NRO it does before main: FFNx's
 * guest static block (src/ffnx_port/ffnx_guest_static.cpp) maps it during static initialisation. */
int nx_guest_window_present(void);

/* Unmaps the window's memory and drops its reservation (guest_mem_os_release: the alias backend's physical memory,
 * or the heap backend's pieces, after which the heap shrinks back), logging the backend, every step and a
 * [check] PASS/FAIL line; with no window, one line and nothing else. Runs once: later calls return the first one's
 * result. 0 when nothing of the window is left mapped, -1 when memory is still mapped (the heap restore would then
 * be refused). The atexit handler and the game NRO's _exit (nx_exit.c) both call it. */
int nx_guest_window_release(void);

/* What FFNx's guest static block appends to nx.log when it cannot reserve the window before main (static_fatal in
 * src/ffnx_port/ffnx_guest_static.cpp): SystemResourceSize total and used, the process's memory, the region the window goes into (the
 * alias region; without system resource memory, on Switch 1, the stack region) and an svcQueryMemory walk of it (blocks, free
 * blocks, the largest free range, bytes mapped). Writes one line into buf (no newline); calls no
 * logging, so it works before nx.log is open. Returns buf. */
char *nx_window_region_summary(char *buf, unsigned long n);

/* Registers the atexit handler that runs nx_guest_window_release. nx_startup calls it right after it registers the
 * heap restore (which must run after it: the kernel takes the heap back only once the window's physical memory is
 * free), so every exit from there on releases the window; it must come BEFORE ff7_audio_out_open (whose close must
 * run before it). Later calls do nothing. */
void nx_guest_window_install_release(void);

#ifdef __cplusplus
}
#endif
#endif
