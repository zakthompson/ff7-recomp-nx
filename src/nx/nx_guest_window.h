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
 * permission), at most 40 blocks, then a total. Returns the bytes in blocks that are not unmapped. */
uint64_t nx_guest_window_log_blocks(const char *when);

/* 1 when the guest window exists (guest_mem_init has succeeded), else 0. In the game NRO it does before main: FFNx's
 * guest static block (src/ffnx_port/ffnx_guest_static.cpp) maps it during static initialisation. */
int nx_guest_window_present(void);

/* Registers the atexit handler that unmaps the window's physical memory and drops its reservation
 * (guest_mem_os_release), logging every step and a [check] PASS/FAIL line. Call it after guest_mem_init succeeded,
 * AFTER nx_startup (whose heap restore must run after it: the kernel takes the heap back only once the window's
 * physical memory is free) and BEFORE ff7_audio_out_open (whose close must run before it). Once only. */
void nx_guest_window_install_release(void);

#ifdef __cplusplus
}
#endif
#endif
