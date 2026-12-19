/* ff7_perf.h - the FF7_PERF=1 measurement probes (S1c, .superpowers/sdd/s1c/survey.md section 3).
 *
 * Off by default: every probe site tests g_ff7_perf_on (constant-initialised 0, set once at the first drawn frame from
 * FF7_PERF in env.txt or the environment) and costs one load and a branch when it is 0. The probes are compiled only
 * where FF7_PERF_PROBES is defined (ff7_core and ffnx, cmake/ff7core.cmake and cmake/ffnx.cmake); the same sources built
 * elsewhere (the launcher, the Mac test harnesses) get empty macros and no reference to ff7_perf.c.
 *
 * Threads: the game thread's probes (frame split, textures, files, interpreter) add to the window's aggregate directly
 * (nx_perf.h), and only on the game thread (a probe elsewhere is not counted); bgfx's render thread (through the hook
 * of patches/bgfx/nx-0005) and the audio feeder add to relaxed atomics that the window's end collects. Nothing here
 * logs, opens a file, makes a thread or registers an exit handler; the lines are formatted on the game thread at the
 * window's end and written by the caller (nx_frames.c's queue to nx_main's pump on the console, stderr on the Mac).
 *
 * Publication: g_ff7_perf_on goes 0 -> 1 once, with a release store, after everything the probes use is in place; a
 * probe on another thread (render, feeder, pump) loads it with acquire before it touches shared state. The tick rate
 * needs no init (ff7r_perf_freq reads the counter's rate, or is a constant), so no probe can see "on" with an unset
 * rate. A probe whose t0 is 0 (perf came on after its T0) records nothing.
 *
 * Usage at a probe site:
 *     FF7R_PERF_T0(t0);                          (declares t0: the tick when on, 0 when off)
 *     ... the measured work ...
 *     FF7R_PERF(ff7r_perf_read(t0, bytes));      (runs only when on)
 */
#ifndef FF7_PERF_H
#define FF7_PERF_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

extern int g_ff7_perf_on;

/* The tick counter the probes stamp with: the CPU's system counter on the console (cntpct_el0, what armGetSystemTick
 * reads), CLOCK_MONOTONIC in ns elsewhere. ff7r_perf_freq() is its rate. */
#if defined(__SWITCH__) && defined(__aarch64__)
static inline uint64_t ff7r_perf_ticks(void)
{
    uint64_t t;
    __asm__ __volatile__("mrs %0, cntpct_el0" : "=r"(t));
    return t;
}
static inline uint64_t ff7r_perf_freq(void)
{
    uint64_t f;
    __asm__ __volatile__("mrs %0, cntfrq_el0" : "=r"(f));
    return f ? f : 1;
}
#else
uint64_t ff7r_perf_ticks(void);
static inline uint64_t ff7r_perf_freq(void) { return 1000000000ull; }   /* CLOCK_MONOTONIC in ns */
#endif

/* g_ff7_perf_on at a probe site (relaxed: one plain load; the other-thread probes acquire it again themselves) */
#define FF7R_PERF_ON() __atomic_load_n(&g_ff7_perf_on, __ATOMIC_RELAXED)

#ifdef FF7_PERF_PROBES
#define FF7R_PERF_T0(v) const uint64_t v = FF7R_PERF_ON() ? ff7r_perf_ticks() : (uint64_t)0
#define FF7R_PERF(call) do { if (FF7R_PERF_ON()) { call; } } while (0)
#else
#define FF7R_PERF_T0(v) const uint64_t v __attribute__((unused)) = 0
#define FF7R_PERF(call) ((void)0)
#endif

/* ---- the driver (the console's nx_frames.c, the Mac's headless runner) ---- */
/* Reads FF7_PERF once (the first call; later calls return at once) on the game thread, which it marks as the thread
 * whose work is counted. Returns g_ff7_perf_on. */
int ff7r_perf_init(void);
/* A drawn frame's boundary on the game thread (now: ff7r_perf_ticks), with the game's driver mode and the apm
 * configuration in effect (0: none). */
void ff7r_perf_frame(int mode, uint64_t now, uint32_t apm_conf);
/* At the window's end: the window's lines (nx_perf.h's format) into buf, newline-separated, no newline at the end; the
 * window's aggregate is then reset. The first call also says whether the GPU timer works. Returns the length. */
