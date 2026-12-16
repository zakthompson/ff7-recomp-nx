/*
 * ff7_boot.c - boot and run the lifted ff7_en.exe (shared by the headless runner and the
 * Android app).
 *
 * Maps the PE at its own VAs (flat memory), reserves the guest heap arena and the
 * VirtualAlloc region, registers FF7's shims ahead of win32hle's, binds every import (an
 * unknown one to a self-naming stub, so the first missing import stops the run with its
 * name), then calls the lifted CRT entry on the calling thread. Base memory (no
 * RECOMP_FLAT_MEMORY): all of it inside the guest window, reserved first (guest_mem.h).
 */
#define _GNU_SOURCE
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>
#ifdef RECOMP_FLAT_MEMORY
#include <sys/mman.h>   /* flat only: the large-heap test mapping; base memory goes through guest_mem */
#endif
#if defined(__linux__) && !defined(MAP_FIXED_NOREPLACE)
#define MAP_FIXED_NOREPLACE 0x100000
#endif
#include "guest_alloc.h"
#include "host.h"
#include "win32hle.h"
#include "ff7_hle.h"
#include "ff7_boot.h"
#include "ff7_savestate.h"
#include "mods.h"

void ff7_install_crash_handler(void);
void ff7_start_watchdog(void);   /* ff7_crash.c, FF7_WATCHDOG=<s> */
void ff7_stop_watchdog(void);    /* ff7_crash.c: the watcher threads stop at the teardown */
int ff7_ffnx_attach(void);   /* src/ffnx_port/ffnx_boot.cpp (FF7_WITH_FFNX) */
void ff7_hext_apply_mods(void);   /* ff7_hext.cpp */
/* src/ffnx_port/ffnx_guest_static.cpp (moved where 0x6B000000 is taken, #36); weak: the
 * headless runner has no FFNx */
__attribute__((weak)) uint32_t ffnx_guest_static_base(void) { return 0x6B000000u; }

/* Where the guest heap arena and the VirtualAlloc region go. Their usual places,
 * [FF7_ARENA_LO, FF7_ARENA_HI) and [FF7_VM_LO, FF7_VM_HI), when both are free: on most devices
 * ART's Java heap ("dalvik-main space", 0x12C00000 + dalvik.vm.heapsize) ends below them.
 * A phone with a larger Java heap (1-1.5 GB) covers them; then both go into the largest free
 * gap in [FF7_LAYOUT_MIN, FF7_LAYOUT_MAX): the arena, then a 32 MB VirtualAlloc region at its
 * end. The game uses a few tens of MB of heap and 4 MB of VirtualAlloc (the CRT's heap). */
#define FF7_LAYOUT_MIN 0x01000000u   /* above the exe image (mapped after this) */
#define FF7_LAYOUT_MAX 0x80000000u   /* guest pointers stay positive as 32-bit ints */
#define FF7_VM_MOVED   0x02000000u   /* 32 MB */
#define FF7_ARENA_NEED 0x06000000u   /* 96 MB at least */
static int ff7_pick_layout(uint32_t *alo, uint32_t *ahi, uint32_t *vlo, uint32_t *vhi) {
    *alo = FF7_ARENA_LO; *ahi = FF7_ARENA_HI; *vlo = FF7_VM_LO; *vhi = FF7_VM_HI;
#ifndef RECOMP_FLAT_MEMORY
    return 0;   /* base memory: the guest window is ours alone, so the usual layout always fits */
#endif
    FILE *f = fopen("/proc/self/maps", "r");
    if (!f) return 0;
    /* the occupied ranges below FF7_LAYOUT_MAX, in address order (maps is sorted) */
    static uint32_t occ[1024][2];
    int n = 0;
    char line[512];
    while (fgets(line, sizeof line, f) && n < 1024) {
        unsigned long long a, b;
        if (sscanf(line, "%llx-%llx", &a, &b) != 2 || a >= FF7_LAYOUT_MAX) continue;
        occ[n][0] = (uint32_t)a; occ[n][1] = (uint32_t)(b < FF7_LAYOUT_MAX ? b : FF7_LAYOUT_MAX); n++;
    }
    fclose(f);
    int clash = 0;
    for (int i = 0; i < n; i++)
        if (occ[i][0] < FF7_VM_HI && occ[i][1] > FF7_ARENA_LO) clash = 1;   /* arena and VM are adjacent */
    if (!clash) return 0;
    uint32_t best_lo = 0, best_hi = 0, at = FF7_LAYOUT_MIN;
    for (int i = 0; i <= n; i++) {
        uint32_t end = i < n ? occ[i][0] : FF7_LAYOUT_MAX;
        if (i < n && occ[i][1] <= at) continue;
        if (end > at && end - at > best_hi - best_lo) { best_lo = at; best_hi = end; }
        if (i < n && occ[i][1] > at) at = occ[i][1];
    }
    best_lo = (best_lo + 0xFFFFFu) & ~0xFFFFFu;   /* 1 MB aligned */
    best_hi &= ~0xFFFFFu;
    if (best_hi <= best_lo || best_hi - best_lo < FF7_ARENA_NEED + FF7_VM_MOVED) {
        fprintf(stderr, "[ff7] no room for the game's memory: [0x%08X,0x%08X) is in use and no free gap of 128 MB is left below 0x%08X\n",
                FF7_ARENA_LO, FF7_VM_HI, FF7_LAYOUT_MAX);
        return -1;
    }
    uint32_t arena = best_hi - best_lo - FF7_VM_MOVED;
    if (arena > FF7_ARENA_HI - FF7_ARENA_LO) arena = FF7_ARENA_HI - FF7_ARENA_LO;
    *alo = best_lo; *ahi = best_lo + arena;
    *vlo = *ahi; *vhi = *ahi + FF7_VM_MOVED;
    fprintf(stderr, "[ff7] [0x%08X,0x%08X) is in use (a large Java heap): game memory moved to [0x%08X,0x%08X)\n",
            FF7_ARENA_LO, FF7_VM_HI, *alo, *vhi);
    return 0;
}

