/*
 * ff7_savestate.c - save states: the whole running game, saved and loaded at a frame
 * boundary (docs/SAVESTATES.md).
 *
 * The safe point is the top of FFNx's per-frame core loop (ff7_core_game_loop calls
 * ff7_savestate_frame first): no game-mode code is on the host stack there, so the C call
 * chain is the same whenever a state is saved or loaded and the guest state alone
 * describes the game. A state holds:
 *   - the guest registers, flags and x87 stack;
 *   - guest memory: the exe's .data/.bss, FFNx's static block, every allocated range of the
 *     heap arena (the guest stack included) and the VirtualAlloc regions;
 *   - the host-side bookkeeping that memory depends on: the heap's free list, the
 *     VirtualAlloc table, the DirectSound voices, the open file handles, the guest cwd;
 *   - whatever the FFNx port registers (ff7_savestate_hooks: its graphics/audio state).
 * Saving copies all of it at the safe point and compresses/writes it on a worker thread;
 * loading reads/decompresses on a worker and applies it at the next safe point.
 *
 * Buttons: Select+L1 quick save, Select+R1 quick load (src/android keeps those from the game).
 * Files: <files>/savestates/quick.ff7s (+ .bak of the previous one).
 */
#define _GNU_SOURCE
#include <ctype.h>
#include <errno.h>
#include "ff7_rename.h"
#include "ff7_fclose.h"
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <zlib.h>
#ifdef __APPLE__
#include <dlfcn.h>
#include <mach-o/getsect.h>
#endif
#include "recomp_types.h"
#include "guest_alloc.h"
#include "win32hle.h"
#include "ff7_hle.h"
#include "ff7_com.h"
#include "ff7_paths.h"
#include "ff7_savestate.h"
#include "mods.h"

#define SS_MAGIC   "FF7RSS\x1a\x01"
#define SS_VERSION 3   /* 3: records the graphics settings (R_CONFIG) */
#define IMG_DATA_LO 0x007BA000u          /* ff7_en .data/.bss */
#define IMG_DATA_HI 0x00F51000u
/* M4b-R45: the menu archive's name in .data ("menu/menu_us.lgp" in ff7_en.exe 1.02; FFNx's French, German and
 * Spanish data patches write menu_fr, menu_gm, menu_sp), its NUL and the padding before "wm/world_us.lgp". */
#define SS_LANG_VA  0x007BAA84u
#define SS_LANG_LEN 20u
#define FFNX_STATIC_LO 0x6B000000u       /* src/ffnx_port/ffnx_guest_static.cpp: its usual place */
#define FFNX_STATIC_SIZE 0x10000u

enum { R_CPU = 1, R_MEM, R_FREE, R_VREGIONS, R_DSOUND, R_FILES, R_CWD, R_HOOK, R_CONFIG, R_SHIMS, R_END = 0xFFFF };

typedef struct {
    uint32_t eax, ecx, edx, ebx, esp, ebp, esi, edi;
    uint32_t flag_k, flag_a, flag_b, flag_cf;
    double st[8];
    int64_t st_i64[8];
    int32_t fp_top;
    uint16_t fpu_cw, pad;
    uint32_t fs_base, gs_base;
    uint64_t host_depth;                 /* bytes of host stack in use at the safe point */
} ss_cpu;

/* How deep the host stack is here: the same call chain gives the same depth, so a state is
 * only applied where it was taken from (the flip of the game's own frame loop, not a flip
 * some nested loading loop made).
 * The top it is measured from: the game thread's entry frame where the platform records it
 * (ff7_savestate_set_stack_top: the Switch's game_thread, the headless runner's main), so the
 * depth is the same launch to launch whatever lies above that frame (argv, the environment);
 * otherwise the thread's stack end (Android, as before). */
static uint64_t g_depth_now;            /* measured at the top of ff7_savestate_frame */
static uintptr_t g_stack_top;           /* ff7_savestate_set_stack_top */
void ff7_savestate_set_stack_top(const void *frame) {
    g_stack_top = (uintptr_t)frame;
    fprintf(stderr, "[savestate] host stack depths are measured from the game thread's entry frame\n");
}
static uint64_t host_depth_at(void *frame) {
    static uintptr_t top;
    if (!top) top = g_stack_top;
    if (!top) {
#if defined(__APPLE__)
        top = (uintptr_t)pthread_get_stackaddr_np(pthread_self());   /* the stack's high end */
#elif defined(__SWITCH__)
        /* Horizon has no pthread_getattr_np, and svcGetInfo's stack region is the process's, not
         * this thread's: without the recorded entry frame (nx_main.c's game_thread sets it) the
         * depth is unknown, and states are applied without the depth check, said once. */
        static int logged;
        if (!logged) { logged = 1; fprintf(stderr, "[ff7] savestate: host stack depth unavailable on Horizon (no entry frame recorded); the depth check is skipped\n"); }
#else
        pthread_attr_t a;
        void *base; size_t size;
        if (pthread_getattr_np(pthread_self(), &a) == 0) {
            if (pthread_attr_getstack(&a, &base, &size) == 0) top = (uintptr_t)base + size;
            pthread_attr_destroy(&a);
        }
#endif
    }
    return top > (uintptr_t)frame ? (uint64_t)(top - (uintptr_t)frame) : 0;
}
static uint64_t host_depth(void) { return g_depth_now; }

/* ---- the build a state was made by ---------------------------------------------------------
 * A state holds host function VAs and the host stack depth of the build that made it, so it is
 * only loaded by that build (M3-R7): its id is the version (git describe, FF7NX_VERSION from
 * src/nx/CMakeLists.txt and tests/headless/CMakeLists.txt) and a hash of the running code, which
 * also tells apart two builds of one version (a -dirty tree, a configure that was not rerun). */
#ifndef FF7NX_VERSION
#define FF7NX_VERSION "unversioned"
#endif
#if defined(__SWITCH__)
/* libounce's switch.ld: the NRO's code runs from __start__ up to the read-only data.
 * PROVISIONAL until Q-M3-4: that [__start__, __rodata_start) is the whole code and only code (the
 * hash changes with a build and with nothing else); the console's build-id lines confirm it. */
extern const uint8_t __start__[] __attribute__((visibility("hidden")));
extern const uint8_t __rodata_start[] __attribute__((visibility("hidden")));
#endif
int ff7_savestate_image_text(const void **lo, size_t *n) {
#if defined(__SWITCH__)
    *lo = __start__;
    *n = (size_t)(__rodata_start - __start__);
    return 1;
#elif defined(__APPLE__)
    Dl_info i;
    unsigned long size = 0;
    if (!dladdr((const void *)&ff7_savestate_image_text, &i) || !i.dli_fbase) return 0;
    uint8_t *p = getsectiondata((const struct mach_header_64 *)i.dli_fbase, "__TEXT", "__text", &size);
    if (!p || !size) return 0;
    *lo = p;
    *n = (size_t)size;
    return 1;
#else
    (void)lo; (void)n;
    return 0;
#endif
}

/* 64 bits over the code, four lanes at a time (tens of ms for the ~150 MB lift). */
static uint64_t text_hash(const uint8_t *p, size_t n) {
    const uint64_t K = 0x9E3779B97F4A7C15ull;
#define SS_ROTL(x, r) (((x) << (r)) | ((x) >> (64 - (r))))
    uint64_t a = n, b = ~(uint64_t)n, c = K, d = K ^ n, w[4];
    size_t i = 0;
    for (; i + 32 <= n; i += 32) {
        memcpy(w, p + i, 32);
        a = SS_ROTL((a ^ w[0]) * K, 31); b = SS_ROTL((b ^ w[1]) * K, 31);
        c = SS_ROTL((c ^ w[2]) * K, 31); d = SS_ROTL((d ^ w[3]) * K, 31);
    }
    for (; i < n; i++) a = SS_ROTL((a ^ p[i]) * K, 31);
    uint64_t h = a ^ SS_ROTL(b, 13) ^ SS_ROTL(c, 29) ^ SS_ROTL(d, 47);
#undef SS_ROTL
    h ^= h >> 33; h *= 0xFF51AFD7ED558CCDull; h ^= h >> 33; h *= 0xC4CEB9FE1A85EC53ull; h ^= h >> 33;
    return h;
}

static char g_build[64];                 /* < sizeof ss_header.build, so a header holds all of it */
static pthread_mutex_t g_build_lock = PTHREAD_MUTEX_INITIALIZER;
const char *ff7_savestate_build_id(void) {
    pthread_mutex_lock(&g_build_lock);
    if (!g_build[0]) {
#ifdef __ANDROID__
        /* as before: Android loads states from other builds with a note (its shim keys are
         * function names, which hold across builds) */
        snprintf(g_build, sizeof g_build, "%s", __DATE__ " " __TIME__);
#else
        const void *lo;
        size_t n;
        struct timespec t0, t1;
        clock_gettime(CLOCK_MONOTONIC, &t0);
        if (ff7_savestate_image_text(&lo, &n)) {
            const unsigned long long h = (unsigned long long)text_hash((const uint8_t *)lo, n);
            clock_gettime(CLOCK_MONOTONIC, &t1);
            snprintf(g_build, sizeof g_build, "%.40s text %016llx", FF7NX_VERSION, h);
            fprintf(stderr, "[savestate] build id \"%s\" (%.1f MB of code hashed in %.0f ms)\n", g_build, n / 1048576.0,
                    (t1.tv_sec - t0.tv_sec) * 1e3 + (t1.tv_nsec - t0.tv_nsec) / 1e6);
        } else {
            snprintf(g_build, sizeof g_build, "%.40s %s", FF7NX_VERSION, __DATE__ " " __TIME__);
            fprintf(stderr, "[savestate] build id \"%s\" (where the code is is not known here: no code hash)\n", g_build);
        }
#endif
    }
    pthread_mutex_unlock(&g_build_lock);
    return g_build;
}
static const char *build_id(void) { return ff7_savestate_build_id(); }

/* The guard: a state from another build is refused before anything is touched. Off on Android
 * (see above); FF7_SAVESTATE_ANY_BUILD=1 turns it off elsewhere, said once. */
static int build_guard(void) {
#ifdef __ANDROID__
    return 0;
#else
    static int on = -1;
    if (on < 0) {
        const char *e = getenv("FF7_SAVESTATE_ANY_BUILD");
        on = !(e && !strcmp(e, "1"));
        if (!on) fprintf(stderr, "[savestate] FF7_SAVESTATE_ANY_BUILD=1: the build check is off (another build's shim keys are still refused: a key embeds its build id)\n");
    }
    return on;
#endif
}

typedef struct {
    char magic[8];
    uint32_t version, header_size;
    char build[64];
    int64_t saved_at;
    int32_t mode;
    uint32_t raw_size;                   /* the uncompressed record stream */
    char label[64];                      /* the slot ("slot3") */
    char location[48];                   /* where in the game, for the slot lists */
    uint32_t play_seconds;               /* the game's play-time counter */
} ss_header;

/* ---- a growing byte buffer ---------------------------------------------------------------- */
typedef struct { uint8_t *p; size_t n, cap; } buf_t;
static int buf_put(buf_t *b, const void *d, size_t n) {
    if (b->n + n > b->cap) {
        size_t c = b->cap ? b->cap : (64u << 20);
        while (c < b->n + n) c *= 2;
        uint8_t *q = realloc(b->p, c);
        if (!q) return -1;
        b->p = q; b->cap = c;
    }
    memcpy(b->p + b->n, d, n);
    b->n += n;
    return 0;
}
static int rec(buf_t *b, uint32_t id, const void *d, uint32_t n) {
    uint32_t h[2] = { id, n };
    return buf_put(b, h, sizeof h) || (n && buf_put(b, d, n));
}
static int rec_mem(buf_t *b, uint32_t lo, uint32_t hi) {
    if (hi <= lo) return 0;
    uint32_t h[3] = { R_MEM, (hi - lo) + 4, lo };
    return buf_put(b, h, sizeof h) || buf_put(b, G2H(lo), hi - lo);
}

/* rec_mem for the committed runs of [lo,hi) only: a VirtualAlloc reservation is committed per
 * MEM_COMMIT, and the rest is not mapped (base memory). Flat: all of it. */
static int rec_mem_committed(buf_t *b, uint32_t lo, uint32_t hi) {
#ifdef RECOMP_FLAT_MEMORY
    return rec_mem(b, lo, hi);
#else
    const uint32_t pg = 0x1000;
    for (uint32_t p = lo; p < hi; ) {
        if (!guest_mem_committed(p, p + pg)) { p += pg; continue; }
        uint32_t q = p + pg;
        while (q < hi && guest_mem_committed(q, q + pg)) q += pg;
        if (rec_mem(b, p, q < hi ? q : hi)) return -1;
        p = q;
    }
    return 0;
#endif
}

/* ---- hooks (the FFNx port's state) ------------------------------------------------------- */
#define MAX_HOOKS 16
static const ff7_savestate_hook *g_hooks[MAX_HOOKS];
static int g_nhooks;
void ff7_savestate_register(const ff7_savestate_hook *h) { if (g_nhooks < MAX_HOOKS) g_hooks[g_nhooks++] = h; }

/* Optional, from the FFNx port (weak: the headless runner has none). */
__attribute__((weak)) int ff7_ss_driver_mode(void) { return -1; }
__attribute__((weak)) int ff7_ss_can_save(const char **why) { (void)why; return 1; }
__attribute__((weak)) int ff7_ss_can_load(int saved_mode, const char **why) { (void)saved_mode; (void)why; return 1; }
__attribute__((weak)) void ff7_ss_notify(const char *msg) { (void)msg; }
__attribute__((weak)) void ff7_achievements_reset(void) {}   /* src/ffnx_port/achievements.cpp */
/* The settings a state depends on (FFNx's frame-rate and widescreen patches change code and
 * data layouts): a state is only loaded under the same ones. */
__attribute__((weak)) void ff7_ss_config(char *out, unsigned n) { if (n) out[0] = 0; }
/* Where the FFNx port's guest static block is (it moves where its usual place is taken, #36). */
__attribute__((weak)) uint32_t ffnx_guest_static_base(void) { return FFNX_STATIC_LO; }
__attribute__((weak)) void ff7_ss_location(char *out, unsigned n, uint32_t *play_seconds) { if (n) out[0] = 0; *play_seconds = 0; }
/* The settings a state must match: FFNx's graphics settings, and the guest arena when it is
 * not at its usual place (ff7_boot.c moves it on devices with a large Java heap, and where the holes of a heap-backed window
 * leave no other way). At its usual place with a hole in it (Switch 1), nothing is said: a state does not depend on it. */
static void ss_config(char *out, unsigned n) {
    ff7_ss_config(out, n);
    uint32_t lo, hi;
    guest_alloc_arena(&lo, &hi);
    size_t l = strlen(out);
    if (lo != FF7_ARENA_LO && l < n) snprintf(out + l, n - l, ", memory at 0x%08X", lo);
    const uint32_t st = ffnx_guest_static_base();
    l = strlen(out);
    if (st != FFNX_STATIC_LO && l < n) snprintf(out + l, n - l, ", FFNx block at 0x%08X", st);
}
/* Set once ff7_savestate_shutdown begins: the game's on-screen notes are being torn down, so a
 * job finishing during the exit only logs (M3 Task 6 fix round 1). */
static int g_shutting_down;
static void notify(const char *msg) {
    fprintf(stderr, "[savestate] %s\n", msg);
    fflush(stderr);
    if (!__atomic_load_n(&g_shutting_down, __ATOMIC_ACQUIRE)) ff7_ss_notify(msg);
}

/* FFNx's static block exists only when FFNx is linked and has set it up. Without it (the
 * headless runner) nothing is there to save, and in base memory nothing commits it, so reading
 * it faults: the state then has no record for it (a load needs none). Logged once. */
