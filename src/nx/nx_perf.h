/* nx_perf - the FF7_PERF=1 measurement build's aggregator (S1c): per 5 s
 * window and per game mode, where a frame's time goes (game thread, bgfx's render thread, the GPU), what resources and
 * files were made or read, and what the interpreter ran; once per window the clocks, the threads' CPU and the cores'
 * idle time. Pure: no platform headers, so the Mac tests it (tests/nx/test_nx_perf.c, tools/test_nx_pure.sh) and the
 * Mac headless runner links it (cmake/ff7core.cmake). The probes (src/host/ff7_perf.h, ff7_perf.c) feed it on the game
 * thread; the render thread's and the audio feeder's numbers arrive through ff7_perf.c's atomics at the window's end.
 * Times are microseconds, printed as milliseconds (avg/max). */
#ifndef NX_PERF_H
#define NX_PERF_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

#define NX_PERF_MODES 8    /* as nx_frames: distinct game modes per window; further ones are dropped (counted) */
#define NX_PERF_FNS   16   /* interpreted functions tracked per mode per window; more are counted in fn_lost */
#define NX_PERF_TOP   3
#define NX_PERF_NOROOM 64  /* bytes kept for "nx: perf: N mode(s) not logged (no room)" */
#define NX_PERF_PRESENT 5  /* the render thread's swap-to-swap intervals: <=17.5, <=25, <=34, <=50, >50 ms */

/* FF7_GL_NOFINISH's state at a frame, the windows' "| finish" tag (0: the setting is not in use) */
enum { NX_PERF_FINISH_KEEP = 1, NX_PERF_FINISH_SKIP = 2 };
/* FF7_FIELD_NATIVE=alt's turn at a frame, the windows' "| native" tag (0: no turns). PART, NONE: the native code's turn, but
 * some of its functions, or all, ran lifted (a mod's patch or a hook in them) */
enum { NX_PERF_NATIVE_ON = 1, NX_PERF_NATIVE_OFF = 2, NX_PERF_NATIVE_PART = 3, NX_PERF_NATIVE_NONE = 4 };

/* FF7_PACE at a frame, the windows' "| pace" tag (0: off, or a frame the count of what is seen leaves out): the turn that held it, or NONE,
 * neither did (not held, or a picture is in reserve: src/host/ff7_pace.h) */
enum { NX_PERF_PACE_LOCK = 1, NX_PERF_PACE_EDGE = 2, NX_PERF_PACE_NONE = 3 };

/* The windows' "| scene" tag (0: none): the colour format of the target the scene is drawn into (FF7_SCENE_FORMAT), or, with FF7_BATTLE_RES=alt,
 * its size: full, the usual one, or screen, the console's own */
enum { NX_PERF_SCENE_RGBA16 = 1, NX_PERF_SCENE_RGB10A2 = 2, NX_PERF_SCENE_FULL = 3, NX_PERF_SCENE_SCREEN = 4, NX_PERF_SCENE_N };

/* FF7_GPU_PASSES: what a render view draws. menu: the scene once the battle has cleared the depth for its windows; other: a view nobody
 * named (the copies of a capture, a supersampled picture made smaller) */
enum { NX_PERF_PASS_OTHER, NX_PERF_PASS_SHADOW, NX_PERF_PASS_SCENE, NX_PERF_PASS_MENU, NX_PERF_PASS_POST, NX_PERF_PASS_OVERLAY, NX_PERF_PASS_N };

typedef struct { uint32_t n, max_us; uint64_t sum_us; } nx_perf_stat;
typedef struct { uint32_t n, max_us; uint64_t sum_us, bytes; } nx_perf_io;
typedef struct { uint32_t va, calls; uint64_t us; } nx_perf_fn;

/* A picture the count looked at (S1c Task 38; src/host/ff7_shown.c), times in ms */
enum { NX_PERF_SHOWN_OK = 1, NX_PERF_SHOWN_REPEAT, NX_PERF_SHOWN_LOST };
typedef struct nx_perf_picture {
    int what;                        /* NX_PERF_SHOWN_*: it came as many refreshes after the last one as its mode's rate allows; later, so
                                      * the last one stayed; at the same one, so the last one was never seen */
    int two;                         /* two were waiting in the display's queue at its queue call */
    int gpu_late;                    /* its queue call came before the GPU was done with the one before */
    double room, early;              /* the GPU's end: before the refresh it was seen at; after the one before that end */
    double queue, start;             /* the queue call: after a refresh; the GPU's begin after the queue call (often before: below 0) */
    double refresh;                  /* a refresh is so long */
} nx_perf_picture;
typedef struct {
    uint32_t ok, repeat, lost, two, gpu_late;
    double room, room_min, early, early_min, start;   /* summed; the least */
    double queue_x, queue_y, refresh;                 /* the queue calls' mean on the circle of a refresh */
} nx_perf_shown;

