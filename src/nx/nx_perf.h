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
#define NX_PERF_NOROOM 64  /* bytes kept for "nx: perf: N mode(s) not logged (no room)" */    /* of those, the most expensive are named on the line */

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
    nx_perf_stat submit, flip, cmds; /* render thread, per render frame: renderer submit, flip (swap), resource commands */
    nx_perf_stat wait_submit;        /* bgfx stats: the render thread waiting for the game thread's next frame */
    nx_perf_stat gpu;                /* bgfx stats: GPU frame time, per new timer result */
    nx_perf_stat draws;              /* bgfx stats: draw calls per drawn frame (sum_us/max_us hold counts) */
    nx_perf_io tex;                  /* game thread: FFNx texture loads from files (decode + bgfx create) */
    nx_perf_io tex_rt;               /* render thread: CreateTexture commands */
    nx_perf_io upd_rt;               /* render thread: texture updates (n is updates, one batch per sample) */
    nx_perf_io prog_rt, shader_rt;   /* render thread: CreateProgram and CreateShader commands */
    nx_perf_io open;                 /* game thread: guest path mappings (hle_host_path, mod overlay included) */
    nx_perf_io stat;                 /* game thread: the mod cache's stat() per redirected open (mods.cpp materialize) */
    nx_perf_io extract;              /* game thread: first-use extraction from an .iro (read, write .part, rename) */
    nx_perf_io read;                 /* game thread: file reads (k_ReadFile, FFNx's lgp and file reads, .iro reads) */
    nx_perf_io decode;               /* game thread: PNG decodes (FFNx createTextureLibPng, also in tex) */
    nx_perf_stat interp;             /* outermost interpreter activations: n calls, time */
    uint64_t interp_steps;           /* instructions they executed */
    int nfns;
    uint32_t fn_lost;                /* activations of functions past NX_PERF_FNS */
    nx_perf_fn fn[NX_PERF_FNS];
    uint32_t apm;                    /* the apm configuration in effect (FF7_PERF_APM_ALT), 0 = none tagged */
    int apm_mixed;                   /* the configuration changed inside the window */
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
/* An outermost interpreter activation of the function at va. */
void nx_perf_interp(nx_perf_mode *m, uint32_t va, uint64_t us, uint64_t steps);
/* The apm configuration in effect at a frame of this mode (0: no experiment). */
void nx_perf_tag_apm(nx_perf_mode *m, uint32_t conf);

/* The three lines of the i-th mode seen, newline-separated, no newline at the end:
 *   nx: perf: mode M n N undrawn U | work A/X limit A bgfx.frame A/X | rt submit A/X flip A/X cmds A/X waitSubmit A |
 *             gpu A/X | draws D [| apm 0xC | apm mixed]
 *   nx: perf: mode M res: tex+ N B.BMB Tms (rt Tms) upd N B.BMB Tms prog+ N shader+ N Tms | io open N Tms stat N Tms
 *             extract N B.BMB Tms reads N B.BMB Tms max Tms decode N Tms
 *   nx: perf: mode M interp: F fn C calls S steps Tms max Tms; top 0xVA Tms ...
 * (A/X: average/maximum in ms; "-" where nothing was sampled). Returns the length, 0 if i is out of range or it does
 * not fit. */
int nx_perf_mode_lines(const nx_perf *p, int i, char *buf, size_t n);
/* Every mode's lines (and a dropped-modes line first, if any), newline-separated, no newline at the end. Whole modes
 * only: the modes that do not fit are counted on a last line, "nx: perf: N mode(s) not logged (no room)". */
int nx_perf_window_text(const nx_perf *p, char *buf, size_t n);

/* The once-per-window system line (nx_perf_sys.c fills it on the console):
 *   nx: perf: sys C/G/E MHz apm conf 0xC handheld|docked | cpu% game G render R main M feeder F |
 *             idle% c0 I c1 I c2 I | audio mix A/X ms per 10 ms block, underruns U
 * A negative percentage or clock prints "-". */
typedef struct nx_perf_sys {
    int clk_mhz[3];                  /* cpu, gpu, emc; -1 unknown */
    uint32_t apm_conf;               /* apmGetPerformanceConfiguration(apmGetPerformanceMode()); 0 unknown */
    int docked;                      /* 1 docked (console), 0 handheld, -1 unknown */
    int cpu_pct[4];                  /* game, render, main, feeder; -1 unknown */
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
