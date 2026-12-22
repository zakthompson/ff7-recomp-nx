/* nx_perf - the FF7_PERF=1 measurement build's aggregator (S1c, .superpowers/sdd/s1c/survey.md section 3): per 5 s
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

typedef struct { uint32_t n, max_us; uint64_t sum_us; } nx_perf_stat;
typedef struct { uint32_t n, max_us; uint64_t sum_us, bytes; } nx_perf_io;
typedef struct { uint32_t va, calls; uint64_t us; } nx_perf_fn;

typedef struct nx_perf_mode {
    int mode;
    uint32_t frames;                 /* drawn frames (intervals between two drawn frames) */
    uint32_t undrawn;                /* frames the catch-up skipped (not drawn, not presented) inside those intervals */
    nx_perf_stat work;               /* interval - limiter wait - bgfx::frame: the game thread's own work */
    nx_perf_stat limit;              /* FFNx's frame limiter: wait per interval (0 when it did not wait) */
    nx_perf_stat frame;              /* bgfx::frame on the game thread (waits for the render thread, then kicks it) */
    nx_perf_stat submit, flip, cmds; /* render thread, per render frame: renderer submit, flip, resource commands */
    nx_perf_stat swap, finish;       /* render thread (OpenGL ES): inside flip, eglSwapBuffers and the glFinish after it */
    uint32_t present[NX_PERF_PRESENT]; /* render thread (OpenGL ES): swap-to-swap intervals per bucket */
    nx_perf_stat wait_submit;        /* bgfx stats: the render thread waiting for the game thread's next frame */
    nx_perf_stat gpu;                /* bgfx stats: GPU frame time, per new timer result */
    nx_perf_stat draws;              /* bgfx stats: draw calls per drawn frame (sum_us/max_us hold counts) */
    nx_perf_io tex;                  /* game thread: FFNx texture loads from files (decode + bgfx create) */
    nx_perf_io tex_rt;               /* render thread: CreateTexture commands */
    nx_perf_io upd_rt;               /* render thread: texture updates (n is updates, one batch per sample) */
    nx_perf_io prog_rt, shader_rt;   /* render thread: CreateProgram and CreateShader commands */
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
    uint32_t wmesh_of;               /* its shapes x 9 (the copies of the world around the player), the last frame's */
    nx_perf_stat terrain;            /* game thread: the world map's terrain function (0x751EFC), per call */
    uint64_t terrain_blocks;         /* the blocks of ground it went through, summed over them */
    uint32_t lit_n[2];               /* drawn frames with lit draws (FFNx nx-0028): with FFNx's set, with the lean one */
    uint64_t lit_lean, lit_full;     /* those draws through the lean and the full program, summed over them */
    uint32_t lit_box;                /* half the side of the light's box at the last of them, units */
    nx_perf_stat interp;             /* outermost interpreter activations: n calls, time */
    uint64_t interp_steps;           /* instructions they executed */
    int nfns;
    uint32_t fn_lost;                /* activations of functions past NX_PERF_FNS */
    nx_perf_fn fn[NX_PERF_FNS];
    uint32_t apm;                    /* the apm configuration in effect (FF7_PERF_APM_ALT), 0 = none tagged */
    int apm_mixed;                   /* the configuration changed inside the window */
    int finish_tag;                  /* FF7_GL_NOFINISH: NX_PERF_FINISH_KEEP / _SKIP in effect, 0 = none tagged */
    int finish_mixed;                /* it changed inside the window */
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
void nx_perf_stat_add(nx_perf_stat *s, uint64_t us);
void nx_perf_io_add(nx_perf_io *s, uint64_t us, uint64_t bytes);
/* A drawn-frame interval ending now: its length, the limiter's waits and bgfx::frame's time inside it, and how many
 * undrawn frames ran inside it. work = interval - limit - frame (0 if negative). */