typedef struct nx_perf_mode {
    int mode;
    int scene;                       /* FF7_SCENE_FORMAT: NX_PERF_SCENE_*, 0 = not in use. A slot is a mode's in one format */
    uint32_t frames;                 /* drawn frames (intervals between two drawn frames) */
    uint32_t undrawn;                /* frames the catch-up skipped (not drawn, not presented) inside those intervals */
    nx_perf_stat work;               /* interval - limiter wait - bgfx::frame: the game thread's own work */
    nx_perf_stat limit;              /* FFNx's frame limiter: wait per interval (0 when it did not wait) */
    nx_perf_stat frame;              /* bgfx::frame on the game thread (waits for the render thread, then kicks it) */
    nx_perf_stat submit, flip, cmds; /* render thread, per render frame: renderer submit, flip, resource commands */
    nx_perf_stat swap, finish;       /* render thread (OpenGL ES): inside flip, eglSwapBuffers and the glFinish after it */
    uint32_t present[NX_PERF_PRESENT]; /* render thread (OpenGL ES): swap-to-swap intervals per bucket */
    nx_perf_shown shown;             /* Switch 1: at which refresh each picture was seen */
    nx_perf_stat wait_submit;        /* bgfx stats: the render thread waiting for the game thread's next frame */
    nx_perf_stat gpu;                /* bgfx stats: GPU frame time, per new timer result */
    nx_perf_stat draws;              /* bgfx stats: draw calls per drawn frame (sum_us/max_us hold counts) */
    nx_perf_io tex;                  /* game thread: FFNx texture loads from files (decode + bgfx create) */
    nx_perf_io tex_rt;               /* render thread: CreateTexture commands */
    nx_perf_io upd_rt;               /* render thread: texture updates (n is updates, one batch per sample) */
    nx_perf_io prog_rt, shader_rt;   /* render thread: CreateProgram and CreateShader commands */
    nx_perf_io tbuf_rt;              /* render thread (OpenGL ES): the frames' transient buffer updates (patches/bgfx/nx-0008): n is
                                      * the GL buffers made or grown, bytes their storage, time the whole updates */
    nx_perf_io bo_hit, bo_made, bo_del;   /* render thread (OpenGL ES): the driver's buffers (src/nx/libdrm_nouveau, S1c Task 32):
                                      * out of the pool, made, deleted (into the pool or for good) */
    nx_perf_io open;                 /* game thread: guest path mappings (hle_host_path, mod overlay included) */
    uint32_t open_failed;            /* of those, the paths that were missing (no game file, no mod's) */
    nx_perf_io stat;                 /* game thread: the mod cache's stat() per redirected open (mods.cpp materialize) */
    nx_perf_io extract;              /* game thread: first-use extraction from an .iro (read, write .part, rename) */
    nx_perf_io read;                 /* game thread: file reads (k_ReadFile, FFNx's lgp and file reads, .iro reads) */
    nx_perf_io decode;               /* game thread: PNG decodes (FFNx createTextureLibPng, also in tex) */
    nx_perf_io tex_kept;             /* game thread: mod textures taken from the kept ones, not their files (nx-0024) */
    uint64_t tex_aside;              /* the bytes of the free mod textures kept, at this mode's last frame (nx-0024) */
    uint32_t wmesh_n;                /* drawn frames with FFNx's external world mesh (nx-0026) */
    uint64_t wmesh_kept, wmesh_shadow;   /* its copies drawn to the picture and into the shadow map, summed over them */
    uint64_t wmesh_draws, wmesh_sdraws;  /* the draws that took, for each: pieces are joined (nx-0030) */
    uint32_t wmesh_of;               /* its shapes x 9 (the copies of the world around the player), the last frame's */
    nx_perf_stat terrain;            /* game thread: the world map's terrain function (0x751EFC), per call */
    uint64_t terrain_blocks;         /* the blocks of ground it went through, summed over them */
    uint32_t lit_n[2];               /* drawn frames with lit draws (FFNx nx-0028): with FFNx's set, with the lean one */
    uint64_t lit_lean, lit_full;     /* those draws through the lean and the full program, summed over them */
    uint32_t lit_box;                /* half the side of the light's box at the last of them, units */
    uint64_t tiles, tiles_us;        /* game thread: a field's background tiles taken, and making them (S1c Task 34) */
    uint64_t models, parts;          /* game thread: a field's model calls, and FFNx's draws inside them */
    uint64_t models_us, draw_us;     /* ... the time of the calls without those draws, and the draws' */
    nx_perf_stat undrawn_work;       /* game thread: the work of a frame the catch-up skipped */
    nx_perf_stat interp;             /* outermost interpreter activations: n calls, time */
    uint64_t interp_steps;           /* instructions they executed */
    int nfns;
    uint32_t fn_lost;                /* activations of functions past NX_PERF_FNS */
    nx_perf_fn fn[NX_PERF_FNS];
    uint32_t apm;                    /* the apm configuration in effect (FF7_PERF_APM_ALT), 0 = none tagged */
    int apm_mixed;                   /* the configuration changed inside the window */
    int finish_tag;                  /* FF7_GL_NOFINISH: NX_PERF_FINISH_KEEP / _SKIP in effect, 0 = none tagged */
    int finish_mixed;                /* it changed inside the window */
    int native_tag;                  /* FF7_FIELD_NATIVE=alt: NX_PERF_NATIVE_*, 0 = no turns */
    int native_mixed;                /* the turn changed inside the window */
    int pace_tag;                    /* FF7_PACE: NX_PERF_PACE_*, 0 = off, or no frame counted */
    int pace_mixed;                  /* more than one of them inside the window */
    uint32_t pass_n;                 /* FF7_GPU_PASSES: the frames measured */
    uint32_t pass_seen;              /* the passes any of them had, a bit each */
    uint64_t pass_ns[NX_PERF_PASS_N], pass_max[NX_PERF_PASS_N];   /* the GPU's time in each pass: summed over them, the longest */
    uint32_t prims_n;                /* drawn frames whose primitives were counted (0: FF7_GPU_PASSES is off) */
    uint64_t prims;                  /* ... and those, copies of instanced draws included */
} nx_perf_mode;

typedef struct nx_perf {
    int nmodes;
    uint32_t dropped;                /* samples whose mode did not fit */
    nx_perf_mode m[NX_PERF_MODES];
} nx_perf;

void nx_perf_reset(nx_perf *p);
/* The slot of a mode (made on first use, in order of appearance, as nx_frames does); -1 when all slots are taken
 * (counted in dropped). */
int nx_perf_slot(nx_perf *p, int mode);
/* The same for a mode in one of FF7_SCENE_FORMAT's formats (NX_PERF_SCENE_*; 0: not in use, nx_perf_slot's own). */
int nx_perf_slot_in(nx_perf *p, int mode, int scene);
void nx_perf_stat_add(nx_perf_stat *s, uint64_t us);
void nx_perf_io_add(nx_perf_io *s, uint64_t us, uint64_t bytes);
/* A drawn-frame interval ending now: its length, the limiter's waits and bgfx::frame's time inside it, and how many
 * undrawn frames ran inside it. work = interval - limit - frame (0 if negative). */
void nx_perf_interval(nx_perf_mode *m, uint64_t interval_us, uint64_t limit_us, uint64_t frame_us, uint32_t undrawn);
/* A drawn frame's external world mesh (S1c Task 19): copies drawn to the picture, into the shadow map, of all of them.
 * The mode's frame line then says "| wmesh kept <n> shadow <n> of <shapes x 9> draws <n>+<n>", averages per drawn frame. */
void nx_perf_wmesh(nx_perf_mode *m, uint32_t kept, uint32_t shadow, uint32_t of, uint32_t draws, uint32_t sdraws);
/* A call of the world map's terrain function (S1c Task 22): its time and the blocks of ground it transformed. The
 * mode's frame line then says "| terrain <avg>/<max ms> blocks <avg>". */
void nx_perf_terrain(nx_perf_mode *m, uint64_t us, uint32_t blocks);
/* A drawn frame with Advanced lighting (S1c Task 24): the set in use (1: FF7_LIGHT_LEAN's lean one, 0: FFNx's), its lit
 * draws through the lean and the full program, half the side of the light's box. The mode's frame line then says "| lit
 * <lean|ffnx|both>: lean <n> full <n> box <units>", averages per such frame. */
void nx_perf_lit(nx_perf_mode *m, int lean_set, uint32_t lean, uint32_t full, uint32_t box);
/* A field's frame (S1c Task 34): its background tiles (the game's function that takes them and makes their vertices: its time
 * and the tiles taken), a call that draws one model (its time, FFNx's draws inside it and their time), and the work of a frame
 * the catch-up did not draw (the time since the frame before it, drawn or not, less the limiter and bgfx::frame). Mode 0's frame
 * line then says "| field tiles <n> <ms> models <n>/<parts> <ms> draw <ms> undrawn <ms>": averages per game frame, drawn or not,
 * the draws' time taken out of the models'; undrawn is the average of those frames alone ("-": there was none). */