static int ffnx_static_saved(uint32_t st) {
    const char *why = NULL;
#ifndef FF7_WITH_FFNX
    why = "FFNx is not linked";
#elif !defined(RECOMP_FLAT_MEMORY)
    if (!guest_mem_committed(st, st + FFNX_STATIC_SIZE)) why = "it is not committed in the guest window";
#endif
    if (!why) return 1;
    static int said;
    if (!said) { said = 1; fprintf(stderr, "[savestate] FFNx static block [0x%08X,+0x%X) not saved: %s\n", st, FFNX_STATIC_SIZE, why); }
    return 0;
}

/* ---- paths --------------------------------------------------------------------------------- */
static char g_dir[1024];
static void ss_paths(void) {
    if (g_dir[0]) return;
    const char *e = getenv("FF7_SAVESTATE_DIR");   /* runners and tests: states somewhere else */
    if (e && *e) {
        snprintf(g_dir, sizeof g_dir, "%s", e);
        mkdir(g_dir, 0775);
        fprintf(stderr, "[savestate] FF7_SAVESTATE_DIR: states in %s\n", g_dir);
        return;
    }
    /* the process runs in <files>/game */
    if (ff7_paths_parent(g_dir, sizeof g_dir, "savestates") != 0) {
        /* no absolute place is known: the relative folder is inside game/, which is where a state
         * would otherwise land unannounced */
        snprintf(g_dir, sizeof g_dir, "savestates");
        fprintf(stderr, "[savestate] cannot find the folder beside game/: states go in ./savestates (inside the game folder)\n");
    }
    mkdir(g_dir, 0775);
}

/* ---- what a state may name (M3 Task 6 fix round 1) ------------------------------------------ */
#ifndef RECOMP_FLAT_MEMORY
#define SS_GUEST_LIMIT guest_mem_window_size()   /* the window granted (Switch 1's heap backend: 0x6C000000) */
#else
#define SS_GUEST_LIMIT 0x100000000ull       /* flat: any 32-bit VA, but no range wraps */
#endif
int ff7_savestate_guest_range_ok(uint32_t va, uint64_t size) { return (uint64_t)va + size <= SS_GUEST_LIMIT; }

/* "sdmc:/..." (Horizon), "usb:/...": a device of two or more characters, then ":/" */
static int ss_device_prefix(const char *s) {
    size_t k = 0;
    while (isalnum((unsigned char)s[k]) || s[k] == '_' || s[k] == '-') k++;
    return k >= 2 && s[k] == ':' && s[k + 1] == '/';
}
/* A host absolute path ("/...", "sdmc:/..."). */
static int ss_absolute(const char *s) { return s[0] == '/' || ss_device_prefix(s); }
static int ss_under(const char *path, const char *root) {
    size_t k = strlen(root);
    while (k > 1 && root[k - 1] == '/') k--;
#ifdef __ANDROID__
    /* shared storage ignores case, and FFNx lower-cases some paths it builds from its base
     * directory (src/hle/ff7_paths.c hle_host_path) */
    return k > 1 && !strncasecmp(path, root, k) && path[k] == '/';
#else
    return k > 1 && !strncmp(path, root, k) && path[k] == '/';
#endif
}
/* A mode that cannot change the file: the HLE's "rb" and FFNx's "rb"/"r". Everything else may write. */
static int ss_mode_readonly(const char *mode) { return mode && (!strcmp(mode, "rb") || !strcmp(mode, "r")); }
/* Under the game folder (the process's cwd: a relative path is) or the save-state folder; a
 * read-only open also under the mods/ and modcache/ folders beside game/ (M3-R26/R28: the HLE
 * records the host path after the mod overlay, <files>/mods/<mod>/... for a folder mod and
 * <files>/modcache/<mod>/... for an .iro archive's extracted entry; reading a mod's file can
 * change nothing, writing there is never what the game does). */
static int ss_in_roots(const char *p, int readonly) {
    if (!ss_absolute(p)) return 1;
    char root[1024];
    if (getcwd(root, sizeof root) && ss_under(p, root)) return 1;
    ss_paths();
    if (ss_absolute(g_dir) && ss_under(p, g_dir)) return 1;   /* a relative g_dir is inside game/ */
    if (!readonly) return 0;
    static const char *const mod_dirs[] = { "mods", "modcache" };
    for (size_t i = 0; i < sizeof mod_dirs / sizeof mod_dirs[0]; i++)
        if (ff7_paths_parent(root, sizeof root, mod_dirs[i]) == 0 && ss_absolute(root) && ss_under(p, root)) return 1;
    return 0;
}
/* M3-R25. The path is checked twice: as written (the HLE's reopen opens it as it is), and as the
 * game's mapping turns it into a host path (FFNx's reopen goes through ffnx_fopen ->
 * hle_host_path), without the mod overlay: a mapped path under the game folder may open the file
 * a mod puts in its place, which the installed mods choose, not the state. The mapping joins
 * relative paths to the running game's working directory; the state's own (R_CWD) passes this
 * same check, so the reopen's join stays inside too. `mode` is the open mode ("rb", "r": read-only,
 * which may also name a file under mods/ or modcache/ beside game/; NULL or any other: writable). */
int ff7_savestate_file_allowed(const char *path, const char *mode, const char **why) {
    if (!path || !path[0]) { *why = "an empty path"; return 0; }
    for (const char *s = path; *s;) {
        const char *e = s;
        while (*e && *e != '/' && *e != '\\') e++;
        if (e - s == 2 && s[0] == '.' && s[1] == '.') { *why = "a path through \"..\""; return 0; }
        s = *e ? e + 1 : e;
    }
    /* a ':' only as a guest drive letter ("C:") or a host device prefix ("sdmc:/"): any other
     * names a device ("sdmc:\\x", "C:\\FF7\\sdmc:\\x") */
    const char *dev = ss_device_prefix(path) ? strchr(path, ':') : NULL;
    for (const char *c = strchr(path, ':'); c; c = strchr(c + 1, ':'))
        if (c != dev && !(c == path + 1 && isalpha((unsigned char)path[0]))) { *why = "a path with a device (':') inside"; return 0; }
    const int ro = ss_mode_readonly(mode);
    if (!ss_in_roots(path, ro)) { *why = "a path outside the game and save-state folders"; return 0; }
    char mapped[1024];
    ff7_host_path_no_mods(path, mapped, sizeof mapped);
    if (!mapped[0]) { *why = "a path the game's mapping refuses"; return 0; }
    if (!ss_in_roots(mapped, ro)) { *why = "a path that maps outside the game and save-state folders"; return 0; }
    return 1;
}
/* "iro:/<folder>/<entry>", as the mod overlay names a file it reads from its archive in place (src/mods/iro_device.hpp): two
 * parts or more, none empty, "." or "..", no backslash and no second ':'. */
static int ss_iro_path(const char *p) {
    if (strncmp(p, "iro:/", 5)) return 0;
    int before = 0;                          /* parts before this one */
    for (const char *s = p + 5;; s++, before++) {
        const size_t n = strcspn(s, "/\\:");
        if (!n || (n <= 2 && s[0] == '.' && s[n - 1] == '.')) return 0;
        s += n;
        if (!*s) return before > 0;
        if (*s != '/') return 0;
    }
}
/* The modes the HLE's CreateFileA opens with (win32hle kernel32_ext.c); a load reopens "wb+" as
 * "rb+", never emptying the file. */
static int hle_mode_ok(const char *m) { return !strcmp(m, "rb") || !strcmp(m, "rb+") || !strcmp(m, "wb+"); }

#define SS_SLOTS 10
static int g_cur = 1;                     /* the slot the buttons use (savestates/current.txt) */
static int slot_number(const char *slot) {
    if (!slot || !*slot || !strcmp(slot, "quick") || !strcmp(slot, "current")) return g_cur;
    if (!strncmp(slot, "slot", 4)) slot += 4;
    int n = atoi(slot);
    return n >= 1 && n <= SS_SLOTS ? n : 0;
}
static void slot_path(const char *slot, char *out, size_t n) {
    ss_paths();
    int k = slot_number(slot);
    if (k) snprintf(out, n, "%s/slot%02d.ff7s", g_dir, k);
    else snprintf(out, n, "%s/%s.ff7s", g_dir, slot);   /* a named slot (scripts) */
}
static void save_current(void) {
    char p[1100];
    ss_paths();
    snprintf(p, sizeof p, "%s/current.txt", g_dir);
    FILE *f = fopen(p, "wb");
    if (f) { fprintf(f, "%d\n", g_cur); ff7_fclose_written(f); }
}
/* Once: the current slot, and the old single quick state becomes slot 1. */
static void slots_init(void) {
    static int done;
    if (done) return;
    done = 1;
    ss_paths();
    char p[1100], q[1100];
    snprintf(p, sizeof p, "%s/current.txt", g_dir);
    FILE *f = fopen(p, "rb");
    if (f) { int k = 0; if (fscanf(f, "%d", &k) == 1 && k >= 1 && k <= SS_SLOTS) g_cur = k; fclose(f); }
    snprintf(p, sizeof p, "%s/quick.ff7s", g_dir);
    snprintf(q, sizeof q, "%s/slot01.ff7s", g_dir);
    if (access(p, F_OK) == 0 && access(q, F_OK) != 0) rename(p, q);
}

/* ---- host functions by name -----------------------------------------------------------------
 * The numbers game memory holds for the host's functions (see shims_pair below), each with its
 * name: a load finds the running game's number by name (#133, upstream 3c8ea04). Native function
 * pointers ("host:%p") are left out: src/ffnx_port/shim_ids.cpp records those. */
#define SHIM_LO 0x7F000000u
#define SHIM_N  2048u                    /* MAX_SHIMS, win32hle/host_lite.c */
extern const char *hle_name(uint32_t va);

static int shims_record(buf_t *b) {
    buf_t t = { 0 };
    int r = 0;
    for (uint32_t i = 1; i < SHIM_N && !r; i++) {
        const char *nm = hle_name(SHIM_LO + 16u * i);
        if (!nm) break;                                  /* numbered without gaps */
        if (!strncmp(nm, "host", 4) && strchr(nm, ':')) continue;
        const uint16_t k[2] = { (uint16_t)i, (uint16_t)strlen(nm) };
        r = buf_put(&t, k, sizeof k) || buf_put(&t, nm, k[1]);
    }
    if (!r) r = rec(b, R_SHIMS, t.p, (uint32_t)t.n);
    free(t.p);
    return r;
}

/* ---- capture -------------------------------------------------------------------------------- */
static int capture(buf_t *b) {
    ss_cpu c;
    memset(&c, 0, sizeof c);
    c.eax = g_eax; c.ecx = g_ecx; c.edx = g_edx; c.ebx = g_ebx; c.esp = g_esp; c.ebp = g_ebp; c.esi = g_esi; c.edi = g_edi;
    c.flag_k = g_flag_k; c.flag_a = g_flag_a; c.flag_b = g_flag_b; c.flag_cf = g_flag_cf;
    for (int i = 0; i < 8; i++) { c.st[i] = g_st[i]; c.st_i64[i] = g_st_i64[i]; }
    c.fp_top = g_fp_top; c.fpu_cw = g_fpu_cw; c.fs_base = g_fs_base; c.gs_base = g_gs_base;
    c.host_depth = host_depth();
    if (rec(b, R_CPU, &c, sizeof c)) return -1;
    char cfg[96];
    ss_config(cfg, sizeof cfg);
    if (rec(b, R_CONFIG, cfg, (uint32_t)strlen(cfg))) return -1;

    if (rec_mem(b, IMG_DATA_LO, IMG_DATA_HI)) return -1;
    const uint32_t st = ffnx_guest_static_base();
    if (ffnx_static_saved(st) && rec_mem(b, st, st + FFNX_STATIC_SIZE)) return -1;

    /* the heap: everything between the free ranges (under the allocator lock) */
    uint32_t lo, hi;
    guest_alloc_arena(&lo, &hi);
    uint32_t nf = guest_alloc_free_ranges(NULL, 0);
    uint32_t *fr = malloc(sizeof(uint32_t) * 2 * (nf + 1) + 16);
    if (!fr) return -1;
    nf = guest_alloc_free_ranges(fr, nf);
    uint32_t at = lo;
    for (uint32_t i = 0; i < nf; i++) {
        if (rec_mem(b, at, fr[2 * i])) { free(fr); return -1; }
        at = fr[2 * i] + fr[2 * i + 1];
    }
    if (rec_mem(b, at, hi)) { free(fr); return -1; }
    {   /* the free list itself, and the live byte count */
        buf_t t = { 0 };
        uint64_t live = guest_alloc_live_bytes();
        if (buf_put(&t, &live, 8) || buf_put(&t, fr, sizeof(uint32_t) * 2 * nf) || rec(b, R_FREE, t.p, (uint32_t)t.n)) { free(t.p); free(fr); return -1; }
        free(t.p);
    }
    free(fr);

    uint32_t vr[2 * 1024];
    int nv = ff7_virtual_regions(vr, 1024);
    if (rec(b, R_VREGIONS, vr, (uint32_t)(sizeof(uint32_t) * 2 * nv))) return -1;
    for (int i = 0; i < nv; i++) if (rec_mem_committed(b, vr[2 * i], vr[2 * i] + vr[2 * i + 1])) return -1;

    {
        unsigned n = ff7_dsound_state_size();
        void *v = malloc(n);
        if (!v) return -1;
        ff7_dsound_state_save(v);
        int r = rec(b, R_DSOUND, v, n);
        free(v);
        if (r) return -1;
    }
    {   /* open files: slot, mode, position, path */
        buf_t t = { 0 };
        for (int i = 0; i < hle_file_slots(); i++) {
            char path[512], mode[8];
            long pos;
            if (!hle_file_info(i, path, sizeof path, mode, &pos)) continue;
            int32_t slot = i;
            int64_t p64 = pos;
            uint32_t len = (uint32_t)strlen(path);
            if (buf_put(&t, &slot, 4) || buf_put(&t, mode, 8) || buf_put(&t, &p64, 8) || buf_put(&t, &len, 4) || buf_put(&t, path, len)) { free(t.p); return -1; }
        }
        int r = rec(b, R_FILES, t.p, (uint32_t)t.n);
        free(t.p);
        if (r) return -1;
    }
    {
        const char *cwd = ff7_guest_cwd();
        if (rec(b, R_CWD, cwd ? cwd : "", cwd ? (uint32_t)strlen(cwd) : 0)) return -1;
    }
    for (int i = 0; i < g_nhooks; i++) {
        buf_t t = { 0 };
        uint32_t nlen = (uint32_t)strlen(g_hooks[i]->name);
        if (buf_put(&t, &nlen, 4) || buf_put(&t, g_hooks[i]->name, nlen)) { free(t.p); return -1; }
        if (g_hooks[i]->save && g_hooks[i]->save(g_hooks[i]->ctx, (ff7_ss_writer)buf_put, &t)) { free(t.p); return -1; }
        int r = rec(b, R_HOOK, t.p, (uint32_t)t.n);
        free(t.p);
        if (r) return -1;
    }
    if (shims_record(b)) return -1;
    return rec(b, R_END, NULL, 0);
}

/* ---- restore ---------------------------------------------------------------------------- */
/* Everything this build must accept, before anything is touched. It commits, writes and frees
 * nothing (M3 Task 6): a refused state leaves the running game exactly as it was. (files_ok may
 * unpack a mod's file into the mod cache, as any open of it would.) */
