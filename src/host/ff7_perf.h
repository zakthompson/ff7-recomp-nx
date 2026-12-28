/* ff7_perf.h - the FF7_PERF=1 measurement probes (S1c).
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
/* FF7_PERF asked for (FF7_PERF=1): ff7r_perf_init's own test, for a probe installed before it runs (FFNx's hooks: the
 * battle's .p regeneration span, nx-0025, is installed only then). Reads the environment; no state. */
int ff7r_perf_requested(void);
/* A drawn frame's boundary on the game thread (now: ff7r_perf_ticks), with the game's driver mode, the apm
 * configuration in effect (0: none) and FF7_GL_NOFINISH's state (nx_perf.h NX_PERF_FINISH_KEEP / _SKIP; 0: none). */
void ff7r_perf_frame(int mode, uint64_t now, uint32_t apm_conf, int finish);
/* At the window's end: the window's lines (nx_perf.h's format) into buf, newline-separated, no newline at the end; the
 * window's aggregate is then reset. The first call also says whether the GPU timer works. Returns the length. */
int ff7r_perf_window_text(char *buf, size_t n);
/* Hitches (src/nx/nx_perf.h nx_perf_hitch): the lines of the frames found to be hitches so far (each is decided a
 * frame or two after it ends, once its render frame is in, and logged NX_PERF_HITCH_NEXT render frames later).
 * ff7r_perf_hitch_pending: an upper bound on take's length (0: none waiting); ff7r_perf_hitch_take moves them into buf
 * (n >= NX_PERF_HITCH_TEXT + 64 holds them all, with a last "N hitch(es) not logged (no room)" line when some were
 * dropped: all the waiting ones when buf is short) and returns the length. Game thread only. */
size_t ff7r_perf_hitch_pending(void);
int ff7r_perf_hitch_take(char *buf, size_t n);
/* The audio feeder's mix times and underruns since the last call (for nx_perf_sys). */
void ff7r_perf_take_audio(uint32_t *n, uint64_t *sum_us, uint32_t *max_us, uint32_t *underruns);
/* The Mac headless runner's driver (src/host/ff7_headless_main.c, once per drawn frame): FF7_PERF=1 windows of 5 s
 * written to stderr. */
void ff7r_perf_headless_frame(void);

/* What the freeze watcher looks at (src/nx/nx_freeze.c): a counter each for the game thread (its frames, drawn or left out), the render
 * thread (its presents) and the audio feeder (its rounds, silent ones too). ff7r_perf_beats, any thread: their values; *steps:
 * the files, textures and programs the game and the render thread have finished, by which a load is told from a freeze; *mode: the
 * last frame's game mode. All stand at 0 while perf is off. */
enum { FF7R_BEAT_GAME, FF7R_BEAT_RENDER, FF7R_BEAT_MIXER, FF7R_BEAT_N };
void ff7r_perf_beats(uint32_t beat[FF7R_BEAT_N], uint32_t *steps, int *mode);
/* The feeder, once a round. */
void ff7r_perf_beat_mixer(void);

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
    uint32_t prims;                                       /* numPrims, all kinds: logged with FF7_GPU_PASSES only */
    int gpu_timer;                                        /* bgfx_nx_perf_gpu_timer (patches/bgfx/nx-0005) */
} ff7r_perf_bgfx;
void ff7r_perf_bgfx_frame(uint64_t t0, const ff7r_perf_bgfx *s);
/* A load's frame waited for its texture uploads (FFNx nx-0032, FF7_GL_LOAD_DRAIN), right after its bgfx::frame: the wait in
 * ticks, the textures it had made and their bytes. The wait is counted to that frame, and the next one begins after it.
 * On the hitch line as "drain". */
void ff7r_perf_drain(uint64_t ticks, uint32_t textures, uint64_t bytes);
/* A texture loaded from a file on the game thread (FFNx createTextureHandle, createTextureLibPng: mod textures): t0
 * before it, the decoded size; png: a PNG decode (createTextureLibPng). */
void ff7r_perf_tex(uint64_t t0, uint64_t bytes, int png);
/* A texture load the game asked FFNx for (common_load_texture, patches/ffnx/nx-0022): the game's own image's
 * conversion, with any mod texture file tried inside it (timed on its own). */
