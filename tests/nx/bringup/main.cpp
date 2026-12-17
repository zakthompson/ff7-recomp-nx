// ff7nx-bringup: the console bring-up NRO (M2 Tasks 11 and 14). One launch checks the platform layer before the game
// exists on the console. In order:
//   nx_startup     logs, the launch check (an album/applet launch ends here with its message), the heap split
//   cores          svcGetInfo(CoreMask); a short test thread on each core 0..3 (the game thread runs on core 1),
//                  each closed; then a detached std::thread and pthread, waited for and reaped, their stacks checked
//                  released
//   guest window   guest_mem_init(2 GB window asked; the backend grants it, or 1728 MB when heap-backed), 1 GB (or
//                  the budget, if lower) committed in 32 MB steps from guest 0, skipping steps that hold a host
//                  hole: fresh pages read zero, a pattern written and verified per step and again over every step,
//                  then zeroed; the window's release (registered with atexit by nx_startup) runs before the heap
//                  restore
//   audio          ff7_audio_out_open(48000): a 440 Hz sine while Y is held, silence otherwise
//   renderer       bgfx (no fallback) on ff7_platform_window, the build's renderer set (cmake/bgfx.cmake): Vulkan on
//                  OunceVK (Switch 2, nx) or OpenGL ES on switch-mesa (Switch 1, nx-gles: its GL_VENDOR, GL_RENDERER
//                  and GL_VERSION logged, and the window's size checked against the backbuffer's at start and after
//                  each reset); clearing to a colour that cycles each second; A, B, X, Y set red, green, blue, white
//   pad            the game's path, ff7_platform_pad_state (nx_pad_to_xinput + ff7_pad_finish), checked against
//                  the raw HID buttons on every face-button press
//   display/focus  every operation-mode change, window-size change and focus step (park/resume), logged
//   tls            with FF7NX_TLS=libnx (M4a's HTTPS check, tls_check.c), before the loop starts: five HTTPS
//                  GETs with certificate checks on, one [check] line each (normally seconds; at most 5 x 30 s plus
//                  the system resolver's name lookups; skipped at once when nifm says there is no network); the
//                  screen holds a steady pink meanwhile (no frames are drawn and HOME or a dock change waits)
//   exit           Plus (or the system's exit request): the renderer shut down, the GPU teardown, the audio closed,
//                  then "still locked at exit" (Q-S1-2 run 3): every block of this NRO's own heap that is not plain
//                  heap is logged and must be none (an unclosed thread's stack there crashed hbmenu); "bringup done",
//                  then atexit releases the guest window and restores the heap
// Every step goes to sdmc:/ff7-recomp-nx/logs/nx.log. Lines a script can judge start "[check] PASS" or
// "[check] FAIL"; lines for a person to read start "[check] INFO". Built by tools/nx/build_switch2.sh --bringup into
// build/nx-bringup/ff7nx-bringup.nro, and by tools/nx/build_switch1.sh --bringup into build/nx1-bringup.
//
// The applet pump (M2-R25): main is the only thread that calls appletMainLoop, once per loop iteration. It does not
// call ff7_platform_frame_window: that parks inside itself until appletGetFocusState leaves Background, and the
// focus state only changes when appletMainLoop runs - on this same thread, so it would never return. The loop calls
// the pure steps it is built on, nx_focus_step and nx_display_poll, itself (and ff7_platform_window for the size).
#include <bgfx/bgfx.h>
#include <atomic>
#include <cinttypes>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <pthread.h>
#include <system_error>
#include <thread>

#include <switch.h>

#include "ff7_audio_out.h"
#include "ff7_boot.h"
#include "guest_mem.h"
#include "nx_display.h"
#include "nx_gpu_teardown.h"
#include "nx_guest_window.h"
#include "nx_heap.h"
#include "nx_launch.h"
#include "nx_log.h"
#include "nx_pad_map.h"
#include "nx_pure.h"
#include "nx_startup.h"
#include "tls_check.h"

// The renderer this build's bgfx has (cmake/bgfx.cmake makes BGFX_CONFIG_RENDERER_VULKAN and, on nx-gles,
// BGFX_CONFIG_RENDERER_OPENGLES public), its names in the log, and its start-up trace: in release builds the
// renderer's BX_TRACE lines and failed BX_WARN checks go to an in-memory buffer, not to the callback below.
#if BGFX_CONFIG_RENDERER_VULKAN
// patches/bgfx/0004, extended to NX by nx-0002
extern "C" const char *ff7_bgfx_vk_trace();
#define BRINGUP_GFX "Vulkan"
#define BRINGUP_GFX_LIB "OunceVK"
constexpr bgfx::RendererType::Enum kRenderer = bgfx::RendererType::Vulkan;
static const char *gfx_trace() { return ff7_bgfx_vk_trace(); }
#elif BGFX_CONFIG_RENDERER_OPENGLES
// patches/bgfx/nx-0003 (EGL and the GL renderer's traces)
#include <GLES2/gl2.h>
extern "C" const char *ff7_bgfx_gl_trace();
#define BRINGUP_GFX "OpenGL ES"
#define BRINGUP_GFX_LIB "switch-mesa"
constexpr bgfx::RendererType::Enum kRenderer = bgfx::RendererType::OpenGLES;
static const char *gfx_trace() { return ff7_bgfx_gl_trace(); }
#else
#error "the bring-up needs bgfx with Vulkan (FF7_BGFX_RENDERERS=nx) or OpenGL ES (nx-gles)"
#endif

// newlib's heap bounds (nx_initheap.c sets them): this NRO's own heap, for the exit's "still locked" check
extern "C" char *fake_heap_start, *fake_heap_end;