/* How long each part of the start took, in ff7.log (issue #76: slow starts with mods on an SD card). */
long long ff7_boot_t0;      /* when the start began; quickboot.cpp logs the first screens against it */
static long long boot_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* Weak: aaudio (Android) has no close of its own; the FFNx half exists only in builds with FFNx (win32_compat.cpp). */
extern void ff7_audio_out_close(void) __attribute__((weak));
extern void ff7_ffnx_teardown(void) __attribute__((weak));

static void (*g_teardown_begin)(void), (*g_teardown_end)(void);

void ff7_teardown_set_watch(void (*begin)(void), void (*end)(void)) {
    g_teardown_begin = begin;
    g_teardown_end = end;
}

void ff7_teardown(const char *why) {
    static atomic_int done;
    if (atomic_exchange(&done, 1)) return;
    if (g_teardown_begin) g_teardown_begin();
    const long long t0 = boot_ms();
    fprintf(stderr, "[ff7] teardown (%s): audio output%s\n", why,
            ff7_ffnx_teardown ? ", FFNx (timers, then its cleanup: ff7sound.cfg, audio engine, renderer)" : "");
    fflush(stderr);
    ff7_stop_watchdog();        /* FF7_WATCHDOG/FF7_MEMDIFF/FF7_WATCH: a thread left running would mean svcExitProcess */
    ff7_savestate_shutdown();   /* a save still being written finishes (bounded), and its thread is joined */
    if (ff7_audio_out_close) ff7_audio_out_close();
    if (ff7_ffnx_teardown) ff7_ffnx_teardown();
    fprintf(stderr, "[ff7] teardown done after %lld ms\n", boot_ms() - t0);
    fflush(stderr);
    if (g_teardown_end) g_teardown_end();
}

static atomic_int g_game_started;

int ff7_boot_game_started(void) { return atomic_load(&g_game_started); }