void ff7r_perf_tex_game(uint64_t t0);
/* A mod texture taken from the kept ones instead of its file (FFNx nx-0024, FF7_TEXKEEP_MB): its size. */
void ff7r_perf_tex_kept(uint64_t bytes);
/* The bytes of the free mod textures kept now, at each frame (nx-0024): the window's res line says the mode's last. */
void ff7r_perf_tex_aside(uint64_t bytes);
/* A drawn frame's external world mesh (FFNx nx-0026): copies of its shapes drawn to the picture, into the shadow map,
 * and all of them (shapes x 9); the draws they took (nx-0030 joins neighbours), for the picture and for the shadow map. On the
 * window's frame line as "wmesh". */
void ff7r_perf_wmesh(uint32_t kept, uint32_t shadow, uint32_t of, uint32_t draws, uint32_t sdraws);
/* The world map's terrain function (0x751EFC, src/host/ff7_world_native.c): t0 before it, the blocks of ground it went
 * through. On the window's frame line as "terrain". */
void ff7r_perf_terrain(uint64_t t0, uint32_t blocks);
/* A field's frame split (S1c Task 34), on mode 0's frame line as "field". The game's function that takes the background tiles
 * and makes their vertices (0x640F22, src/host/ff7_field_native.c): t0 before it, the tiles taken. */
void ff7r_perf_field_tiles(uint64_t t0, uint32_t tiles);
/* A model of the field drawn (FFNx nx-0033: field_draw_kawai_model) and, inside it, FFNx's draw of one part (ff7gl_field_78).
 * The begins return the t0 to give to the ends: 0 while perf is off, and for a part outside of a model or inside another part. */
uint64_t ff7r_perf_model_begin(void);
void ff7r_perf_model_end(uint64_t t0);
uint64_t ff7r_perf_part_begin(void);
void ff7r_perf_part_end(uint64_t t0);
/* FF7_FIELD_NATIVE=alt: whose turn this game frame was, and what of it was native (nx_perf.h's NX_PERF_NATIVE_*). On the window's
 * frame line as "native". */
void ff7r_perf_native(int state);
/* FF7_PACE (ff7_pace.c): which turn held this frame's distance from the display's refreshes, or that none did (nx_perf.h's NX_PERF_PACE_*). On
 * the window's frame line as "pace". */
void ff7r_perf_pace(int turn);
/* A picture whose refresh is known now, of the game's mode then (ff7_shown.c). On the window's frame line as "shown". */
struct nx_perf_picture;
void ff7r_perf_shown(int mode, const struct nx_perf_picture *p);
/* The 5 s windows logged so far: the next one is this one's. */
unsigned ff7r_perf_windows(void);
/* A drawn frame's lit draws (FFNx nx-0028, FF7_LIGHT_LEAN): the set in use (1: the lean one), those through the lean and
 * FFNx's full program, half the side of the light's box. On the window's frame line as "lit". */
void ff7r_perf_lit(int lean_set, uint32_t lean, uint32_t full, uint32_t box);
/* FF7_SCENE_FORMAT (FFNx nx-0047): the format the scene is drawn in from here, or with FF7_BATTLE_RES=alt (nx-0048) its size (nx_perf.h's NX_PERF_SCENE_*; 0: neither). A mode's
 * windows are kept apart by it, and name it as "scene". */
void ff7r_perf_scene(int tag);

/* ---- FF7_GPU_PASSES (Switch 1's OpenGL ES): the GPU's time in each render pass ----
 * FF7_GPU_PASSES=1 with FF7_PERF=1: bgfx's per-view timer queries run, with a wait for the GPU before each stamp (patches/bgfx/nx-0013),
 * and the window's frame line gets "pass" (src/nx/nx_perf.h). The waits cost time, so it is no mode to play in. */