void nx_perf_interval(nx_perf_mode *m, uint64_t interval_us, uint64_t limit_us, uint64_t frame_us, uint32_t undrawn);
/* A drawn frame's external world mesh (S1c Task 19): copies drawn to the picture, into the shadow map, of all of them.
 * The mode's frame line then says "| wmesh kept <n> shadow <n> of <shapes x 9>", averages per drawn frame. */
void nx_perf_wmesh(nx_perf_mode *m, uint32_t kept, uint32_t shadow, uint32_t of);
/* A call of the world map's terrain function (S1c Task 22): its time and the blocks of ground it transformed. The
 * mode's frame line then says "| terrain <avg>/<max ms> blocks <avg>". */
void nx_perf_terrain(nx_perf_mode *m, uint64_t us, uint32_t blocks);
/* A drawn frame with Advanced lighting (S1c Task 24): the set in use (1: FF7_LIGHT_LEAN's lean one, 0: FFNx's), its lit
 * draws through the lean and the full program, half the side of the light's box. The mode's frame line then says "| lit
 * <lean|ffnx|both>: lean <n> full <n> box <units>", averages per such frame. */
void nx_perf_lit(nx_perf_mode *m, int lean_set, uint32_t lean, uint32_t full, uint32_t box);
/* An outermost interpreter activation of the function at va. */
void nx_perf_interp(nx_perf_mode *m, uint32_t va, uint64_t us, uint64_t steps);
/* The apm configuration in effect at a frame of this mode (0: no experiment). */
void nx_perf_tag_apm(nx_perf_mode *m, uint32_t conf);
/* FF7_GL_NOFINISH's state at a frame of this mode (NX_PERF_FINISH_KEEP / _SKIP; 0: not in use). */
void nx_perf_tag_finish(nx_perf_mode *m, int finish);
/* The present bucket (0..NX_PERF_PRESENT-1) of a swap-to-swap interval in us. */
int nx_perf_present_bucket(uint64_t us);

/* The three lines of the i-th mode seen, newline-separated, no newline at the end:
 *   nx: perf: mode M n N undrawn U | work A/X limit A bgfx.frame A/X | rt submit A/X flip A/X swap A/X finish A/X
 *             cmds A/X waitSubmit A | gpu A/X | draws D | present P1/P2/P3/P4/P5 [| apm 0xC | apm mixed]
 *             [| finish keep|skip|mixed]
 *   (flip is the whole flip: the swap, the glFinish and the little around them; swap and finish are "-/-" and present
 *   "-" where the renderer has no such step (Vulkan, Noop); present counts swap-to-swap intervals per bucket.)
 *   nx: perf: mode M res: tex+ N B.BMB Tms (rt Tms) upd N B.BMB Tms prog+ N shader+ N Tms | io open N Tms (failed F)
 *             stat N Tms extract N B.BMB Tms reads N B.BMB Tms max Tms decode N Tms
 *             [| kept N B.BMB, aside B.BMB]   (FFNx nx-0024: mod textures taken from the kept ones instead of their
 *             files, and the free ones kept at the mode's last frame; only when either is not 0)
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

/* ---- Switch 1's battle clock policy (FF7_BATTLE_CLOCK, S1c Task 14; independent of FF7_PERF) ----
 * Handheld battles run at NX_BCLK_BATTLE_CONF (GPU 384 MHz); while frames run late they boost to NX_BCLK_BOOST_CONF
 * (GPU 460.8 MHz); everywhere else, and on every exit path, the stock configuration read at start-up. Docked, nothing is
 * set (apm's Normal-mode configuration only applies handheld). Two pure machines: nx_bclk decides, once per drawn frame
 * on the game thread, the configuration wanted; nx_bclk_apm, on the main thread's pump, carries it out with apm (one
 * call at a time, a failed call turning the policy off for the run) and keeps each battle's numbers for its line.
 * Every threshold is here. */