int ff7_boot_and_run(const char *game_dir) {
    const long long t0 = ff7_boot_t0 = boot_ms();
    if (chdir(game_dir) != 0) {
        perror("[ff7] chdir to game dir");
        return FF7_BOOT_ERR_GAME_DIR;
    }
    ff7_install_crash_handler();
    ff7_start_watchdog();
    /* 7th Heaven mods: <game>/../mods/profile.xml (the launcher writes it), archive entries
     * extracted to <game>/../modcache on first use. No profile = no mods. */
    {
        char profile[1100], cache[1100];
        if (ff7_paths_parent(profile, sizeof profile, "mods/profile.xml") == 0 &&
            ff7_paths_parent(cache, sizeof cache, "modcache") == 0)
            ff7_mods_load(profile, cache);
    }
    const long long t_mods = boot_ms();
    uint32_t arena_lo, arena_hi, vm_lo, vm_hi;
#ifdef RECOMP_FLAT_MEMORY
    /* Test: FF7_SIMULATE_HEAP_MB=1024 occupies what a device with that Java heap size has
     * mapped (0x12C00000 + size), as on phones whose heap reaches into the arena. */
    if (getenv("FF7_SIMULATE_HEAP_MB")) {
        uint32_t end = 0x12C00000u + (uint32_t)atoi(getenv("FF7_SIMULATE_HEAP_MB")) * 0x100000u;
        if (end > FF7_ARENA_LO && end <= FF7_LAYOUT_MAX &&
            mmap(G2H_RAW(FF7_ARENA_LO), end - FF7_ARENA_LO, PROT_NONE,
                 MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_FIXED_NOREPLACE, -1, 0) != MAP_FAILED)
            fprintf(stderr, "[ff7] test: [0x%08X,0x%08X) occupied\n", FF7_ARENA_LO, end);
    }
#else
    /* Base memory: the guest's 2 GB live in one reserved host window (FF7_GUEST_BASE=<hex>
     * picks its host address; guest_mem.c). Nothing else can be mapped inside it, so the
     * large-Java-heap test above has nothing to simulate. */
    if (getenv("FF7_SIMULATE_HEAP_MB"))
        fprintf(stderr, "[ff7] FF7_SIMULATE_HEAP_MB ignored: base memory has no Java heap in the guest's range\n");
    if (guest_mem_init(GUEST_WINDOW_SIZE, 0) != 0) {
        fprintf(stderr, "[ff7] cannot reserve the guest window\n");
        return FF7_BOOT_ERR_MEMORY;
    }
    fprintf(stderr, "[ff7] guest window at %p (base mode)\n", G2H_RAW(0));
#ifdef __SWITCH__
    ff7_platform_guest_window_ready();   /* the window's release at exit, before anything opens audio */
#endif
#endif
    if (ff7_pick_layout(&arena_lo, &arena_hi, &vm_lo, &vm_hi) != 0) return FF7_BOOT_ERR_MEMORY;
    if (guest_alloc_init(arena_lo, arena_hi) != 0) return FF7_BOOT_ERR_MEMORY;
    if (ff7_virtual_init(vm_lo, vm_hi) != 0) return FF7_BOOT_ERR_MEMORY;
    fprintf(stderr, "[ff7] guest arena [0x%08X,0x%08X), FFNx block 0x%08X, game dir %s\n", arena_lo, arena_hi,
            ffnx_guest_static_base(), game_dir);

    ff7_hle_register();          /* FF7 shims first: a name here wins over win32hle */
    ff7_dsound_open_output();    /* F.3a: audio starts now, not at the game's DirectSoundCreate (FFNx's source joins later) */
    recomp_host_init();
    if (getenv("FF7_TRACE_IMPORTS")) win32hle_trace = 1;
    if (recomp_host_boot_permissive("ff7_en.exe") != 0) {
        fprintf(stderr, "[ff7] could not map ff7_en.exe in %s\n", game_dir);
        return FF7_BOOT_ERR_EXE;
    }
    /* The mods' hext patches: after the image is mapped, before FFNx (7th Heaven patches the
     * process before the driver loads). */
    const long long t_image = boot_ms();
    ff7_hext_apply_mods();
    const long long t_hext = boot_ms();
#ifdef FF7_WITH_FFNX
    /* FFNx's DllMain: version check on the mapped image, FFNx.toml, hooks. As AF3DN.P on
     * Windows it runs before WinMain, so here it runs before the entry. */
    if (ff7_ffnx_attach() != 0) {
        fprintf(stderr, "[ff7] FFNx refused this exe (see FFNx.log)\n");
        return FF7_BOOT_ERR_FFNX;
    }
#endif
    fprintf(stderr, "[ff7] start: mods %lld ms, game image %lld ms, mod patches %lld ms, FFNx %lld ms\n",
            t_mods - t0, t_image - t_mods, t_hext - t_image, boot_ms() - t_hext);
    fprintf(stderr, "[ff7] calling lifted entry 0x%08X\n", recomp_host_entry());
    atomic_store(&g_game_started, 1);
    uint32_t rc = recomp_host_run();
    fprintf(stderr, "[ff7] entry returned 0x%08X\n", rc);
    return (int)rc;
}