enum { FF7R_PASSES_OFF, FF7R_PASSES_ON, FF7R_PASSES_NO_PERF, FF7R_PASSES_NO_TIMERS, FF7R_PASSES_BAD };
/* The setting's text, FF7_PERF's state and whether this renderer has the timers: what to do. */
static inline int ff7r_passes_choose(const char *e, int perf, int timers)
{
    if (!e || !*e || (e[0] == '0' && !e[1])) return FF7R_PASSES_OFF;
    if (e[0] != '1' || e[1]) return FF7R_PASSES_BAD;
    return !timers ? FF7R_PASSES_NO_TIMERS : perf ? FF7R_PASSES_ON : FF7R_PASSES_NO_PERF;
}
extern int g_ff7_gpu_passes;         /* set once, by ff7r_perf_passes_on, before the first frame of the game */
void ff7r_perf_passes_on(void);
/* What a view of the frame being made draws (nx_perf.h's NX_PERF_PASS_*), on the game thread; the last one said counts. */
enum { FF7R_PASS_OTHER, FF7R_PASS_SHADOW, FF7R_PASS_SCENE, FF7R_PASS_MENU, FF7R_PASS_POST, FF7R_PASS_OVERLAY };
void ff7r_perf_view(uint32_t view, int role);
#ifdef FF7_PERF_PROBES
#define FF7R_PASS(view, role) do { if (__atomic_load_n(&g_ff7_gpu_passes, __ATOMIC_RELAXED)) ff7r_perf_view(view, role); } while (0)
#else
#define FF7R_PASS(view, role) ((void)0)
#endif
/* bgfx's render thread (patches/bgfx/nx-0013's bgfx_nx_gpu_view): a view's two stamps, some frames later, in the GPU's own ticks. */
void ff7r_perf_gpu_view(uint32_t frame, uint32_t view, uint64_t begin, uint64_t end);
/* The field file's decompression (FFNx read_field_file's lzss_decode, nx-0022). */
void ff7r_perf_lzss(uint64_t t0);
/* Files on the game thread.
 * A guest path mapped (hle_host_path, outermost): host is the path it mapped to; flags: FF7R_PERF_OPEN_REL a
 * guest-relative path (the rest are host-absolute ones FFNx built), FF7R_PERF_OPEN_MISSING a component of it was not
 * on the card (no game file there), FF7R_PERF_OPEN_MOD a mod's file took its place. */
enum { FF7R_PERF_OPEN_MISSING = 1, FF7R_PERF_OPEN_MOD = 2, FF7R_PERF_OPEN_REL = 4 };
void ff7r_perf_open(uint64_t t0, const char *host, int flags);
/* A file call, the mapping of its path included: the game's CreateFileA (pcrecomp's open probe) and FFNx's fopen,
 * stat, access (src/ffnx_port/win32_compat.cpp), a folder listing (FindFirstFileA); ok: it succeeded. ABSENT: an FFNx
 * read the path index (src/hle/ff7_path_index.h) answered "missing" after the mapping, without the card (counted).
 * LIST: the path index's listings, taken from its stats at each frame (not a call made here). WRITE, CLOSE (S1c Task
 * 18): FFNx's write_file (its fwrite) and a close_file that fcloses a file (patches/ffnx/nx-0025; host: the file's
 * name as the game gave it). */
enum { FF7R_PERF_FILE_FOPEN, FF7R_PERF_FILE_STAT, FF7R_PERF_FILE_ACCESS, FF7R_PERF_FILE_FIND, FF7R_PERF_FILE_ABSENT = 8,
       FF7R_PERF_FILE_LIST = 9, FF7R_PERF_FILE_WRITE = 10, FF7R_PERF_FILE_CLOSE = 11 };
void ff7r_perf_file(int kind, uint64_t t0, int ok, const char *host);
/* FFNx's seek_file and lgp_seek_file (nx-0025): counted only (no clock read, no span). */
void ff7r_perf_seek(void);
/* The battle's regeneration of the polygon-type .p files (nx-0025: FFNx's call at graphics_render_sub_68A638 + 0xD3,
 * 0x670DA4, through a timing shim): t0 before the call. Its whole span, nested spans and its CPU included. */
void ff7r_perf_pgen(uint64_t t0);
/* A generated .p file served from memory (nx-0025, FF7_PFILES_RAM): read 0, made in memory (a create); 1, read from
 * the copy kept in memory. Counted. */