#define NX_BCLK_BATTLE_CONF     0x00020004u   /* 1020/384/1331.2 MHz: Nintendo's handheld configuration, battles */
#define NX_BCLK_BOOST_CONF      0x92220008u   /* 1020/460.8/1331.2 MHz: the boost while frames run late */
#define NX_BCLK_LATE_PRESENT_US 17500u        /* a late frame: its drawn-frame interval over this, */
#define NX_BCLK_LATE_WORK_US    16000u        /* ... its game-thread work under this (a CPU load is not late), */
#define NX_BCLK_LATE_WAIT_US    500u          /* ... and the frame limiter's wait under this (it had no time left to
                                               * wait: at 30 or 15 FPS, or in slow motion, a frame the limiter paced
                                               * is not late) */
#define NX_BCLK_WINDOW          30            /* the last drawn (presented) frames looked at */
#define NX_BCLK_BOOST_LATE      3             /* late frames among them that boost */
#define NX_BCLK_QUIET_US        5000000u      /* boosted, no late frame for this long: back to the battle clock */
#define NX_BCLK_GAP_US          500000u       /* at least this between two changes inside a battle (its entry
                                               * counts as one); leaving the battle is never held back */
#define NX_BCLK_ENTRY_GRACE     60            /* a battle's first judged frames, never counted late: its entry's
                                               * uploads (render-thread work the GPU clock cannot help) */
#define NX_BCLK_BLIND_FRAMES    300           /* a battle this long with no frame judged: said (the signals are gone) */
/* FF7_BATTLE_CLOCK: 0 stock everywhere; 1 battles at NX_BCLK_BATTLE_CONF, no boost; 2 (Switch 1's default) with it */
enum { NX_BCLK_OFF = 0, NX_BCLK_BATTLE = 1, NX_BCLK_BOOST = 2 };
#define NX_BCLK_DEFAULT NX_BCLK_BOOST
/* The setting's text (surrounding blanks ignored): 0, 1 or 2, or -1 when not understood. */
int nx_bclk_parse(const char *text);
/* The setting in effect from FF7_BATTLE_CLOCK's text (knob) and FF7_PERF_APM_ALT's (experiment; either may be NULL),
 * and *from, why: the knob's own value, unset or empty (the default), not understood (the default), or the experiment's
 * variable is set (off: the experiment wins, one per run). */
enum { NX_BCLK_FROM_KNOB, NX_BCLK_FROM_UNSET, NX_BCLK_FROM_INVALID, NX_BCLK_FROM_EXPERIMENT };
int nx_bclk_choose(const char *knob, const char *experiment, int *from);
/* What a battle wants: stock, the battle clock, the boost. */
enum { NX_BCLK_W_STOCK = 0, NX_BCLK_W_BATTLE = 1, NX_BCLK_W_BOOST = 2 };
uint32_t nx_bclk_conf(int want, uint32_t stock);
/* Whether a drawn frame was late: 1 late, 0 not, -1 not judged (measured 0: the frame limiter's wait or bgfx::frame's
 * end not seen since the previous drawn frame, as with the "Original" rate, a movie, the quick menu's held frames).
 * interval: drawn frame to drawn frame (the game thread's, as the frame log's); wait: the limiter's wait inside it;
 * frame: bgfx::frame inside it (the previous drawn frame's hand-off: where the game thread waits for the render thread,
 * so for the GPU). The game thread's work is what is left, as FF7_PERF counts it: interval - wait - frame (0 if
 * negative). */
