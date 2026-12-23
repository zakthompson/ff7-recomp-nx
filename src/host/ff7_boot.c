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
#include <string.h>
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
#include "ff7_layout.h"
#include "ff7_boot.h"
#include "ff7_savestate.h"
#include "ff7_world_native.h"
#include "ff7_field_native.h"
#include "mods.h"
#include "ff7_path_index.h"

void ff7_install_crash_handler(void);
void ff7_start_watchdog(void);   /* ff7_crash.c, FF7_WATCHDOG=<s> */
void ff7_stop_watchdog(void);    /* ff7_crash.c: the watcher threads stop at the teardown */
int ff7_ffnx_attach(void);   /* src/ffnx_port/ffnx_boot.cpp (FF7_WITH_FFNX) */
void ff7_hext_apply_mods(void);   /* ff7_hext.cpp */
/* src/ffnx_port/ffnx_guest_static.cpp (moved where 0x6B000000 is taken, #36); weak: the
 * headless runner has no FFNx */
__attribute__((weak)) uint32_t ffnx_guest_static_base(void) { return 0x6B000000u; }

#ifndef RECOMP_FLAT_MEMORY
static ff7_range g_hold_arena[GUEST_MEM_MAX_HOLES], g_hold_vm[GUEST_MEM_MAX_HOLES];   /* the holes in the usual places */
static int g_nhold_arena, g_nhold_vm;
#endif
/* Where the guest heap arena and the VirtualAlloc region go: ff7_layout.h's rule, around the guest ranges
 * something else holds. Flat memory (Android): what /proc/self/maps shows below FF7_LAYOUT_MAX. On most devices
 * ART's Java heap ("dalvik-main space", 0x12C00000 + dalvik.vm.heapsize) ends below the usual places; a larger
 * Java heap (1-1.5 GB) covers them. Base memory: the guest window's host holes (guest_mem_holes: host blocks inside a
 * heap-backed window, the Switch 1), below the window's end: the usual layout with the holes left out, whenever they lie
 * beyond the parts of it the game uses (ff7_layout_keeps); with no hole, the usual layout, as always before. */
static int ff7_pick_layout(uint32_t *alo, uint32_t *ahi, uint32_t *vlo, uint32_t *vhi) {
    *alo = FF7_ARENA_LO; *ahi = FF7_ARENA_HI; *vlo = FF7_VM_LO; *vhi = FF7_VM_HI;
#ifndef RECOMP_FLAT_MEMORY
    gm_hole holes[GUEST_MEM_MAX_HOLES];
    size_t nh = guest_mem_holes(holes, GUEST_MEM_MAX_HOLES);
    if (!nh) return 0;   /* no host hole (every window but a heap-backed one): the usual layout always fits */
    if (nh > GUEST_MEM_MAX_HOLES) nh = GUEST_MEM_MAX_HOLES;   /* never: a backend keeps at most that many */
    ff7_range held[GUEST_MEM_MAX_HOLES];
    for (size_t i = 0; i < nh; i++) held[i].lo = holes[i].lo, held[i].hi = holes[i].hi;
    /* the guest space above the window is not backed: the layout stays below its end (R15) */
    const uint64_t win = guest_mem_window_size();
    const uint32_t top = win < FF7_LAYOUT_MAX ? (uint32_t)win : FF7_LAYOUT_MAX;
    if (top >= FF7_VM_HI && ff7_layout_keeps(held, nh, ffnx_guest_static_base())) {
        for (size_t i = 0; i < nh; i++) {
            const ff7_range a = ff7_layout_part(held[i], FF7_ARENA_LO, FF7_ARENA_HI), v = ff7_layout_part(held[i], FF7_VM_LO, FF7_VM_HI);
            if (a.hi > a.lo) g_hold_arena[g_nhold_arena++] = a;
            if (v.hi > v.lo) g_hold_vm[g_nhold_vm++] = v;
        }
        fprintf(stderr, "[ff7] %zu host hole(s) in the guest window: the usual layout, %d in the arena beyond its first %u MB, "
                        "%d in the VirtualAlloc range beyond its first %u MB\n", nh, g_nhold_arena, FF7_ARENA_CLEAR >> 20,
                g_nhold_vm, FF7_VM_CLEAR >> 20);
        return 0;
    }
    ff7_layout bl;
    const int brc = ff7_layout_pick(held, nh, top, ffnx_guest_static_base(), &bl);
    if (brc < 0) {   /* a logged boot failure (boot error 70), never a silent fallback (R16) */
        fprintf(stderr, "[ff7] no room for the game's memory: %zu host hole(s) in the guest window leave no free gap of "
                        "128 MB below 0x%08X\n", nh, top);
        return -1;
    }
    *alo = bl.arena_lo; *ahi = bl.arena_hi; *vlo = bl.vm_lo; *vhi = bl.vm_hi;
    if (brc == 1)
        fprintf(stderr, "[ff7] [0x%08X,0x%08X) holds a host hole: game memory moved to [0x%08X,0x%08X)\n",
                FF7_ARENA_LO, FF7_VM_HI, *alo, *vhi);
    else
        fprintf(stderr, "[ff7] %zu host hole(s) in the guest window, none in [0x%08X,0x%08X): the usual layout\n", nh,
                FF7_ARENA_LO, FF7_VM_HI);
    return 0;
#endif
    FILE *f = fopen("/proc/self/maps", "r");
    if (!f) return 0;
    /* the occupied ranges below FF7_LAYOUT_MAX */
    static ff7_range occ[1024];
    size_t n = 0;
    char line[512];
    while (fgets(line, sizeof line, f) && n < 1024) {
        unsigned long long a, b;
        if (sscanf(line, "%llx-%llx", &a, &b) != 2 || a >= FF7_LAYOUT_MAX) continue;
        occ[n].lo = (uint32_t)a; occ[n].hi = (uint32_t)(b < FF7_LAYOUT_MAX ? b : FF7_LAYOUT_MAX); n++;
    }
    fclose(f);
    ff7_layout l;
    const int rc = ff7_layout_pick(occ, n, FF7_LAYOUT_MAX, ffnx_guest_static_base(), &l);
    if (rc < 0) {
        fprintf(stderr, "[ff7] no room for the game's memory: [0x%08X,0x%08X) is in use and no free gap of 128 MB is left below 0x%08X\n",
                FF7_ARENA_LO, FF7_VM_HI, FF7_LAYOUT_MAX);
        return -1;
    }
    *alo = l.arena_lo; *ahi = l.arena_hi; *vlo = l.vm_lo; *vhi = l.vm_hi;
    if (rc == 1)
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
    {   /* how much of its memory the game took: what the sizes in ff7_layout.h are chosen by */
        uint32_t lo, hi, top, largest;
        guest_alloc_arena(&lo, &hi);
        guest_alloc_most(&top, &largest);
        fprintf(stderr, "[ff7] game memory: the arena was used up to %.1f of %u MB, largest block %.1f MB; VirtualAlloc up to %.1f MB\n",
                top / 1048576.0, (hi - lo) >> 20, largest / 1048576.0, ff7_virtual_most() / 1048576.0);
    }
    fprintf(stderr, "[ff7] teardown done after %lld ms\n", boot_ms() - t0);
    fflush(stderr);
    if (g_teardown_end) g_teardown_end();
}

