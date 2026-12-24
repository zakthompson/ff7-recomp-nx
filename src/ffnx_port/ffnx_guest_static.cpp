// ffnx_guest_static.cpp - a guest-memory block for FFNx globals the game reads.
//
// FFNx patches the game's code to read some of its own variables (sfx volume table, the
// widescreen viewport, 60 FPS swirl constants, ...): on Windows any address fits in 32
// bits. Here those globals live in a 64 KB block below 2 GB, reserved when libff7.so loads
// (static initialisation, before the guest heap exists). Its usual place is 0x6B000000, just
// above the VirtualAlloc region and below ART's boot image (see src/hle/ff7_hle.h). Some
// devices already have something mapped there (#36: a Retroid Pocket Classic, Android 14);
// then it goes into a free gap /proc/self/maps shows, away from where the guest heap and the
// VirtualAlloc region usually go. The patches take the address as it is, so any place below
// 2 GB works; save states note a moved block (ff7_savestate.c).
// Base mode (no RECOMP_FLAT_MEMORY; Mac, Switch): the block is guest [0x6B000000, +64 KB) inside the
// guest window, made on first use: this runs from static initialisation, so it initialises the
// window itself (guest_mem_init is idempotent) and commits the range. The mmap and
// /proc/self/maps paths below are flat mode only.
// ffnx_guest.h's ffnx_guest_static<T> / ffnx_guest_static_copy hand out its pieces.
#ifdef RECOMP_FLAT_MEMORY
#include <sys/mman.h>   // flat mode only: the Switch's newlib has none
#endif
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <mutex>
#ifdef __SWITCH__
#include <sys/stat.h>
#include <unistd.h>
#endif
#include "guest_mem.h"
#undef fopen   // ffnx_prelude.h's guest-path fopen: these are host paths, read at load time

#ifdef __SWITCH__
// src/nx/nx_launch.c (the game NRO): shows the message (the launch refusal's text when the launch is refused, the
// likelier cause, else this failure's) and ends through _exit, which on the main thread gives the guest window and the
// loader's heap back first (final review I1). A weak reference: only the game NRO links nx_platform.
extern "C" [[noreturn]] void nx_fatal_static(const char *what) __attribute__((weak));
// src/nx/nx_guest_window.c (the game NRO): the state of the region the window goes into, for a reservation that failed.
extern "C" char *nx_window_region_summary(char *buf, unsigned long n) __attribute__((weak));
#endif