static int g_test_skip_stack;            /* ff7_savestate_test_validate: not at the safe point */
/* A record whose shape this build cannot apply safely: said, and the state refused. */
static int refuse_rec(const char *rec, const char *reason, const char **why) {
    static char msg[256];
    fprintf(stderr, "[savestate] refused: %s %s\n", rec, reason);
    snprintf(msg, sizeof msg, "damaged (%s: %s)", rec, reason);
    *why = msg;
    return -1;
}
/* Every (start, size) pair of a free-list or region record inside guest memory. */
static int ranges_ok(const uint8_t *d, uint32_t len) {
    for (uint32_t q = 0; q + 8 <= len; q += 8) {
        uint32_t r[2];
        memcpy(r, d + q, 8);
        if (!ff7_savestate_guest_range_ok(r[0], r[1])) return 0;
    }
    return 1;
}
/* The state reads a mod's archive in place, and that file cannot be opened now: said by the archive's name, with the reason. */
static int refuse_mod(const char *iro, const char *reason, const char **why) {
    static char msg[256];
    const int n = (int)strcspn(iro + 5, "/");
    fprintf(stderr, "[savestate] refused: R_FILES names a mod's file that cannot be opened now (\"%s\")\n", iro);
    snprintf(msg, sizeof msg, "it uses a file of the mod \"%.*s\", %s", n < 80 ? n : 80, iro + 5, reason);
    *why = msg;
    return -1;
}
/* R_FILES: slot, mode[8], position, path length, path; each entry whole, its mode one the HLE
 * opens with, its path under the game or save-state folder, or a mod's file read in place (iro:/, only to read) that the
 * mods loaded now have. ff7_mods_path_now is asked for a copy's path too: what has to be unpacked for the reopen is unpacked
 * here, before the load holds the heap's lock. (A copy that cannot be made here is no refusal if the state names the copy: the
 * reopen then tries it once more, under that lock.) */
static int files_ok(const uint8_t *d, uint32_t len, const char **why) {
    size_t q = 0;
    while (q < len) {
        if (len - q < 24) return refuse_rec("R_FILES", "ends inside an entry", why);
        int32_t slot; char mode[8]; uint32_t plen;
        memcpy(&slot, d + q, 4); memcpy(mode, d + q + 4, 8); memcpy(&plen, d + q + 20, 4);
        if (plen > len - q - 24) return refuse_rec("R_FILES", "has a path past the record's end", why);
        if (!memchr(mode, 0, sizeof mode)) return refuse_rec("R_FILES", "has a mode without a NUL", why);
        if (!hle_mode_ok(mode)) return refuse_rec("R_FILES", "has a mode the game does not open files with", why);
        if (slot < 0 || slot >= hle_file_slots()) return refuse_rec("R_FILES", "names a file handle slot out of range", why);
        if (plen == 0 || plen >= 512 || memchr(d + q + 24, 0, plen)) return refuse_rec("R_FILES", "has an empty, overlong or NUL-holding path", why);
        char path[512], reason[200];
        const char *r = NULL;
        memcpy(path, d + q + 24, plen);
        path[plen] = 0;
        const int ro = ss_mode_readonly(mode), iro = ro && ss_iro_path(path);
        if (!iro && !ff7_savestate_file_allowed(path, mode, &r)) {
            snprintf(reason, sizeof reason, "names %s (\"%.120s\")", r, path);
            return refuse_rec("R_FILES", reason, why);
        }
        char now[1024];                      /* (longer than a file handle's path, 512: to tell the two reasons apart) */
        const char *at_now = ro ? ff7_mods_path_now(path, now, sizeof now) : NULL;
        if (iro && !at_now) return refuse_mod(path, "which is off, gone or changed (or the SD card is full)", why);
        if (iro && strlen(at_now) >= 512) return refuse_mod(path, "whose path is too long as a copy on the SD card", why);
        q += 24 + (size_t)plen;
    }
    return 0;
}
/* R_CWD: the guest working directory every later relative open joins (M3-R25): the same rule
 * as an open file's path; empty is the game folder itself. */
static int cwd_ok(const uint8_t *d, uint32_t len, const char **why) {
    if (!len) return 0;
    if (len >= 512) return refuse_rec("R_CWD", "is too long", why);
    if (memchr(d, 0, len)) return refuse_rec("R_CWD", "holds a NUL", why);
    char cwd[512], reason[200];
    const char *r = NULL;
    memcpy(cwd, d, len);
    cwd[len] = 0;
    if (ff7_savestate_file_allowed(cwd, NULL, &r)) return 0;
    snprintf(reason, sizeof reason, "names %s (\"%.120s\")", r, cwd);
    return refuse_rec("R_CWD", reason, why);
}
/* M4b-R45: the game's language. A state holds the LGP archives' tables of contents (they live in the guest heap), not
 * the archives: those are host files this run opened at boot for its own language (FFNx's multilanguage init opens
 * fflevel.lgp, menu_fr.lgp, world_fr.lgp, ... in French), behind the same handles in every language. A state made in
 * another language then reads its fields at the other archive's offsets, and the next field load crashed (a SIGSEGV
 * in fread on the Mac, a data abort on the console; upstream records no language and would crash the same way). The
 * menu archive's name in .data, which every state holds, tells the languages apart: no record and no format change,
 * so states already on a card are covered. The names are the launcher's (src/launcher/core/game_install.cpp). */
static const char *lang_name(const char *menu) {
    static const char *const names[][2] = {
        { "menu/menu_us.lgp", "English" }, { "menu/menu_fr.lgp", "Fran\xC3\xA7" "ais" },
        { "menu/menu_gm.lgp", "Deutsch" }, { "menu/menu_sp.lgp", "Espa\xC3\xB1ol" },
    };
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++)
        if (!strcmp(menu, names[i][0])) return names[i][1];
    return NULL;
}
/* The name at `b` (up to its NUL), printable ASCII only, for the log and lang_name. */
static void lang_archive(const uint8_t *b, char out[SS_LANG_LEN + 1]) {
    size_t i = 0;
    for (; i < SS_LANG_LEN && b[i]; i++) out[i] = b[i] >= 0x20 && b[i] < 0x7F ? (char)b[i] : '?';
    out[i] = 0;
}
static int lang_check(const uint8_t *p, size_t n, const char **why) {
    const uint8_t *saved = NULL;
    for (size_t at = 0; at + 8 <= n && !saved;) {   /* the state's .data range holding the name */
        uint32_t id, len, va;
        memcpy(&id, p + at, 4); memcpy(&len, p + at + 4, 4);
        if (id == R_END || len > n - at - 8) break;
        if (id == R_MEM && len >= 4) {
            memcpy(&va, p + at + 8, 4);
            if (va <= SS_LANG_VA && (uint64_t)SS_LANG_VA + SS_LANG_LEN <= (uint64_t)va + (len - 4))
                saved = p + at + 12 + (SS_LANG_VA - va);
        }
        at += 8 + len;
    }
    if (!saved) return 0;   /* none: the checks after this one refuse a damaged state */
    const uint8_t *now = G2H(SS_LANG_VA);
    const size_t ls = strnlen((const char *)saved, SS_LANG_LEN), ln = strnlen((const char *)now, SS_LANG_LEN);
    if (ls == ln && !memcmp(saved, now, ls)) return 0;
    char was[SS_LANG_LEN + 1], is[SS_LANG_LEN + 1];
    lang_archive(saved, was);
    lang_archive(now, is);
    const char *lw = lang_name(was), *li = lang_name(is);
    fprintf(stderr, "[savestate] refused: made in %s (%s), the game runs in %s (%s)\n", lw ? lw : "another language",
            strncmp(was, "menu/", 5) ? was : was + 5, li ? li : "another language", strncmp(is, "menu/", 5) ? is : is + 5);
    static char msg[160];
    if (lw) snprintf(msg, sizeof msg, "This save state was made with the game in %s. Set the language back to %s to load it.", lw, lw);
    else snprintf(msg, sizeof msg, "This save state was made with the game in another language. Set the language back to the one it was made in to load it.");
    *why = msg;
    return -1;
}
/* A state's settings (ss_config): how long the graphics settings are, before the memory's places. */
static size_t config_graphics(const char *s, size_t n) {
    static const char *const place[] = { ", memory at ", ", FFNx block at " };
    for (size_t i = 0; i < n; i++)
        for (int k = 0; k < 2; k++)
            if (n - i >= strlen(place[k]) && !memcmp(s + i, place[k], strlen(place[k]))) return i;
    return n;
}
/* Guest [va, va+size) lies over a block of the host's in this session's window (guest_mem_holes). */
static int over_hole(uint32_t va, uint64_t size) {
    gm_hole h[GUEST_MEM_MAX_HOLES];
    size_t n = guest_mem_holes(h, GUEST_MEM_MAX_HOLES);
    if (n > GUEST_MEM_MAX_HOLES) n = GUEST_MEM_MAX_HOLES;
    for (size_t i = 0; i < n; i++) if (va < h[i].hi && va + size > h[i].lo) return 1;
    return 0;
}
/* The game's memory goes around the host's block in the window (Switch 1; ff7_boot.c), which lies elsewhere in each new
 * process. A state does not say where it was; one whose memory in use lies where the block is now cannot be put back here. */
static int refuse_hole(uint32_t va, uint32_t size, const char **why) {
    fprintf(stderr, "[savestate] refused: its memory [0x%08X,+0x%X) lies over the host's in this session\n", va, size);
    *why = "it needs memory that is taken in this session; close the software, start it again and load it";
    return -1;
}
/* The settings the state was made under, before anything else of it: with another memory layout the guest stack lies elsewhere, and
 * with other graphics settings anything may, and the records' own checks would name such a symptom (one that a load waits
 * 10 s for to pass) and not the reason. */
static int config_check(const uint8_t *p, size_t n, const char **why) {
    for (size_t at = 0; at + 8 <= n;) {
        uint32_t id, len;
        memcpy(&id, p + at, 4); memcpy(&len, p + at + 4, 4);
        if (id == R_END || len > n - at - 8) return 0;   /* none, or damaged: said by the checks after this one */
        if (id != R_CONFIG) { at += 8 + len; continue; }
        /* loading under other frame-rate / widescreen settings crashes the game */
        static char msg[200];
        const char *was = (const char *)(p + at + 8);
        char now[96];
        ss_config(now, sizeof now);
        if (len == strlen(now) && !memcmp(was, now, len)) return 0;
        const size_t wg = config_graphics(was, len), ng = config_graphics(now, strlen(now));
        if (wg == ng && !memcmp(was, now, ng)) {   /* the graphics settings are the same: where the memory lies differs */
            fprintf(stderr, "[savestate] refused: made with another memory layout (\"%.*s\"; now \"%s\")\n", (int)len, was, now);
            *why = "it was made with another memory layout; save it again in this one";
            return -1;
        }
        snprintf(msg, sizeof msg, "saved with other graphics settings (%.*s; now %s)", (int)(len < 64 ? len : 64), was, now);
        *why = msg;
        return -1;
    }
    return 0;
}
/* The pairs (address, size) of a list as the game's memory gives it: rising, apart, not empty, on `align`, inside [lo, hi). A list
 * that is not could hand out memory twice, or memory that is not the game's. */
static int list_ok(const uint8_t *d, uint32_t len, uint32_t align, uint32_t lo, uint32_t hi) {
    uint64_t at = lo;
    for (uint32_t q = 0; q + 8 <= len; q += 8) {
        uint32_t r[2];
        memcpy(r, d + q, 8);
        if (r[0] < at || !r[1] || ((r[0] | r[1]) & (align - 1)) || (uint64_t)r[0] + r[1] > hi) return 0;
        at = (uint64_t)r[0] + r[1];
    }
    return 1;
}
static int validate(const ss_header *h, const uint8_t *p, size_t n, const char **why) {
    if (build_guard() && strncmp(h->build, build_id(), sizeof h->build)) {
        fprintf(stderr, "[savestate] refused: made by build \"%.*s\"; this is \"%s\"\n", (int)sizeof h->build, h->build, build_id());
        *why = "it was made by another build of FF7 Recomp; save the state again in this one";
        return -1;
    }
    /* before every record's own check: a state from the other language must say so, not fail on a symptom of it (an
       unknown shim key: the French text wrappers are host functions an English run never makes) */
    if (lang_check(p, n, why)) return -1;
    if (config_check(p, n, why)) return -1;
    size_t at = 0;
    int have_config = 0;
    while (at + 8 <= n) {
        uint32_t id, len;
        memcpy(&id, p + at, 4); memcpy(&len, p + at + 4, 4);
        if (at + 8 + len > n) { *why = "damaged (truncated)"; return -1; }
        if (id == R_CPU) {
            ss_cpu c;
            if (len != sizeof c) { *why = "another build (layout changed)"; return -1; }
            memcpy(&c, p + at + 8, sizeof c);
            if (g_test_skip_stack) { /* the test's own call, off the safe point */ }
            else if (c.esp != g_esp) { *why = "the game is somewhere a state cannot be loaded (guest stack differs)"; return -1; }
            else if (c.host_depth != host_depth()) { *why = "the game is somewhere a state cannot be loaded (host stack differs)"; return -1; }
        }
#ifndef RECOMP_FLAT_MEMORY
        if (id == R_MEM) {   /* base memory: every range inside the guest window (flat: as before, unchecked) */
            uint32_t va = 0;
            if (len >= 4) memcpy(&va, p + at + 8, 4);
            if (len < 4 || (uint64_t)va + (len - 4) > guest_mem_window_size()) { *why = "damaged (a range outside guest memory)"; return -1; }
            if (over_hole(va, len - 4)) return refuse_hole(va, len - 4, why);
        }
#endif
        if (id == R_FREE) {   /* the live byte count, then (start, size) pairs */
            if (len < 8 || (len - 8) % 8) return refuse_rec("R_FREE", "has a length that is not 8 + 8n", why);
            if (!ranges_ok(p + at + 16, len - 8)) return refuse_rec("R_FREE", "has a range outside guest memory", why);
            uint32_t alo, ahi;
            guest_alloc_arena(&alo, &ahi);
            if (!list_ok(p + at + 16, len - 8, 16, alo, ahi)) return refuse_rec("R_FREE", "is not a list of the arena's free memory", why);
            uint32_t *fr = malloc(len);   /* aligned; len is over 0 */
            if (!fr) { *why = "not enough memory"; return -1; }
            memcpy(fr, p + at + 16, len - 8);
            const int fits = guest_alloc_fits(fr, (len - 8) / 8);
            free(fr);
            /* memory in use over the host's: its R_MEM record came first and was refused there, so this list has none for it */
            if (!fits) return refuse_rec("R_FREE", "names memory in use that no record holds", why);
        }
        if (id == R_VREGIONS) {
            if (len % 8) return refuse_rec("R_VREGIONS", "has a length that is not a multiple of 8", why);
            if (!ranges_ok(p + at + 8, len)) return refuse_rec("R_VREGIONS", "has a range outside guest memory", why);
            uint32_t vlo, vhi;
            ff7_virtual_range(&vlo, &vhi);
            if (len > 8 * 1024 || !list_ok(p + at + 8, len, 0x10000u, vlo, vhi)) return refuse_rec("R_VREGIONS", "is not a list of VirtualAlloc regions", why);
            for (uint32_t q = 0; q < len; q += 8) {
                uint32_t r[2];
                memcpy(r, p + at + 8 + q, 8);
                if (!ff7_virtual_fits(r, 1)) return refuse_hole(r[0], r[1], why);
            }
        }
        if (id == R_FILES && files_ok(p + at + 8, len, why)) return -1;
        if (id == R_CWD && cwd_ok(p + at + 8, len, why)) return -1;
        if (id == R_DSOUND && len != ff7_dsound_state_size()) { *why = "another build (sound layout changed)"; return -1; }
        if (id == R_HOOK) {   /* a hook's data this run cannot apply (an unknown shim key, M3-R19) refuses the state */
            uint32_t nlen = 0;
            if (len >= 4) memcpy(&nlen, p + at + 8, 4);
            if (len < 4 || nlen > len - 4) { *why = "damaged (a hook record)"; return -1; }
            for (int i = 0; i < g_nhooks; i++)
                if (g_hooks[i]->check && strlen(g_hooks[i]->name) == nlen && !memcmp(g_hooks[i]->name, p + at + 12, nlen) &&
                    g_hooks[i]->check(g_hooks[i]->ctx, p + at + 12 + nlen, len - 4 - nlen, why) != 0)
                    return -1;
        }
        if (id == R_CONFIG) have_config = 1;   /* looked at already: config_check */
        if (id == R_END) {
            /* states from before the settings were recorded: their settings are unknown */
            if (!have_config) { *why = "from an older version (save it again)"; return -1; }
            return 0;
        }
        at += 8 + len;
    }
    *why = "damaged (no end)";
    return -1;
}