int nx_bclk_late(int measured, uint64_t interval_us, uint64_t wait_us, uint64_t frame_us);
/* The game thread's machine: one step per drawn frame. */
typedef struct nx_bclk {
    int setting;                     /* NX_BCLK_OFF / _BATTLE / _BOOST */
    int off;                         /* an apm call failed (nx_bclk_stop): stock for the rest of the run */
    int in;                          /* a battle runs on the policy's clocks (it began handheld) */
    int docked;                      /* the current battle began docked: nothing is set for it */
    unsigned k;                      /* the current or last battle (nx_perf_battle_step's count) */
    int want;                        /* NX_BCLK_W_* */
    uint64_t changed_us;             /* the last change inside the battle (its entry included) */
    uint64_t late_us;                /* the last late frame (the battle's entry until one comes) */
    unsigned char ring[NX_BCLK_WINDOW];   /* the last drawn frames: 1 late */
    unsigned pos, nlate;
    unsigned frames, judged;         /* this battle's handheld drawn frames, and those judged (late or not) */
} nx_bclk;
void nx_bclk_init(nx_bclk *s, int setting);
/* step: nx_perf_battle_step's result for this frame (1 entry, -1 left, 0), k its battle number; handheld: now;
 * late: nx_bclk_late's. Returns the configuration wanted now (NX_BCLK_W_*). Boosted when NX_BCLK_BOOST_LATE of the last
 * NX_BCLK_WINDOW drawn frames were late, back to the battle clock after NX_BCLK_QUIET_US without one, neither within
 * NX_BCLK_GAP_US of the battle's last change; the battle's first NX_BCLK_ENTRY_GRACE judged frames are never late;
 * frames while docked change nothing (no action on a dock or undock). */
int nx_bclk_frame(nx_bclk *s, int step, unsigned k, int handheld, uint64_t now_us, int late);
/* The pump said an apm call failed: stock from now on. */
void nx_bclk_stop(nx_bclk *s);
/* The word the game thread publishes to the pump each frame (one atomic): want (2 bits), docked (1), the late frames
 * in the window (5), this battle's frames and judged frames (20 bits each, held at their maximum), the battle's number
 * (16 bits: it wraps after 65535 battles). */
typedef struct nx_bclk_pub { int want, docked; unsigned nlate, frames, judged, k; } nx_bclk_pub;
uint64_t nx_bclk_pack(const nx_bclk *s);
nx_bclk_pub nx_bclk_unpack(uint64_t w);

/* The main thread's machine: what the game thread wants, carried out. */
typedef struct nx_bclk_line { unsigned k, boosts, frames, judged; uint64_t boost_us; } nx_bclk_line;
typedef struct nx_bclk_apm {
    uint32_t stock;
    uint32_t set;                    /* the configuration in place (stock until a battle sets one) */
    int off;                         /* a call failed: only stock is set from then on (once on the pump; the exit
                                      * paths try again) */
    int restore_tries;               /* failed restores since the last good one */
    int said_docked;
    nx_bclk_line cur;                /* the battle whose clocks are in place (k 0: none) */
    uint64_t boost_t0;               /* when the boost in place was set */
    int again;                       /* set the wanted configuration at the next step, changed or not */
    nx_bclk_line done;               /* a battle over, its line due (k 0: none) */
} nx_bclk_apm;
enum { NX_BCLK_ACT_NONE, NX_BCLK_ACT_SET, NX_BCLK_ACT_SAY_DOCKED };
typedef struct nx_bclk_action {
    int act;                         /* NX_BCLK_ACT_* */
    uint32_t conf;                   /* SET: the configuration to set */
    unsigned k;                      /* the battle it belongs to */
    const char *why;                 /* a SET to stock: "left", "the game's teardown", "off", an exit path's;
                                      * NX_BCLK_WHY_AGAIN; else "" */
} nx_bclk_action;
void nx_bclk_apm_init(nx_bclk_apm *s, uint32_t stock);
/* One pump step: want, k and docked as the game thread published them; exiting once the game's teardown has begun. */
nx_bclk_action nx_bclk_apm_step(nx_bclk_apm *s, int want, unsigned k, int docked, int exiting, uint64_t now_us);
/* Before each step: the game thread's frame counts for battle k (kept when it is the battle whose clocks are in place,
 * for its line). */
void nx_bclk_apm_counts(nx_bclk_apm *s, unsigned k, unsigned frames, unsigned judged);
/* The CPU boost (nx_boost below) just ended: what its end leaves in place is not known, so the next step sets the wanted
 * configuration again even when it is the one in place (why NX_BCLK_WHY_AGAIN; no change for the battle's line). Not
 * once a call has failed, nor at the teardown. */