namespace {

constexpr uint32_t kReset = BGFX_RESET_VSYNC;
constexpr uint32_t kMaxSeconds = 15 * 60;   // a forgotten bring-up ends itself (logged)
// One clear colour per second (RGBA) while no face button is held: none of them is red, green, blue or white.
constexpr uint32_t kCycle[] = {0x8020c0ff, 0xc0a020ff, 0x20a0a0ff, 0xc06020ff, 0x404040ff};
constexpr uint32_t kNetColour = 0xff80c0ff;   // pink, held while the network checks (tls) block the loop
constexpr uint64_t kHeapWindow = 0x6C000000ull;    // what the heap backend grants of the 2 GB (guest_mem_horizon.c)
constexpr uint64_t kCommit = 1ull << 30;            // 1 GB committed (or the budget, if lower)
constexpr uint64_t kStep = 32ull << 20;             // in 32 MB steps
constexpr uint64_t kMargin = 32ull << 20;           // of the process's unused memory, kept for what the kernel takes later
constexpr uint32_t kRate = 48000;
constexpr double kToneHz = 440.0;
constexpr float kToneGain = 0.25f;

// ---- [check] lines ----------------------------------------------------------------------------------------------
unsigned g_pass, g_fail;
char g_failed[8][160];   // the first failures, repeated in the summary

void vcheck(bool ok, const char *fmt, va_list ap)
{
    char text[480];
    vsnprintf(text, sizeof text, fmt, ap);
    nx_logf("[check] %s %s", ok ? "PASS" : "FAIL", text);
    if (ok) {
        ++g_pass;
    } else {
        if (g_fail < sizeof g_failed / sizeof g_failed[0]) {   // cut to fit
            const size_t len = strnlen(text, sizeof g_failed[0] - 1);
            memcpy(g_failed[g_fail], text, len);
            g_failed[g_fail][len] = 0;
        }
        ++g_fail;
    }
}

__attribute__((format(printf, 2, 3))) bool check(bool ok, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vcheck(ok, fmt, ap);
    va_end(ap);
    return ok;
}

void vinfo(const char *fmt, va_list ap)
{
    char text[480];
    vsnprintf(text, sizeof text, fmt, ap);
    nx_logf("[check] INFO %s", text);
}

__attribute__((format(printf, 1, 2))) void info(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vinfo(fmt, ap);
    va_end(ap);
}

uint64_t us_since(uint64_t t0) { return (armGetSystemTick() - t0) * 1000000 / armGetSystemTickFreq(); }
uint64_t ms_since(uint64_t t0) { return us_since(t0) / 1000; }
// nx_logf lines carry no time: the applet, focus, display and loop-gap lines say how long after main's start they
// happened ("t+N ms"), so a paused process, a broken focus path and a HOME press that never came look different.
uint64_t g_t_start;
uint64_t t_ms() { return ms_since(g_t_start); }

const char *op_mode_name(int m)
{
    return m == AppletOperationMode_Handheld ? "handheld" : m == AppletOperationMode_Console ? "docked" : "?";
}
int fs_now() { return (int)appletGetFocusState(); }
const char *focus_name(int f)
{
    return f == AppletFocusState_InFocus ? "InFocus" : f == AppletFocusState_OutOfFocus ? "OutOfFocus"
           : f == AppletFocusState_Background ? "Background" : "?";
}

// ---- applet hooks: every applet message appletMainLoop handles, logged ------------------------------------------
AppletHookCookie g_hook;

void on_applet_hook(AppletHookType hook, void *)
{
    static const char *const names[] = {"FocusState", "OperationMode", "PerformanceMode", "ExitRequest", "Resume",
                                        "CaptureButtonShortPressed", "AlbumScreenShotTaken", "RequestToDisplay"};
    const char *name = (unsigned)hook < sizeof names / sizeof names[0] ? names[hook] : "?";
    nx_logf("bringup: [t+%" PRIu64 " ms] applet message %s (hook %d): focus %s, operation mode %s, performance mode %d",
            t_ms(), name, (int)hook, focus_name((int)appletGetFocusState()), op_mode_name((int)appletGetOperationMode()),
            (int)appletGetPerformanceMode());
}

// ---- cores ------------------------------------------------------------------------------------------------------
void core_probe(void *arg) { static_cast<std::atomic<int> *>(arg)->store((int)svcGetCurrentProcessorNumber()); }

// Static, not on run_on_core's stack: a thread that does not finish in time is left running (and its Thread linked
// into libounce's thread list), so neither may go away under it. g_core_left marks it: the exit closes it if it has
// ended by then (close_threads_left), since an unclosed thread's stack stays locked in hbloader's heap (Q-S1-2 run 3).
Thread g_core_thread[4];
std::atomic<int> g_core_cpu[4];
bool g_core_left[4];

// Runs core_probe on `core` (0..3); returns the processor it ran on, -1 if the thread could not be made or started or
// did not finish within 1 s (a starved core must not hang the bring-up at its first step).
int run_on_core(int core)
{
    Thread &t = g_core_thread[core];
    std::atomic<int> &cpu = g_core_cpu[core];
    cpu.store(-1);
    Result rc = threadCreate(&t, core_probe, &cpu, nullptr, 0x10000, 0x2C, core);
    if (R_FAILED(rc)) {
        nx_logf("bringup: core %d: threadCreate(prio 0x2C) failed rc 0x%x", core, (unsigned)rc);
        return -1;
    }
    rc = threadStart(&t);
    if (R_FAILED(rc)) {
        nx_logf("bringup: core %d: threadStart failed rc 0x%x", core, (unsigned)rc);
        threadClose(&t);
        return -1;
    }
    const uint64_t t0 = armGetSystemTick();
    const Result wrc = svcWaitSynchronizationSingle(t.handle, 1000000000ull);
    if (R_FAILED(wrc)) {
        check(false, "core %d test thread did not finish within 1 s (wait rc 0x%x, processor seen %d): left running, "
                     "not closed (the exit tries again)", core, (unsigned)wrc, cpu.load());
        g_core_left[core] = true;
        return -1;
    }
    threadClose(&t);
    nx_logf("bringup: core %d: test thread ran on processor %d (finished in %" PRIu64 " us)", core, cpu.load(),
            us_since(t0));
    return cpu.load();
}

void check_cores()
{
    u64 mask = 0;
    const Result rc = svcGetInfo(&mask, InfoType_CoreMask, CUR_PROCESS_HANDLE, 0);
    nx_logf("bringup: svcGetInfo(CoreMask) = 0x%" PRIx64 " (rc 0x%x); main thread on processor %u", (uint64_t)mask,
            (unsigned)rc, (unsigned)svcGetCurrentProcessorNumber());
    check(R_SUCCEEDED(rc) && (mask & 2), "core 1 is in the core mask (0x%" PRIx64 ", rc 0x%x)", (uint64_t)mask,
          (unsigned)rc);
    int on1 = -1;
    for (int core = 0; core < 4; core++) {
        const int on = run_on_core(core);
        if (core == 1) on1 = on;
    }
    check(on1 == 1, "core 1 test thread ran (on processor %d)", on1);
}

// ---- detached threads (M3 task 1; Q-M3-1; Q-S1-2 run 3) --------------------------------------------------------
// libsysbase's pthread_detach returned ENOSYS and std::thread::detach() threw (and aborted) until nx_thread_detach.c
// defined __syscall_thread_detach. That hook only marks the game's thread registry, which the bring-up does not link:
// here it only returns 0, and nothing closes a detached thread when it ends. libnx's threadCreate memaligns the stack
// from the heap and svcMapMemory mirrors it, which leaves those heap pages borrowed (perm 0) until threadClose unmaps
// them; and nothing is closed when an NRO returns to hbloader. Until Q-S1-2 run 3 the std::thread below was detached
// and never closed: its 132 KB stack stayed borrowed at heap 0x798b127000, and hbmenu, loaded into the same heap,
// faulted on that very address. The game reaps a detached thread from its pump once the kernel says it has ended
// (nx_exit.c, nx_exit_reap_detached: pthread_join, which returns at once, threadCloses and frees the Thread). Here:
// detach both, wait for each end on the thread's handle (at most 1 s), see what the end alone released, reap the way
// the game does (only an ended thread whose stack is still held), then check that the stack's heap pages are plain
// heap again and its mirror is unmapped.
void *detach_probe(void *arg)
{
    static_cast<std::atomic<int> *>(arg)->store(1);
    return nullptr;
}

struct DetachedProbe {
    const char *name;
    bool made;
    pthread_t th;             // a libnx Thread * underneath (libnx's and libounce's __syscall_thread_create)
    Handle handle;
    uint64_t stack, mirror;   // its stack_mem (heap) and stack_mirror (stack region), copied before the detach
    uint64_t stack_sz;
    bool ended;               // its handle signalled within 1 s
    bool held_after_end;      // the stack was still locked once it ended: only a reap releases it
    bool reaped;              // joined (the game's reap)
    bool released;            // the stack's heap block is plain heap again and its mirror unmapped
};

// What svcQueryMemory says of the block holding a: plain heap (Heap, no attribute, RW), or unmapped.
bool block_plain_heap(uint64_t a)
{
    MemoryInfo mi;
    u32 pi = 0;
    return R_SUCCEEDED(svcQueryMemory(&mi, &pi, a)) && (mi.type & 0xff) == 5 &&
           !nx_mem_block_odd(mi.type & 0xff, mi.attr, mi.perm);
}
bool block_unmapped(uint64_t a)
{
    MemoryInfo mi;
    u32 pi = 0;
    return R_SUCCEEDED(svcQueryMemory(&mi, &pi, a)) && (mi.type & 0xff) == 0;
}

void probe_take(DetachedProbe &p, pthread_t th)
{
    const Thread *t = reinterpret_cast<const Thread *>(th);
    p.made = true, p.th = th, p.handle = t->handle;
    p.stack = (uint64_t)(uintptr_t)t->stack_mem, p.mirror = (uint64_t)(uintptr_t)t->stack_mirror;
    p.stack_sz = (uint64_t)t->stack_sz;
}

void probe_reap(DetachedProbe &p)
{
    if (!p.made) return;
    const Result wrc = svcWaitSynchronizationSingle(p.handle, 1000000000ull);
    p.ended = R_SUCCEEDED(wrc);
    p.held_after_end = !block_plain_heap(p.stack);
    if (p.ended && p.held_after_end) {
        pthread_join(p.th, nullptr);   // the game's reap (nx_exit.c join_one); its rc is always 0, so not judged
        p.reaped = true;
    }
    // a stack with no mirror of its own (mirror == stack) has no mirror to unmap
    const bool heap_plain = block_plain_heap(p.stack), mirror_gone = p.mirror == p.stack || block_unmapped(p.mirror);
    p.released = heap_plain && mirror_gone;
    nx_logf("bringup: detach %s: stack 0x%" PRIx64 " (stack_sz 0x%" PRIx64 ") mirror 0x%" PRIx64 "; %s (wait rc 0x%x); "
            "the end alone left the stack %s; %s; now the stack's heap is %s and the mirror %s",
            p.name, p.stack, p.stack_sz, p.mirror, p.ended ? "ended" : "NOT ENDED within 1 s", (unsigned)wrc,
            !p.ended ? "locked (it has not ended)"
                     : p.held_after_end ? "locked (nothing but a reap releases it)" : "released",
            p.reaped ? "reaped by pthread_join" : p.ended ? "no reap needed" : "not reaped (it may still run there)",
            heap_plain ? "plain" : "STILL LOCKED", mirror_gone ? "unmapped" : "STILL MAPPED");
}

const char *probe_outcome(const DetachedProbe &p)
{
    if (!p.made) return "not made";
    if (!p.ended) return "did not end";
    if (!p.released) return "STILL LOCKED";
    return p.reaped ? "released by the reap" : "released by its end";
}

void check_detach()
{
    static std::atomic<int> ran_std, ran_pt;
    DetachedProbe ps{}, pp{};
    ps.name = "std::thread", pp.name = "pthread";
    bool threw = false;
    try {
        std::thread th([] { ran_std.store(1); });
        probe_take(ps, th.native_handle());
        th.detach();
    } catch (const std::system_error &e) {
        threw = true;
        nx_logf("bringup: std::thread (or its detach) threw: %s (code %d)", e.what(), e.code().value());
    }
    pthread_t t;
    const int crc = pthread_create(&t, nullptr, detach_probe, &ran_pt);
    if (crc == 0) probe_take(pp, t);
    const int drc = crc == 0 ? pthread_detach(t) : -1;
    nx_logf("bringup: pthread_create rc %d, pthread_detach rc %d", crc, drc);
    probe_reap(ps);
    probe_reap(pp);
    check(!threw && drc == 0 && ran_std.load() == 1 && ran_pt.load() == 1,
          "detach: std::thread detach %s, pthread_detach rc %d, both ran %d/%d", threw ? "threw" : "returned", drc,
          ran_std.load(), ran_pt.load());
    check(ps.made && pp.made && ps.ended && pp.ended && ps.released && pp.released,
          "detach: both detached threads ended and their stacks were released (heap plain again, mirror unmapped): "
          "std::thread %s, pthread %s",
          probe_outcome(ps), probe_outcome(pp));
}

// ---- guest window -----------------------------------------------------------------------------------------------
bool g_guest_ok;        // guest_mem_init succeeded
uint64_t g_committed;   // bytes committed, in whole 32 MB steps from guest 0 up (steps holding a host hole skipped)
uint64_t g_step_mask;   // the committed steps: bit k is guest [k * 32 MB, +32 MB)

inline uint64_t pattern(uint32_t off) { return ((uint64_t)off << 32) | (off ^ 0xA5A5A5A5u); }

volatile uint64_t *guest_words(uint32_t off) { return static_cast<volatile uint64_t *>(G2H_RAW(off)); }

// Mismatches of the pattern in guest [lo, lo+size); the first few are logged.
uint64_t verify(uint32_t lo, uint64_t size, const char *pass, unsigned *logged)
{
    volatile uint64_t *p = guest_words(lo);
    const uint64_t n = size / 8;
    uint64_t bad = 0;
    for (uint64_t k = 0; k < n; k++) {
        const uint32_t off = lo + (uint32_t)(k * 8);
        const uint64_t got = p[k], want = pattern(off);
        if (got != want) {
            if (*logged < 8) {
                ++*logged;
                nx_logf("bringup: mem %s: guest 0x%08x: 0x%016" PRIx64 ", expected 0x%016" PRIx64, pass, off, got, want);
            }
            ++bad;
        }
    }
    return bad;
}

void used_memory(const char *when)
{
    u64 used = 0, total = 0;
    const Result r1 = svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);
    const Result r2 = svcGetInfo(&total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
    nx_logf("bringup: process memory %s: used %" PRIu64 " MB of %" PRIu64 " MB, %" PRIu64 " MB unused (rc 0x%x, 0x%x)",
            when, (uint64_t)used / NX_MB, (uint64_t)total / NX_MB, (uint64_t)(total > used ? total - used : 0) / NX_MB,
            (unsigned)r1, (unsigned)r2);
}

// The commit target: 1 GB, or the budget if lower: the process's unused memory (TotalMemorySize - UsedMemorySize) less
// a 32 MB margin, in whole steps. Logged.
uint64_t commit_target()
{
    u64 used = 0, total = 0;
    svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);
    svcGetInfo(&total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
    const uint64_t unused = total > used ? total - used : 0;
    const uint64_t budget = unused > kMargin ? (unused - kMargin) / kStep * kStep : 0;
    const uint64_t target = budget < kCommit ? budget : kCommit;
    nx_logf("bringup: guest commit target %" PRIu64 " MB: 1024 MB, or the budget if lower (%" PRIu64 " MB unused, less a %"
            PRIu64 " MB margin: %" PRIu64 " MB)", target / NX_MB, unused / NX_MB, kMargin / NX_MB, budget / NX_MB);
    return target;
}

bool holds_hole(uint32_t lo, uint64_t hi, const gm_hole *h, size_t n)
{
    for (size_t i = 0; i < n; i++)
        if (lo < h[i].hi && hi > h[i].lo) return true;
    return false;
}

void check_guest_window()
{
    used_memory("before guest_mem_init");
    uint64_t t0 = armGetSystemTick();
    const int rc = guest_mem_init(GUEST_WINDOW_SIZE, 0);
    const uint64_t base = (uint64_t)g_mem_base, win = guest_mem_window_size();
    const char *backend = guest_mem_os_backend();
    const bool heap = strcmp(backend, "heap") == 0;
    nx_logf("bringup: guest_mem_init(0x80000000, 0) = %d in %" PRIu64 " us: backend %s, g_mem_base 0x%" PRIx64 ", window %"
            PRIu64 " MB granted (its [guest_mem] lines are in ff7.log)", rc, us_since(t0), backend, base, win / NX_MB);
    nx_log_sync_game();
    if (!check(rc == 0, "guest_mem_init(2 GB window, any base) returned %d", rc)) return;
    g_guest_ok = true;
    gm_hole holes[GUEST_MEM_MAX_HOLES];
    size_t nh = guest_mem_holes(holes, GUEST_MEM_MAX_HOLES);
    if (nh > GUEST_MEM_MAX_HOLES) nh = GUEST_MEM_MAX_HOLES;
    for (size_t i = 0; i < nh; i++)
        nx_logf("bringup: host hole guest [0x%08x,0x%08x) (%u KB): never committed", holes[i].lo, holes[i].hi,
                (holes[i].hi - holes[i].lo) / 1024);
    if (heap) {
        check(win == kHeapWindow, "heap backend: window %" PRIu64 " MB granted (expected %" PRIu64 " MB, guest [0, 0x%08" PRIx64
              "))", win / NX_MB, kHeapWindow / NX_MB, kHeapWindow);
        check((base & 0x1FFFFFull) == 0, "heap backend: window base 0x%" PRIx64 " is 2 MB aligned", base);
    } else {
        check(win == GUEST_WINDOW_SIZE, "%s backend: window %" PRIu64 " MB granted (the %" PRIu64 " MB asked)", backend,
              win / NX_MB, (uint64_t)GUEST_WINDOW_SIZE / NX_MB);
        check((base & 0xFFFFFFFFull) == 0x80000000ull,
              "guest window base 0x%" PRIx64 ": low 32 bits 0x%08" PRIx64 " (expected 0x80000000)", base,
              (uint64_t)(base & 0xFFFFFFFFull));
    }
    check(base >= 0x100000000ull, "guest window base 0x%" PRIx64 " is above 4 GB", base);
    // nx_startup registered the release already (right after its heap restore, so it runs before it); this call does
    // nothing then, and keeps the bring-up correct on its own. Before ff7_audio_out_open: atexit runs last-in
    // first-out, so the release runs after the audio close.
    nx_guest_window_install_release();

    const uint64_t target = commit_target();
    uint64_t commit_us = 0, nonzero = 0, bad = 0, end = 0;
    unsigned logged = 0, steps = 0;
    const uint64_t t_all = armGetSystemTick();
    for (uint64_t lo = 0; g_committed < target && lo + kStep <= win; lo += kStep) {
        const uint32_t l = (uint32_t)lo, h = (uint32_t)(lo + kStep);
        if (holds_hole(l, lo + kStep, holes, nh)) {
            nx_logf("bringup: mem step [0x%08x,0x%08x) skipped: it holds a host hole", l, h);
            continue;
        }
        t0 = armGetSystemTick();
        const int crc = guest_mem_commit(l, h);
        const uint64_t c_us = us_since(t0);
        commit_us += c_us;
        if (!check(crc == 0, "guest_mem_commit step %u [0x%08x,0x%08x) returned %d after %" PRIu64 " us", steps, l, h,
                   crc, c_us)) {
            used_memory("at the failed commit");
            nx_log_sync_game();
            break;
        }
        volatile uint64_t *p = guest_words(l);
        const uint64_t n = kStep / 8;
        // freshly committed memory must read zero (the game's VirtualAlloc relies on it)
        t0 = armGetSystemTick();
        uint64_t nz = 0;
        for (uint64_t k = 0; k < n; k++) nz += p[k] != 0;
        const uint64_t z_us = us_since(t0);
        nonzero += nz;
        t0 = armGetSystemTick();
        for (uint64_t k = 0; k < n; k++) p[k] = pattern(l + (uint32_t)(k * 8));
        const uint64_t w_us = us_since(t0);
        t0 = armGetSystemTick();
        const uint64_t b = verify(l, kStep, "step verify", &logged);
        const uint64_t v_us = us_since(t0);
        bad += b;
        nx_logf("bringup: mem step %2u [0x%08x,0x%08x): commit %" PRIu64 " us, zero scan %" PRIu64 " us (%" PRIu64
                " non-zero words), write %" PRIu64 " us, verify %" PRIu64 " us (%" PRIu64 " bad words)",
                steps, l, h, c_us, z_us, nz, w_us, v_us, b);
        g_step_mask |= 1ull << (lo / kStep);
        g_committed += kStep;
        end = lo + kStep;
        ++steps;
    }
    const uint64_t all_ms = ms_since(t_all);
    check(target && g_committed == target,
          "%" PRIu64 " MB committed of the %" PRIu64 " MB target: %u steps of 32 MB; commit calls %" PRIu64
          " ms in all, steps with their scans %" PRIu64 " ms",
          g_committed / NX_MB, target / NX_MB, steps, commit_us / 1000, all_ms);
    if (!g_committed) return;
    check(nonzero == 0, "freshly committed memory reads zero (%" PRIu64 " MB scanned, %" PRIu64 " non-zero words)",
          g_committed / NX_MB, nonzero);
    check(bad == 0, "pattern verify per step (%" PRIu64 " MB, %" PRIu64 " bad words)", g_committed / NX_MB, bad);
    // again over every step, once every step is written: two steps backed by the same memory would show here
    t0 = armGetSystemTick();
    uint64_t bad2 = 0;
    int all_committed = 1;
    for (uint64_t lo = 0; lo < end; lo += kStep)
        if (g_step_mask & (1ull << (lo / kStep))) bad2 += verify((uint32_t)lo, kStep, "full verify", &logged);
    check(bad2 == 0,
          "pattern verify of all %" PRIu64 " MB after the last step (no aliasing between steps): %" PRIu64
          " bad words in %" PRIu64 " ms",
          g_committed / NX_MB, bad2, ms_since(t0));
    // zeroed again, as committed guest memory is (ff7_pad_finish reads two game words in it)
    t0 = armGetSystemTick();
    for (uint64_t lo = 0; lo < end; lo += kStep)
        if (g_step_mask & (1ull << (lo / kStep))) {
            memset(G2H_RAW((uint32_t)lo), 0, kStep);
            all_committed &= guest_mem_committed((uint32_t)lo, (uint32_t)(lo + kStep)) == 1;
        }
    nx_logf("bringup: mem: %" PRIu64 " MB zeroed again in %" PRIu64 " ms", g_committed / NX_MB, ms_since(t0));
    check(all_committed, "guest_mem_committed = 1 for each of the %u committed steps", steps);
    if (end < win)
        check(guest_mem_committed((uint32_t)end, (uint32_t)end + 0x1000) == 0,
              "guest_mem_committed says the page after the committed part is not committed");
    const uint64_t mapped = nx_guest_window_log_blocks("after the commit");
    check(mapped == g_committed, "svcQueryMemory sees %" PRIu64 " MB mapped in the window, host holes left out (committed %"
          PRIu64 " MB)", mapped / NX_MB, g_committed / NX_MB);
    used_memory("after the commit");
    nx_heap_log_usage();
    nx_log_sync_game();
}

// ---- audio: a 440 Hz sine while Y is held -------------------------------------------------------------------------
std::atomic<bool> g_tone{false};
std::atomic<uint64_t> g_mix_calls{0}, g_mix_frames{0}, g_tone_frames{0};
double g_phase;   // cycles, 0..1; feeder thread only, continuous across calls and across tone on/off
float g_gain;     // ramps to the target over 5 ms, so starting and stopping do not click

void mix_sine(float *out, int frames)
{
    const float target = g_tone.load(std::memory_order_relaxed) ? kToneGain : 0.0f;
    const float step = kToneGain / (kRate * 0.005f);
    uint64_t audible = 0;
    for (int i = 0; i < frames; i++) {
        if (g_gain < target) g_gain = g_gain + step > target ? target : g_gain + step;
        else if (g_gain > target) g_gain = g_gain - step < target ? target : g_gain - step;
        const float s = g_gain * sinf((float)(2.0 * M_PI * g_phase));
        g_phase += kToneHz / kRate;
        if (g_phase >= 1.0) g_phase -= 1.0;
        out[2 * i] = out[2 * i + 1] = s;
        audible += g_gain > 0.0f;
    }
    g_mix_calls.fetch_add(1, std::memory_order_relaxed);
    g_mix_frames.fetch_add((uint64_t)frames, std::memory_order_relaxed);
    g_tone_frames.fetch_add(audible, std::memory_order_relaxed);
}

void atexit_audio_note()
{
    nx_logf("bringup: atexit: the audio output's atexit close is next (main closed it before the exit check: nothing "
            "left to do, unless main never got there)");
}

bool open_audio()
{
    nx_logf("bringup: ff7_audio_out_open(%u, 440 Hz sine while Y is held) (its [audio] lines are in ff7.log)",
            (unsigned)kRate);
    const uint64_t t0 = armGetSystemTick();
    const int rc = ff7_audio_out_open((int)kRate, mix_sine);
    nx_log_sync_game();
    if (!check(rc == 0, "ff7_audio_out_open(48000) returned %d in %" PRIu64 " ms", rc, ms_since(t0))) return false;
    // registered after the open's own atexit(ff7_audio_out_close), so it runs just before it
    if (atexit(atexit_audio_note) != 0) nx_logf("bringup: atexit(atexit_audio_note) failed");
    return true;
}

// ---- bgfx -------------------------------------------------------------------------------------------------------
// bgfx's fatal errors to nx.log. A fatal error that is not a debug check ends the program through nx_fatal (logged,
// shown, heap restored) in place of bgfx's abort(), which would leave no trace. traceVargs is called only by a debug
// bgfx (BX_CONFIG_DEBUG=1); this release build's renderer traces are in gfx_trace() (log_gfx_trace).
struct NxBgfxCallback final : bgfx::CallbackI {
    void fatal(const char *file, uint16_t line, bgfx::Fatal::Enum code, const char *str) override
    {
        nx_logf("bringup: bgfx FATAL 0x%08x at %s:%u: %s", (unsigned)code, file, (unsigned)line, str);
        if (code != bgfx::Fatal::DebugCheck) {
            char msg[256];
            snprintf(msg, sizeof msg, "bgfx fatal error 0x%08x: %s", (unsigned)code, str);
            nx_fatal(msg);
        }
    }
    void traceVargs(const char *file, uint16_t line, const char *format, va_list args) override
    {
        char text[1024];
        vsnprintf(text, sizeof text, format, args);
        nx_logf("bringup: bgfx %s:%u: %s", file, (unsigned)line, text);
    }
    void profilerBegin(const char *, uint32_t, const char *, uint16_t) override {}
    void profilerBeginLiteral(const char *, uint32_t, const char *, uint16_t) override {}
    void profilerEnd() override {}
    uint32_t cacheReadSize(uint64_t) override { return 0; }
    bool cacheRead(uint64_t, void *, uint32_t) override { return false; }
    void cacheWrite(uint64_t, const void *, uint32_t) override {}
    void screenShot(const char *, uint32_t, uint32_t, uint32_t, bgfx::TextureFormat::Enum, const void *, uint32_t,
                    bool) override {}
    void captureBegin(uint32_t, uint32_t, uint32_t, bgfx::TextureFormat::Enum, bool) override {}
    void captureEnd() override {}
    void captureFrame(const void *, uint32_t) override {}
};

NxBgfxCallback g_callback;

// The whole start-up trace to nx.log, in writes of whole lines under nx_logf's 1 KB (one write cut the rest off).
void log_gfx_trace(const char *why)
{
    const char *t = gfx_trace();
    if (!t || !*t) {
        nx_logf("bringup: bgfx " BRINGUP_GFX " trace (%s): empty", why);
        return;
    }
    nx_logf("bringup: bgfx " BRINGUP_GFX " trace (%s):", why);
    constexpr size_t kChunk = 960;
    while (*t) {
        size_t n = strnlen(t, kChunk);
        if (t[n]) {   // more follows: end the chunk after its last whole line (a longer line is cut where it is)
            size_t cut = n;
            while (cut > 0 && t[cut - 1] != '\n') --cut;
            if (cut) n = cut;
        }
        nx_logf("%.*s", (int)n, t);
        t += n;
    }
}

// bgfx is running a renderer other than the build's (no fallback is asked for, but device loss can switch to Noop):
// the trace says why; then the program ends.
[[noreturn]] void fatal_wrong_renderer(const char *when)
{
    nx_logf("[check] FAIL %s: bgfx's renderer is %s, not " BRINGUP_GFX, when,
            bgfx::getRendererName(bgfx::getRendererType()));
    log_gfx_trace(when);
    nx_heap_log_usage();
    nx_fatal("bgfx is not running " BRINGUP_GFX " (" BRINGUP_GFX_LIB "); see nx.log.");
}

#if BGFX_CONFIG_RENDERER_OPENGLES
// Switch 1: the window's own size (nwindowGetDimensions) is the backbuffer's, at start and after every reset: switch-mesa
// sizes its surface from the window, and a new size reaches the window only through bgfx's reset (patches/bgfx/nx-0003).
void check_window_size(NWindow *nw, uint32_t width, uint32_t height, const char *when)
{
    u32 w = 0, h = 0;
    const Result rc = nwindowGetDimensions(nw, &w, &h);
    if (!check(R_SUCCEEDED(rc) && w == width && h == height,
               "%s: the window is %ux%u (rc 0x%x), the backbuffer %ux%u", when, (unsigned)w, (unsigned)h, (unsigned)rc,
               (unsigned)width, (unsigned)height))
        log_gfx_trace(when);
}
#endif

// ---- pad --------------------------------------------------------------------------------------------------------
// The Switch's face buttons and the XInput bit each must reach the game as, by layout (FF7NX_PAD_LAYOUT in env.txt,
// read as nx_platform.c reads it). Nintendo (default): by position, so A (the right button) is XInput B, the
// confirm button; Xbox: by letter. The colour each one sets.
struct FaceButton {
    const char *name;
    u64 hid;
    uint16_t xi[2];   // [nintendo, xbox]
    uint32_t colour;
    const char *colour_name;
};
constexpr FaceButton kFace[] = {
    {"A", HidNpadButton_A, {0x2000, 0x1000}, 0xff0000ff, "red"},
    {"B", HidNpadButton_B, {0x1000, 0x2000}, 0x00ff00ff, "green"},
    {"X", HidNpadButton_X, {0x8000, 0x4000}, 0x0000ffff, "blue"},
    {"Y", HidNpadButton_Y, {0x4000, 0x8000}, 0xffffffff, "white"},
};
constexpr u64 kFaceHid = HidNpadButton_A | HidNpadButton_B | HidNpadButton_X | HidNpadButton_Y;

const char *xi_name(uint16_t bit)
{
    switch (bit) {
    case 0x1: return "Up";
    case 0x2: return "Down";
    case 0x4: return "Left";
    case 0x8: return "Right";
    case 0x10: return "Start";
    case 0x20: return "Back";
    case 0x40: return "LThumb";
    case 0x80: return "RThumb";
    case 0x100: return "LB";
    case 0x200: return "RB";
    case 0x1000: return "A";
    case 0x2000: return "B";
    case 0x4000: return "X";
    case 0x8000: return "Y";
    default: return "?";
    }
}

void xi_names(uint16_t b, char *out, size_t n)
{
    out[0] = 0;
    for (unsigned i = 0; i < 16; i++)
        if (b & (1u << i)) {
            const size_t len = strlen(out);
            snprintf(out + len, n - len, "%s%s", len ? " " : "", xi_name((uint16_t)(1u << i)));
        }
}

void hid_names(u64 b, char *out, size_t n)
{
    static const char *const names[16] = {"A", "B", "X", "Y", "LStick", "RStick", "L", "R",
                                          "ZL", "ZR", "Plus", "Minus", "Left", "Up", "Right", "Down"};
    out[0] = 0;
    for (unsigned i = 0; i < 16; i++)
        if (b & (1ull << i)) {
            const size_t len = strlen(out);
            snprintf(out + len, n - len, "%s%s", len ? " " : "", names[i]);
        }
}

// ---- the exit: nothing this NRO made may stay locked in hbloader's heap (Q-S1-2 run 3) --------------------------
// The next NRO (hbmenu) is loaded into this process and reuses this heap; a page still borrowed there faults it (run
// 3: Data Abort at 0x798b127000, the start of an unclosed thread's stack). Runs before main returns, never in atexit.

// Core threads a timeout left running (g_core_left): closed now if they have ended since (up to 1 s each). Returns how
// many are still open.
unsigned close_threads_left()
{
    unsigned open = 0;
    for (int core = 0; core < 4; core++) {
        if (!g_core_left[core]) continue;
        Thread &t = g_core_thread[core];
        const Result wrc = svcWaitSynchronizationSingle(t.handle, 1000000000ull);
        const Result crc = R_SUCCEEDED(wrc) ? threadClose(&t) : wrc;
        if (R_SUCCEEDED(crc)) {
            g_core_left[core] = false;
            nx_logf("bringup: exit: core %d's test thread had ended: closed now", core);
        } else {
            ++open;
            nx_logf("bringup: exit: core %d's test thread is still open (wait rc 0x%x, close rc 0x%x): its stack stays "
                    "locked", core, (unsigned)wrc, (unsigned)crc);
        }
    }
    return open;
}

// Walks the heap region and places every block that is not plain heap against this NRO's own heap (nx_heap_place).
// Logs each one inside it ("bringup: still locked at exit: [..."), capped, and returns how many; *ok is false when the
// walk could not be done (the caller then fails the check: an unknown answer is not "nothing").
constexpr unsigned kLockedLines = 16;
unsigned heap_locked_at_exit(bool *ok, char *summary, size_t n)
{
    *ok = false;
    summary[0] = 0;
    uint64_t base = 0, size = 0;
    const Result r1 = svcGetInfo(&base, InfoType_HeapRegionAddress, CUR_PROCESS_HANDLE, 0);
    const Result r2 = svcGetInfo(&size, InfoType_HeapRegionSize, CUR_PROCESS_HANDLE, 0);
    const uint64_t lo = (uint64_t)(uintptr_t)fake_heap_start, hi = (uint64_t)(uintptr_t)fake_heap_end;
    if (R_FAILED(r1) || R_FAILED(r2) || size == 0 || hi <= lo) {
        snprintf(summary, n, "not walked: svcGetInfo(heap region) rc 0x%x/0x%x size 0x%" PRIx64 ", own heap [0x%" PRIx64
                 ", 0x%" PRIx64 ")", (unsigned)r1, (unsigned)r2, size, lo, hi);
        return 0;
    }
    const uint64_t end = base + size;
    unsigned count[3] = {0, 0, 0};
    uint64_t bytes[3] = {0, 0, 0};
    uint64_t a = base;
    bool walked = true;
    while (a < end) {
        MemoryInfo mi;
        u32 pi = 0;
        const Result rc = svcQueryMemory(&mi, &pi, a);
        if (R_FAILED(rc) || mi.size == 0) {
            nx_logf("bringup: still locked at exit: svcQueryMemory(0x%" PRIx64 ") rc 0x%x: the walk stopped", a,
                    (unsigned)rc);
            walked = false;
            break;
        }
        const uint64_t bend = mi.addr + mi.size;
        if (nx_mem_block_odd(mi.type & 0xff, mi.attr, mi.perm)) {
            const int at = nx_heap_place(mi.addr, mi.size, lo, hi);
            ++count[at];
            bytes[at] += mi.size;
            if (at == NX_HEAP_PLACE_OWN && count[at] <= kLockedLines) {
                char attr[96];
                nx_logf("bringup: still locked at exit: [0x%" PRIx64 ", +0x%" PRIx64 ") type 0x%x attr %s perm %u "
                        "ipc %u device %u, in this NRO's heap (hbmenu would fault here)%s",
                        (uint64_t)mi.addr, (uint64_t)mi.size, (unsigned)(mi.type & 0xff),
                        nx_mem_attr_text(mi.attr, attr, sizeof attr), (unsigned)mi.perm, (unsigned)mi.ipc_refcount,
                        (unsigned)mi.device_refcount, count[at] == kLockedLines ? " (the last one logged)" : "");
            }
        }
        if (bend <= a) break;
        a = bend;
    }
    *ok = walked;
    snprintf(summary, n,
             "%u block(s), %" PRIu64 " KB, not plain heap in this NRO's heap [0x%" PRIx64 ", 0x%" PRIx64 "); outside "
             "it: %u below (%" PRIu64 " KB: hbloader's mapping of this NRO's image, hbloader's to release), %u above (%"
             PRIu64 " KB: the guest window's heap sources, its atexit release unmaps them)",
             count[NX_HEAP_PLACE_OWN], bytes[NX_HEAP_PLACE_OWN] >> 10, lo, hi, count[NX_HEAP_PLACE_BELOW],
             bytes[NX_HEAP_PLACE_BELOW] >> 10, count[NX_HEAP_PLACE_ABOVE], bytes[NX_HEAP_PLACE_ABOVE] >> 10);
    return count[NX_HEAP_PLACE_OWN];
}

}  // namespace