/* Once the state is known good, right before apply: in base memory a range it holds may lie
 * where the running game has not committed guest memory (the heap commits as it grows). Commit
 * them before shims_pair reads the running game's bytes there and apply copies the state's over
 * them. A commit only adds zeroed pages, so one that fails leaves the running game as it was. */
static int commit_ranges(const uint8_t *p, size_t n, const char **why) {
#ifndef RECOMP_FLAT_MEMORY
    for (size_t at = 0; at + 8 <= n;) {
        uint32_t id, len, va;
        memcpy(&id, p + at, 4); memcpy(&len, p + at + 4, 4);
        if (id == R_END) break;
        if (id == R_MEM && len >= 4) {
            memcpy(&va, p + at + 8, 4);
            if (guest_mem_commit(va, va + (len - 4)) != 0) {
                fprintf(stderr, "[savestate] cannot commit guest memory [0x%08X,+0x%X) for the state\n", va, len - 4);
                *why = "not enough memory for the state's guest memory";
                return -1;
            }
        }
        at += 8 + len;
    }
#else
    (void)p; (void)n; (void)why;
#endif
    return 0;
}

/* The state's CPU record (for the log when a load is refused). */
static int cpu_record(const uint8_t *p, size_t n, ss_cpu *out) {
    size_t at = 0;
    while (at + 8 <= n) {
        uint32_t id, len;
        memcpy(&id, p + at, 4); memcpy(&len, p + at + 4, 4);
        if (at + 8 + len > n) return 0;
        if (id == R_CPU && len == sizeof *out) { memcpy(out, p + at + 8, sizeof *out); return 1; }
        if (id == R_END) return 0;
        at += 8 + len;
    }
    return 0;
}

/* ---- host functions in game memory ---------------------------------------------------------
 * The game's imports and FFNx's own functions (the driver table, COM vtables, callbacks) sit in
 * game memory as made-up addresses, 0x7F000000 + 16 * the order they were first used in. Another
 * build, or other mods, have other numbers, so a state from there called the wrong function on
 * its first frame (GitHub #74: begin_scene reached load_group). Both moments hold most of them at
 * the same places: pair the state's with the running game's, take each one's usual
 * partner, and renumber the state's. That fails for what sits in the heap when the two runs'
 * heaps differ (GitHub #133: a state saved in English loaded in French, sound calls then reached
 * the next methods along), so the names the state recorded decide first, and for states without
 * them the COM vtables are recognised by their length. (Upstream 3c8ea04's form, unchanged but
 * for where it sits: the fork's COM vtables are guest pointers through H2G, src/hle/ff7_com.c.) */
#define SHIM_CAND 4
static int shim_index(uint32_t v) {
    return v > SHIM_LO && v < SHIM_LO + 16 * SHIM_N && !(v & 15) ? (int)((v - SHIM_LO) >> 4) : -1;
}
static uint16_t g_shim_to[SHIM_N];       /* the state's number -> the running game's (0 = unknown) */
static uint32_t g_shim_fixed;            /* cells renumbered */

static uint16_t g_shim_sure[SHIM_N];     /* as g_shim_to, known by name or by vtable */

/* From R_SHIMS: the state's names. 1 = the state has them. */
static int shims_by_name(const uint8_t *d, uint32_t len) {
    char nm[256];
    for (uint32_t q = 0; q + 4 <= len;) {
        uint16_t k[2];
        memcpy(k, d + q, 4);
        q += 4;
        if (q + k[1] > len) break;
        if (k[0] < SHIM_N && k[1] < sizeof nm) {
            memcpy(nm, d + q, k[1]);
            nm[k[1]] = 0;
            const int to = shim_index(hle_resolve(nm));
            if (to > 0) g_shim_sure[k[0]] = (uint16_t)to;
        }
        q += k[1];
    }
    return 1;
}

/* A state without names: a vtable in its heap is a run of consecutive numbers (its methods were
 * registered together), as long as the interface has methods. */
static void shims_by_vtable(const uint8_t *mem, uint32_t size) {
    for (uint32_t o = 0; o + 4 <= size;) {
        uint32_t v, run = 0;
        memcpy(&v, mem + o, 4);
        const int first = shim_index(v);
        if (first < 0) { o += 4; continue; }
        while (o + 4 * run + 4 <= size) {
            memcpy(&v, mem + o + 4 * run, 4);
            if (shim_index(v) != first + (int)run) break;
            run++;
        }
        const ff7_com_method *m, *hit = NULL;
        int cnt, same = 0;
        for (int i = 0; (m = ff7_com_interface(i, &cnt)) != NULL; i++)
            if (run >= 5 && (uint32_t)cnt == run) { hit = m; same++; }
        if (same == 1)
            for (uint32_t i = 0; i < run; i++) {
                const int to = shim_index(hle_resolve(hit[i].name));
                if (to > 0) g_shim_sure[first + i] = (uint16_t)to;
            }
        o += 4 * run;
    }
}

static int shims_pair(const uint8_t *p, size_t n) {   /* before anything is overwritten; 1 = they differ */
    struct cand { uint16_t to; uint32_t votes; };
    struct cand (*c)[SHIM_CAND] = calloc(SHIM_N, sizeof *c);
    memset(g_shim_to, 0, sizeof g_shim_to);
    memset(g_shim_sure, 0, sizeof g_shim_sure);
    g_shim_fixed = 0;
    if (!c) return 0;
    ff7_dsound_register();                /* the state may hold sound buffers before this run made one */
    {
        uint32_t lo, hi;
        int named = 0;
        guest_alloc_arena(&lo, &hi);
        for (int pass = 0; pass < 2 && !named; pass++)
            for (size_t at = 0; at + 8 <= n;) {
                uint32_t id, len, va;
                memcpy(&id, p + at, 4); memcpy(&len, p + at + 4, 4);
                if (id == R_END) break;
                if (!pass && id == R_SHIMS) named = shims_by_name(p + at + 8, len);
                if (pass && id == R_MEM && len > 4) {
                    memcpy(&va, p + at + 8, 4);
                    if (va >= lo && va < hi && !(va & 3)) shims_by_vtable(p + at + 12, len - 4);
                }
                at += 8 + len;
            }
    }
    for (size_t at = 0; at + 8 <= n;) {
        uint32_t id, len;
        memcpy(&id, p + at, 4); memcpy(&len, p + at + 4, 4);
        if (id == R_END) break;
        if (id == R_MEM && len >= 8) {
            uint32_t va, s, now;
            memcpy(&va, p + at + 8, 4);
            for (uint32_t o = (4 - (va & 3)) & 3; o + 8 <= len; o += 4) {
                memcpy(&s, p + at + 12 + o, 4);
                int from = shim_index(s);
                if (from < 0) continue;
                memcpy(&now, G2H(va + o), 4);
                int to = shim_index(now);
                if (to < 0 || !hle_name(now)) continue;
                for (int k = 0; k < SHIM_CAND; k++) {
                    if (c[from][k].votes && c[from][k].to != to) continue;
                    c[from][k].to = (uint16_t)to;
                    c[from][k].votes++;
                    break;
                }
            }
        }
        at += 8 + len;
    }
    int differ = 0;
    for (uint32_t i = 0; i < SHIM_N; i++) {
        uint32_t best = 0;
        for (int k = 0; k < SHIM_CAND; k++) if (c[i][k].votes > best) { best = c[i][k].votes; g_shim_to[i] = c[i][k].to; }
    }
    free(c);
    for (uint32_t i = 0; i < SHIM_N; i++) if (g_shim_sure[i]) g_shim_to[i] = g_shim_sure[i];
    /* a number seen only where the running game has something else: what its neighbours say */
    for (uint32_t i = 1; i < SHIM_N; i++) {
        if (g_shim_to[i]) continue;
        uint32_t lo = i - 1, hi = i + 1;
        while (lo && !g_shim_to[lo]) lo--;
        while (hi < SHIM_N && !g_shim_to[hi]) hi++;
        if (!lo || hi >= SHIM_N) continue;
        int dl = (int)g_shim_to[lo] - (int)lo, dh = (int)g_shim_to[hi] - (int)hi;
        int to = (int)i + dl;
        if (dl == dh && to > 0 && hle_name(SHIM_LO + 16u * (uint32_t)to)) g_shim_to[i] = (uint16_t)to;
    }
    for (uint32_t i = 0; i < SHIM_N; i++) if (g_shim_to[i] && g_shim_to[i] != i) differ = 1;
    return differ;
}

static void shims_renumber(uint32_t va, uint32_t size) {
    for (uint32_t a = (va + 3) & ~3u; a + 4 <= va + size; a += 4) {
        uint32_t v;
        memcpy(&v, G2H(a), 4);
        int from = shim_index(v);
        if (from < 0 || !g_shim_to[from] || g_shim_to[from] == from) continue;
        v = SHIM_LO + 16u * g_shim_to[from];
        memcpy(G2H(a), &v, 4);
        g_shim_fixed++;
    }
}

static int g_test_poison;                /* FF7_SAVESTATE_TEST: fill the state's ranges first */
static void test_poison(const uint8_t *p, size_t n);

static void apply(const uint8_t *p, size_t n) {
    for (int i = 0; i < g_nhooks; i++) if (g_hooks[i]->before_load) g_hooks[i]->before_load(g_hooks[i]->ctx);
    guest_alloc_lock();
    const int renumber = shims_pair(p, n);
    if (g_test_poison) test_poison(p, n);
    size_t at = 0;
    while (at + 8 <= n) {
        uint32_t id, len;
        memcpy(&id, p + at, 4); memcpy(&len, p + at + 4, 4);
        const uint8_t *d = p + at + 8;
        switch (id) {
        case R_CPU: {
            ss_cpu c;
            memcpy(&c, d, sizeof c);
            g_eax = c.eax; g_ecx = c.ecx; g_edx = c.edx; g_ebx = c.ebx; g_esp = c.esp; g_ebp = c.ebp; g_esi = c.esi; g_edi = c.edi;
            g_flag_k = c.flag_k; g_flag_a = c.flag_a; g_flag_b = c.flag_b; g_flag_cf = c.flag_cf;
            for (int i = 0; i < 8; i++) { g_st[i] = c.st[i]; g_st_i64[i] = c.st_i64[i]; }
            g_fp_top = c.fp_top; g_fpu_cw = c.fpu_cw; g_fs_base = c.fs_base; g_gs_base = c.gs_base;
            break;
        }
        case R_MEM: {
            uint32_t va;
            memcpy(&va, d, 4);
            memcpy(G2H(va), d + 4, len - 4);   /* committed by commit_ranges() in base memory */
            if (renumber) shims_renumber(va, len - 4);
            break;
        }
        case R_FREE: {
            uint64_t live;
            if (len < 8 || (len - 8) % 8) break;   /* validate() refuses it; never reached */
            {   /* diagnostics: is this the heap layout the running game has? */
                uint32_t ncur = guest_alloc_free_ranges(NULL, 0);
                uint32_t *cur = malloc(sizeof(uint32_t) * 2 * (ncur + 1));
                if (cur) {
                    ncur = guest_alloc_free_ranges(cur, ncur);
                    uint32_t nsav = (len - 8) / 8, same = 0;
                    const uint32_t *sav = (const uint32_t *)(d + 8);
                    for (uint32_t i = 0; i < nsav && i < ncur; i++) { if (sav[2*i] != cur[2*i] || sav[2*i+1] != cur[2*i+1]) break; same++; }
                    fprintf(stderr, "[savestate] heap: %u free ranges saved, %u now, first %u identical", nsav, ncur, same);
                    if (same < nsav && same < ncur)
                        fprintf(stderr, " (first difference: saved 0x%08X+0x%X, now 0x%08X+0x%X)", sav[2*same], sav[2*same+1], cur[2*same], cur[2*same+1]);
                    fprintf(stderr, "\n");
                    free(cur);
                }
            }
            memcpy(&live, d, 8);
            uint32_t nf = (len - 8) / 8;
            uint32_t *fr = malloc(sizeof(uint32_t) * 2 * (nf + 1));
            if (fr) { memcpy(fr, d + 8, sizeof(uint32_t) * 2 * nf); guest_alloc_set_free_ranges(fr, nf, live); free(fr); }
            break;
        }
        case R_VREGIONS: ff7_virtual_set_regions((const uint32_t *)d, (int)(len / 8)); break;
        case R_DSOUND: ff7_dsound_state_restore(d); break;
        case R_FILES: {
            int keep[256] = { 0 };
            size_t q = 0;
            while (q + 24 <= len) {   /* the shape, modes and paths were checked by validate() */
                int32_t slot; char mode[8]; int64_t pos; uint32_t plen;
                memcpy(&slot, d + q, 4); memcpy(mode, d + q + 4, 8); memcpy(&pos, d + q + 12, 8); memcpy(&plen, d + q + 20, 4);
                if (plen > len - q - 24) break;
                mode[7] = 0;
                char path[512];
                uint32_t c = plen < sizeof path - 1 ? plen : (uint32_t)sizeof path - 1;
                memcpy(path, d + q + 24, c);
                path[c] = 0;
                /* a mod's file: where it is now, in its archive or as its copy; else (its mod is off) the state's own path */
                char now[512];
                const char *at_now = ss_mode_readonly(mode) ? ff7_mods_path_now(path, now, sizeof now) : NULL;
                if (!at_now) at_now = path;
                if (!hle_file_reopen(slot, at_now, mode, (long)pos))
                    fprintf(stderr, "[savestate] could not reopen %s (handle slot %d)\n", at_now, slot);
                if (slot >= 0 && slot < 256) keep[slot] = 1;
                q += 24 + plen;
            }
            for (int i = 0; i < hle_file_slots() && i < 256; i++)
                if (!keep[i] && hle_file_info(i, NULL, 0, NULL, NULL)) hle_file_reopen(i, NULL, NULL, 0);
            break;
        }
        case R_CWD: {
            char cwd[512];
            uint32_t c = len < sizeof cwd - 1 ? len : (uint32_t)sizeof cwd - 1;
            memcpy(cwd, d, c);
            cwd[c] = 0;
            ff7_restore_guest_cwd(cwd);
            break;
        }
        case R_HOOK: {
            uint32_t nlen;
            memcpy(&nlen, d, 4);
            for (int i = 0; i < g_nhooks; i++)
                if (strlen(g_hooks[i]->name) == nlen && !memcmp(g_hooks[i]->name, d + 4, nlen) && g_hooks[i]->restore)
                    g_hooks[i]->restore(g_hooks[i]->ctx, d + 4 + nlen, len - 4 - nlen);
            break;
        }
        }
        if (id == R_END) break;
        at += 8 + len;
    }
    if (g_shim_fixed) fprintf(stderr, "[savestate] %u host function pointers renumbered (another build or other mods)\n", g_shim_fixed);
    guest_alloc_unlock();
    for (int i = 0; i < g_nhooks; i++) if (g_hooks[i]->after_load) g_hooks[i]->after_load(g_hooks[i]->ctx);
}

/* ---- files ----------------------------------------------------------------------------------- */

static int write_file(const char *path, const ss_header *h, const uint8_t *raw, size_t n, const char **why) {
    char tmp[1100], bak[1100];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    snprintf(bak, sizeof bak, "%s.bak", path);
    FILE *f = fopen(tmp, "wb");
    if (!f) { *why = "cannot create the file"; return -1; }
    int ok = fwrite(h, sizeof *h, 1, f) == 1;
    z_stream z;
    memset(&z, 0, sizeof z);
    ok = ok && deflateInit(&z, 1) == Z_OK;
    static uint8_t out[1 << 20];
    z.next_in = (Bytef *)raw;
    z.avail_in = 0;
    size_t left = n;
    int flush = Z_NO_FLUSH;
    while (ok) {
        if (!z.avail_in && left) { uInt c = left > (1u << 30) ? (1u << 30) : (uInt)left; z.avail_in = c; left -= c; }
        flush = left || z.avail_in ? Z_NO_FLUSH : Z_FINISH;
        z.next_out = out; z.avail_out = sizeof out;
        int r = deflate(&z, flush);
        if (r == Z_STREAM_ERROR) { ok = 0; break; }
        size_t have = sizeof out - z.avail_out;
        if (have && fwrite(out, 1, have, f) != have) { ok = 0; break; }
        if (r == Z_STREAM_END) break;
    }
    deflateEnd(&z);
    ok = (ff7_fclose_written(f) == 0) && ok;
    if (!ok) { remove(tmp); *why = "cannot write the file (disk full?)"; return -1; }
    /* Horizon's rename does not overwrite: ff7_replace_keep_bak (src/host/ff7_rename.h) */
    if (ff7_replace_keep_bak(tmp, path, bak) != 0) { remove(tmp); *why = "cannot replace the file"; return -1; }
    return 0;
}