#define NX_BCLK_WHY_AGAIN "set again after the CPU boost"
void nx_bclk_apm_again(nx_bclk_apm *s);
/* An exit path: stock back if anything else is set. */
nx_bclk_action nx_bclk_apm_exit(nx_bclk_apm *s, const char *why);
/* The action's outcome (ok: apm accepted it), at now_us. */
void nx_bclk_apm_done(nx_bclk_apm *s, const nx_bclk_action *a, int ok, uint64_t now_us);
/* A finished battle's line, once (then cleared): "nx: battle clock: battle <k>: 384 MHz, boosted <n> time(s), <s> s at
 * 460.8 MHz, <j> frame(s) judged". Returns the length, 0 when none is due (or it does not fit). warn (wn bytes) gets a
 * second line when the battle ran NX_BCLK_BLIND_FRAMES frames or more and judged none (the policy could not see late
 * frames), else "". */
int nx_bclk_apm_take_line(nx_bclk_apm *s, char *buf, size_t n, char *warn, size_t wn);

/* ---- Switch 1's CPU boost while a frame is stalled (FF7_LOAD_BOOST, S1c Task 21; independent of FF7_PERF) ----
 * The applet's FastLoad mode (CPU 1785 MHz, GPU 76.8 MHz) while the game thread is busy inside one frame: any stalled
 * frame, not a list of screens. What counts is the game thread's own work in a game frame, its time outside bgfx::frame
 * (where it waits for the render thread, so for the GPU) and outside the frame limiter's wait. A frame's whole length
 * would not do: at 76.8 MHz every battle frame is long because of the boost, which would then hold itself on.
 * The game thread publishes one word each time it starts or stops its own work (nx_boost_tick, _work, _undrawn); the main
 * thread's pump runs the machine (nx_boost), makes the applet's calls, and publishes one word back (nx_boost_word), from
 * which the game thread takes how much of each frame was boosted. Every threshold is here. */
#define NX_BOOST_ON_MS      40u      /* own work so far in the frame in progress, and still at it: a stall */
#define NX_BOOST_GOOD_MS    25u      /* a drawn frame with less own work than this is a good one */
#define NX_BOOST_OFF_FRAMES 1u       /* good frames in a row that end a stall */
#define NX_BOOST_MAX_MS     3000u    /* a stall's length at most; then none until a good frame was drawn */
#define NX_BOOST_BLIND_FRAMES 300    /* drawn frames in a row whose limiter wait never ended: said */
#define NX_BOOST_LOG_CAPS   3u       /* the run's boosts stopped by NX_BOOST_MAX_MS that get a line; all are counted */
#define NX_BOOST_AFTER      5        /* the drawn frames after a stall whose longest is kept */
#define NX_BOOST_LOG_STALLS 6u       /* FF7_PERF: the run's stalls whose calls are logged with the clocks (IPC) */
/* FF7_LOAD_BOOST: 0 off, 1 every stall, alt the 2nd, 4th, ... stall (the others run at stock, counted alike) */
enum { NX_BOOST_OFF = 0, NX_BOOST_ALL = 1, NX_BOOST_ALT = 2 };
#define NX_BOOST_DEFAULT NX_BOOST_OFF
/* The setting's text (surrounding blanks ignored, "alt" in any case): NX_BOOST_*, or -1 when not understood. */
int nx_boost_parse(const char *text);
/* The game thread's side; each call returns the word for the pump (0 before the first drawn frame). One word holds it
 * all, so the pump needs no lock and cannot read half of a change. */