int ff7r_perf_window_text(char *buf, size_t n);
/* The audio feeder's mix times and underruns since the last call (for nx_perf_sys). */
void ff7r_perf_take_audio(uint32_t *n, uint64_t *sum_us, uint32_t *max_us, uint32_t *underruns);
/* The Mac headless runner's driver (src/host/ff7_headless_main.c, once per drawn frame): FF7_PERF=1 windows of 5 s
 * written to stderr. */
void ff7r_perf_headless_frame(void);

/* The platform's thread sampler (the console: svcGetInfo on the calling thread; src/nx/nx_perf_sys.c): called by the
 * render thread about once a second, by the feeder every 100 blocks. NULL: none. Set with a release store before
 * FF7_PERF's first window (nx_perf_sys_start), read with acquire. */
enum { FF7R_PERF_THR_GAME, FF7R_PERF_THR_RENDER, FF7R_PERF_THR_MAIN, FF7R_PERF_THR_FEEDER, FF7R_PERF_THR_N };
extern void (*ff7r_perf_thread_sampler)(int which);

/* ---- the probes ---- */
/* FFNx's frame limiter (ff7_limit_fps): its entry (ffnx_recomp::step_code) and the end of its wait
 * (ffnx_catch_up_owed). */
void ff7r_perf_limit_begin(void);
void ff7r_perf_limit_end(void);
/* A frame the catch-up left undrawn (FFNx Renderer::show). */
void ff7r_perf_undrawn(void);
/* After bgfx::frame (FFNx Renderer::ff7rFrame): t0 before it, and bgfx::getStats()'s numbers. */
typedef struct ff7r_perf_bgfx {
    int64_t wait_submit, wait_render, cpu_freq;           /* bgfx::Stats waitSubmit, waitRender, cpuTimerFreq */
    int64_t gpu_begin, gpu_end, gpu_freq;                 /* gpuTimeBegin, gpuTimeEnd, gpuTimerFreq */
    uint32_t gpu_frame;                                   /* gpuFrameNum: a new GPU result when it changes */
    uint32_t draws;                                       /* numDraw */
    int gpu_timer;                                        /* bgfx_nx_perf_gpu_timer (patches/bgfx/nx-0005) */
} ff7r_perf_bgfx;
void ff7r_perf_bgfx_frame(uint64_t t0, const ff7r_perf_bgfx *s);
/* A texture loaded from a file on the game thread (FFNx createTextureHandle, createTextureLibPng): t0 before it, the
 * decoded size; png: a PNG decode (createTextureLibPng). */
void ff7r_perf_tex(uint64_t t0, uint64_t bytes, int png);
/* Files on the game thread: a guest path mapped (hle_host_path, outermost), the mod cache's stat, an .iro entry
 * extracted to the cache, a read (bytes read). */
void ff7r_perf_open(uint64_t t0);
void ff7r_perf_stat(uint64_t t0);
void ff7r_perf_extract(uint64_t t0, uint64_t bytes);
void ff7r_perf_read(uint64_t t0, uint64_t bytes);
/* An outermost interpreter activation of va (x86_interp.c): t0 before it, the instructions it ran. */
void ff7r_perf_interp(uint32_t va, uint64_t t0, uint64_t steps);
/* The audio feeder (ff7_audio_out_audren.c): one 10 ms block mixed (t0 before the mix), an underrun. */
void ff7r_perf_audio_mix(uint64_t t0);
void ff7r_perf_audio_underrun(void);
/* bgfx's render thread (installed as patches/bgfx/nx-0005's bgfx_nx_perf hook by FFNx's ff7rFrame; the numbers are
 * that patch's). */
enum {
    FF7R_PERF_RT_FLIP_BEGIN, FF7R_PERF_RT_FLIP_END,
    FF7R_PERF_RT_CMDS_BEGIN, FF7R_PERF_RT_CMDS_END,       /* a: 1 at the frame's last batch */
    FF7R_PERF_RT_SUBMIT_BEGIN, FF7R_PERF_RT_SUBMIT_END,
    FF7R_PERF_RT_TEX_BEGIN, FF7R_PERF_RT_TEX_END,         /* a: bytes */
    FF7R_PERF_RT_UPD_BEGIN, FF7R_PERF_RT_UPD_END,         /* a: updates, b: bytes */
    FF7R_PERF_RT_SHADER_BEGIN, FF7R_PERF_RT_SHADER_END,   /* a: bytes */
    FF7R_PERF_RT_PROG_BEGIN, FF7R_PERF_RT_PROG_END,
    FF7R_PERF_RT_N
};
void ff7r_perf_bgfx_event(int ev, uint32_t a, uint32_t b);

#ifdef __cplusplus
}
#endif
#endif