static uint8_t *read_file(const char *path, ss_header *h, size_t *n, const char **why) {
    FILE *f = fopen(path, "rb");
    if (!f) { *why = "empty slot"; return NULL; }
    if (fread(h, sizeof *h, 1, f) != 1 || memcmp(h->magic, SS_MAGIC, 8) || h->version != SS_VERSION || h->header_size != sizeof *h) {
        fclose(f); *why = "not a save state of this version"; return NULL;
    }
    uint8_t *raw = malloc(h->raw_size ? h->raw_size : 1);
    if (!raw) { fclose(f); *why = "not enough memory"; return NULL; }
    z_stream z;
    memset(&z, 0, sizeof z);
    inflateInit(&z);
    static uint8_t in[1 << 20];
    z.next_out = raw; z.avail_out = h->raw_size;
    int r = Z_OK;
    while (r != Z_STREAM_END) {
        if (!z.avail_in) { z.avail_in = (uInt)fread(in, 1, sizeof in, f); z.next_in = in; if (!z.avail_in) break; }
        r = inflate(&z, Z_NO_FLUSH);
        if (r != Z_OK && r != Z_STREAM_END) break;
    }
    inflateEnd(&z);
    fclose(f);
    if (r != Z_STREAM_END || z.total_out != h->raw_size) { free(raw); *why = "damaged"; return NULL; }
    *n = h->raw_size;
    return raw;
}

/* ---- the worker and the frame hook ----------------------------------------------------------- */
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static int g_busy;                        /* a save or load is in flight */
static int g_want_save, g_want_load;      /* requests for the next safe point */
static char g_slot[32] = "quick";
static uint8_t *g_loaded;                 /* a read state waiting for the safe point */
static struct timespec g_wait_since;      /* a load waiting for the game's own frame loop */
static size_t g_loaded_n;
static ss_header g_loaded_h;
static int g_quiet;                       /* the job in flight: ff7_savestate_request_quiet's (set with g_busy) */
static void notify_ok(const char *msg) {  /* that it goes well */
    if (!g_quiet) { notify(msg); return; }
    fprintf(stderr, "[savestate] %s\n", msg);
    fflush(stderr);
}
/* The job's thread (M3 Task 6): joined, not detached. g_busy lets one job run at a time, so the
 * next request joins the previous thread, which has returned or is about to; the exit joins the
 * last one (ff7_savestate_shutdown, bounded). */
static pthread_t g_worker;
static int g_worker_live;                 /* g_worker was made and is not joined yet */
static int g_worker_running;              /* its function has not returned yet (g_lock) */

typedef struct { char path[1100]; ss_header h; uint8_t *raw; size_t n; } job_t;

static void worker_done(void) { pthread_mutex_lock(&g_lock); g_worker_running = 0; pthread_mutex_unlock(&g_lock); }

static void *save_worker(void *arg) {
    job_t *j = arg;
    const char *why = NULL;
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    int rc = write_file(j->path, &j->h, j->raw, j->n, &why);
    clock_gettime(CLOCK_MONOTONIC, &t1);
    char msg[256];
    if (rc) snprintf(msg, sizeof msg, "Could not save the state: %s", why);
    else snprintf(msg, sizeof msg, "State saved (%.0f MB, %.1f s)", j->n / 1048576.0,
                  (t1.tv_sec - t0.tv_sec) + (t1.tv_nsec - t0.tv_nsec) / 1e9);
    if (rc) notify(msg);
    else notify_ok(msg);
    free(j->raw);
    free(j);
    pthread_mutex_lock(&g_lock); g_busy = 0; pthread_mutex_unlock(&g_lock);
    worker_done();
    return NULL;
}

static void *load_worker(void *arg) {
    job_t *j = arg;
    const char *why = NULL;
    size_t n = 0;
    ss_header h;
    uint8_t *raw = read_file(j->path, &h, &n, &why);
    if (!raw) {
        char msg[256];
        snprintf(msg, sizeof msg, "Cannot load the state: %s", why);
        notify(msg);
        pthread_mutex_lock(&g_lock); g_busy = 0; pthread_mutex_unlock(&g_lock);
    } else {
        pthread_mutex_lock(&g_lock);
        g_loaded = raw; g_loaded_n = n; g_loaded_h = h; g_want_load = 1;
        pthread_mutex_unlock(&g_lock);
    }
    free(j);
    worker_done();
    return NULL;
}

/* The previous job's thread: it has returned, or is about to (it cleared g_busy last).
 * g_worker and g_worker_live are taken under g_lock (a request may come off the game thread,
 * M3 Task 11), and the join runs outside it: the thread locks g_lock on its way out. */
static void join_worker(const char *when) {
    pthread_mutex_lock(&g_lock);
    const int live = g_worker_live;
    const pthread_t t = g_worker;
    g_worker_live = 0;
    pthread_mutex_unlock(&g_lock);
    if (!live) return;
    const int rc = pthread_join(t, NULL);
    if (rc) fprintf(stderr, "[savestate] %s: joining the previous save/load thread failed (rc %d)\n", when, rc);
}

static void start(void *(*fn)(void *), job_t *j) {
    join_worker("a new save/load");
    pthread_mutex_lock(&g_lock);
    g_worker_running = 1;
    const int rc = pthread_create(&g_worker, NULL, fn, j);   /* the thread waits for g_lock if it needs it */
    if (rc == 0) g_worker_live = 1;
    pthread_mutex_unlock(&g_lock);
    if (rc == 0) return;
    /* no thread: the job runs here (a hitch, but the save or load still happens) */
    fprintf(stderr, "[savestate] pthread_create failed (rc %d): the job runs on this thread\n", rc);
    fn(j);
}

/* The exit (ff7_teardown): a save still being written is given up to SS_EXIT_WAIT_MS to finish
 * (a player who saves and quits keeps the state), then its thread is joined. A thread still
 * running after that is left alone and said so: the exit never waits on it further (the
 * teardown has 15 s in all on the Switch, docs/NX_NOTES.md). */
#define SS_EXIT_WAIT_MS 8000
void ff7_savestate_shutdown(void) {
    __atomic_store_n(&g_shutting_down, 1, __ATOMIC_RELEASE);
    pthread_mutex_lock(&g_lock);
    const int live = g_worker_live;
    pthread_mutex_unlock(&g_lock);
    if (!live) return;
    int running = 1, waited = 0;
    for (; waited <= SS_EXIT_WAIT_MS; waited += 10) {
        pthread_mutex_lock(&g_lock); running = g_worker_running; pthread_mutex_unlock(&g_lock);
        if (!running) break;
        if (waited == 0) fprintf(stderr, "[savestate] exit: a save or load is still working; waiting up to %d ms\n", SS_EXIT_WAIT_MS);
        struct timespec ts = { 0, 10 * 1000000L };
        nanosleep(&ts, NULL);
    }
    if (running) {
        fprintf(stderr, "[savestate] exit: the save/load thread still runs after %d ms: not joined (the exit goes on)\n", SS_EXIT_WAIT_MS);
        return;
    }
    join_worker("exit");
    fprintf(stderr, "[savestate] exit: save/load thread joined%s\n", waited ? " (it finished during the exit)" : "");
    pthread_mutex_lock(&g_lock);
    free(g_loaded); g_loaded = NULL; g_want_load = 0;   /* a state read but not applied: nothing will apply it now */
    pthread_mutex_unlock(&g_lock);
}

/* ---- slots for the menus (M3 Task 11's quick menu) -------------------------------------------- */
int ff7_savestate_slot_info(int slot, ff7_slot_info *out) {
    if (!out) return -1;
    memset(out, 0, sizeof *out);
    if (slot < 1 || slot > SS_SLOTS) return -1;
    slots_init();
    char path[1100];
    snprintf(path, sizeof path, "%s/slot%02d.ff7s", g_dir, slot);
    struct stat st;
    if (stat(path, &st) != 0) return 0;
    out->exists = 1;
    out->mtime = (int64_t)st.st_mtime;
    ss_header h;
    FILE *f = fopen(path, "rb");
    const int ok = f && fread(&h, sizeof h, 1, f) == 1 && !memcmp(h.magic, SS_MAGIC, 8) && h.version == SS_VERSION;
    if (f) fclose(f);
    if (!ok) snprintf(out->label, sizeof out->label, "%s", "from an older version");
    else snprintf(out->label, sizeof out->label, "%.*s", (int)(sizeof out->label - 1), h.location[0] ? h.location : "?");
    return 0;
}
int ff7_savestate_current_slot(void) { slots_init(); return g_cur; }
void ff7_savestate_set_slot(int slot) {
    if (slot < 1 || slot > SS_SLOTS) { fprintf(stderr, "[savestate] set slot %d: not a slot (1-%d); the slot stays %d\n", slot, SS_SLOTS, g_cur); return; }
    slots_init();
    g_cur = slot;
    save_current();
    fprintf(stderr, "[savestate] current slot %d\n", g_cur);
}
int ff7_savestate_path(const char *slot, char *out, size_t n) {
    slots_init();
    slot_path(slot ? slot : "current", out, n);
    return 0;
}

static void slot_note(int k) {
    char path[1100], msg[256], when[32] = "";
    snprintf(path, sizeof path, "%s/slot%02d.ff7s", g_dir, k);
    ss_header h;
    FILE *f = fopen(path, "rb");
    int ok = f && fread(&h, sizeof h, 1, f) == 1 && !memcmp(h.magic, SS_MAGIC, 8) && h.version == SS_VERSION;
    if (f) fclose(f);
    if (!ok) { snprintf(msg, sizeof msg, "Slot %d: %s", k, f ? "from an older version" : "empty"); notify(msg); return; }
    time_t t = (time_t)h.saved_at;
    struct tm tm;
    localtime_r(&t, &tm);
    strftime(when, sizeof when, "%d %b %H:%M", &tm);
    snprintf(msg, sizeof msg, "Slot %d: %s - %u:%02u:%02u - saved %s", k, h.location[0] ? h.location : "?",
             h.play_seconds / 3600, h.play_seconds / 60 % 60, h.play_seconds % 60, when);
    notify(msg);
}

static void request(int load, const char *slot, int quiet) {
    pthread_mutex_lock(&g_lock);
    if (g_busy) { pthread_mutex_unlock(&g_lock); notify("A save or load is still working"); return; }
    g_busy = 1;
    g_quiet = quiet;
    slots_init();
    snprintf(g_slot, sizeof g_slot, "%s", slot ? slot : "quick");
    if (!load) { g_want_save = 1; pthread_mutex_unlock(&g_lock); return; }
    pthread_mutex_unlock(&g_lock);
    job_t *j = calloc(1, sizeof *j);
    slot_path(g_slot, j->path, sizeof j->path);
    notify_ok("Loading state...");
    start(load_worker, j);
}
void ff7_savestate_request(int load, const char *slot) { request(load, slot, 0); }
void ff7_savestate_request_quiet(int load, const char *slot) { request(load, slot, 1); }

/* Buttons: Select+L1 save, Select+R1 load, Select+Left / Select+Right the previous / next slot
 * (XInput BACK 0x20, LB 0x100, RB 0x200, DPAD_LEFT 0x4, DPAD_RIGHT 0x8). */
extern int ff7_platform_pad_buttons(void);
static void poll_buttons(void) {
    static int prev;
    int b = ff7_platform_pad_buttons();
    int pressed = b & ~prev;
    prev = b;
    if (!(b & 0x0020)) return;
    slots_init();
    if (pressed & 0x0100) ff7_savestate_request(0, "current");
    else if (pressed & 0x0200) ff7_savestate_request(1, "current");
    else if (pressed & (0x0004 | 0x0008)) {
        g_cur += (pressed & 0x0008) ? 1 : -1;
        if (g_cur < 1) g_cur = SS_SLOTS;
        if (g_cur > SS_SLOTS) g_cur = 1;
        save_current();
        slot_note(g_cur);
    }
}

/* Tests and scripts: <files>/savestates/cmd holding "save <slot>" or "load <slot>" is done
 * and removed (checked twice a second). */
static void poll_cmd_file(void) {
    static struct timespec last;
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    if ((now.tv_sec - last.tv_sec) * 1000 + (now.tv_nsec - last.tv_nsec) / 1000000 < 500) return;
    last = now;
    char path[1100];
    ss_paths();
    snprintf(path, sizeof path, "%s/cmd", g_dir);
    FILE *f = fopen(path, "rb");
    if (!f) return;
    char line[64] = "", what[16] = "", slot[32] = "quick";
    if (fgets(line, sizeof line, f)) sscanf(line, "%15s %31s", what, slot);
    fclose(f);
    remove(path);
    if (!strcmp(what, "save")) ff7_savestate_request(0, slot);
    else if (!strcmp(what, "load")) ff7_savestate_request(1, slot);
}

/* States applied so far (ff7_savestate_loads_applied); written and read on the game thread. */
static unsigned g_loads_applied;
unsigned ff7_savestate_loads_applied(void) { return g_loads_applied; }

void ff7_savestate_frame(void) {
    g_depth_now = host_depth_at(__builtin_frame_address(0));
    poll_buttons();
    poll_cmd_file();
    pthread_mutex_lock(&g_lock);
    int want_save = g_want_save, want_load = g_want_load;
    g_want_save = 0;
    pthread_mutex_unlock(&g_lock);

    if (want_save) {
        const char *why = NULL;
        if (!ff7_ss_can_save(&why)) {
            char msg[256]; snprintf(msg, sizeof msg, "Cannot save now: %s", why ? why : "busy");
            notify(msg);
            pthread_mutex_lock(&g_lock); g_busy = 0; pthread_mutex_unlock(&g_lock);
            return;
        }
        job_t *j = calloc(1, sizeof *j);
        buf_t b = { 0 };
        guest_alloc_lock();
        int rc = capture(&b);
        guest_alloc_unlock();
        if (rc || !j) {
            free(b.p); free(j);
            notify("Could not save the state: not enough memory");
            pthread_mutex_lock(&g_lock); g_busy = 0; pthread_mutex_unlock(&g_lock);
            return;
        }
        memcpy(j->h.magic, SS_MAGIC, 8);
        j->h.version = SS_VERSION;
        j->h.header_size = sizeof j->h;
        snprintf(j->h.build, sizeof j->h.build, "%s", build_id());
        j->h.saved_at = (int64_t)time(NULL);
        j->h.mode = ff7_ss_driver_mode();
        j->h.raw_size = (uint32_t)b.n;
        snprintf(j->h.label, sizeof j->h.label, "slot%d", slot_number(g_slot));
        ff7_ss_location(j->h.location, sizeof j->h.location, &j->h.play_seconds);
        slot_path(g_slot, j->path, sizeof j->path);
        j->raw = b.p; j->n = b.n;
        fprintf(stderr, "[savestate] saving at host stack depth %llu, guest esp 0x%08X (%s)\n", (unsigned long long)host_depth(), g_esp, j->path);
        notify_ok("Saving state...");
        start(save_worker, j);
        return;
    }
    if (want_load) {
        pthread_mutex_lock(&g_lock);
        uint8_t *raw = g_loaded; size_t n = g_loaded_n; ss_header h = g_loaded_h;
        g_loaded = NULL; g_want_load = 0;
        pthread_mutex_unlock(&g_lock);
        const char *why = NULL;
        char msg[256];
        /* any mode: the safe point is the same flip in every mode (the stack checks in validate()
           hold the rest), and the FFNx hooks rebuild what scene entry would have set up */
        if (!why) ff7_ss_can_load(h.mode, &why);   /* the title screen: before a game is running (#21) */
        if (!why) validate(&h, raw, n, &why);
        if (why && strstr(why, "somewhere a state cannot be loaded")) {
            /* a nested loop (a loading screen, a transition) is flipping: wait for the game's
               own frame loop, up to 10 s */
            struct timespec now;
            clock_gettime(CLOCK_MONOTONIC, &now);
            if (!g_wait_since.tv_sec) g_wait_since = now;
            if (now.tv_sec - g_wait_since.tv_sec < 10) {
                pthread_mutex_lock(&g_lock);
                g_loaded = raw; g_loaded_n = n; g_loaded_h = h; g_want_load = 1;
                pthread_mutex_unlock(&g_lock);
                return;
            }
        }
        g_wait_since.tv_sec = 0;
        /* a state from another version waits like any other, but when it still does not fit,
           the version is the likely reason (its saved stack depth is that build's) */
        if (why && strstr(why, "stack differs")) {
            ss_cpu c;
            if (cpu_record(raw, n, &c))
                fprintf(stderr, "[savestate] stack check: saved host %llu guest 0x%08X, now host %llu guest 0x%08X; built \"%.*s\", now \"%s\"\n",
                        (unsigned long long)c.host_depth, c.esp, (unsigned long long)host_depth(), g_esp, (int)sizeof h.build, h.build, build_id());
        }
        const int other_build = strncmp(h.build, build_id(), sizeof h.build) != 0;
        if (why && strstr(why, "host stack differs") && other_build)
            why = "it was made by another version of FF7Recomp; save the state again in this version";
        if (!why) commit_ranges(raw, n, &why);   /* known good: only now is anything touched */
        if (why) { snprintf(msg, sizeof msg, "Cannot load the state: %s", why); notify(msg); }
        else {
            ss_cpu c;
            if (cpu_record(raw, n, &c))
                fprintf(stderr, "[savestate] loading at host stack depth %llu (saved at %llu), guest esp 0x%08X\n",
                        (unsigned long long)host_depth(), (unsigned long long)c.host_depth, g_esp);
            apply(raw, n);
            g_loads_applied++;
            ff7_achievements_reset();   /* nothing unlocks from the jump itself */
            snprintf(msg, sizeof msg, "State loaded%s", other_build ? " (made by another build)" : "");
            notify_ok(msg);
        }
        free(raw);
        pthread_mutex_lock(&g_lock); g_busy = 0; pthread_mutex_unlock(&g_lock);
    }
}