#define NX_BOOST_TICKS 128
typedef struct nx_boost_frames {
    unsigned seq;                    /* the drawn frame (1..NX_BOOST_TICKS-1, round and round; 0: none yet) */
    int working;                     /* at its own work now */
    uint64_t since_us;               /* working: since then, */
    uint64_t own_us;                 /* ... on top of this much of the game frame's */
    int waiting;                     /* the limiter's wait began and has not ended */
    int held;
    unsigned good, blind;            /* drawn frames in a row: good; with a wait that never ended */
    uint64_t tick_us[NX_BOOST_TICKS];   /* by seq: the tick each drawn frame began at, and the scene then. The pump reads */
    uint64_t scene[NX_BOOST_TICKS];  /* ... those the word has reached: written before it, and once in 127 frames */
} nx_boost_frames;
/* What is on at a tick, in one word: the game's mode, the battle formation (-1: not known) and the battle's number. */
uint64_t nx_boost_scene(int mode, int battle, unsigned k);
/* A drawn frame's tick: it ends, and bgfx::frame comes next (no own work until it returns). held: a movie plays or the
 * quick menu holds the game, so the frame that begins now is no load. scene: nx_boost_scene's word (0: not asked for). */
uint64_t nx_boost_tick(nx_boost_frames *f, uint64_t now_us, int held, uint64_t scene);
/* Own work starts (on: bgfx::frame returned, the limiter's wait ended) or stops (the limiter's wait begins). */
uint64_t nx_boost_work(nx_boost_frames *f, uint64_t now_us, int on);
/* A game frame the catch-up left undrawn ends: the next one's own work counts from 0. (Up to 3 of them run between two
 * drawn frames, without a wait: together they are no load, and must not hold a boost on.) */
uint64_t nx_boost_undrawn(nx_boost_frames *f, uint64_t now_us);
/* NX_BOOST_BLIND_FRAMES or more drawn frames in a row had a limiter wait that never ended (the "Original" rate): their
 * own work is not known, and none of them can start a boost. */
int nx_boost_blind(uint64_t word);
/* The pump's machine. */
typedef struct nx_boost {
    int setting;                     /* NX_BOOST_* */
    int off;                         /* a call failed: no boost for the rest of the run */
    int ended;                       /* a teardown or an exit has begun: likewise */
    int on;                          /* FastLoad is in place (after a failed off too: taken to be) */
    int off_tries;                   /* failed offs */
    int stall;                       /* inside a stall, boosted or not */
    int capped;                      /* the last stall ended at NX_BOOST_MAX_MS */
    unsigned frame;                  /* the drawn frame the stall began in; capped: the one the cap came in */
    uint64_t own_us;                 /* that frame's own work when the stall was seen */
    uint64_t stall_t0, on_t0;        /* when the stall was seen; when the boost in place was set */
    int boosted_this;                /* the boost came on in the last stall */
    unsigned stalls, boosted;        /* this run's */
    unsigned caps;                   /* of the boosted ones, those stopped at NX_BOOST_MAX_MS (the step that does counts) */
    uint64_t boosted_us;             /* the boosts over, in all */
} nx_boost;
enum { NX_BOOST_ACT_NONE, NX_BOOST_ACT_ON, NX_BOOST_ACT_OFF };
void nx_boost_init(nx_boost *s, int setting);
/* One pump step: word, the game thread's (0: no frame drawn yet); held: the pump's own reason (out of focus); exiting
 * once a teardown has begun. Returns the call to make (NX_BOOST_ACT_*). */
int nx_boost_step(nx_boost *s, uint64_t word, int held, int exiting, uint64_t now_us);
/* An exit path: ACT_OFF when the boost is in place; none is made after it. */
int nx_boost_exit(nx_boost *s);
/* The call's outcome (ok: the applet accepted it), at now_us. Returns whether a boost ended with it, a retried off
 * included: the battle clock's configuration must then be set again (nx_bclk_apm_again). */
int nx_boost_done(nx_boost *s, int act, int ok, uint64_t now_us);
/* The boost is in place by the machine's choice: the battle clock's changes wait (0 once a call has failed). */
int nx_boost_holds(const nx_boost *s);
/* The word for the game thread, and the run's boosted time at now_us from it. */
uint64_t nx_boost_word(const nx_boost *s);
uint64_t nx_boost_total(uint64_t word, uint64_t now_us);
/* Each stall's length, boosted or not, to compare the two (FF7_LOAD_BOOST=alt): from the tick the stalled frame began at
 * to the tick at which the first good drawn frame ended. Both are the game thread's own ticks, so neither the pump's
 * timing nor the cap moves them. The good frame is in it (at 76.8 MHz the first price of the boost). */