// The [check] helpers for the C checks (tls_check.c): counted in the summary like main's own lines.
extern "C" int bringup_check(int ok, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vcheck(ok != 0, fmt, ap);
    va_end(ap);
    return ok != 0;
}

extern "C" void bringup_info(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vinfo(fmt, ap);
    va_end(ap);
}

int main(int argc, char **argv)
{
    (void)argc, (void)argv;
    g_t_start = armGetSystemTick();
    nx_startup();   // registers the heap restore (atexit); an applet-mode launch ends here with its message
    nx_logf("bringup: start (M2 Task 14: cores, guest window, audio, " BRINGUP_GFX ", pad, display, focus; Plus exits)");
    appletHook(&g_hook, on_applet_hook, nullptr);
    nx_logf("bringup: applet type %d, operation mode %s, performance mode %d, focus %s", (int)appletGetAppletType(),
            op_mode_name((int)appletGetOperationMode()), (int)appletGetPerformanceMode(),
            focus_name((int)appletGetFocusState()));

    check_cores();
    check_detach();
    check_guest_window();   // registers the window release (atexit) before the audio opens
    const bool audio = open_audio();

    // ---- the window: the game's ff7_platform_window (its first call sets the focus mode, the mode sizes, the frame
    // rates and the pad up: nx_platform.c's platform_init)
    int pw = 0, ph = 0;
    NWindow *nw = static_cast<NWindow *>(ff7_platform_window(&pw, &ph));
    const int nw_valid = nw ? (int)nwindowIsValid(nw) : 0;
    check(nw && nw_valid, "ff7_platform_window: window %p (valid %d), %dx%d", (void *)nw, nw_valid, pw, ph);
    if (!nw) nx_fatal("ff7_platform_window returned no window.");
#ifdef __SWITCH2__
    {
        u16 num = 0, den = 0;
        const Result rci = nwindowGetPresentInterval(nw, &num, &den);
        nx_logf("bringup: present interval rc 0x%x %u/%u s", (unsigned)rci, (unsigned)num, (unsigned)den);
    }
#else
    nx_logf("bringup: present interval: not read (libnx has no nwindowGetPresentInterval; Switch 1 runs at 60 Hz)");
#endif
    uint32_t width = (uint32_t)pw, height = (uint32_t)ph;
    if (width == 0 || height == 0) {
        width = 1920, height = 1080;
        nx_logf("bringup: the window reports no size; bgfx starts at %ux%u", (unsigned)width, (unsigned)height);
    }

    // ---- bgfx: Vulkan or OpenGL ES (kRenderer)
    // Single-threaded bgfx: renderFrame before init makes the calling thread the render thread.
    const bgfx::RenderFrame::Enum rf = bgfx::renderFrame();
    nx_logf("bringup: bgfx::renderFrame() before init = %d (single-threaded)", (int)rf);
    bgfx::Init init;
    init.type = kRenderer;
    init.swapChain.nwh = nw;
    init.swapChain.width = width;
    init.swapChain.height = height;
    init.reset = kReset;
    init.callback = &g_callback;
    init.fallback = false;   // a renderer failure must fail init, not quietly give the Noop renderer
    nx_logf("bringup: bgfx::init(" BRINGUP_GFX ", no fallback, nwh %p, %ux%u, reset 0x%x)", (void *)nw, (unsigned)width,
            (unsigned)height, (unsigned)kReset);
    const u64 freq = armGetSystemTickFreq();
    const u64 t_init = armGetSystemTick();
    if (!bgfx::init(init)) {
        nx_logf("[check] FAIL bgfx::init (" BRINGUP_GFX ") failed after %" PRIu64 " ms", ms_since(t_init));
        log_gfx_trace("bgfx::init failed");
        nx_heap_log_usage();
        nx_fatal("bgfx::init (" BRINGUP_GFX " on " BRINGUP_GFX_LIB ") failed; see nx.log.");
    }
    if (bgfx::getRendererType() != kRenderer) fatal_wrong_renderer("after bgfx::init");
    log_gfx_trace("bgfx::init ok");
    const bgfx::Caps *caps = bgfx::getCaps();
    check(true, "bgfx::init in %" PRIu64 " ms: renderer %s, vendor 0x%04x device 0x%04x, %u GPU(s), maxTextureSize %u",
          ms_since(t_init), bgfx::getRendererName(bgfx::getRendererType()), (unsigned)caps->vendorId,
          (unsigned)caps->deviceId, (unsigned)caps->numGPUs, (unsigned)caps->limits.maxTextureSize);
#if BGFX_CONFIG_RENDERER_OPENGLES
    // single-threaded bgfx: this thread renders, with bgfx's EGL context current
    const GLubyte *gl_vendor = glGetString(GL_VENDOR), *gl_renderer = glGetString(GL_RENDERER),
                  *gl_version = glGetString(GL_VERSION);
    info("GL_VENDOR '%s', GL_RENDERER '%s', GL_VERSION '%s'", gl_vendor ? (const char *)gl_vendor : "(null)",
         gl_renderer ? (const char *)gl_renderer : "(null)", gl_version ? (const char *)gl_version : "(null)");
    check_window_size(nw, width, height, "after bgfx::init");
    // bgfx's clear quad (its programs vs_clear + fs_clear0..N-1, one per frame-buffer attachment count) is made by init
    // from bgfx's embedded OpenGL ES shaders. Without them (BGFX_PLATFORM_SUPPORTS_ESSL, cmake/bgfx.cmake) none of its
    // programs exists and the first touched view's submit reads a program that was never made (Q-S1-2 run 1: a data
    // abort). bgfx's own program count is the direct evidence: every program init makes (the clear quad's, the debug
    // text's, any compute fallback's) comes from that embedded table, so without it the count is 0. Judged here, before
    // the first touch, so a missing table is a FAIL and a fatal, not a crash.
    {
        const bgfx::Stats *st = bgfx::getStats();
        const unsigned need = (unsigned)caps->limits.maxFBAttachments;
        if (!check(st->numPrograms >= need,
                   "bgfx's embedded OpenGL ES shaders: %u program(s) and %u shader(s) after init (the clear quad's %u "
                   "programs need them)", (unsigned)st->numPrograms, (unsigned)st->numShaders, need)) {
            log_gfx_trace("no clear quad programs");
            nx_heap_log_usage();
            nx_fatal("bgfx has no embedded OpenGL ES shaders (its clear quad); see nx.log.");
        }
    }
#endif
    nx_heap_log_usage();
    bgfx::setViewRect(0, 0, 0, bgfx::BackbufferRatio::Equal);

    // ---- the pad: the game's path, and the raw HID buttons to judge it by
    const char *lay = getenv("FF7NX_PAD_LAYOUT");
    const int layout = lay && (!strcmp(lay, "xbox") || !strcmp(lay, "1"));
    // ff7_pad_finish reads two game words (0x9A864C, 0xDC16B4) through G2H: only with that memory committed
    const bool game_pad = g_guest_ok && guest_mem_committed(0, 0x01000000);
    if (!game_pad)
        check(false, "the game's pad path (ff7_platform_pad_state) needs guest memory 0..16 MB committed: the buttons "
                     "are read through nx_pad_to_xinput alone");
    nx_logf("bringup: pad: layout %s; %s", layout ? "xbox" : "nintendo",
            game_pad ? "ff7_platform_pad_state (nx_pad_to_xinput + ff7_pad_finish)" : "nx_pad_to_xinput only");
    PadState raw;
    padInitializeAny(&raw);
    padUpdate(&raw);   // the buttons still held from the launch (R) are the starting state, not presses
    nx_logf("bringup: buttons held at the start: hid 0x%" PRIx64, (uint64_t)padGetButtons(&raw));
    int pad_result[4] = {0, 0, 0, 0};   // per face button: 0 not judged, 1 pass, -1 failed at least once

    // ---- display and focus state
    nx_display disp = {};
    nx_display_poll(&disp, (uint32_t)pw, (uint32_t)ph);   // the starting size: later polls report changes
    int op_mode = (int)appletGetOperationMode();
    int focus = (int)appletGetFocusState();
    int parked = 0;
    unsigned op_changes = 0, size_changes = 0, parks = 0, resumes = 0;
    u64 park_tick = 0, prev_iter = 0;
    unsigned gaps = 0;

#ifdef FF7NX_TLS_CHECK
    // M4a's TLS spike (FF7NX_TLS): after the display checks, before the loop (the loop's per-second counts start after).
    // Its HTTPS calls block this thread for seconds to minutes: no frame is drawn and the applet messages (HOME, a dock
    // change) wait until the loop. The screen shows it (Q-S1-2 run 1, R20): a steady pink, in neither the cycle nor the
    // button colours, presented before the checks and held until the cycle starts.
    info("network checks: the screen stays pink while they run (up to 2.5 minutes); the steps start once the colours "
         "cycle");
    for (int i = 0; i < 3; i++) {   // every buffer of the swap chain holds it
        bgfx::setViewClear(0, BGFX_CLEAR_COLOR | BGFX_CLEAR_DEPTH, kNetColour, 1.0f, 0);
        bgfx::touch(0);
        bgfx::frame();
    }
    bringup_tls_check();
    nx_heap_log_usage();
#else
    nx_logf("bringup: tls: not built in (FF7NX_TLS=off)");
#endif

    info("now: press A, B, X and Y (red, green, blue, white), hold Y for the tone, dock and undock, HOME for 5 s and "
         "back, then Plus");
    const u64 t0 = armGetSystemTick();
    u64 t_sec = t0, last_press = 0;
    uint32_t frames = 0, frames_sec = 0, second = 0, pressed_colour = 0;
    uint64_t mix_frames_prev = g_mix_frames.load(), mix_calls_prev = g_mix_calls.load(), tone_prev = g_tone_frames.load();
    bool audio_judged = false, frames_judged = false, tone_on = false;
#if BGFX_CONFIG_RENDERER_OPENGLES
    bool window_reset = false;
#endif
    uint16_t last_xi = 0;
    u64 last_hid = padGetButtons(&raw) & 0xFFFF;
    uint8_t last_lt = 0, last_rt = 0;
    const char *why = "?";
    for (;;) {
        // the only applet pump (M2-R25): focus, operation mode and the exit request are refreshed here
        if (!appletMainLoop()) {
            why = "the system asked the program to exit";
            break;
        }
        const u64 now = armGetSystemTick();
        // An iteration takes a frame (or 50 ms parked). More than 1 s since the last one: the process did not run -
        // AM can pause it on HOME before main sees FocusStateChanged(Background), and on resume focus reads InFocus
        // again, so without this line nothing would show the HOME visit at all.
        if (prev_iter && now - prev_iter > freq) {
            ++gaps;
            nx_logf("bringup: [t+%" PRIu64 " ms] the loop did not run for %" PRIu64 " ms (process paused by the system?); "
                    "focus now %s, operation mode %s", t_ms(), (now - prev_iter) * 1000 / freq, focus_name(fs_now()),
                    op_mode_name((int)appletGetOperationMode()));
        }
        prev_iter = now;

        const int om = (int)appletGetOperationMode();
        if (om != op_mode) {
            ++op_changes;
            info("[t+%" PRIu64 " ms] operation mode change #%u: %s -> %s", t_ms(), op_changes, op_mode_name(op_mode),
                 op_mode_name(om));
            op_mode = om;
        }
        const int fs = (int)appletGetFocusState();
        if (fs != focus) {
            nx_logf("bringup: [t+%" PRIu64 " ms] focus %s -> %s", t_ms(), focus_name(focus), focus_name(fs));
            focus = fs;
        }
        const nx_focus_action fa = nx_focus_step(&parked, fs);
        if (fa == NX_PARK) {
            ++parks;
            park_tick = now;
            info("[t+%" PRIu64 " ms] focus park #%u: nx_focus_step -> NX_PARK (focus %s): no frames drawn, audio paused",
                 t_ms(), parks, focus_name(fs));
            if (audio) ff7_audio_out_pause(1);
            nx_log_sync_game();
        } else if (fa == NX_RESUME) {
            ++resumes;
            info("[t+%" PRIu64 " ms] focus resume #%u: nx_focus_step -> NX_RESUME (focus %s) after %" PRIu64
                 " ms parked: drawing again, audio resumed",
                 t_ms(), resumes, focus_name(fs), (now - park_tick) * 1000 / freq);
            if (audio) ff7_audio_out_pause(0);
            nx_log_sync_game();
            t_sec = now;   // the per-second counts restart
            frames_sec = 0;
        }
        if (parked) {
            svcSleepThread(50ll * 1000 * 1000);
            continue;
        }

        // the size through the game's path (ff7_platform_window logs "nx: display WxH" itself on a change)
        pw = ph = 0;
        ff7_platform_window(&pw, &ph);
        const uint32_t ow = disp.w, oh = disp.h;
        if (nx_display_poll(&disp, (uint32_t)pw, (uint32_t)ph)) {
            ++size_changes;
            info("[t+%" PRIu64 " ms] display size change #%u: %ux%u -> %dx%d (operation mode %s)", t_ms(), size_changes,
                 (unsigned)ow, (unsigned)oh, pw, ph, op_mode_name(op_mode));
        }
        if (pw > 0 && ph > 0 && ((uint32_t)pw != width || (uint32_t)ph != height)) {
            nx_logf("bringup: [t+%" PRIu64 " ms] bgfx::reset %ux%u -> %dx%d", t_ms(), (unsigned)width,
                    (unsigned)height, pw, ph);
            width = (uint32_t)pw, height = (uint32_t)ph;
            bgfx::SwapChain sc;   // neutral fields keep their value; only the size changes
            sc.width = width;
            sc.height = height;
            bgfx::reset(kReset, &sc);
#if BGFX_CONFIG_RENDERER_OPENGLES
            window_reset = true;   // checked after the next frame, which applies the reset (single-threaded bgfx)
#endif
        }

        // the pad: raw HID first, then the game's path (a press landing between the two reads then shows in the
        // game's path first, never in the raw buttons alone)
        padUpdate(&raw);
        const u64 hid = padGetButtons(&raw), hid_down = padGetButtonsDown(&raw);
        ff7_pad_state st = {};
        if (game_pad) {
            if (!ff7_platform_pad_state(0, &st)) nx_logf("bringup: ff7_platform_pad_state(0) returned 0");
        } else {
            st.buttons = nx_pad_to_xinput(hid, layout);
        }
        if (st.buttons != last_xi || (hid & 0xFFFF) != last_hid || st.left_trigger != last_lt ||
            st.right_trigger != last_rt) {
            char hn[160], xn[160];
            hid_names(hid, hn, sizeof hn);
            xi_names(st.buttons, xn, sizeof xn);
            nx_logf("bringup: pad hid 0x%" PRIx64 " [%s] -> xinput 0x%04x [%s], triggers %u/%u, sticks L (%d,%d) "
                    "R (%d,%d)",
                    (uint64_t)hid, hn, (unsigned)st.buttons, xn, (unsigned)st.left_trigger, (unsigned)st.right_trigger,
                    st.lx, st.ly, st.rx, st.ry);
            last_xi = st.buttons, last_hid = hid & 0xFFFF, last_lt = st.left_trigger, last_rt = st.right_trigger;
        }
        for (unsigned i = 0; i < 4; i++) {
            const FaceButton &f = kFace[i];
            if (!(hid_down & f.hid)) continue;
            const uint16_t want = f.xi[layout], got = st.buttons & 0xF000;
            if ((hid & kFaceHid) != f.hid) {
                info("pad %s pressed with another face button held (hid 0x%" PRIx64 "): not judged", f.name,
                     (uint64_t)hid);
                continue;
            }
            const bool ok = got == want;
            check(ok, "pad %s -> xinput 0x%04x (%s), expected 0x%04x (%s, %s layout)", f.name, (unsigned)got,
                  got ? xi_name(got) : "none", (unsigned)want, xi_name(want), layout ? "xbox" : "nintendo");
            if (pad_result[i] >= 0) pad_result[i] = ok ? 1 : -1;
        }
        if (hid_down & HidNpadButton_Plus) {
            why = "Plus was pressed";
            break;
        }

        // colour: a held face button (as the game sees it) sets its colour, kept 1.5 s after release; else the cycle
        for (unsigned i = 0; i < 4; i++)
            if (st.buttons & kFace[i].xi[layout]) {
                if (pressed_colour != kFace[i].colour)
                    nx_logf("bringup: colour %s (%s held)", kFace[i].colour_name, kFace[i].name);
                pressed_colour = kFace[i].colour;
                last_press = now;
                break;
            }
        if (pressed_colour && now - last_press > freq * 3 / 2) pressed_colour = 0;
        const uint32_t colour = pressed_colour ? pressed_colour : kCycle[second % (sizeof kCycle / sizeof kCycle[0])];

        // the tone follows Y as the game sees it
        const bool want_tone = (st.buttons & kFace[3].xi[layout]) != 0;
        if (want_tone != tone_on) {
            tone_on = want_tone;
            g_tone.store(want_tone, std::memory_order_relaxed);
            nx_logf("bringup: tone %s (Y %s)%s", want_tone ? "on" : "off", want_tone ? "held" : "let go",
                    audio ? "" : ": no audio output is open");
        }

        bgfx::setViewClear(0, BGFX_CLEAR_COLOR | BGFX_CLEAR_DEPTH, colour, 1.0f, 0);
        bgfx::touch(0);
        bgfx::frame();
        ++frames, ++frames_sec;
#if BGFX_CONFIG_RENDERER_OPENGLES
        if (window_reset) {
            window_reset = false;
            check_window_size(nw, width, height, "after bgfx::reset");
        }
#endif

        const u64 after = armGetSystemTick();
        if (after - t_sec >= freq) {
            const bgfx::Stats *bs = bgfx::getStats();
            const uint64_t mf = g_mix_frames.load(), mc = g_mix_calls.load(), tf = g_tone_frames.load();
            nx_logf("bringup: second %u: %s, %u frames, backbuffer %ux%u, colour 0x%08x, gpu mem %" PRId64 " of %" PRId64
                    "; audio %" PRIu64 " mix calls, %" PRIu64 " frames (%" PRIu64 " with the tone)",
                    (unsigned)second, bgfx::getRendererName(bgfx::getRendererType()), (unsigned)frames_sec,
                    (unsigned)bs->width, (unsigned)bs->height, (unsigned)colour, (int64_t)bs->gpuMemoryUsed,
                    (int64_t)bs->gpuMemoryMax, mc - mix_calls_prev, mf - mix_frames_prev, tf - tone_prev);
            if (bgfx::getRendererType() != kRenderer) fatal_wrong_renderer("during the loop");
            if (!frames_judged && second >= 2) {
                frames_judged = true;
                check(frames_sec >= 30, "frames presented: %u in second %u (at least 30 expected)",
                      (unsigned)frames_sec, (unsigned)second);
            }
            if (audio && !audio_judged && second >= 2) {
                audio_judged = true;
                const uint64_t d = mf - mix_frames_prev;
                check(d >= 44000 && d <= 52000,
                      "the audren feeder pulls about 48000 frames a second: %" PRIu64 " in second %u (%" PRIu64
                      " mix calls)",
                      d, (unsigned)second, mc - mix_calls_prev);
            }
            mix_frames_prev = mf, mix_calls_prev = mc, tone_prev = tf;
            frames_sec = 0;
            t_sec = after;
            ++second;
            nx_log_sync_game();
            if (second % 10 == 0) nx_heap_log_usage();
            if (second >= kMaxSeconds) {
                why = "the 15-minute limit";
                break;
            }
        }
    }
    nx_logf("bringup: loop ended (%s): %u frames in %" PRIu64 " ms", why, (unsigned)frames, ms_since(t0));
    for (unsigned i = 0; i < 4; i++)
        nx_logf("bringup: pad %s: %s", kFace[i].name,
                pad_result[i] == 1 ? "PASS" : pad_result[i] < 0 ? "FAIL" : "not pressed (alone)");
    info("display: %u operation-mode change(s), %u window-size change(s); focus: %u park(s), %u resume(s); %u loop "
         "gap(s) over 1 s; tone frames %" PRIu64,
         op_changes, size_changes, parks, resumes, gaps, g_tone_frames.load());
    nx_log_sync_game();

    bgfx::shutdown();
    nx_logf("bringup: bgfx::shutdown done");
    // what the GPU driver left open (switch-mesa: the nv service and its transfer memory, Q-S1-2 run 2's hbmenu crash),
    // logged and closed here, before return from main (not in an atexit handler)
    nx_gpu_teardown("bringup");
    // The audio output is closed here, not left to its atexit close: its feeder's stack, audren's work buffer (transfer
    // memory) and its mempool lock heap pages too, and the check below must see them gone. Its atexit close then finds
    // nothing to do.
    if (audio) {
        ff7_audio_out_close();
        nx_log_sync_game();
        nx_logf("bringup: audio output closed before the exit check (its [audio] line is in ff7.log)");
    }
    // Q-S1-2 run 3: whatever is still locked in this NRO's heap now outlives it, and hbmenu faults on it
    const unsigned threads_open = close_threads_left();
    bool walked = false;
    char where[400];
    const unsigned locked = heap_locked_at_exit(&walked, where, sizeof where);
    check(walked && locked == 0 && threads_open == 0, "still locked at exit: %s; core test threads still open: %u",
          where, threads_open);
    nx_heap_log_usage();
    nx_logf("[check] summary: %u PASS, %u FAIL (before exit; the guest window release logs its own [check] after "
            "this)",
            g_pass, g_fail);
    for (unsigned i = 0; i < g_fail && i < sizeof g_failed / sizeof g_failed[0]; i++)
        nx_logf("[check] summary: FAIL %s", g_failed[i]);
    nx_logf("bringup done (%s); at exit: guest window release, heap restore, logs closed (the audio was closed above)",
            why);
    nx_log_sync_game();
    return 0;
}