/* ---- FF7_SAVESTATE_TEST=1: a save state taken at one window base, loaded at another --------
 * The headless runner never reaches the game's frame loop, so the test runs where the run
 * ends: ff7_savestate_test_point() at the graphics-driver stub stop (src/ffnx_bridge). No slot
 * 99 there yet: save it, and its checksum beside it (slot99.sum). Slot 99 present: load it at
 * the same point (same guest and host stack), with every range it holds first filled with
 * 0xA5 so only the state's own bytes can match, and compare the checksum. A state holding
 * only guest addresses loads under any FF7_GUEST_BASE. Exit 96 when it fails. */
static void test_poison(const uint8_t *p, size_t n) {
    for (size_t at = 0; at + 8 <= n;) {
        uint32_t id, len, va;
        memcpy(&id, p + at, 4); memcpy(&len, p + at + 4, 4);
        if (id == R_END) break;
        if (id == R_MEM && len > 4) { memcpy(&va, p + at + 8, 4); memset(G2H(va), 0xA5, len - 4); }
        at += 8 + len;
    }
}

/* crc32 over every range the state holds: its address and size, and the bytes there now
 * (through G2H). -1 when a range is not committed. */
static int test_checksum(const uint8_t *p, size_t n, uint32_t *crc_out, uint32_t *nranges, uint64_t *bytes) {
    uLong crc = crc32(0L, Z_NULL, 0);
    *nranges = 0; *bytes = 0;
    for (size_t at = 0; at + 8 <= n;) {
        uint32_t id, len, va, size;
        memcpy(&id, p + at, 4); memcpy(&len, p + at + 4, 4);
        if (id == R_END) break;
        if (id == R_MEM && len > 4) {
            memcpy(&va, p + at + 8, 4);
            size = len - 4;
#ifndef RECOMP_FLAT_MEMORY
            if (!guest_mem_committed(va, va + size)) {
                fprintf(stderr, "[savestate] test: range [0x%08X,+0x%X) is not committed\n", va, size);
                return -1;
            }
#endif
            crc = crc32(crc, (const Bytef *)&va, 4);
            crc = crc32(crc, (const Bytef *)&size, 4);
            crc = crc32(crc, (const Bytef *)G2H(va), size);
            (*nranges)++; *bytes += size;
        }
        at += 8 + len;
    }
    *crc_out = (uint32_t)crc;
    return 0;
}

/* Where the running game differs from the state before the load (a run is not deterministic:
 * timers, tick counts): the number of differing 4-byte words, and the first few. */
static void test_diff(const uint8_t *p, size_t n) {
    uint64_t words = 0;
    int shown = 0;
    for (size_t at = 0; at + 8 <= n;) {
        uint32_t id, len, va;
        memcpy(&id, p + at, 4); memcpy(&len, p + at + 4, 4);
        if (id == R_END) break;
        if (id == R_MEM && len > 4) {
            memcpy(&va, p + at + 8, 4);
            const uint8_t *sv = p + at + 12, *now = (const uint8_t *)G2H(va);
            for (uint32_t o = 0; o + 4 <= len - 4; o += 4) {
                if (!memcmp(sv + o, now + o, 4)) continue;
                words++;
                if (shown++ < 8) {
                    uint32_t a, b;
                    memcpy(&a, sv + o, 4); memcpy(&b, now + o, 4);
                    fprintf(stderr, "[savestate] test:   0x%08X saved 0x%08X now 0x%08X\n", va + o, a, b);
                }
            }
        }
        at += 8 + len;
    }
    fprintf(stderr, "[savestate] test: %llu words differ from the state before the load%s\n", (unsigned long long)words,
            words > 8 ? " (first 8 above)" : "");
}

static unsigned long long test_base(void) {
#ifdef RECOMP_FLAT_MEMORY
    return 0;                             /* flat: guest address == host address */
#else
    return (unsigned long long)(uintptr_t)G2H_RAW(0);
#endif
}

static void test_fail(const char *what) {
    fprintf(stderr, "[savestate] test FAILED: %s\n", what);
    exit(96);
}

/* M3 Task 6: states the load must refuse, tried before the real load.
 *   The crafted records (fix round 1, test_crafted_records): savestate_free_len4_refused (R_FREE of 4
 *     bytes), savestate_vregions_len_refused (R_VREGIONS of 12), savestate_files_plen_overrun_refused
 *     (an R_FILES path length past the record's end), savestate_files_mode_no_nul_refused (a mode[8]
 *     with no NUL), savestate_files_path_outside_refused ("/etc/hosts"): each refused with
 *     "[savestate] refused: <record> <reason>" and no guest commit.
 *   savestate_refuse_commits_nothing: the state with its tail damaged (its END record replaced by a
 *     range at a guest page nothing has committed, then a cut-off record) is refused, and no guest
 *     page is committed for it (guest_mem_os_commit_observer counts every new commit).
 *   savestate_cross_build_refused: the state under a header naming another build is refused, with
 *     "[savestate] refused: made by build ...". */
#ifndef RECOMP_FLAT_MEMORY
static unsigned g_test_commits;
static void test_count_commit(void *host, uint64_t size) { (void)host; (void)size; g_test_commits++; }
#endif
/* M3 Task 6 fix rounds 1-2: the state with its first record `id` replaced by a crafted one (put
 * before END if it has none) is refused for the reason `rec` ("<record>: <reason>"), and commits
 * nothing. */
/* The state with its first record `id` replaced by a crafted one (put before END if it has none). */
static void test_splice(buf_t *b, const uint8_t *raw, size_t n, uint32_t id, const void *data, uint32_t len) {
    int put = 0;
    for (size_t at = 0; at + 8 <= n;) {
        uint32_t rid, rlen;
        memcpy(&rid, raw + at, 4); memcpy(&rlen, raw + at + 4, 4);
        if (at + 8 + rlen > n) break;
        if (!put && (rid == id || rid == R_END)) {
            const uint32_t hd[2] = { id, len };
            if (buf_put(b, hd, 8) || (len && buf_put(b, data, len))) test_fail("crafted record: out of memory");
            put = 1;
            if (rid == id) { at += 8 + rlen; continue; }
        }
        if (buf_put(b, raw + at, 8 + rlen)) test_fail("crafted record: out of memory");
        at += 8 + rlen;
        if (rid == R_END) break;
    }
}
/* M3-R26/R28: the crafted state is accepted by validate (end to end, not only the predicate). */
static void test_crafted_accepted(const char *name, const ss_header *h, const uint8_t *raw, size_t n,
                                  uint32_t id, const void *data, uint32_t len) {
    buf_t b = { 0 };
    const char *why = NULL;
    test_splice(&b, raw, n, id, data, len);
    g_test_skip_stack = 1;
    const int rc = validate(h, b.p, b.n, &why);
    g_test_skip_stack = 0;
    free(b.p);
    if (rc != 0) { char msg[300]; snprintf(msg, sizeof msg, "%s: refused (%s)", name, why ? why : "-"); test_fail(msg); }
    fprintf(stderr, "[savestate] test: %s passed (accepted by validate)\n", name);
}
static void test_crafted(const char *name, const ss_header *h, const uint8_t *raw, size_t n,
                         uint32_t id, const char *rec, const void *data, uint32_t len) {
    char msg[300];
    buf_t b = { 0 };
    test_splice(&b, raw, n, id, data, len);
    const char *why = NULL;
    unsigned commits = 0;
#ifndef RECOMP_FLAT_MEMORY
    void (*was)(void *, uint64_t) = guest_mem_os_commit_observer;
    g_test_commits = 0;
    guest_mem_os_commit_observer = test_count_commit;
#endif
    g_test_skip_stack = 1;
    const int rc = validate(h, b.p, b.n, &why);
    g_test_skip_stack = 0;
#ifndef RECOMP_FLAT_MEMORY
    guest_mem_os_commit_observer = was;
    commits = g_test_commits;
#endif
    free(b.p);
    if (rc == 0 || !why || !strstr(why, rec) || commits) {   /* rec: the record and its reason, as why holds them */
        snprintf(msg, sizeof msg, "%s: %s (%s), %u guest commit(s)", name, rc == 0 ? "accepted" : "refused", why ? why : "-", commits);
        test_fail(msg);
    }
    fprintf(stderr, "[savestate] test: %s passed (refused: %s; 0 guest commits)\n", name, why);
}
/* An R_FILES record of one entry. */
static uint32_t test_files_entry(uint8_t *out, int32_t slot, const char *mode, size_t mode_n, const char *path, uint32_t plen) {
    int64_t pos = 0;
    uint32_t pn = (uint32_t)strlen(path);
    memset(out, 0, 24);
    memcpy(out, &slot, 4);
    memcpy(out + 4, mode, mode_n);
    memcpy(out + 12, &pos, 8);
    memcpy(out + 20, &plen, 4);
    memcpy(out + 24, path, pn);
    return 24 + pn;
}
static void test_crafted_records(const ss_header *h, const uint8_t *raw, size_t n) {
    uint8_t f[24 + 64];
    uint32_t len;
    const uint8_t four[4] = { 0 };
    test_crafted("savestate_free_len4_refused", h, raw, n, R_FREE, "R_FREE: has a length that is not 8 + 8n", four, 4);
    const uint32_t fr[4] = { 0, 0, 0xFFFFF000u, 0x2000u };   /* live bytes, then a range past 4 GB */
    test_crafted("savestate_free_range_outside_refused", h, raw, n, R_FREE, "R_FREE: has a range outside guest memory", fr, 16);
    const uint32_t vr[3] = { 0x00400000u, 0x1000u, 0 };
    test_crafted("savestate_vregions_len_refused", h, raw, n, R_VREGIONS, "R_VREGIONS: has a length that is not a multiple of 8", vr, 12);
    const uint32_t vo[2] = { 0xFFFFF000u, 0x2000u };
    test_crafted("savestate_vregions_range_outside_refused", h, raw, n, R_VREGIONS, "R_VREGIONS: has a range outside guest memory", vo, 8);
    len = test_files_entry(f, 0, "rb", 3, "data/a.lgp", 100);                     /* past the record's end */
    test_crafted("savestate_files_plen_overrun_refused", h, raw, n, R_FILES, "R_FILES: has a path past the record's end", f, len);
    len = test_files_entry(f, 0, "rbrbrbrb", 8, "data/a.lgp", 10);                /* no NUL inside mode[8] */
    test_crafted("savestate_files_mode_no_nul_refused", h, raw, n, R_FILES, "R_FILES: has a mode without a NUL", f, len);
    len = test_files_entry(f, 0, "a", 2, "data/a.lgp", 10);
    test_crafted("savestate_files_mode_a_refused", h, raw, n, R_FILES, "R_FILES: has a mode the game does not open files with", f, len);
    len = test_files_entry(f, 0, "r+", 3, "data/a.lgp", 10);
    test_crafted("savestate_files_mode_rplus_refused", h, raw, n, R_FILES, "R_FILES: has a mode the game does not open files with", f, len);
    len = test_files_entry(f, 9999, "rb", 3, "data/a.lgp", 10);
    test_crafted("savestate_files_slot_range_refused", h, raw, n, R_FILES, "R_FILES: names a file handle slot out of range", f, len);
    len = test_files_entry(f, 0, "rb", 3, "/etc/hosts", 10);                     /* outside the game and save-state folders */
    test_crafted("savestate_files_path_outside_refused", h, raw, n, R_FILES, "R_FILES: names a path outside the game and save-state folders", f, len);
    len = test_files_entry(f, 0, "rb", 3, "data/../../etc/hosts", 20);
    test_crafted("savestate_files_dotdot_refused", h, raw, n, R_FILES, "R_FILES: names a path through \"..\"", f, len);
    len = test_files_entry(f, 0, "rb+", 4, "C:\\FF7\\sdmc:\\atmosphere\\x", 25);    /* M3-R25: a device inside */
    test_crafted("savestate_files_device_refused", h, raw, n, R_FILES, "R_FILES: names a path with a device (':') inside", f, len);
    /* M3-R26/R28: a read-only open of a file under mods/ or modcache/ beside game/ is allowed, a writable one is not */
    {
        static const char *const dirs[] = { "mods", "modcache" };
        for (int d = 0; d < 2; d++) {
            char root[1024], f2[1100], nm[80];
            const char *r = NULL;
            if (ff7_paths_parent(root, sizeof root, dirs[d]) != 0 || !ss_absolute(root)) {
                fprintf(stderr, "[savestate] test: savestate_files_%s_rb_allowed skipped (no folder beside game/)\n", dirs[d]);
                continue;
            }
            snprintf(f2, sizeof f2, "%s/DataTest/data/lang-en/kernel/KERNEL.BIN", root);
            if (!ff7_savestate_file_allowed(f2, "rb", &r) || !ff7_savestate_file_allowed(f2, "r", &r))
                test_fail("a read-only open under mods/ or modcache/ was refused");
            if (ff7_savestate_file_allowed(f2, "rb+", &r) || ff7_savestate_file_allowed(f2, "wb+", &r) ||
                ff7_savestate_file_allowed(f2, "r+b", &r) || ff7_savestate_file_allowed(f2, NULL, &r))
                test_fail("a writable open under mods/ or modcache/ was allowed");
            const size_t pl = strlen(f2);
            uint8_t big[24 + 512];
            if (pl >= 512) continue;
            len = test_files_entry(big, 0, "rb", 3, f2, (uint32_t)pl);
            snprintf(nm, sizeof nm, "savestate_files_%s_rb_allowed", dirs[d]);
            test_crafted_accepted(nm, h, raw, n, R_FILES, big, len);
            len = test_files_entry(big, 0, "rb+", 4, f2, (uint32_t)pl);
            snprintf(nm, sizeof nm, "savestate_files_%s_rbplus_refused", dirs[d]);
            test_crafted(nm, h, raw, n, R_FILES, "R_FILES: names a path outside the game and save-state folders", big, len);
        }
    }
    test_crafted("savestate_cwd_device_refused", h, raw, n, R_CWD, "R_CWD: names a path with a device (':') inside", "sdmc:", 5);
}
/* #133 (upstream 3c8ea04, the fork's H2G form): a state records its host functions' names, and a load renumbers by
 * them first; a state without names has its COM vtables recognised by their length. On the slot this run loads,
 * after commit_ranges (shims_pair reads the running game's memory) and before the load:
 *   savestate_shims_recorded: the state has an R_SHIMS record naming every number it holds, each the running game's
 *     own (same build, same stop point);
 *   savestate_shims_by_name: a crafted R_SHIMS that swaps two names maps each number to the other's, and skips an
 *     unknown name, a number past the table and a cut-off entry;
 *   savestate_shims_names_decide: that record spliced into the state wins over the address pairing in shims_pair;
 *   savestate_shims_by_vtable: a run of consecutive numbers as long as the sound buffer's vtable (21 methods), at
 *     numbers the running game has elsewhere, maps each to that method's number; a run of 4 maps nothing. */