void ff7r_perf_pmem(int read);
/* A directory scanned for a path component not spelt as on the card (ff7_paths.c match_component). */
void ff7r_perf_scan(uint64_t t0, int found, const char *dir, const char *name);
/* The mod cache's stat (path: the cached copy), an .iro entry extracted to it, a read (bytes read). */
void ff7r_perf_stat(uint64_t t0, const char *path);
void ff7r_perf_extract(uint64_t t0, uint64_t bytes, const char *path);
void ff7r_perf_read(uint64_t t0, uint64_t bytes);
/* An outermost interpreter activation of va (x86_interp.c): t0 before it, the instructions it ran. */
void ff7r_perf_interp(uint32_t va, uint64_t t0, uint64_t steps);
/* The audio feeder (ff7_audio_out_audren.c): one 10 ms block mixed (t0 before the mix), an underrun. */
void ff7r_perf_audio_mix(uint64_t t0);
void ff7r_perf_audio_underrun(void);
/* A buffer of the OpenGL driver's (src/nx/libdrm_nouveau, Switch 1), on bgfx's render thread: one out of the pool, one made
 * (all of them with FF7_GL_BOCACHE=0), one deleted (into the pool or for good, with what had to go for it). begin: the t0 to
 * give, 0 while perf is off. On the window's res line as "bo". */
enum { FF7R_PERF_BO_HIT, FF7R_PERF_BO_MISS, FF7R_PERF_BO_DEL, FF7R_PERF_BO_KINDS };
uint64_t ff7r_perf_bo_begin(void);
void ff7r_perf_bo(int kind, uint64_t t0, uint64_t bytes);
/* bgfx's render thread (installed as patches/bgfx/nx-0005's bgfx_nx_perf hook by FFNx's ff7rFrame; the numbers are
 * that patch's and nx-0006's). Begin/end pairs, then two single events. The swap and the glFinish (nx-0006) are
 * OpenGL ES only (Switch 1), inside the flip pair. */
enum {
    FF7R_PERF_RT_FLIP_BEGIN, FF7R_PERF_RT_FLIP_END,
    FF7R_PERF_RT_CMDS_BEGIN, FF7R_PERF_RT_CMDS_END,       /* a: 1 at the frame's last batch */
    FF7R_PERF_RT_SUBMIT_BEGIN, FF7R_PERF_RT_SUBMIT_END,   /* a (begin): the render frame's number (nx-0006) */
    FF7R_PERF_RT_TEX_BEGIN, FF7R_PERF_RT_TEX_END,         /* a: bytes */
    FF7R_PERF_RT_UPD_BEGIN, FF7R_PERF_RT_UPD_END,         /* a: updates, b: bytes */
    FF7R_PERF_RT_SHADER_BEGIN, FF7R_PERF_RT_SHADER_END,   /* a: bytes */
    FF7R_PERF_RT_PROG_BEGIN, FF7R_PERF_RT_PROG_END,
    FF7R_PERF_RT_SWAP_BEGIN, FF7R_PERF_RT_SWAP_END,       /* eglSwapBuffers; the end is also a present (its interval); a (end,
                                                             nx-0011): 1 the GPU was done with the frame before, 2 it was not,
                                                             0 not known (not read: ff7_shown.c has the GPU's own times) */
    FF7R_PERF_RT_FINISH_BEGIN, FF7R_PERF_RT_FINISH_END,   /* the glFinish after the swap (about 0 when skipped) */
    FF7R_PERF_RT_PAIRS,
    FF7R_PERF_RT_GPU_RATE_POINT = FF7R_PERF_RT_PAIRS,     /* GL_TIMESTAMP now (a: low, b: high 32 bits), the CPU's stamp
                                                             taken when the event arrives; then a query counter issued */
    FF7R_PERF_RT_GPU_RATE_QUERY,                          /* that query's result (a: low, b: high), in point order */
    FF7R_PERF_RT_CMD_BEGIN, FF7R_PERF_RT_CMD_END,         /* one resource command (a: bgfx's CommandBuffer::Enum) */
    FF7R_PERF_RT_TBUF_BEGIN, FF7R_PERF_RT_TBUF_END,       /* a frame's transient buffer update (OpenGL ES, nx-0008); end:
                                                             a the GL buffers made or grown, b their bytes */
    FF7R_PERF_RT_DRAIN_BEGIN, FF7R_PERF_RT_DRAIN_END,     /* the glFinish after a load's texture uploads (OpenGL ES, nx-0009),
                                                             inside the submit pair */
    FF7R_PERF_RT_N
};
void ff7r_perf_bgfx_event(int ev, uint32_t a, uint32_t b);

#ifdef __cplusplus
}
#endif
#endif