typedef struct nx_boost_stall {
    unsigned n;                      /* the run's stall */
    int boosted, capped;
    int cut;                         /* no length: a movie, the quick menu, the focus, an exit or a failed call ended it */
    uint64_t len_us;
    int64_t gap_us;                  /* from the last stall's end to its beginning; -1: not known. 0: one load in two */
    int mode, battle;                /* the scene at its end */
    unsigned k;
    int after_n;                     /* the drawn frames after it, up to NX_BOOST_AFTER, */
    uint64_t after_us;               /* ... and the longest of them */
} nx_boost_stall;
typedef struct nx_boost_meter {
    int open, pending;               /* cur is being measured; done waits for the frames after it */
    unsigned frame, end;             /* cur's stalled frame; the drawn frame done's end began */
    uint64_t start_us, end_us;       /* cur's beginning; the last end (0: not known) */
    nx_boost_stall cur, done;
} nx_boost_meter;
/* The pump, after each nx_boost_step and its nx_boost_done, with the same word and held: the stalls to log now (0 to 2),
 * oldest first. */
int nx_boost_meter_step(nx_boost_meter *m, const nx_boost *s, const nx_boost_frames *f, uint64_t word, int held,
                        nx_boost_stall out[2]);
/* "nx: load boost: stall <n>: length <ms> ms, boosted|not boosted[, at the cap], mode <m> battle <b> #<k>, gap <ms> ms|-,
 * after <n> max <ms> ms"; "cut short" in the length's place. Returns the length, 0 when it does not fit. */
int nx_boost_stall_line(const nx_boost_stall *s, char *buf, size_t n);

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
#define NX_PERF_HITCH_AFTER 5        /* the drawn frames after it whose longest interval is kept */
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
    uint64_t interp_us;
    uint32_t boost_us;               /* how much of the interval ran with the CPU boost on (FF7_LOAD_BOOST) */
    int after_n;                     /* of the NX_PERF_HITCH_AFTER drawn frames after it, seen */
    uint32_t after_us;               /* the longest of their intervals */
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
/* The path part shown: after "/game/" when the path has it, else from "modcache/" or "mods/" on (the folders beside
 * the game folder), else the path (the caller strips the game folder itself first). */
const char *nx_perf_hitch_path(const char *path);
/* A file call of the interval: counted under its kind, and kept when among the NX_PERF_HITCH_OPS slowest (no heap). */
void nx_perf_hitch_file(nx_perf_hitch *h, int kind, uint64_t us, int fail, const char *path);
/* A drawn frame's interval after it (the first NX_PERF_HITCH_AFTER count). */
void nx_perf_hitch_after(nx_perf_hitch *h, uint64_t interval_us);
/* A render frame before its own (at: -2, then -1), given before its own. */
void nx_perf_hitch_rt_prev(nx_perf_hitch *h, const nx_perf_rtf *r, int at);
/* The next render frame (its own first). */
void nx_perf_hitch_rt(nx_perf_hitch *h, const nx_perf_rtf *r);
/* Whether it is a hitch: the interval, or its own render frame's commands + submit + flip, over NX_PERF_HITCH_US. */
int nx_perf_hitch_is(const nx_perf_hitch *h);
/* The hitch's lines, newline-separated, no newline at the end (ms; n/ms counts and times; MB):
 *   nx: perf: hitch mode M field F battle B frame I ms | work W limit L bgfx.frame B | timed T unattributed U |
 *             boost on|off ms | after K max ms
 *             (boost: how much of the frame ran with FF7_LOAD_BOOST's CPU boost; after: the longest interval of the K
 *             drawn frames after it, up to NX_PERF_HITCH_AFTER. S1c Task 21)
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