static int test_find(const uint8_t *raw, size_t n, uint32_t want, const uint8_t **d, uint32_t *len) {
    for (size_t at = 0; at + 8 <= n;) {
        uint32_t id, l;
        memcpy(&id, raw + at, 4); memcpy(&l, raw + at + 4, 4);
        if (at + 8 + l > n) return 0;
        if (id == want) { *d = raw + at + 8; *len = l; return 1; }
        if (id == R_END) return 0;
        at += 8 + l;
    }
    return 0;
}
static uint32_t test_shim_entry(uint8_t *out, uint16_t num, const char *name) {
    const uint16_t k[2] = { num, (uint16_t)strlen(name) };
    memcpy(out, k, 4);
    memcpy(out + 4, name, k[1]);
    return 4u + k[1];
}
static void test_shims(const uint8_t *raw, size_t n) {
    char msg[300];
    const uint8_t *d = NULL;
    uint32_t len = 0, names = 0, same = 0;
    if (!test_find(raw, n, R_SHIMS, &d, &len)) test_fail("savestate_shims_recorded: the state has no R_SHIMS record");
    for (uint32_t q = 0; q + 4 <= len;) {
        uint16_t k[2];
        char nm[256];
        memcpy(k, d + q, 4);
        q += 4;
        if (q + k[1] > len || k[1] >= sizeof nm) test_fail("savestate_shims_recorded: an R_SHIMS entry is cut off or overlong");
        memcpy(nm, d + q, k[1]);
        nm[k[1]] = 0;
        q += k[1];
        names++;
        const char *now = k[0] < SHIM_N ? hle_name(SHIM_LO + 16u * k[0]) : NULL;
        if (now && !strcmp(now, nm)) same++;
    }
    if (names < 20 || same != names) {
        snprintf(msg, sizeof msg, "savestate_shims_recorded: %u name(s) recorded, %u at the running game's number", names, same);
        test_fail(msg);
    }
    fprintf(stderr, "[savestate] test: savestate_shims_recorded passed (%u host function names)\n", names);

    /* two named host functions of the running game, a and b, and an unnamed number u between them or after */
    uint32_t a = 0, b = 0;
    for (uint32_t i = 1; i < SHIM_N && !b; i++) {
        const char *nm = hle_name(SHIM_LO + 16u * i);
        if (!nm) break;
        if (!strncmp(nm, "host", 4) && strchr(nm, ':')) continue;
        if (hle_resolve(nm) != SHIM_LO + 16u * i) continue;   /* a name registered twice: its first number only */
        if (!a) a = i; else b = i;
    }
    if (!a || !b) test_fail("savestate_shims_by_name: the running game has fewer than two named host functions");
    const char *na = hle_name(SHIM_LO + 16u * a), *nb = hle_name(SHIM_LO + 16u * b);
    uint8_t rec_[1024];
    uint32_t rl = test_shim_entry(rec_, (uint16_t)a, nb);
    rl += test_shim_entry(rec_ + rl, (uint16_t)b, na);
    const uint32_t swap_len = rl;
    const uint32_t unknown = b + 1 < SHIM_N ? b + 1 : 1;
    rl += test_shim_entry(rec_ + rl, (uint16_t)unknown, "ff7-test: no such host function");
    rl += test_shim_entry(rec_ + rl, (uint16_t)(SHIM_N + 3), na);              /* past the table: skipped */
    const uint16_t cut[2] = { (uint16_t)unknown, 200 };                         /* cut off: the walk ends */
    memcpy(rec_ + rl, cut, 4);
    rl += 4 + 3;
    memcpy(rec_ + rl - 3, "abc", 3);
    memset(g_shim_sure, 0, sizeof g_shim_sure);
    shims_by_name(rec_, rl);
    if (g_shim_sure[a] != b || g_shim_sure[b] != a || g_shim_sure[unknown]) {
        snprintf(msg, sizeof msg, "savestate_shims_by_name: %u -> %u (want %u), %u -> %u (want %u), unknown %u -> %u (want 0)",
                 a, g_shim_sure[a], b, b, g_shim_sure[b], a, unknown, g_shim_sure[unknown]);
        test_fail(msg);
    }
    fprintf(stderr, "[savestate] test: savestate_shims_by_name passed (%s and %s swapped by name)\n", na, nb);

    buf_t sp = { 0 };
    test_splice(&sp, raw, n, R_SHIMS, rec_, swap_len);
    guest_alloc_lock();
    const int differ = shims_pair(sp.p, sp.n);
    const uint16_t to_a = g_shim_to[a], to_b = g_shim_to[b];
    guest_alloc_unlock();
    free(sp.p);
    if (!differ || to_a != b || to_b != a) {
        snprintf(msg, sizeof msg, "savestate_shims_names_decide: shims_pair gave %u -> %u, %u -> %u (want %u, %u), differ %d",
                 a, to_a, b, to_b, b, a, differ);
        test_fail(msg);
    }
    fprintf(stderr, "[savestate] test: savestate_shims_names_decide passed\n");

    /* the sound buffer's interface (shims_pair registered it), and a vtable of it at other numbers */
    const ff7_com_method *m = NULL, *buf_if = NULL;
    int cnt = 0, buf_n = 0;
    for (int i = 0; (m = ff7_com_interface(i, &cnt)) != NULL; i++)
        if (!strncmp(m[0].name, "IDirectSoundBuffer::", 20)) { buf_if = m; buf_n = cnt; }
    if (!buf_if || buf_n < 5) test_fail("savestate_shims_by_vtable: the sound buffer's interface is not registered");
    for (int i = 0; (m = ff7_com_interface(i, &cnt)) != NULL; i++)
        if (m != buf_if && cnt == buf_n) test_fail("savestate_shims_by_vtable: another interface has the sound buffer's length");
    const uint32_t first = SHIM_N - 64u;                 /* numbers no method of the running game has */
    uint32_t mem[64];
    uint32_t w = 0;
    mem[w++] = 0x12345678u;
    for (int i = 0; i < buf_n; i++) mem[w++] = SHIM_LO + 16u * (first + (uint32_t)i);
    mem[w++] = 0;
    for (uint32_t i = 0; i < 4; i++) mem[w++] = SHIM_LO + 16u * (first + 40u + i);   /* a run of 4: no vtable */
    mem[w++] = 0xFFFFFFFFu;
    memset(g_shim_sure, 0, sizeof g_shim_sure);
    shims_by_vtable((const uint8_t *)mem, 4u * w);
    for (int i = 0; i < buf_n; i++) {
        const int want = shim_index(hle_resolve(buf_if[i].name));
        if (want <= 0 || g_shim_sure[first + (uint32_t)i] != (uint16_t)want) {
            snprintf(msg, sizeof msg, "savestate_shims_by_vtable: %s: %u -> %u (want %d)", buf_if[i].name,
                     first + (uint32_t)i, g_shim_sure[first + (uint32_t)i], want);
            test_fail(msg);
        }
    }
    for (uint32_t i = 0; i < 4; i++)
        if (g_shim_sure[first + 40u + i]) test_fail("savestate_shims_by_vtable: a run of 4 numbers was taken for a vtable");
    memset(g_shim_sure, 0, sizeof g_shim_sure);
    fprintf(stderr, "[savestate] test: savestate_shims_by_vtable passed (%d methods)\n", buf_n);
}
/* M4b-R45: a state made in another language is refused before anything is touched, naming that language; the same
 * language loads. The state's menu archive name (.data 0x7BAA84) is edited in a copy for one direction, the running
 * game's for the other (put back at once). Each refusal commits no guest page and leaves the running game's .data as
 * it was. */
static int test_validate_counted(const ss_header *h, const uint8_t *p, size_t n, const char **why, unsigned *commits) {
    *commits = 0;
#ifndef RECOMP_FLAT_MEMORY
    void (*was)(void *, uint64_t) = guest_mem_os_commit_observer;
    g_test_commits = 0;
    guest_mem_os_commit_observer = test_count_commit;
#endif
    g_test_skip_stack = 1;
    const int rc = validate(h, p, n, why);
    g_test_skip_stack = 0;
#ifndef RECOMP_FLAT_MEMORY
    guest_mem_os_commit_observer = was;
    *commits = g_test_commits;
#endif
    return rc;
}
static uint32_t test_data_crc(void) {
    return (uint32_t)crc32(crc32(0L, Z_NULL, 0), (const Bytef *)G2H(IMG_DATA_LO), IMG_DATA_HI - IMG_DATA_LO);
}
/* A copy of the state with its menu archive name set to `menu`. */
static uint8_t *test_lang_state(const uint8_t *raw, size_t n, const char *menu) {
    uint8_t *c = malloc(n);
    if (!c) test_fail("savestate_lang: out of memory");
    memcpy(c, raw, n);
    for (size_t at = 0; at + 8 <= n;) {
        uint32_t id, len, va;
        memcpy(&id, c + at, 4); memcpy(&len, c + at + 4, 4);
        if (id == R_END || len > n - at - 8) break;
        if (id == R_MEM && len >= 4) {
            memcpy(&va, c + at + 8, 4);
            if (va <= SS_LANG_VA && (uint64_t)SS_LANG_VA + SS_LANG_LEN <= (uint64_t)va + (len - 4)) {
                uint8_t *d = c + at + 12 + (SS_LANG_VA - va);
                memset(d, 0, SS_LANG_LEN);
                memcpy(d, menu, strlen(menu));
                return c;
            }
        }
        at += 8 + len;
    }
    test_fail("savestate_lang: the state holds no range with the menu archive's name (0x7BAA84)");
    return NULL;
}
static void test_lang_refused(const char *name, const ss_header *h, const uint8_t *p, size_t n, const char *want) {
    char msg[400];
    const char *why = NULL;
    unsigned commits = 0;
    const uint32_t before = test_data_crc();
    const int rc = test_validate_counted(h, p, n, &why, &commits);
    const uint32_t after = test_data_crc();
    if (rc == 0 || !why || strcmp(why, want) || commits || after != before) {
        snprintf(msg, sizeof msg, "%s: %s (%s), %u guest commit(s), .data 0x%08X -> 0x%08X; wanted refused (%s)", name,
                 rc == 0 ? "accepted" : "refused", why ? why : "-", commits, before, after, want);
        test_fail(msg);
    }
    fprintf(stderr, "[savestate] test: %s passed (refused: %s; 0 guest commits, .data unchanged)\n", name, why);
}
static void test_language(const ss_header *h, const uint8_t *raw, size_t n) {
    static const struct { const char *name, *menu, *want; } cases[] = {
        { "savestate_lang_fr_refused", "menu/menu_fr.lgp",
          "This save state was made with the game in Fran\xC3\xA7" "ais. Set the language back to Fran\xC3\xA7" "ais to load it." },
        { "savestate_lang_de_refused", "menu/menu_gm.lgp",
          "This save state was made with the game in Deutsch. Set the language back to Deutsch to load it." },
        { "savestate_lang_es_refused", "menu/menu_sp.lgp",
          "This save state was made with the game in Espa\xC3\xB1ol. Set the language back to Espa\xC3\xB1ol to load it." },
        { "savestate_lang_unknown_refused", "menu/menu_xx.lgp",
          "This save state was made with the game in another language. Set the language back to the one it was made in to load it." },
    };
    char msg[300];
    const char *why = NULL;
    unsigned commits = 0;
    uint8_t *now = G2H(SS_LANG_VA);
    if (memcmp(now, "menu/menu_us.lgp", 17)) test_fail("savestate_lang: this run's menu archive is not menu/menu_us.lgp (an FFNx language?)");
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {   /* the state in another language, this run English */
        uint8_t *c = test_lang_state(raw, n, cases[i].menu);
        test_lang_refused(cases[i].name, h, c, n, cases[i].want);
        free(c);
    }
    uint8_t keep[SS_LANG_LEN];                                     /* the state English, this run "French" */
    memcpy(keep, now, sizeof keep);
    memset(now, 0, SS_LANG_LEN);
    memcpy(now, "menu/menu_fr.lgp", 16);
    test_lang_refused("savestate_lang_en_in_fr_refused", h, raw, n,
                      "This save state was made with the game in English. Set the language back to English to load it.");
    memcpy(now, keep, sizeof keep);
    if (test_validate_counted(h, raw, n, &why, &commits) != 0) {   /* the same language: accepted */
        snprintf(msg, sizeof msg, "savestate_lang_same_accepted: refused (%s)", why ? why : "-");
        test_fail(msg);
    }
    fprintf(stderr, "[savestate] test: savestate_lang_same_accepted passed (accepted by validate)\n");
}
/* The memory's places (fix A): a state of another layout is refused for that, one of other graphics settings for those; and in
 * a session with a hole in the arena or the VirtualAlloc range (FF7_TEST_GUEST_HOLE), one whose memory in use lies over
 * it is refused, one whose free list is cut beside it is not. */