void nx_perf_field_tiles(nx_perf_mode *m, uint64_t us, uint32_t tiles);
void nx_perf_field_model(nx_perf_mode *m, uint64_t us, uint32_t parts, uint64_t draw_us);
void nx_perf_undrawn_work(nx_perf_mode *m, uint64_t us);
/* A picture that was seen, or not (S1c Task 38). The mode's frame line then says, after the present part, "| shown ok <n> repeat <n>
 * lost <n> room <avg>/<min> early <avg>/<min> queue <avg> start <avg> two <n> gpu late <n>" (nx_perf_picture's names). repeat: the
 * picture before stayed for at least one refresh more than it should; a frame the catch-up did not draw makes one too. */
void nx_perf_shown_add(nx_perf_mode *m, const nx_perf_picture *p);
/* An outermost interpreter activation of the function at va. */
void nx_perf_interp(nx_perf_mode *m, uint32_t va, uint64_t us, uint64_t steps);
/* The apm configuration in effect at a frame of this mode (0: no experiment). */
void nx_perf_tag_apm(nx_perf_mode *m, uint32_t conf);
/* FF7_GL_NOFINISH's state at a frame of this mode (NX_PERF_FINISH_KEEP / _SKIP; 0: not in use). */
void nx_perf_tag_finish(nx_perf_mode *m, int finish);
/* FF7_FIELD_NATIVE=alt's turn at a frame of this mode (NX_PERF_NATIVE_*; 0: no turns): "| native on|off|part|none|mixed". */
void nx_perf_tag_native(nx_perf_mode *m, int turn);
/* FF7_PACE at a frame of this mode (NX_PERF_PACE_*; 0: nothing to say): "| pace lock|edge|none|mixed". */
void nx_perf_tag_pace(nx_perf_mode *m, int turn);

/* ---- the GPU's passes (FF7_GPU_PASSES) ----
 * bgfx numbers the views of each frame anew, so the same number is the menu in one frame and a capture's copy in the next, and the GPU's
 * times come some frames later. The game thread notes each view's role as it sets it (nx_perf_pass_view) and keeps the roles of the last
 * NX_PERF_PASS_FRAMES frames under the number bgfx gave them (nx_perf_pass_sent); a result finds its own frame's by that number.
 * A view's time runs from the end of the view before it, so the copies bgfx makes ahead of a view are in it and the passes add up to the
 * frame. The renderer waits for the GPU before each stamp (patches/bgfx/nx-0013), else a stamp would say when the shapes were read, not
 * when the pixels were done. A frame is counted as a whole or not at all: when a result of the next one comes. */
#define NX_PERF_PASS_FRAMES 8
#define NX_PERF_PASS_VIEWS  256      /* the views with a role: the overlay's is 255, a game's frame has about ten */
#define NX_PERF_PASS_LONG   250000000ull   /* ns: no frame of ours; the console slept, or the HOME menu was open */
typedef struct { uint32_t frame; int kept, mode, scene; unsigned char role[NX_PERF_PASS_VIEWS]; } nx_perf_pass_frame;
typedef struct nx_perf_passes {
    unsigned char next[NX_PERF_PASS_VIEWS];              /* the roles of the frame being made */
    nx_perf_pass_frame ring[NX_PERF_PASS_FRAMES];
    unsigned sent;
    int open, bad;                                       /* a frame's results are coming in; it will not be counted */
    nx_perf_pass_frame of;                               /* that frame (a copy: the ring goes on) */
    uint64_t first, last;                                /* its first stamp, the end of its last view so far */
    uint64_t ns[NX_PERF_PASS_N];
    uint32_t seen;
} nx_perf_passes;
typedef struct { int mode, scene; uint32_t seen; uint64_t ns[NX_PERF_PASS_N]; } nx_perf_pass_sum;
/* A view of the frame being made gets a role (the last one counts); a number or a role out of range is left alone. */
void nx_perf_pass_view(nx_perf_passes *s, uint32_t view, int role);
/* That frame was handed to the renderer under this number, drawn in this mode and format; the next one starts with no roles. */
void nx_perf_pass_sent(nx_perf_passes *s, uint32_t frame, int mode, int scene);
/* A view's result, begin and end in ns; lost: some before it were dropped on the way. Returns 1 when the frame before it is whole and
 * *done holds it. A result of an older frame than the last one's is ignored; a frame that is not in the ring any more, that lost a
 * result, whose stamps run backwards or that took longer than NX_PERF_PASS_LONG is not counted. */
int nx_perf_pass_result(nx_perf_passes *s, uint32_t frame, uint32_t view, uint64_t begin, uint64_t end, int lost, nx_perf_pass_sum *done);
/* A whole frame into its mode's window, and a drawn frame's primitives. The mode's frame line then ends in "| pass n <frames
 * measured> shadow <avg>/<max> scene .. menu .. post .. over .. other .. sum <avg> prims <avg>": real ms, averages over all the frames
 * measured (a pass a frame does not have is 0 in it), so that the passes add up to the sum; "-/-": no frame had that pass; prims: over
 * the drawn frames. */
void nx_perf_pass_add(nx_perf_mode *m, const nx_perf_pass_sum *f);
void nx_perf_prims(nx_perf_mode *m, uint64_t prims);

/* The present bucket (0..NX_PERF_PRESENT-1) of a swap-to-swap interval in us. */
int nx_perf_present_bucket(uint64_t us);

/* The three lines of the i-th mode seen, newline-separated, no newline at the end:
 *   nx: perf: mode M n N undrawn U | work A/X limit A bgfx.frame A/X | rt submit A/X flip A/X swap A/X finish A/X
 *             cmds A/X waitSubmit A | gpu A/X | draws D | present P1/P2/P3/P4/P5 [| shown ok N repeat N lost N
 *             room A/MIN early A/MIN queue A start A two N gpu late N] [| apm 0xC | apm mixed]
 *             [| finish keep|skip|mixed] [| native on|off|part|none|mixed] [| pace lock|edge|none|mixed]
 *             [| scene rgba16|rgb10a2|full|screen] [| pass n N shadow A/X scene A/X menu A/X post A/X over A/X other A/X sum A prims N]
 *   (flip is the whole flip: the swap, the glFinish and the little around them; swap and finish are "-/-" and present
 *   "-" where the renderer has no such step (Vulkan, Noop); present counts swap-to-swap intervals per bucket.)
 *   nx: perf: mode M res: tex+ N B.BMB Tms (rt Tms) upd N B.BMB Tms prog+ N shader+ N Tms | io open N Tms (failed F)
 *             stat N Tms extract N B.BMB Tms reads N B.BMB Tms max Tms decode N Tms
 *             [| tbuf+ N B.BMB Tms]   (bgfx nx-0008, OpenGL ES: the GL buffers made for the frames' transient vertex and
 *             index buffers, their storage, and the time of those buffers' updates; only when a frame had one: stock bgfx
 *             makes 2 per frame, FF7_GL_TRANSIENT_RING's ring a few in all)
 *             [| kept N B.BMB, aside B.BMB]   (FFNx nx-0024: mod textures taken from the kept ones instead of their
 *             files, and the free ones kept at the mode's last frame; only when either is not 0)
 *             [| bo hit N B.BMB Tms made N B.BMB Tms del N Tms]   (OpenGL ES: the driver's buffers out of its pool, made, and
 *             deleted, FF7_GL_BOCACHE; with 0 all are made; inside tex+'s rt time, the uploads' and the submit's; only when
 *             there was one)
 *   nx: perf: mode M interp: F fn C calls S steps Tms max Tms; top 0xVA Tms ...
 * (A/X: average/maximum in ms; "-" where nothing was sampled). Returns the length, 0 if i is out of range or it does
 * not fit. */