static atomic_int g_game_started;
static int g_path_index = -1;   /* FF7_PATH_INDEX (default on; 0 off), read once at boot */

int ff7_boot_game_started(void) { return atomic_load(&g_game_started); }

int ff7_boot_and_run(const char *game_dir) {
    const long long t0 = ff7_boot_t0 = boot_ms();
    if (chdir(game_dir) != 0) {
        perror("[ff7] chdir to game dir");
        return FF7_BOOT_ERR_GAME_DIR;
    }
    ff7_install_crash_handler();
    ff7_start_watchdog();
    /* The path index (src/hle/ff7_path_index.h): the game folder's listings kept in memory, so a lookup of a file that
     * is not there costs no card round trip. Before the mods load: their cache joins it as a root (Task 5). It logs
     * its own "on"/"off" line. */
    {
        const char *e = getenv("FF7_PATH_INDEX");
        g_path_index = !(e && !strcmp(e, "0"));
        if (e && *e && strcmp(e, "0") && strcmp(e, "1"))
            fprintf(stderr, "[paths] FF7_PATH_INDEX=%s not understood (0 off, 1 on): on\n", e);
        char root[1024];
        ff7_pathindex_init(g_path_index, getcwd(root, sizeof root) ? root : "", NULL);
    }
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
#ifndef RECOMP_FLAT_MEMORY
    for (int i = 0; i < g_nhold_arena; i++) if (guest_alloc_hold(g_hold_arena[i].lo, g_hold_arena[i].hi) != 0) return FF7_BOOT_ERR_MEMORY;
    for (int i = 0; i < g_nhold_vm; i++) if (ff7_virtual_hold(g_hold_vm[i].lo, g_hold_vm[i].hi) != 0) return FF7_BOOT_ERR_MEMORY;
#endif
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
    ff7_world_native_install();   /* after hext and FFNx: what they hooked or patched is theirs */
    ff7_field_native_install();
    fprintf(stderr, "[ff7] start: mods %lld ms, game image %lld ms, mod patches %lld ms, FFNx %lld ms\n",
            t_mods - t0, t_image - t_mods, t_hext - t_image, boot_ms() - t_hext);
    fprintf(stderr, "[ff7] calling lifted entry 0x%08X\n", recomp_host_entry());
    atomic_store(&g_game_started, 1);
    uint32_t rc = recomp_host_run();
    fprintf(stderr, "[ff7] entry returned 0x%08X\n", rc);
    return (int)rc;
}