static void test_place(const char *name, const ss_header *h, const uint8_t *raw, size_t n, uint32_t id, const void *d, uint32_t len, const char *want) {
    char msg[400];
    buf_t b = { 0 };
    const char *why = NULL;
    unsigned commits = 0;
    test_splice(&b, raw, n, id, d, len);
    const int rc = test_validate_counted(h, b.p, b.n, &why, &commits);
    free(b.p);
    if ((rc == 0) != !want || (want && (!why || !strstr(why, want))) || commits) {
        snprintf(msg, sizeof msg, "%s: %s (%s), %u guest commit(s); wanted %s", name, rc == 0 ? "accepted" : "refused", why ? why : "-", commits, want ? want : "accepted");
        test_fail(msg);
    }
    fprintf(stderr, "[savestate] test: %s passed (%s)\n", name, rc == 0 ? "accepted" : why);
}
static void test_places(const ss_header *h, const uint8_t *raw, size_t n) {
    char now[96], text[160];
    ss_config(now, sizeof now);
    const int g = (int)config_graphics(now, strlen(now));
    snprintf(text, sizeof text, "%.*s, memory at 0x02000000", g, now);
    test_place("savestate_layout_refused", h, raw, n, R_CONFIG, text, (uint32_t)strlen(text), "made with another memory layout");
    snprintf(text, sizeof text, "%.*s and more, memory at 0x01000000", g, now);
    test_place("savestate_graphics_refused", h, raw, n, R_CONFIG, text, (uint32_t)strlen(text), "saved with other graphics settings");
    uint32_t lo, hi, vlo, vhi;
    guest_alloc_arena(&lo, &hi);
    ff7_virtual_range(&vlo, &vhi);
    if (lo == FF7_ARENA_LO && hi == FF7_ARENA_HI && vlo == FF7_VM_LO) {   /* lists the game never writes */
        static const struct { const char *name; uint32_t len, d[8]; } lists[] = {
            /* the first two would have handed out a host block at [0x46000000,0x46100000), and memory outside the arena */
            { "savestate_free_overlap_refused", 32, { 0, 0, 0x45000000u, 0x02000000u, 0x46000000u, 0x00100000u, 0x47000000u, 0x14000000u } },
            { "savestate_free_outside_arena_refused", 24, { 0, 0, 0x20000000u, 0x00100000u, 0x34000000u, 0x27000000u } },
            { "savestate_free_past_end_refused", 16, { 0, 0, 0x34000000u, 0x27000010u } },
            { "savestate_free_falling_refused", 24, { 0, 0, 0x50000000u, 0x1000u, 0x40000000u, 0x1000u } },
            { "savestate_free_empty_range_refused", 24, { 0, 0, 0x40000000u, 0, 0x50000000u, 0x0B000000u } },
            { "savestate_free_unaligned_refused", 16, { 0, 0, 0x40000008u, 0x1AFFFFF8u } },
        }, regions[] = {
            { "savestate_regions_overlap_refused", 16, { 0x5B000000u, 0x20000u, 0x5B010000u, 0x10000u } },
            { "savestate_regions_falling_refused", 16, { 0x5B100000u, 0x10000u, 0x5B000000u, 0x10000u } },
            { "savestate_regions_outside_refused", 8, { 0x40000000u, 0x10000u } },
            { "savestate_regions_empty_refused", 8, { 0x5B000000u, 0 } },
            { "savestate_regions_unaligned_refused", 8, { 0x5B001000u, 0x10000u } },
        };
        for (size_t i = 0; i < sizeof lists / sizeof lists[0]; i++)
            test_place(lists[i].name, h, raw, n, R_FREE, lists[i].d, lists[i].len, "R_FREE: is not a list of the arena's free memory");
        for (size_t i = 0; i < sizeof regions / sizeof regions[0]; i++)
            test_place(regions[i].name, h, raw, n, R_VREGIONS, regions[i].d, regions[i].len, "R_VREGIONS: is not a list of VirtualAlloc regions");
    }
#ifndef RECOMP_FLAT_MEMORY
    gm_hole holes[GUEST_MEM_MAX_HOLES];
    const size_t nh = guest_mem_holes(holes, GUEST_MEM_MAX_HOLES);
    for (size_t i = 0; i < nh && i < GUEST_MEM_MAX_HOLES; i++) {
        const uint32_t a = holes[i].lo, b = holes[i].hi;
        if (a > lo + 0x10000 && b + 0x10000 < hi) {   /* live bytes (2 words), then the free list */
            const uint32_t over[] = { 0, 0, lo, a + 0x1000 - lo, b, hi - b }, cut[] = { 0, 0, lo, a - 0x1000 - lo, a, hi - a },
                           exact[] = { 0, 0, a, b - a }, part[] = { 0, 0, lo, a + 0x1000 - lo, a + 0x2000, hi - a - 0x2000 };
            const uint32_t live[1 + 0x2000 / 4] = { a - 0x1000 };   /* what a real one has with it: the memory in use, saved before the list */
            test_place("savestate_over_hole_refused", h, raw, n, R_MEM, live, 4 + 0x2000, "it needs memory that is taken in this session");
            test_place("savestate_list_over_hole_refused", h, raw, n, R_FREE, over, sizeof over, "R_FREE: names memory in use that no record holds");
            test_place("savestate_list_across_hole_refused", h, raw, n, R_FREE, part, sizeof part, "R_FREE: names memory in use that no record holds");
            test_place("savestate_beside_hole_accepted", h, raw, n, R_FREE, cut, sizeof cut, NULL);
            test_place("savestate_around_hole_accepted", h, raw, n, R_FREE, exact, sizeof exact, NULL);
        } else if (a > vlo && b < vhi) {
            const uint32_t over[] = { (a & ~0xFFFFu) - 0x10000u, 0x30000u }, beside[] = { (a & ~0xFFFFu) - 0x10000u, 0x10000u };
            test_place("savestate_region_over_hole_refused", h, raw, n, R_VREGIONS, over, sizeof over, "it needs memory that is taken in this session");
            test_place("savestate_region_beside_hole_accepted", h, raw, n, R_VREGIONS, beside, sizeof beside, NULL);
        }
    }
#endif
}
static void test_refusals(const ss_header *h, const uint8_t *raw, size_t n) {
    test_crafted_records(h, raw, n);
    test_places(h, raw, n);
    const char *why = NULL;
#ifndef RECOMP_FLAT_MEMORY
    char msg[300];
    uint32_t spare = 0;                    /* a guest page in the window nothing has committed */
    for (uint32_t va = 0x70000000u; va >= 0x10000000u && !spare; va -= 0x01000000u)
        if ((uint64_t)va + 0x1000 <= guest_mem_window_size() && !guest_mem_committed(va, va + 0x1000)) spare = va;
    if (!spare) test_fail("savestate_refuse_commits_nothing: no uncommitted guest page to aim the damaged state at");
    if (n < 8) test_fail("savestate_refuse_commits_nothing: the state is too short");
    const size_t keep = n - 8;             /* everything but the END record */
    uint8_t *bad = malloc(keep + 12 + 0x1000 + 4);
    if (!bad) test_fail("savestate_refuse_commits_nothing: out of memory");
    memcpy(bad, raw, keep);
    const uint32_t mh[3] = { R_MEM, 0x1000 + 4, spare };
    memcpy(bad + keep, mh, sizeof mh);
    memset(bad + keep + 12, 0x5A, 0x1000);
    memcpy(bad + keep + 12 + 0x1000, "\x02\x00\x00", 4);   /* a record header cut short: the damaged tail */
    void (*was)(void *, uint64_t) = guest_mem_os_commit_observer;
    g_test_commits = 0;
    guest_mem_os_commit_observer = test_count_commit;
    const int rc = validate(h, bad, keep + 12 + 0x1000 + 4, &why);
    guest_mem_os_commit_observer = was;
    free(bad);
    if (rc == 0) test_fail("savestate_refuse_commits_nothing: the damaged state was accepted");
    if (g_test_commits || guest_mem_committed(spare, spare + 0x1000)) {
        snprintf(msg, sizeof msg, "savestate_refuse_commits_nothing: refused (%s), but %u guest range(s) were committed for it "
                 "(page 0x%08X %s)", why, g_test_commits, spare, guest_mem_committed(spare, spare + 0x1000) ? "committed" : "not committed");
        test_fail(msg);
    }
    fprintf(stderr, "[savestate] test: savestate_refuse_commits_nothing passed (refused: %s; 0 guest commits, page 0x%08X untouched)\n",
            why, spare);
#endif
    ss_header other = *h;
    snprintf(other.build, sizeof other.build, "%s", "v0.0.0-test-other-build text 0000000000000000");
    why = NULL;
    if (validate(&other, raw, n, &why) == 0) test_fail("savestate_cross_build_refused: a state from another build was accepted");
    fprintf(stderr, "[savestate] test: savestate_cross_build_refused passed (%s)\n", why);
    test_language(h, raw, n);
}

void ff7_savestate_test_point(const char *where) {
    const char *e = getenv("FF7_SAVESTATE_TEST");
    if (!e || strcmp(e, "1")) return;
    static int done;
    if (done) return;
    done = 1;
    g_depth_now = host_depth_at(__builtin_frame_address(0));
    char path[1100], sum[1100], msg[300];
    slot_path("slot99", path, sizeof path);
    snprintf(sum, sizeof sum, "%s/slot99.sum", g_dir);
    const unsigned long long base = test_base();
    fprintf(stderr, "[savestate] test: at %s, guest window at 0x%llX, guest esp 0x%08X, host depth %llu\n",
            where, base, g_esp, (unsigned long long)g_depth_now);
    uint32_t crc, nr;
    uint64_t bytes;
    const char *why = NULL;

    if (access(path, F_OK) != 0) {        /* first run: save */
        buf_t b = { 0 };
        guest_alloc_lock();
        int rc = capture(&b);
        guest_alloc_unlock();
        if (rc) test_fail("capture: not enough memory");
        if (test_checksum(b.p, b.n, &crc, &nr, &bytes)) test_fail("a saved range is not committed");
        ss_header h;
        memset(&h, 0, sizeof h);
        memcpy(h.magic, SS_MAGIC, 8);
        h.version = SS_VERSION;
        h.header_size = sizeof h;
        snprintf(h.build, sizeof h.build, "%s", build_id());
        h.saved_at = (int64_t)time(NULL);
        h.mode = ff7_ss_driver_mode();
        h.raw_size = (uint32_t)b.n;
        snprintf(h.label, sizeof h.label, "slot99");
        snprintf(h.location, sizeof h.location, "%s", where);
        if (write_file(path, &h, b.p, b.n, &why)) { snprintf(msg, sizeof msg, "write %s: %s", path, why); test_fail(msg); }
        free(b.p);
        FILE *f = fopen(sum, "wb");
        if (!f || fprintf(f, "crc 0x%08X ranges %u bytes %llu base 0x%llX\n", crc, nr, (unsigned long long)bytes, base) < 0 || ff7_fclose_written(f)) {
            snprintf(msg, sizeof msg, "write %s", sum); test_fail(msg);
        }
        fprintf(stderr, "[savestate] saved slot 99 at base 0x%llX: %s (checksum 0x%08X over %u ranges, %llu bytes)\n",
                base, path, crc, nr, (unsigned long long)bytes);
        return;
    }

    /* next run: load */
    ss_header h;
    size_t n = 0;
    uint8_t *raw = read_file(path, &h, &n, &why);
    if (!raw) { snprintf(msg, sizeof msg, "read %s: %s", path, why); test_fail(msg); }
    unsigned saved_crc = 0, saved_nr = 0;
    unsigned long long saved_bytes = 0, saved_base = 0;
    FILE *f = fopen(sum, "rb");
    if (!f || fscanf(f, "crc 0x%X ranges %u bytes %llu base 0x%llX", &saved_crc, &saved_nr, &saved_bytes, &saved_base) != 4) {
        if (f) fclose(f);
        snprintf(msg, sizeof msg, "read %s", sum); test_fail(msg);
    }
    fclose(f);
    fprintf(stderr, "[savestate] test: slot 99 was saved at base 0x%llX, loading at base 0x%llX%s\n", saved_base, base,
            saved_base == base ? " (the same base: run again with another FF7_GUEST_BASE)" : "");
    /* the real load's own checks first, the stack's included: what it is refused for is not mixed up with the crafted states below */
    int refused = validate(&h, raw, n, &why);
    if (!refused) {
        test_refusals(&h, raw, n);
        refused = commit_ranges(raw, n, &why);
    }
    if (refused) {
        ss_cpu c;
        if (strstr(why, "host stack differs") && cpu_record(raw, n, &c))
            fprintf(stderr, "[savestate] test: host depth saved %llu, now %llu (measured from %s)\n",
                    (unsigned long long)c.host_depth, (unsigned long long)g_depth_now,
                    g_stack_top ? "the runner's main frame" : "the stack's top, which holds argv and the environment: both runs need the same ones");
        snprintf(msg, sizeof msg, "cannot load slot 99: %s", why);
        test_fail(msg);
    }
    test_shims(raw, n);
    uint32_t before = 0;
    if (test_checksum(raw, n, &before, &nr, &bytes)) test_fail("a range is not committed after commit_ranges()");
    if (before != saved_crc) test_diff(raw, n);
    g_test_poison = 1;
    apply(raw, n);
    g_test_poison = 0;
    if (test_checksum(raw, n, &crc, &nr, &bytes)) test_fail("a range is not committed after the load");
    {   /* a second save, right after the load: the state again, byte for byte. R_SHIMS may go on: the load itself names the sound
         * functions (shims_pair), which this run had not made yet */
        buf_t b = { 0 };
        guest_alloc_lock();
        const int rc = capture(&b);
        guest_alloc_unlock();
        if (rc) test_fail("the second capture: not enough memory");
        for (size_t x = 0, y = 0; ; ) {
            uint32_t was[2], is[2];
            memcpy(was, raw + x, 8); memcpy(is, b.p + y, 8);
            if (was[0] != is[0] || (was[0] == R_SHIMS ? is[1] < was[1] : is[1] != was[1]) || memcmp(raw + x + 8, b.p + y + 8, was[1])) {
                uint32_t va = 0;
                if (was[0] == R_MEM) memcpy(&va, raw + x + 8, 4);
                snprintf(msg, sizeof msg, "savestate_saved_again: record %u (0x%08X) of %u bytes, now %u of %u bytes: not the same", was[0], va, was[1], is[0], is[1]);
                test_fail(msg);
            }
            if (was[0] == R_END) break;
            x += 8 + was[1]; y += 8 + is[1];
        }
        free(b.p);
        fprintf(stderr, "[savestate] test: savestate_saved_again passed (the state again)\n");
    }
    free(raw);
    fprintf(stderr, "[savestate] test: running game before the load 0x%08X (%s the state's); ranges filled with 0xA5, then loaded\n",
            before, before == saved_crc ? "same as" : "differs from");
    if (crc != saved_crc || nr != saved_nr || bytes != saved_bytes) {
        snprintf(msg, sizeof msg, "loaded slot 99, checksum 0x%08X over %u ranges, %llu bytes; saved 0x%08X over %u ranges, %llu bytes",
                 crc, nr, (unsigned long long)bytes, saved_crc, saved_nr, saved_bytes);
        test_fail(msg);
    }
    fprintf(stderr, "[savestate] loaded slot 99, checksum ok (0x%08X over %u ranges, %llu bytes; saved at base 0x%llX, loaded at 0x%llX)\n",
            crc, nr, (unsigned long long)bytes, saved_base, base);
}

/* ---- tests: validate() on an edited copy of a slot (ff7_savestate.h) ------------------------ */
int ff7_savestate_test_validate(const char *slot, ff7_ss_test_edit edit, unsigned *commits, const char **why) {
    char path[1100];
    ss_header h;
    size_t n = 0;
    *commits = 0;
    ff7_savestate_path(slot, path, sizeof path);
    uint8_t *raw = read_file(path, &h, &n, why);
    if (!raw) return -2;
    uint8_t *p = raw;
    size_t pn = n;
    buf_t out = { 0 };
    if (edit) {
        int edited = 0;
        for (size_t at = 0; at + 8 <= n;) {
            uint32_t id, len, nlen = 0;
            memcpy(&id, raw + at, 4); memcpy(&len, raw + at + 4, 4);
            if (at + 8 + len > n) break;
            uint8_t *np = NULL;
            size_t nn = 0;
            if (id == R_HOOK && len >= 4) memcpy(&nlen, raw + at + 8, 4);
            if (id == R_HOOK && len >= 4 && nlen <= len - 4 && nlen < 64) {
                char name[64];
                memcpy(name, raw + at + 12, nlen);
                name[nlen] = 0;
                if (edit(name, raw + at + 12 + nlen, len - 4 - nlen, &np, &nn) == 1) {
                    edited = 1;
                    uint32_t hd[3] = { R_HOOK, (uint32_t)(4 + nlen + nn), nlen };
                    if (buf_put(&out, hd, sizeof hd) || buf_put(&out, name, nlen) || (nn && buf_put(&out, np, nn))) { free(np); break; }
                    free(np);
                    at += 8 + len;
                    continue;
                }
            }
            if (buf_put(&out, raw + at, 8 + len)) break;
            at += 8 + len;
            if (id == R_END) break;
        }
        if (!edited) { free(out.p); free(raw); *why = "the edit found nothing to change"; return -2; }
        p = out.p;
        pn = out.n;
    }
#ifndef RECOMP_FLAT_MEMORY
    void (*was)(void *, uint64_t) = guest_mem_os_commit_observer;
    g_test_commits = 0;
    guest_mem_os_commit_observer = test_count_commit;
#endif
    g_test_skip_stack = 1;
    const int rc = validate(&h, p, pn, why);
    g_test_skip_stack = 0;
#ifndef RECOMP_FLAT_MEMORY
    guest_mem_os_commit_observer = was;
    *commits = g_test_commits;
#endif
    free(out.p);
    free(raw);
    return rc ? -1 : 0;
}