int nx_perf_mode_lines(const nx_perf *p, int i, char *buf, size_t n);
/* Every mode's lines (and a dropped-modes line first, if any), newline-separated, no newline at the end. Whole modes
 * only: the modes that do not fit are counted on a last line, "nx: perf: N mode(s) not logged (no room)". */
int nx_perf_window_text(const nx_perf *p, char *buf, size_t n);

/* The once-per-window system line (nx_perf_sys.c fills it on the console):
 *   nx: perf: sys C/G/E MHz apm conf 0xC handheld|docked | cpu% game G render R (core K, by core R0/R1/R2) main M
 *             feeder F | idle% c0 I c1 I c2 I | audio mix A/X ms per 10 ms block, underruns U
 * (core K: the core the render thread was on at its last sample; R0..R2: its time on cores 0..2 in percent of the
 * window, so they add up to R.) A negative percentage, clock or core prints "-". */
typedef struct nx_perf_sys {
    int clk_mhz[3];                  /* cpu, gpu, emc; -1 unknown */
    uint32_t apm_conf;               /* apmGetPerformanceConfiguration(apmGetPerformanceMode()); 0 unknown */
    int docked;                      /* 1 docked (console), 0 handheld, -1 unknown */
    int cpu_pct[4];                  /* game, render, main, feeder; -1 unknown */
    int render_core;                 /* the render thread's core at its last sample; -1 unknown */
    int render_core_pct[3];          /* the render thread's time on cores 0..2, percent of the window; -1 unknown */
    int idle_pct[3];                 /* cores 0..2; -1 unknown */
    nx_perf_stat audio;              /* the mix per 480-frame (10 ms) block */
    uint32_t underruns;              /* in the window */
} nx_perf_sys;
int nx_perf_sys_line(const nx_perf_sys *s, char *buf, size_t n);

/* ---- the battle GPU clock experiment (FF7_PERF_APM_ALT, handheld only) ----
 * Nintendo's own performance configurations (switchbrew PTM_services "PerformanceConfiguration"; see the table in
 * nx_perf.c). alt_ok marks the handheld (Normal mode) configurations the experiment may switch to: not docked-only,
 * not SDEV-only, not the CPU-boost ones (GPU 76.8 MHz). */
typedef struct nx_perf_apm_conf {
    uint32_t id;
    const char *clocks;              /* "cpu/gpu/emc" in MHz, as switchbrew lists them */
    int alt_ok;
} nx_perf_apm_conf;
const nx_perf_apm_conf *nx_perf_apm_find(uint32_t id);
/* FF7_PERF_APM_ALT's text: hex, with or without 0x; 1 and *out when it parses (and is non-zero), 0 otherwise. */
int nx_perf_apm_parse(const char *text, uint32_t *out);
/* Battle k (1-based, counted by entries into battle mode in this game run): the configuration to set on entering it.
 * Every second battle (k even) runs at alt, the others at stock; docked: 0 (nothing is set). */
uint32_t nx_perf_apm_battle_config(unsigned k, int handheld, uint32_t alt, uint32_t stock);

/* The allow-list as text ("0x00020001 0x00020003 ..."), for the refusal's log line. Returns the length (0: too small). */
int nx_perf_apm_allow_text(char *buf, size_t n);

/* Battle entries, seen from the per-frame mode: one step per drawn frame. Returns 1 on an entry into battle mode
 * (MODE_BATTLE, 1), -1 on leaving it, 0 otherwise; *k is the battle's number (entries so far). Leaving counts only
 * after NX_PERF_BATTLE_OUT drawn frames in a row outside battle mode (a mode that flickers inside one battle does not
 * start a new one); a return within them carries on the same battle. */
#define NX_PERF_BATTLE_OUT 30
typedef struct nx_perf_battle { int in; unsigned count, out; } nx_perf_battle;
int nx_perf_battle_step(nx_perf_battle *b, int mode, unsigned *k);

/* The experiment's state machine (the main thread's pump runs it; nx_perf_sys.c carries out its actions). Pure.
 * set: the Normal configuration set now; while it differs from stock, the apm session stays held (nx_perf_sys.c) until
 * stock is back. A failed switch turns the experiment off (no further battles switch); restores still run: a failed
 * one is retried at the game's teardown and on every exit path, whatever else failed. */
typedef struct nx_perf_apm {
    uint32_t alt, stock;             /* alt 0: the experiment is not armed */
    uint32_t set;                    /* the configuration in place (stock until a battle sets one) */
    unsigned acted;                  /* the battle whose entry was handled */
    int off;                         /* a switch failed: battles no longer switch */
    int said_docked;
    int restore_tries;               /* failed restores since the last good one */
} nx_perf_apm;
enum { NX_PERF_APM_NONE, NX_PERF_APM_SET, NX_PERF_APM_SAY_DOCKED };
typedef struct nx_perf_apm_action {
    int act;                         /* NX_PERF_APM_* */
    uint32_t conf;                   /* SET: the configuration to set */
    unsigned k;                      /* the battle it belongs to */
    const char *why;                 /* SET to stock after a battle: "left", "the game's teardown", "docked", ... ; "" */
} nx_perf_apm_action;
void nx_perf_apm_init(nx_perf_apm *s, uint32_t alt, uint32_t stock);
/* One pump step: in_battle and k from the game thread's count, handheld from the operation mode, exiting once the
 * game's teardown has begun. */
nx_perf_apm_action nx_perf_apm_step(nx_perf_apm *s, int in_battle, unsigned k, int handheld, int exiting);
/* An exit path (before exit(), return, svcExitProcess): stock back if anything else is set (why: for the log). */
nx_perf_apm_action nx_perf_apm_exit(nx_perf_apm *s, unsigned k, const char *why);
/* The action's outcome (ok: apm accepted it). */
void nx_perf_apm_done(nx_perf_apm *s, const nx_perf_apm_action *a, int ok);
/* The windows' tag: the configuration in place when handheld and armed, else 0. */
uint32_t nx_perf_apm_effect(const nx_perf_apm *s, int handheld);