namespace {
constexpr uintptr_t k_usual = 0x6B000000u;
constexpr size_t k_size = 0x10000u;   // 64 KB
#ifdef RECOMP_FLAT_MEMORY
constexpr uintptr_t k_lo = 0x01000000u;   // above the exe image
constexpr uintptr_t k_hi = 0x7F000000u;   // below win32hle's synthetic shim addresses
constexpr uintptr_t k_heap_lo = 0x33000000u, k_heap_hi = 0x6B000000u;   // FF7_ARENA_LO..FF7_VM_HI
#endif
uintptr_t g_base;
uintptr_t g_next;
std::mutex g_lock;
#ifdef __SWITCH__
// What guest_mem_init and the block's commit printed: guest_mem_horizon.c says why a reservation or a commit failed (or
// where the window went) on stderr, which nothing reads before main on the Switch. Kept here instead: static_fatal puts it
// in nx.log, and nx_main logs it on every start (ffnx_guest_static_init_note). The heap backend (Switch 1) says the most: its
// choice, the window, each host hole. nx.log cuts a line at 1023 bytes. The commit has its own: with two host holes the first is
// full, and a failed commit's reason was cut off.
char g_init_note[960];
char g_commit_note[512];
#endif

// A failure here ends the process from static initialisation, before main: on the Switch nothing reads stderr yet
// and nx.log is not open (nx_startup opens it), so the line is also appended to nx.log itself, fsynced, first
// (M2-R31); the next boot's "==== nx boot ====" header follows it. sdmc is mounted before static constructors run
// (libnx: __appInit, then __libc_init_array). Then the player is told (nx_fatal_static: before main nx_fatal_before_main, the error applet; after main nx_fatal through the main thread, M2-R39) and
// the process returns to the loader. A launch the game NRO refuses (applet mode, a failed heap split) never gets
// here: nx_main.c's early constructor refuses it, with its message, before these statics run.
[[noreturn]] void static_fatal(const char *what, int rc) {
    std::fprintf(stderr, "[ffnx] FATAL: %s (rc %d)\n", what, rc);
#ifdef __SWITCH__
    mkdir("sdmc:/ff7-recomp-nx", 0777);   // nx_log.h's NX_LOG_DIR; may not exist on a first launch
    mkdir("sdmc:/ff7-recomp-nx/logs", 0777);
    if (FILE *f = std::fopen("sdmc:/ff7-recomp-nx/logs/nx.log", "a")) {
        std::fprintf(f, "[ffnx] FATAL in the guest static block (clock %lld): %s (rc %d); ending with a message\n",
                     (long long)std::time(nullptr), what, rc);
        std::fprintf(f, "[ffnx] guest_mem said: %s\n", g_init_note[0] ? g_init_note : "(nothing)");
        if (g_commit_note[0]) std::fprintf(f, "[ffnx] its commit said: %s\n", g_commit_note);
        if (nx_window_region_summary) {
            char summary[448];
            std::fprintf(f, "[ffnx] at the failure: %s\n", nx_window_region_summary(summary, sizeof summary));
        }
        std::fflush(f);
        fsync(fileno(f));
        std::fclose(f);
    }
    if (nx_fatal_static) {   // before main: the static-initialisation path; after main: through the main thread
        char text[192];
        std::snprintf(text, sizeof text, "%s (rc %d)", what, rc);
        nx_fatal_static(text);
    }
#endif
    std::abort();
}

#ifdef RECOMP_FLAT_MEMORY
bool reserve(uintptr_t at) {
    void *p = mmap(reinterpret_cast<void *>(at), k_size, PROT_READ | PROT_WRITE,
                   MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    if (p == reinterpret_cast<void *>(at)) return true;
    if (p != MAP_FAILED) munmap(p, k_size);   // a kernel without MAP_FIXED_NOREPLACE: elsewhere
    return false;
}

// Test: FF7_SIMULATE_STATIC_TAKEN=1 in files/env.txt maps something at the usual place first
// (GameActivity sets it before loading this library; env.txt is applied later otherwise).
bool simulate_taken() {
    const char *v = std::getenv("FF7_SIMULATE_STATIC_TAKEN");
    return v && v[0] == '1';
}

// The highest free gap of k_size in [lo, hi) as /proc/self/maps shows it, or 0.
uintptr_t free_gap(uintptr_t lo, uintptr_t hi) {
    FILE *f = std::fopen("/proc/self/maps", "r");
    if (!f) return 0;
    uintptr_t best = 0, at = 0;   // at: the end of the mappings so far
    char line[512];
    auto consider = [&](uintptr_t end) {   // the gap [at, end)
        uintptr_t a = at > lo ? at : lo, b = end < hi ? end : hi;
        a = (a + k_size - 1) & ~(uintptr_t)(k_size - 1);
        b &= ~(uintptr_t)(k_size - 1);
        if (b > a && b - a >= k_size) best = b - k_size;   // maps is sorted: later gaps are higher
    };
    while (std::fgets(line, sizeof line, f)) {
        unsigned long long a, b;
        if (std::sscanf(line, "%llx-%llx", &a, &b) != 2) continue;
        if (a >= hi) break;
        consider((uintptr_t)a);
        if ((uintptr_t)b > at) at = (uintptr_t)b;
    }
    std::fclose(f);
    consider(hi);
    return best;
}
#endif  // RECOMP_FLAT_MEMORY

#ifndef RECOMP_FLAT_MEMORY
// f(), a step of the window's making, with what it prints on stderr put in `note` on the Switch (one line: newlines become
// ";"). Static initialisation runs on the main thread alone, so swapping its stderr for a memory stream is safe here.
#ifdef __SWITCH__
template <size_t N, class F> int noted(char (&note)[N], F f) {
    FILE *const saved = stderr;
    FILE *const m = fmemopen(note, N - 1, "w");   // the last byte stays 0
    if (m) stderr = m;
    const int rc = f();
    if (m) {
        std::fflush(m);
        stderr = saved;
        std::fclose(m);
    }
    size_t len = std::strlen(note);
    while (len && (note[len - 1] == '\n' || note[len - 1] == '\r')) note[--len] = 0;
    for (char *c = note; *c; c++)
        if (*c == '\n') *c = ';';
    return rc;
}
#define NOTED(note, call) noted(note, [] { return call; })
#else
#define NOTED(note, call) (call)
#endif
#endif
}  // namespace

#ifdef __SWITCH__
extern "C" const char *ffnx_guest_static_init_note(void) { return g_init_note; }
extern "C" const char *ffnx_guest_static_commit_note(void) { return g_commit_note; }
#endif

void *ffnx_guest_static_alloc(size_t n, size_t align) {
    std::lock_guard<std::mutex> lk(g_lock);
    if (!g_base) {
#ifndef RECOMP_FLAT_MEMORY
        if (!g_mem_base) {
            const int rc = NOTED(g_init_note, guest_mem_init(GUEST_WINDOW_SIZE, 0));
            if (rc != 0) {
                char what[128];
                std::snprintf(what, sizeof what, "cannot reserve the guest window (0x%llx bytes) for the guest static block",
                              (unsigned long long)GUEST_WINDOW_SIZE);
                static_fatal(what, rc);
            }
        }
        if (const int rc = NOTED(g_commit_note, guest_mem_commit((uint32_t)k_usual, (uint32_t)(k_usual + k_size))); rc != 0) {
            char what[96];
            std::snprintf(what, sizeof what, "cannot commit the guest static block at 0x%08lX", (unsigned long)k_usual);
            static_fatal(what, rc);
        }
        g_base = k_usual;
#else
        if (simulate_taken() && reserve(k_usual))
            std::fprintf(stderr, "[ffnx] test: 0x%08lX occupied\n", (unsigned long)k_usual);
        if (reserve(k_usual)) g_base = k_usual;
        // else the highest free place: above the heap's usual place, then below it, then in it
        const uintptr_t ranges[3][2] = { { k_heap_hi, k_hi }, { k_lo, k_heap_lo }, { k_heap_lo, k_heap_hi } };
        for (int r = 0; r < 3 && !g_base; r++)
            for (int tries = 0; tries < 4 && !g_base; tries++) {   // a thread may map it meanwhile
                const uintptr_t at = free_gap(ranges[r][0], ranges[r][1]);
                if (!at) break;
                if (reserve(at)) g_base = at;
            }
        if (!g_base) {
            char what[96];
            std::snprintf(what, sizeof what, "no room below 0x%08lX for the guest static block", (unsigned long)k_hi);
            static_fatal(what, 0);
        }
        if (g_base != k_usual)
            std::fprintf(stderr, "[ffnx] 0x%08lX is in use: guest static block at 0x%08lX\n",
                         (unsigned long)k_usual, (unsigned long)g_base);
#endif
        g_next = g_base;
    }
    if (align < 4) align = 4;
    uintptr_t at = (g_next + align - 1) & ~(uintptr_t)(align - 1);
    if (at + n > g_base + k_size) {
        char what[96];
        std::snprintf(what, sizeof what, "guest static block full (%zu more bytes)", n);
        static_fatal(what, 0);
    }
    g_next = at + n;
#ifdef RECOMP_FLAT_MEMORY
    return reinterpret_cast<void *>(at);   // zeroed (fresh anonymous pages)
#else
    return G2H((uint32_t)at);              // zeroed (committed, fresh pages)
#endif
}

// FF7_TEST_FATAL=1 (src/ffnx_port/test_title.cpp): the same fatal a full block takes, forced at run time.
extern "C" [[noreturn]] void ffnx_guest_static_test_fatal(void) {
    static_fatal("FF7_TEST_FATAL=1: a forced guest static block failure", 0);
}

// Where the block is (save states record it); its usual place before anything was allocated.
extern "C" uint32_t ffnx_guest_static_base(void) {
    std::lock_guard<std::mutex> lk(g_lock);
    return (uint32_t)(g_base ? g_base : k_usual);
}