/* ---- Switch 1's battle clock policy (FF7_BATTLE_CLOCK, S1c Task 14; FF7_MAP_CLOCK, S1c Task 36; independent of
 * FF7_PERF) ----
 * Handheld battles, and the world map while Advanced lighting draws it, run at NX_BCLK_BATTLE_CONF (GPU 384 MHz); while
 * frames run late they boost to NX_BCLK_BOOST_CONF (GPU 460.8 MHz); everywhere else, and on every exit path, the stock
 * configuration read at start-up. Docked, nothing is set (apm's Normal-mode configuration only applies handheld). Two
 * pure machines: nx_bclk decides, once per drawn frame on the game thread, the configuration wanted; nx_bclk_apm, on the
 * main thread's pump, carries it out with apm (one call at a time, a failed call turning the policy off for the run) and
 * keeps the numbers of each battle and each visit to the map for its line. Both kinds share every rule but one: how many
 * frames the late ones are counted in (NX_BCLK_MAP_WINDOW). Every threshold is here. */
#define NX_BCLK_BATTLE_CONF     0x00020004u   /* 1020/384/1331.2 MHz: Nintendo's handheld configuration, battles */
#define NX_BCLK_BOOST_CONF      0x92220008u   /* 1020/460.8/1331.2 MHz: the boost while frames run late */
#define NX_BCLK_STOCK_CONF      0x00020003u   /* 1020/307.2/1331.2 MHz: the console's own handheld configuration */
#define NX_BCLK_LATE_PRESENT_US 17500u        /* a late frame: its drawn-frame interval over this, */
#define NX_BCLK_LATE_WORK_US    16000u        /* ... its game-thread work under this (a CPU load is not late), */
#define NX_BCLK_LATE_STOP_US    250000u       /* ... itself under this (a stop: a load's uploads, the HOME menu; no clock
                                               * helps), */
#define NX_BCLK_LATE_WAIT_US    500u          /* ... and the frame limiter's wait under this (it had no time left to
                                               * wait: at 30 or 15 FPS, or in slow motion, a frame the limiter paced
                                               * is not late) */
#define NX_BCLK_WINDOW          30            /* the last drawn (presented) frames looked at in a battle */
#define NX_BCLK_MAP_WINDOW      120           /* ... and on the map. In a slow camera turn the GPU is a little over a
                                               * refresh for seconds, and misses one in 12 to 45 frames (Switch 1's
                                               * logs: 12 to 24 of 290): 30 frames often hold one or two of them */
#define NX_BCLK_BOOST_LATE      3             /* late frames among them that boost */
#define NX_BCLK_QUIET_US        5000000u      /* boosted, no late frame for this long: back to the battle clock */
#define NX_BCLK_GAP_US          500000u       /* at least this between two changes inside a battle (its entry
                                               * counts as one); leaving the battle is never held back */
#define NX_BCLK_ENTRY_GRACE     60            /* a battle's or a visit's first judged frames, never counted late: its
                                               * entry's uploads (render-thread work the GPU clock cannot help) */
#define NX_BCLK_RESULTS_US      10000000u     /* after a battle on the map its results screen keeps the battle clock for
                                               * up to this, so that the way back is not two changes in a row */
#define NX_BCLK_BLIND_FRAMES    300           /* a battle this long with no frame judged: said (the signals are gone) */
/* the game's modes the rule knows (FFNx's enum game_modes, common.h) */
enum { NX_BCLK_MODE_BATTLE = 1, NX_BCLK_MODE_MAP = 2, NX_BCLK_MODE_MENU = 3, NX_BCLK_MODE_SWIRL = 12 };
/* FF7_BATTLE_CLOCK: 0 battles at stock; 1 at NX_BCLK_BATTLE_CONF, no boost; 2 (Switch 1's default) with it.
 * FF7_MAP_CLOCK: the same for the lit world map */
enum { NX_BCLK_OFF = 0, NX_BCLK_BATTLE = 1, NX_BCLK_BOOST = 2 };
#define NX_BCLK_DEFAULT NX_BCLK_BOOST
/* The setting's text (surrounding blanks ignored): 0, 1 or 2, or -1 when not understood. */
int nx_bclk_parse(const char *text);
/* The setting in effect from FF7_BATTLE_CLOCK's or FF7_MAP_CLOCK's text (knob) and FF7_PERF_APM_ALT's (experiment;
 * either may be NULL), and *from, why: the knob's own value, unset or empty (the default), not understood (the default),
 * or the experiment's variable is set (off: the experiment wins, one per run). */
enum { NX_BCLK_FROM_KNOB, NX_BCLK_FROM_UNSET, NX_BCLK_FROM_INVALID, NX_BCLK_FROM_EXPERIMENT };
int nx_bclk_choose(const char *knob, const char *experiment, int *from);
/* What a battle or the map wants: stock, the battle clock, the boost. */
enum { NX_BCLK_W_STOCK = 0, NX_BCLK_W_BATTLE = 1, NX_BCLK_W_BOOST = 2 };
uint32_t nx_bclk_conf(int want, uint32_t stock);
/* Whether a drawn frame was late: 1 late, 0 not, -1 not judged (measured 0: the frame limiter's wait or bgfx::frame's
 * end not seen since the previous drawn frame, as with the "Original" rate, a movie, the quick menu's held frames). A
 * frame the catch-up did not draw lies inside the interval of the next drawn one, and its work counts there: that frame
 * is rarely late then, but the refresh the GPU missed before it was.
 * interval: drawn frame to drawn frame (the game thread's, as the frame log's); wait: the limiter's wait inside it;
 * frame: bgfx::frame inside it (the previous drawn frame's hand-off: where the game thread waits for the render thread,
 * so for the GPU). The game thread's work is what is left, as FF7_PERF counts it: interval - wait - frame (0 if
 * negative). */
int nx_bclk_late(int measured, uint64_t interval_us, uint64_t wait_us, uint64_t frame_us);
/* A battle or a visit to the map, by one number: battle k is k, visit k has NX_BCLK_MAP_BIT too (both wrap after 32767).
 * Its name in the log ("battle 3", "map visit 2") and the frames its late ones are counted in. */
#define NX_BCLK_MAP_BIT 0x8000u
const char *nx_bclk_name(unsigned id, char *buf, size_t n);
unsigned nx_bclk_window(unsigned id);
/* The game thread's machine: one step per drawn frame. */
enum { NX_BCLK_NO_SCENE = 0, NX_BCLK_BATTLE_SCENE, NX_BCLK_MAP_SCENE, NX_BCLK_RESULTS_SCENE };
typedef struct nx_bclk {
    int battle, map;                 /* FF7_BATTLE_CLOCK's and FF7_MAP_CLOCK's settings: NX_BCLK_OFF / _BATTLE / _BOOST */
    int off;                         /* an apm call failed (nx_bclk_stop): stock for the rest of the run */
    int scene;                       /* NX_BCLK_*_SCENE: a battle, the lit map, the results of a battle on the map */
    int from_map;                    /* the current or last battle began on the lit map */
    int in;                          /* the scene runs on the policy's clocks (it is on, and was handheld at its start) */
    int docked;                      /* the scene began docked: nothing is set for it */
    unsigned k;                      /* the current or last battle or visit, as one number (nx_bclk_name) */
    unsigned visits;                 /* the map's visits so far */
    int want;                        /* NX_BCLK_W_* */
    uint64_t changed_us;             /* the last change inside the scene (its entry included) */
    uint64_t late_us;                /* the last late frame (the scene's entry until one comes) */
    unsigned char ring[NX_BCLK_MAP_WINDOW];   /* the last drawn frames (nx_bclk_window of them): 1 late */
    unsigned pos, nlate;
    unsigned frames, judged;         /* the scene's handheld drawn frames, and those judged (late or not) */
} nx_bclk;
void nx_bclk_init(nx_bclk *s, int battle, int map);
/* step: nx_perf_battle_step's result for this frame (1 entry, -1 left, 0), k its battle number; mode: the game's; lit:
 * Advanced lighting draws the map; handheld: now; late: nx_bclk_late's. Returns the configuration wanted now
 * (NX_BCLK_W_*). Boosted when NX_BCLK_BOOST_LATE of the last drawn frames (nx_bclk_window) were late, back to the battle
 * clock after NX_BCLK_QUIET_US without one, neither within NX_BCLK_GAP_US of the scene's last change; its first
 * NX_BCLK_ENTRY_GRACE judged frames are never late; frames while docked change nothing (no action on a dock or undock,
 * but a visit to the map that began docked starts when the console is undocked).
 * The map's visit begins with its first frame and ends with the first one that is not the lit map: stock at once. Only a
 * battle's swirl keeps the clock as it is, and after a battle that began there its results screen keeps the battle clock
 * (NX_BCLK_RESULTS_US at most). The swirl's frames, the results' and a battle's last NX_PERF_BATTLE_OUT, when another
 * mode runs already (a load, perhaps), are not judged. */
int nx_bclk_frame(nx_bclk *s, int step, unsigned k, int mode, int lit, int handheld, uint64_t now_us, int late);
/* The pump said an apm call failed: stock from now on. */
void nx_bclk_stop(nx_bclk *s);
/* The word the game thread publishes to the pump each frame (one atomic): want (2 bits), docked (1), the late frames
 * in the window (5, held at 31), the scene's frames and judged frames (20 bits each, held at their maximum), its number
 * (16 bits: NX_BCLK_MAP_BIT and 15 more). */
typedef struct nx_bclk_pub { int want, docked; unsigned nlate, frames, judged, k; } nx_bclk_pub;
uint64_t nx_bclk_pack(const nx_bclk *s);
nx_bclk_pub nx_bclk_unpack(uint64_t w);

/* The main thread's machine: what the game thread wants, carried out. "Battle" is a visit to the map too here: k is
 * nx_bclk_name's number. */
typedef struct nx_bclk_line { unsigned k, boosts, frames, judged; uint64_t boost_us; } nx_bclk_line;
typedef struct nx_bclk_apm {
    uint32_t stock;
    uint32_t set;                    /* the configuration in place (stock until a battle sets one) */
    int off;                         /* a call failed: only stock is set from then on (once on the pump; the exit
                                      * paths try again) */
    int restore_tries;               /* failed restores since the last good one */
    int said_docked;
    int original;                    /* the frame rate is "Original": no limiter waits, so no frame can be judged, and the
                                      * line saying that none was is left out */
    nx_bclk_line cur;                /* the battle whose clocks are in place (k 0: none) */
    uint64_t boost_t0;               /* when the boost in place was set */
    nx_bclk_line done;               /* a battle over, its line due (k 0: none) */
} nx_bclk_apm;
enum { NX_BCLK_ACT_NONE, NX_BCLK_ACT_SET, NX_BCLK_ACT_SAY_DOCKED };
typedef struct nx_bclk_action {
    int act;                         /* NX_BCLK_ACT_* */
    uint32_t conf;                   /* SET: the configuration to set */
    unsigned k;                      /* the battle it belongs to */
    const char *why;                 /* a SET to stock: "left", "the game's teardown", "off", an exit path's; else "" */
} nx_bclk_action;
void nx_bclk_apm_init(nx_bclk_apm *s, uint32_t stock);
/* The stock configuration, from what apm reads at the start: one of the two raised ones was left behind by a run that ended
 * hard in a battle or on the map (nothing of ours runs then), and is not the console's own. */
uint32_t nx_bclk_stock_of(uint32_t read);
/* One pump step: want, k and docked as the game thread published them; exiting once the game's teardown has begun. */
nx_bclk_action nx_bclk_apm_step(nx_bclk_apm *s, int want, unsigned k, int docked, int exiting, uint64_t now_us);
/* Before each step: the game thread's frame counts for battle k (kept when it is the battle whose clocks are in place,
 * for its line). */
void nx_bclk_apm_counts(nx_bclk_apm *s, unsigned k, unsigned frames, unsigned judged);
/* An exit path: stock back if anything else is set. */
nx_bclk_action nx_bclk_apm_exit(nx_bclk_apm *s, const char *why);
/* The action's outcome (ok: apm accepted it), at now_us. */
void nx_bclk_apm_done(nx_bclk_apm *s, const nx_bclk_action *a, int ok, uint64_t now_us);
/* A finished battle's line, once (then cleared): "nx: battle clock: battle <k>: 384 MHz, boosted <n> time(s), <s> s at
 * 460.8 MHz, <j> frame(s) judged", or "map visit <k>" for "battle <k>". Returns the length, 0 when none is due (or it
 * does not fit). warn (wn bytes) gets a second line when the battle ran NX_BCLK_BLIND_FRAMES frames or more and judged
 * none (the policy could not see late frames), else "". */
int nx_bclk_apm_take_line(nx_bclk_apm *s, char *buf, size_t n, char *warn, size_t wn);
/* ---- hitches (FF7_PERF): a drawn game frame over NX_PERF_HITCH_US, or one whose render frame took that long ----
 * Game thread: the drawn interval's split (work, the limiter's wait, bgfx.frame), the scene, and every timed part of
 * the work counted for that interval alone (reset at each drawn frame): the file calls (each with its count, time and
 * failures), the mod overlay's stats and extractions, reads, the field file's decompression, texture loads (the game's
 * own conversion apart from mod texture files), the interpreter, and the work no probe covered ("unattributed": the
 * work less the union of the timed spans, which nest: an fopen holds its path mapping, which holds a directory scan).
 * Render thread: the render frame bgfx made of that game frame (bgfx::frame's number, right after the interval), from
 * the end of the previous flip to the end of its own (the resource commands before and after the submit, the whole
 * submit with any first-use compile inside a draw, and the flip that presents it), then the next NX_PERF_HITCH_NEXT
 * render frames' maxima, and the command split by bgfx command type of the one with the most command time. Also the
 * two render frames before its own (NX_PERF_HITCH_PREV): the interval's bgfx.frame is the bgfx::frame call made after
 * the previous interval, which waits for the render frame two before its own, so a long bgfx.frame shows next to the
 * render stall it waited on. */
#define NX_PERF_HITCH_US 50000
#define NX_PERF_HITCH_NEXT 10
#define NX_PERF_HITCH_PREV 2         /* the render frames before its own, folded in (render frame own-2 and own-1) */
#define NX_PERF_HITCH_TEXT (32 * 1024)   /* the hitch lines waiting on the game thread (ff7_perf.c), about 20 hitches */
#define NX_PERF_HITCH_OPS 5          /* the frame's slowest file calls named */
#define NX_PERF_HITCH_PATHLEN 112    /* each path cut to this (bytes, with its 0) */
/* file call kinds: an fopen (the game's CreateFileA or FFNx's fopen, path mapping included), FFNx's stat and access,
 * a folder listing (FindFirstFileA), a directory scan (a path component not spelt as on the card, or missing), a
 * guest path mapping (hle_host_path, outermost), the mod overlay's stat of its cache and an .iro extraction, an FFNx
 * read the path index answered "missing" without the card (counted, not named), and the path index's own folder
 * listings (from its stats, per interval: counted and timed, not named); then (S1c Task 18) FFNx's write_file (one
 * fwrite) and close_file (a close that fcloses a file: not an LGP entry), counted, timed and named like an fopen, and
 * FFNx's seek_file and lgp_seek_file (counted only: not timed, not named) */
enum { NX_PERF_F_FOPEN, NX_PERF_F_STAT, NX_PERF_F_ACCESS, NX_PERF_F_FIND, NX_PERF_F_SCAN, NX_PERF_F_MAP,
       NX_PERF_F_MODSTAT, NX_PERF_F_EXTRACT, NX_PERF_F_ABSENT, NX_PERF_F_LIST, NX_PERF_F_WRITE, NX_PERF_F_CLOSE,
       NX_PERF_F_SEEK, NX_PERF_F_N };
extern const char *const nx_perf_file_kind[NX_PERF_F_N];
typedef struct nx_perf_fop { uint32_t n, fail; uint64_t us; } nx_perf_fop;
/* bgfx command groups (bgfx_p.h CommandBuffer::Enum): texture creates, texture updates, shader and program creates and
 * destroys, buffers (vertex, index, dynamic, layouts, uniforms), texture destroys, frame buffers, read-backs, the rest */
enum { NX_PERF_CMD_TEX, NX_PERF_CMD_UPD, NX_PERF_CMD_PROG, NX_PERF_CMD_BUF, NX_PERF_CMD_TEXDEL, NX_PERF_CMD_FB,
       NX_PERF_CMD_READ, NX_PERF_CMD_OTHER, NX_PERF_CMD_N };
extern const char *const nx_perf_cmd_name[NX_PERF_CMD_N];
int nx_perf_cmd_group(unsigned bgfx_command);
/* one render frame */
typedef struct nx_perf_rtf {
    uint32_t submit_us, cmds_us, flip_us;
    uint32_t cmd_n[NX_PERF_CMD_N], cmd_us[NX_PERF_CMD_N];
    uint64_t tex_bytes, upd_bytes;
    uint32_t drain_us;               /* the glFinish after a load's texture uploads (bgfx nx-0009), inside submit_us */
} nx_perf_rtf;
typedef struct nx_perf_hitch_op { uint32_t us; uint8_t kind, fail; char path[NX_PERF_HITCH_PATHLEN]; } nx_perf_hitch_op;
typedef struct nx_perf_hitch {
    int mode, field, battle;         /* field, battle: the game's field id and battle formation (-1: not known) */
    uint32_t interval_us, work_us, limit_us, frame_us;
    uint64_t timed_us;               /* the union of the timed spans */
    nx_perf_fop f[NX_PERF_F_N];
    uint32_t map_rel_n;              /* of the mappings: guest-relative paths (the rest: host-absolute) */
    uint64_t map_rel_us, extract_bytes;
    uint32_t list_untyped;           /* the path index's entries typed with a stat (readdir gave no d_type) */
    nx_perf_io read, lzss, tex_game, tex_mod, decode;   /* tex_game: its own time, without what it holds */
    nx_perf_io tex_kept;             /* mod textures taken from the kept ones (FFNx nx-0024): n and bytes */
    nx_perf_io pgen;                 /* the battle's .p regeneration (FFNx nx-0025: the call at graphics_render_sub_68A638
                                        + 0xD3, 0x670DA4), its whole span */
    uint32_t pmem_create, pmem_read; /* generated .p files created in, and read from, memory (FFNx nx-0025) */
    nx_perf_io drain;                /* a load's wait for its texture uploads (FFNx nx-0032), after the frame was sent: the
                                        textures made (n), their bytes, the wait. In interval_us, not in work_us */
    uint64_t interp_us;
    int nops;
    nx_perf_hitch_op op[NX_PERF_HITCH_OPS];
    int rt_n;                        /* render frames seen: 0 (not found), 1 (its own), up to 1 + NX_PERF_HITCH_NEXT */
    int prev_n;                      /* of the NX_PERF_HITCH_PREV render frames before its own, found */
    uint32_t prev_submit_us, prev_cmds_us, prev_flip_us;   /* their maxima */
    nx_perf_rtf own;                 /* its own render frame */
    uint32_t max_submit_us, max_cmds_us, max_flip_us;   /* over its own and the next ones */
    int most_at;                     /* the render frame with the most command time, -2..+10 (0: its own) */
    nx_perf_rtf most;
} nx_perf_hitch;
void nx_perf_hitch_reset(nx_perf_hitch *h);
/* The path part shown: all of a mod's file read in place (iro:/<mod>/<file>), as its copy's from "modcache/" on
 * (modcache/<mod>/<file>); from "mods/" on; else after "/game/"; else the path (the caller strips the game folder itself first). */
const char *nx_perf_hitch_path(const char *path);
/* A file call of the interval: counted under its kind, and kept when among the NX_PERF_HITCH_OPS slowest (no heap). */
void nx_perf_hitch_file(nx_perf_hitch *h, int kind, uint64_t us, int fail, const char *path);
/* A render frame before its own (at: -2, then -1), given before its own. */
void nx_perf_hitch_rt_prev(nx_perf_hitch *h, const nx_perf_rtf *r, int at);
/* The next render frame (its own first). */
void nx_perf_hitch_rt(nx_perf_hitch *h, const nx_perf_rtf *r);
/* Whether it is a hitch: the interval, or its own render frame's commands + submit + flip, over NX_PERF_HITCH_US, or any
 * wait for a load's texture uploads. */
int nx_perf_hitch_is(const nx_perf_hitch *h);
/* The hitch's lines, newline-separated, no newline at the end (ms; n/ms counts and times; MB):
 *   nx: perf: hitch mode M field F battle B frame I ms | work W limit L bgfx.frame B | timed T unattributed U
 *             [ | drain n/MB/ms finish F]
 *             (drain: only when the frame waited for its texture uploads, FF7_GL_LOAD_DRAIN: the textures made, their size,
 *             the wait on the game thread, which I holds and W does not; F: the render thread's glFinish, in its submit)
 *   nx: perf: hitch files: fopen n/ms (fail n) stat n/ms (fail n) access n/ms (fail n) find n/ms (fail n)
 *             scan n/ms (fail n) write n/ms close n/ms seek n absent n list n/ms (untyped n) | map n/ms (rel n/ms,
 *             missing n) | mod stat n/ms extract n/MB/ms | pgen n/ms pmem c/r | reads n/MB/ms |
 *             lzss n/ms | tex game n/ms mod n/MB/ms (png n/ms) [kept n/MB] | interp ms
 *             (kept: mod textures taken from the kept ones, FFNx nx-0024; only when some were. write, close, seek:
 *             FFNx's write_file, close_file (one that fcloses a file), seek_file and lgp_seek_file, seek counted only.
 *             pgen: the battle's regeneration of the 16 polygon-type .p files, one span around the call at
 *             graphics_render_sub_68A638 + 0xD3 (0x670DA4), which holds that call's file work and CPU, so its CPU is
 *             timed, not unattributed; pmem: of those files, c created in memory and r read from memory, FFNx nx-0025
 *             and FF7_PFILES_RAM. S1c Task 18)
 *   nx: perf: hitch rt: submit S cmds C flip F | prev K max submit S cmds C flip F | next K max submit S cmds C
 *             flip F | cmds by type (+k): tex+ n/ms upd n/ms prog n/ms buf n/ms tex- n/ms fb n/ms read n/ms other n/ms
 *             (prev: the render frames before its own, K of NX_PERF_HITCH_PREV found; next: maxima over its own and
 *             the K after it; k: the frame with the most command time, -2..+10, 0 its own)
 *   nx: perf: hitch file <ms> <kind> <ok|fail> <path>      (up to NX_PERF_HITCH_OPS, slowest first)
 * ("rt: -" when its render frame was not found; "field -" for -1). Returns the length, 0 when it does not fit. */
int nx_perf_hitch_text(const nx_perf_hitch *h, char *buf, size_t n);

/* ---- FF7_GL_NOFINISH (Switch 1's OpenGL ES: bgfx's flip() skips its glFinish after the swap) ----
 * "0" (or unset): stock; "1": skipped on every frame; "alt": battles 2, 4, 6, ... skip it, battles 1, 3, 5, ... and
 * everything outside battles keep it (the battles counted as FF7_PERF_APM_ALT counts them: nx_perf_battle_step). */
enum { NX_PERF_NOFINISH_OFF = 0, NX_PERF_NOFINISH_ALL = 1, NX_PERF_NOFINISH_ALT = 2 };
/* The setting's text (surrounding blanks ignored, "alt" in any case): NX_PERF_NOFINISH_*, or -1 when not understood. */
int nx_perf_nofinish_parse(const char *text);
/* Whether the glFinish is skipped now: setting, inside a battle or not, the battle's number (1-based). */
int nx_perf_nofinish_skip(int setting, int in_battle, unsigned k);
/* Switch 1's FF7_GL_NOFINISH when the variable is unset or empty, or not understood (S1c Task 9): skipped on every frame,
 * once the dynamic buffers no longer wait for the GPU (FF7_GL_BUFRING). An explicit 0, 1 or alt wins. */
#define NX_PERF_NOFINISH_DEFAULT NX_PERF_NOFINISH_ALL

/* ---- FF7_GL_BUFRING (Switch 1's OpenGL ES: bgfx writes each dynamic buffer's updates through a ring of 3 GL buffers,
 * patches/bgfx/nx-0007, so an update never waits for the GPU) ----
 * "1" (Switch 1's default: unset, empty or not understood): the ring; "0": stock, every update into the one GL buffer. */
#define NX_PERF_BUFRING_DEFAULT 1

/* ---- FF7_GL_TRANSIENT_RING (Switch 1's OpenGL ES: bgfx writes each frame's transient vertex and index buffer through
 * a ring of 3 GL buffers sized to the bytes used, patches/bgfx/nx-0008, not by deleting and making the whole 6 MB + 2 MB
 * buffer in each frame that uses one) ----
 * The setting's text is read with nx_perf_bufring_parse: "1" (Switch 1's default: unset, empty or not understood), the
 * ring; "0": stock. */
#define NX_PERF_TRING_DEFAULT 1

/* ---- FF7_GL_LOAD_DRAIN (Switch 1's OpenGL ES: the game waits for a load's texture uploads inside the load frame,
 * src/host/ff7_load_drain.h, patches/bgfx/nx-0009, patches/ffnx/nx-0032) ----
 * Read with nx_perf_bufring_parse: "1" (Switch 1's default: unset, empty or not understood); "0": it never waits. */
#define NX_PERF_LDRAIN_DEFAULT 1

/* ---- FF7_GL_BOCACHE (Switch 1's OpenGL ES: the driver's deleted buffers are kept and used again, src/nx/nx_gl_bocache.h,
 * and bgfx sends its commands after every 32 texture uploads or 2 MB, patches/bgfx/nx-0010) ----
 * Read with nx_perf_bufring_parse: "1" (Switch 1's default: unset, empty or not understood); "0": the library's own ways. */
#define NX_PERF_BOCACHE_DEFAULT 1
/* The setting's text (surrounding blanks ignored): 0 or 1, or -1 when not understood. */
int nx_perf_bufring_parse(const char *text);

/* A share of time in percent from two samples (v0 at t0, v1 at t1) of a counter that runs on the same clock as t:
 * (v1 - v0) / (t1 - t0) * 100, rounded and clamped to 0..100; -1 when there is no earlier sample (t0 0) or no time
 * passed (t1 <= t0). */
int nx_perf_pct(uint64_t v0, uint64_t v1, uint64_t t0, uint64_t t1);
/* "1.1M", "12.3K", "950" */
void nx_perf_count_text(uint64_t v, char *buf, size_t n);

#ifdef __cplusplus
}
#endif
#endif
