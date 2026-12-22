/* FF7_PERF's pure aggregator (src/nx/nx_perf.c): mode slots, the frame split, the interpreter's top functions, the
 * lines' format and their fit, the sys line, the percentage helper; the apm experiment; FF7_GL_NOFINISH's setting, its
 * battle alternation and tags, the swap/finish split and the present buckets; the battle clock policy (FF7_BATTLE_CLOCK:
 * the knob, the late-frame rule, the boost machine, the pump's machine and its battle lines); the CPU boost while a
 * frame is stalled (FF7_LOAD_BOOST: the knob, the game thread's own work, the stall machine, each stall's length, the battle
 * clock beside it). Built by
 * tools/test_nx_pure.sh. */
#include "nx_perf.h"
#include <stdio.h>
#include <stdint.h>
#include <string.h>

#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); return 1; } } while (0)
#define HAS(s, sub) (strstr((s), (sub)) != NULL)

static nx_perf p;

static int test_slots(void)
{
    nx_perf_reset(&p);
    CHECK(nx_perf_slot(&p, 1) == 0);
    CHECK(nx_perf_slot(&p, 0) == 1);
    CHECK(nx_perf_slot(&p, 1) == 0);
    for (int m = 2; m < 8; m++) CHECK(nx_perf_slot(&p, 10 + m) == m);
    CHECK(p.nmodes == NX_PERF_MODES);
    CHECK(nx_perf_slot(&p, 99) == -1);   /* the ninth mode: dropped, counted */
    CHECK(nx_perf_slot(&p, 99) == -1);
    CHECK(p.dropped == 2);
    CHECK(nx_perf_slot(&p, 1) == 0);     /* the known ones still found */
    return 0;
}

static int test_split(void)
{
    nx_perf_reset(&p);
    nx_perf_mode *m = &p.m[nx_perf_slot(&p, 1)];
    /* 16.7 ms frames: 3.1 ms waited in the limiter, 8.4 ms in bgfx::frame -> 5.2 ms of work */
    nx_perf_interval(m, 16700, 3100, 8400, 0);
    /* a 40 ms interval holding 2 undrawn frames, no wait, 10 ms in bgfx::frame -> 30 ms of work */
    nx_perf_interval(m, 40000, 0, 10000, 2);
    /* waits longer than the interval (a stamp across the boundary): work 0, never negative */
    nx_perf_interval(m, 5000, 4000, 3000, 0);
    CHECK(m->frames == 3 && m->undrawn == 2);
    CHECK(m->work.n == 3 && m->work.sum_us == 5200 + 30000 + 0 && m->work.max_us == 30000);
    CHECK(m->limit.n == 3 && m->limit.sum_us == 7100 && m->limit.max_us == 4000);
    nx_perf_stat_add(&m->frame, 8400);
    nx_perf_stat_add(&m->frame, 10000);
    nx_perf_stat_add(&m->gpu, 16400);
    nx_perf_stat_add(&m->gpu, 22800);
    nx_perf_stat_add(&m->draws, 400);
    nx_perf_stat_add(&m->draws, 424);
    char buf[2048];
    CHECK(nx_perf_mode_lines(&p, 0, buf, sizeof buf) > 0);
    /* avg/max in ms: work (5200+30000+0)/3 = 11733 us -> 11.7, max 30.0; limit 7100/3 = 2366 -> 2.4 */
    CHECK(HAS(buf, "nx: perf: mode 1 n 3 undrawn 2 | work 11.7/30.0 limit 2.4 bgfx.frame 9.2/10.0 | "));
    CHECK(HAS(buf, "| rt submit -/- flip -/- swap -/- finish -/- cmds -/- waitSubmit - | gpu 19.6/22.8 | draws 412 | "
                   "present -\n"));
    CHECK(!HAS(buf, "apm") && !HAS(buf, "| finish"));
    return 0;
}

static int test_res_io_lines(void)
{
    nx_perf_reset(&p);
    nx_perf_mode *m = &p.m[nx_perf_slot(&p, 0)];
    nx_perf_io_add(&m->tex, 20000, 4u << 20);
    nx_perf_io_add(&m->tex, 11000, 5u << 20);
    nx_perf_io_add(&m->tex_rt, 12000, 9u << 20);
    nx_perf_io_add(&m->decode, 26000, 0);
    nx_perf_io_add(&m->open, 3000, 0);
    m->open_failed = 1;
    nx_perf_io_add(&m->stat, 4100, 0);
    nx_perf_io_add(&m->extract, 120000, 1887437);   /* 1.8 MB */
    nx_perf_io_add(&m->read, 6000, 1u << 20);
    nx_perf_io_add(&m->read, 8000, 1258291);         /* 1.2 MB */
    nx_perf_io_add(&m->prog_rt, 2000, 0);
    nx_perf_io_add(&m->shader_rt, 1000, 100);
    char buf[2048];
    CHECK(nx_perf_mode_lines(&p, 0, buf, sizeof buf) > 0);
    CHECK(HAS(buf, "\nnx: perf: mode 0 res: tex+ 2 9.0MB 31ms (rt 12ms) upd 0 0.0MB 0ms prog+ 1 shader+ 1 3ms | io open 1 3.0ms "
                   "(failed 1) stat 1 4.1ms extract 1 1.8MB 120ms reads 2 2.2MB 14ms max 8ms decode 1 26ms\n"));
    CHECK(!HAS(buf, "kept"));                        /* no kept mod textures: the line as before */
    /* FFNx nx-0024: mod textures taken from the kept ones, and the free ones kept at the mode's last frame */
    nx_perf_io_add(&m->tex_kept, 0, 3u << 20);
    nx_perf_io_add(&m->tex_kept, 0, 1u << 19);
    m->tex_aside = 25u << 20;
    CHECK(nx_perf_mode_lines(&p, 0, buf, sizeof buf) > 0);
    CHECK(HAS(buf, "reads 2 2.2MB 14ms max 8ms decode 1 26ms | kept 2 3.5MB, aside 25.0MB\n"));
    m->tex_kept = (nx_perf_io){ 0 };                 /* only kept ones aside: said too (the memory they hold) */
    CHECK(nx_perf_mode_lines(&p, 0, buf, sizeof buf) > 0);
    CHECK(HAS(buf, "decode 1 26ms | kept 0 0.0MB, aside 25.0MB\n"));
    return 0;
}

/* S1c Task 19: an external world mesh's draws, on the frame line: averages per drawn frame */
static int test_wmesh_line(void)
{
    nx_perf_reset(&p);
    nx_perf_mode *m = &p.m[nx_perf_slot(&p, 2)];
    char buf[2048];
    CHECK(nx_perf_mode_lines(&p, 0, buf, sizeof buf) > 0);
    CHECK(!HAS(buf, "wmesh"));                       /* no external world mesh: the line as before */
    nx_perf_wmesh(m, 3300, 280, 19683);
    nx_perf_wmesh(m, 1101, 291, 19683);
    CHECK(nx_perf_mode_lines(&p, 0, buf, sizeof buf) > 0);
    CHECK(HAS(buf, "| present - | wmesh kept 2200 shadow 285 of 19683\n"));
    nx_perf_tag_apm(m, 0x92220008);
    CHECK(nx_perf_mode_lines(&p, 0, buf, sizeof buf) > 0);
    CHECK(HAS(buf, "| present - | wmesh kept 2200 shadow 285 of 19683 | apm 0x92220008\n"));
    nx_perf_reset(&p);
    m = &p.m[nx_perf_slot(&p, 2)];
    nx_perf_wmesh(m, 0, 0, 0);                       /* the option on, no mesh loaded: said */
    CHECK(nx_perf_mode_lines(&p, 0, buf, sizeof buf) > 0);
    CHECK(HAS(buf, "| wmesh kept 0 shadow 0 of 0\n"));
    return 0;
}

/* S1c Task 22: the world map's terrain on the frame line: the game function's time and the blocks it went through */
static int test_terrain_line(void)
{
    nx_perf_reset(&p);
    nx_perf_mode *m = &p.m[nx_perf_slot(&p, 2)];
    char buf[2048];
    CHECK(nx_perf_mode_lines(&p, 0, buf, sizeof buf) > 0);
    CHECK(!HAS(buf, "terrain"));                     /* a mode without it: the line as before */
    nx_perf_terrain(m, 14200, 16);
    nx_perf_terrain(m, 21900, 25);
    CHECK(nx_perf_mode_lines(&p, 0, buf, sizeof buf) > 0);
    CHECK(HAS(buf, "| present - | terrain 18.1/21.9 blocks 20.5\n"));
    nx_perf_wmesh(m, 2200, 0, 19683);
    nx_perf_tag_apm(m, 0x92220008);
    CHECK(nx_perf_mode_lines(&p, 0, buf, sizeof buf) > 0);
    CHECK(HAS(buf, "| wmesh kept 2200 shadow 0 of 19683 | terrain 18.1/21.9 blocks 20.5 | apm 0x92220008\n"));
    return 0;
}

/* S1c Task 24: a mode's lit draws on the frame line: through the lean and FFNx's full program, averages per drawn frame,
 * the set in use (both when FF7_LIGHT_LEAN=alt changed it in the window) and half the side of the light's box */
static int test_lit_line(void)
{
    nx_perf_reset(&p);
    nx_perf_mode *m = &p.m[nx_perf_slot(&p, 2)];
    char buf[2048];
    CHECK(nx_perf_mode_lines(&p, 0, buf, sizeof buf) > 0);
    CHECK(!HAS(buf, "lit "));                        /* Advanced lighting off: the line as before */
    nx_perf_lit(m, 1, 240, 0, 12000);
    nx_perf_lit(m, 1, 261, 3, 16000);
    CHECK(nx_perf_mode_lines(&p, 0, buf, sizeof buf) > 0);
    CHECK(HAS(buf, "| present - | lit lean: lean 250.5 full 1.5 box 16000\n"));
    nx_perf_wmesh(m, 2200, 0, 19683);
    nx_perf_terrain(m, 14200, 16);
    nx_perf_tag_apm(m, 0x92220008);
    CHECK(nx_perf_mode_lines(&p, 0, buf, sizeof buf) > 0);
    CHECK(HAS(buf, "| wmesh kept 2200 shadow 0 of 19683 | terrain 14.2/14.2 blocks 16.0 | lit lean: lean 250.5 full 1.5 box 16000 | apm 0x92220008\n"));
    nx_perf_lit(m, 0, 0, 243, 20000);
    CHECK(nx_perf_mode_lines(&p, 0, buf, sizeof buf) > 0);
    CHECK(HAS(buf, "| lit both: lean 167.0 full 82.0 box 20000 |"));
    nx_perf_reset(&p);
    m = &p.m[nx_perf_slot(&p, 1)];
    nx_perf_lit(m, 0, 0, 90, 20000);
    CHECK(nx_perf_mode_lines(&p, 0, buf, sizeof buf) > 0);
    CHECK(HAS(buf, "| lit ffnx: lean 0.0 full 90.0 box 20000\n"));
    return 0;
}

static int test_interp(void)
{
    nx_perf_reset(&p);
    nx_perf_mode *m = &p.m[nx_perf_slot(&p, 3)];
    char buf[2048];
    CHECK(nx_perf_mode_lines(&p, 0, buf, sizeof buf) > 0);
    CHECK(HAS(buf, "\nnx: perf: mode 3 interp: 0 fn 0 calls 0 steps 0.0ms max 0.0ms"));
    CHECK(!HAS(buf, "top"));
    for (int i = 0; i < 200; i++) nx_perf_interp(m, 0x006CC446, 36, 5000);   /* 7.2 ms */
    for (int i = 0; i < 10; i++) nx_perf_interp(m, 0x006C2025, 110, 100);    /* 1.1 ms */
    nx_perf_interp(m, 0x0063C17F, 900, 1000);                                /* 0.9 ms, the max */
    CHECK(m->nfns == 3 && m->interp.n == 211 && m->interp_steps == 1000000 + 1000 + 1000);
    CHECK(nx_perf_mode_lines(&p, 0, buf, sizeof buf) > 0);
    CHECK(HAS(buf, "interp: 3 fn 211 calls 1.0M steps 9.2ms max 0.9ms; top 0x006CC446 7.2ms 0x006C2025 1.1ms 0x0063C17F 0.9ms"));
    /* past NX_PERF_FNS functions: counted, not named */
    for (uint32_t va = 0x1000; va < 0x1000 + NX_PERF_FNS; va++) nx_perf_interp(m, va, 1, 1);
    CHECK(m->nfns == NX_PERF_FNS && m->fn_lost == 3);
    CHECK(nx_perf_mode_lines(&p, 0, buf, sizeof buf) > 0);
    CHECK(HAS(buf, "(3 calls of further functions not named)"));
    return 0;
}

static int test_apm_tag(void)
{
    nx_perf_reset(&p);
    nx_perf_mode *m = &p.m[nx_perf_slot(&p, 1)];
    nx_perf_interval(m, 16700, 0, 0, 0);
    nx_perf_tag_apm(m, 0x92220008);
    nx_perf_tag_apm(m, 0x92220008);
    char buf[2048];
    CHECK(nx_perf_mode_lines(&p, 0, buf, sizeof buf) > 0);
    CHECK(HAS(buf, "| draws - | present - | apm 0x92220008\n"));
    nx_perf_tag_apm(m, 0x00020003);
    CHECK(nx_perf_mode_lines(&p, 0, buf, sizeof buf) > 0);
    CHECK(HAS(buf, "| apm mixed\n"));
    return 0;
}

static int test_window_fit(void)
{
    nx_perf_reset(&p);
    for (int i = 0; i < 3; i++) nx_perf_interval(&p.m[nx_perf_slot(&p, i)], 16700, 0, 0, 0);
    nx_perf_slot(&p, 50);
    for (int i = 0; i < 6; i++) nx_perf_slot(&p, 60 + i);   /* fills the slots, the last ones dropped */
    char big[8192];
    const int all = nx_perf_window_text(&p, big, sizeof big);
    CHECK(all > 0 && (size_t)all == strlen(big));
    CHECK(HAS(big, "nx: perf: 2 sample(s) in more than 8 modes not counted\nnx: perf: mode 0 n 1"));
    CHECK(big[all - 1] != '\n');
    CHECK(!HAS(big, "not logged"));
    /* a buffer that holds the first two modes' lines only: whole modes, no partial line, the rest counted */
    char one[4096];
    const int l1 = nx_perf_mode_lines(&p, 0, one, sizeof one);
    const int l2 = nx_perf_mode_lines(&p, 1, one, sizeof one);
    const size_t head = strlen("nx: perf: 2 sample(s) in more than 8 modes not counted");
    const char *note = "nx: perf: 6 mode(s) not logged (no room)";
    char cut[4096];
    /* + 20: less than the third mode's lines */
    const size_t room = head + 1 + (size_t)l1 + 1 + (size_t)l2 + NX_PERF_NOROOM + 20;
    const int r = nx_perf_window_text(&p, cut, room);
    CHECK((size_t)r == head + 1 + (size_t)l1 + 1 + (size_t)l2 + 1 + strlen(note));
    CHECK((size_t)r == strlen(cut));
    CHECK(HAS(cut, "nx: perf: mode 1 interp:") && !HAS(cut, "mode 2 "));
    CHECK(!strcmp(cut + r - strlen(note), note) && cut[r - strlen(note) - 1] == '\n');
    /* only the head fits, then the count */
    const int r2 = nx_perf_window_text(&p, cut, head + 1 + NX_PERF_NOROOM);
    CHECK(r2 > 0 && HAS(cut, "nx: perf: 8 mode(s) not logged (no room)") && !HAS(cut, "mode 0 "));
    CHECK(nx_perf_window_text(&p, cut, 10) == 0 && cut[0] == 0);   /* not even the first line */
    return 0;
}

static int test_sys_line(void)
{
    nx_perf_sys s;
    memset(&s, 0, sizeof s);
    s.clk_mhz[0] = 1020; s.clk_mhz[1] = 307; s.clk_mhz[2] = 1331;
    s.apm_conf = 0x00020003;
    s.docked = 0;
    s.cpu_pct[0] = 61; s.cpu_pct[1] = 74; s.cpu_pct[2] = 2; s.cpu_pct[3] = 9;
    s.idle_pct[0] = 18; s.idle_pct[1] = 35; s.idle_pct[2] = 88;
    nx_perf_stat_add(&s.audio, 800);
    nx_perf_stat_add(&s.audio, 2400);
    nx_perf_stat_add(&s.audio, 800);   /* avg 1333 us */
    char buf[512];
    CHECK(nx_perf_sys_line(&s, buf, sizeof buf) > 0);
    s.render_core = 1;
    s.render_core_pct[0] = 3; s.render_core_pct[1] = 70; s.render_core_pct[2] = 1;
    CHECK(nx_perf_sys_line(&s, buf, sizeof buf) > 0);
    CHECK(!strcmp(buf, "nx: perf: sys 1020/307/1331 MHz apm conf 0x00020003 handheld | cpu% game 61 render 74 "
                       "(core 1, by core 3/70/1) main 2 feeder 9 | idle% c0 18 c1 35 c2 88 | audio mix 1.3/2.4 ms per 10 ms "
                       "block, underruns 0"));
    s.clk_mhz[1] = -1; s.apm_conf = 0; s.docked = -1; s.cpu_pct[1] = -1; s.idle_pct[0] = -1; s.underruns = 3;
    s.render_core = -1; s.render_core_pct[0] = s.render_core_pct[1] = s.render_core_pct[2] = -1;
    memset(&s.audio, 0, sizeof s.audio);
    CHECK(nx_perf_sys_line(&s, buf, sizeof buf) > 0);
    CHECK(!strcmp(buf, "nx: perf: sys 1020/-/1331 MHz apm conf - - | cpu% game 61 render - (core -, by core -/-/-) main 2 "
                       "feeder 9 | idle% c0 - c1 35 c2 88 | audio mix -/- ms per 10 ms block, underruns 3"));
    s.docked = 1;
    CHECK(nx_perf_sys_line(&s, buf, sizeof buf) > 0 && HAS(buf, " - docked |"));
    CHECK(nx_perf_sys_line(&s, buf, 20) == 0);   /* too small: nothing */
    return 0;
}

static int test_pct_count(void)
{
    CHECK(nx_perf_pct(0, 50, 0, 100) == -1);       /* no earlier sample */
    CHECK(nx_perf_pct(10, 60, 100, 100) == -1);    /* no time passed */
    CHECK(nx_perf_pct(10, 60, 100, 200) == 50);
    CHECK(nx_perf_pct(10, 10 + 2, 100, 103) == 67); /* rounded */
    CHECK(nx_perf_pct(10, 500, 100, 200) == 100);  /* clamped */
    CHECK(nx_perf_pct(60, 10, 100, 200) == 0);     /* a counter that went back: 0 */
    char t[16];
    nx_perf_count_text(950, t, sizeof t); CHECK(!strcmp(t, "950"));
    nx_perf_count_text(9999, t, sizeof t); CHECK(!strcmp(t, "9999"));
    nx_perf_count_text(12345, t, sizeof t); CHECK(!strcmp(t, "12.3K"));
    nx_perf_count_text(1100000, t, sizeof t); CHECK(!strcmp(t, "1.1M"));
    return 0;
}

static int test_apm_table(void)
{
    const nx_perf_apm_conf *c = nx_perf_apm_find(0x92220008);
    CHECK(c && c->alt_ok && !strcmp(c->clocks, "1020/460.8/1331.2"));
    c = nx_perf_apm_find(0x00020004);
    CHECK(c && c->alt_ok && !strcmp(c->clocks, "1020/384/1331.2"));
    CHECK(nx_perf_apm_find(0x00020003) && nx_perf_apm_find(0x00020003)->alt_ok);   /* stock: allowed (a no-op run) */
    /* docked-only, SDEV-only, the docked default and the CPU boost: known, not allowed */
    static const uint32_t refused[] = { 0x00010000, 0x00010001, 0x00010002, 0x00020000, 0x00020002, 0x92220009,
                                        0x9222000A, 0x9222000B, 0x9222000C };
    for (size_t i = 0; i < sizeof refused / sizeof refused[0]; i++) {
        c = nx_perf_apm_find(refused[i]);
        CHECK(c && !c->alt_ok);
    }
    CHECK(!nx_perf_apm_find(0x00020007) && !nx_perf_apm_find(0) && !nx_perf_apm_find(0x9222000D));
    char t[256];
    CHECK(nx_perf_apm_allow_text(t, sizeof t) > 0);
    CHECK(!strcmp(t, "0x00020001 0x00020003 0x00020004 0x00020005 0x00020006 0x92220007 0x92220008"));
    CHECK(nx_perf_apm_allow_text(t, 12) == 0 && t[0] == 0);
    return 0;
}

static int test_apm_parse(void)
{
    uint32_t v = 0;
    CHECK(nx_perf_apm_parse("0x92220008", &v) && v == 0x92220008);
    CHECK(nx_perf_apm_parse("92220008", &v) && v == 0x92220008);
    CHECK(nx_perf_apm_parse("0X00020004", &v) && v == 0x00020004);
    CHECK(nx_perf_apm_parse(" 20004\r\n", &v) && v == 0x00020004);
    CHECK(nx_perf_apm_parse("0x9222000a", &v) && v == 0x9222000A);
    v = 7;
    CHECK(!nx_perf_apm_parse("", &v) && !nx_perf_apm_parse("0x", &v) && !nx_perf_apm_parse("0", &v));
    CHECK(!nx_perf_apm_parse("0x922200081", &v));   /* nine digits */
    CHECK(!nx_perf_apm_parse("0x9222 0008", &v) && !nx_perf_apm_parse("384MHz", &v) && !nx_perf_apm_parse("-1", &v));
    CHECK(!nx_perf_apm_parse(NULL, &v));
    CHECK(v == 7);   /* untouched on a refusal */
    return 0;
}

static int test_apm_battles(void)
{
    const uint32_t alt = 0x92220008, stock = 0x00020003;
    /* every second battle at alt, counted from 1; docked: nothing */
    CHECK(nx_perf_apm_battle_config(1, 1, alt, stock) == stock);
    CHECK(nx_perf_apm_battle_config(2, 1, alt, stock) == alt);
    CHECK(nx_perf_apm_battle_config(3, 1, alt, stock) == stock);
    CHECK(nx_perf_apm_battle_config(4, 1, alt, stock) == alt);
    CHECK(nx_perf_apm_battle_config(0, 1, alt, stock) == stock);
    CHECK(nx_perf_apm_battle_config(2, 0, alt, stock) == 0);
    CHECK(nx_perf_apm_battle_config(3, 0, alt, stock) == 0);
    /* the entries, from the mode per drawn frame */
    nx_perf_battle b = { 0, 0, 0 };
    unsigned k = 99;
    CHECK(nx_perf_battle_step(&b, 0, &k) == 0 && k == 0);
    CHECK(nx_perf_battle_step(&b, 1, &k) == 1 && k == 1);   /* battle 1 */
    CHECK(nx_perf_battle_step(&b, 1, &k) == 0 && k == 1);
    for (int i = 0; i < NX_PERF_BATTLE_OUT - 1; i++) CHECK(nx_perf_battle_step(&b, 5, &k) == 0);   /* a flicker */
    CHECK(nx_perf_battle_step(&b, 1, &k) == 0 && k == 1);   /* the same battle carries on */
    for (int i = 0; i < NX_PERF_BATTLE_OUT - 1; i++) CHECK(nx_perf_battle_step(&b, 0, &k) == 0);
    CHECK(nx_perf_battle_step(&b, 0, &k) == -1 && k == 1);  /* left: after NX_PERF_BATTLE_OUT frames outside */
    CHECK(nx_perf_battle_step(&b, 0, &k) == 0 && k == 1);
    CHECK(nx_perf_battle_step(&b, 1, &k) == 1 && k == 2);   /* battle 2 */
    for (int i = 0; i < NX_PERF_BATTLE_OUT; i++) nx_perf_battle_step(&b, 2, &k);
    CHECK(!b.in && k == 2);
    CHECK(nx_perf_battle_step(&b, 1, &k) == 1 && k == 3);
    return 0;
}

#define ALT 0x92220008u
#define STOCK 0x00020003u
/* one pump step; *ok decides the SET's outcome */
static nx_perf_apm_action step(nx_perf_apm *s, int in, unsigned k, int handheld, int exiting, int ok)
{
    const nx_perf_apm_action a = nx_perf_apm_step(s, in, k, handheld, exiting);
    nx_perf_apm_done(s, &a, ok);
    return a;
}

static int test_apm_machine(void)
{
    nx_perf_apm s;
    nx_perf_apm_action a;
    /* not armed: nothing, ever */
    nx_perf_apm_init(&s, 0, STOCK);
    CHECK(step(&s, 1, 2, 1, 0, 1).act == NX_PERF_APM_NONE && nx_perf_apm_effect(&s, 1) == 0);
    CHECK(nx_perf_apm_exit(&s, 2, "exit").act == NX_PERF_APM_NONE);

    /* handheld: battle 1 stock, 2 alt, leave restores, 3 stock, 4 alt */
    nx_perf_apm_init(&s, ALT, STOCK);
    CHECK(step(&s, 0, 0, 1, 0, 1).act == NX_PERF_APM_NONE);
    CHECK(nx_perf_apm_effect(&s, 1) == STOCK && nx_perf_apm_effect(&s, 0) == 0);
    a = step(&s, 1, 1, 1, 0, 1);
    CHECK(a.act == NX_PERF_APM_SET && a.conf == STOCK && a.k == 1 && !a.why[0]);
    CHECK(step(&s, 1, 1, 1, 0, 1).act == NX_PERF_APM_NONE);          /* once per battle */
    CHECK(step(&s, 0, 1, 1, 0, 1).act == NX_PERF_APM_NONE);          /* stock in place: nothing to restore */
    a = step(&s, 1, 2, 1, 0, 1);
    CHECK(a.act == NX_PERF_APM_SET && a.conf == ALT && s.set == ALT && nx_perf_apm_effect(&s, 1) == ALT);
    CHECK(step(&s, 1, 2, 1, 0, 1).act == NX_PERF_APM_NONE);
    a = step(&s, 0, 2, 1, 0, 1);
    CHECK(a.act == NX_PERF_APM_SET && a.conf == STOCK && !strcmp(a.why, "left") && s.set == STOCK);
    CHECK(step(&s, 0, 2, 1, 0, 1).act == NX_PERF_APM_NONE);
    CHECK(step(&s, 1, 3, 1, 0, 1).conf == STOCK);
    step(&s, 0, 3, 1, 0, 1);
    CHECK(step(&s, 1, 4, 1, 0, 1).conf == ALT);
    /* an exit path inside battle 4: stock back */
    a = nx_perf_apm_exit(&s, 4, "exit");
    CHECK(a.act == NX_PERF_APM_SET && a.conf == STOCK && !strcmp(a.why, "exit"));
    nx_perf_apm_done(&s, &a, 1);
    CHECK(s.set == STOCK && nx_perf_apm_exit(&s, 4, "exit").act == NX_PERF_APM_NONE);

    /* docked: said once, nothing set; the tag is 0 */
    nx_perf_apm_init(&s, ALT, STOCK);
    CHECK(step(&s, 1, 1, 0, 0, 1).act == NX_PERF_APM_SAY_DOCKED);
    step(&s, 0, 1, 0, 0, 1);
    CHECK(step(&s, 1, 2, 0, 0, 1).act == NX_PERF_APM_NONE && s.set == STOCK && nx_perf_apm_effect(&s, 0) == 0);
    /* undocked for battle 4: alt; docked during it: alt stays (Normal mode's) until the battle ends */
    step(&s, 0, 2, 1, 0, 1);
    step(&s, 1, 3, 1, 0, 1);
    step(&s, 0, 3, 1, 0, 1);
    CHECK(step(&s, 1, 4, 1, 0, 1).conf == ALT);
    CHECK(step(&s, 1, 4, 0, 0, 1).act == NX_PERF_APM_NONE && nx_perf_apm_effect(&s, 0) == 0);
    a = step(&s, 0, 4, 0, 0, 1);
    CHECK(a.act == NX_PERF_APM_SET && a.conf == STOCK && s.set == STOCK);

    /* a missed leave: battle 3 begins while battle 2's alt is in place: battle 3's own (stock) replaces it */
    nx_perf_apm_init(&s, ALT, STOCK);
    step(&s, 1, 1, 1, 0, 1);
    step(&s, 0, 1, 1, 0, 1);
    step(&s, 1, 2, 1, 0, 1);
    a = step(&s, 1, 3, 1, 0, 1);
    CHECK(a.act == NX_PERF_APM_SET && a.conf == STOCK && a.k == 3 && s.set == STOCK);
    /* ... and docked at battle 4's entry with alt still in place (a missed leave of an alt battle): stock back */
    nx_perf_apm_init(&s, ALT, STOCK);
    step(&s, 1, 2, 1, 0, 1);
    a = step(&s, 1, 4, 0, 0, 1);
    CHECK(a.act == NX_PERF_APM_SET && a.conf == STOCK && !strcmp(a.why, "docked"));

    /* a failed alt set: the experiment is off, stock still in place, nothing more is switched */
    nx_perf_apm_init(&s, ALT, STOCK);
    step(&s, 1, 1, 1, 0, 1);
    step(&s, 0, 1, 1, 0, 1);
    CHECK(step(&s, 1, 2, 1, 0, 0).conf == ALT && s.off && s.set == STOCK);
    step(&s, 0, 2, 1, 0, 1);
    CHECK(step(&s, 1, 4, 1, 0, 1).act == NX_PERF_APM_NONE);
    CHECK(nx_perf_apm_exit(&s, 4, "exit").act == NX_PERF_APM_NONE);

    /* a failed restore: no retry on the pump while the game runs, two at the teardown, every exit path tries */
    nx_perf_apm_init(&s, ALT, STOCK);
    step(&s, 1, 2, 1, 0, 1);
    CHECK(step(&s, 0, 2, 1, 0, 0).conf == STOCK && s.off && s.set == ALT && s.restore_tries == 1);
    CHECK(step(&s, 0, 2, 1, 0, 1).act == NX_PERF_APM_NONE);
    CHECK(step(&s, 1, 3, 1, 0, 1).act == NX_PERF_APM_NONE);          /* off: no more battles */
    CHECK(nx_perf_apm_effect(&s, 1) == ALT);                         /* the tag tells the truth */
    CHECK(step(&s, 0, 3, 1, 1, 0).conf == STOCK && s.restore_tries == 2);
    CHECK(step(&s, 0, 3, 1, 1, 0).act == NX_PERF_APM_NONE);
    a = nx_perf_apm_exit(&s, 3, "exit");
    CHECK(a.act == NX_PERF_APM_SET && a.conf == STOCK);
    nx_perf_apm_done(&s, &a, 1);
    CHECK(s.set == STOCK && s.restore_tries == 0);
    return 0;
}

static int test_flip_split_present(void)
{
    /* the bucket edges: <=17.5, <=25, <=34, <=50, >50 ms */
    CHECK(nx_perf_present_bucket(0) == 0 && nx_perf_present_bucket(16667) == 0 && nx_perf_present_bucket(17500) == 0);
    CHECK(nx_perf_present_bucket(17501) == 1 && nx_perf_present_bucket(25000) == 1);
    CHECK(nx_perf_present_bucket(25001) == 2 && nx_perf_present_bucket(33333) == 2 && nx_perf_present_bucket(34000) == 2);
    CHECK(nx_perf_present_bucket(34001) == 3 && nx_perf_present_bucket(50000) == 3);
    CHECK(nx_perf_present_bucket(50001) == 4 && nx_perf_present_bucket(5000000) == 4);
    nx_perf_reset(&p);
    nx_perf_mode *m = &p.m[nx_perf_slot(&p, 1)];
    nx_perf_interval(m, 16700, 0, 0, 0);
    /* flip = swap + finish (+ a little): a 1.0 ms swap and a 14.0 ms wait, then a skipped wait (0) */
    nx_perf_stat_add(&m->flip, 15100);
    nx_perf_stat_add(&m->flip, 1100);
    nx_perf_stat_add(&m->swap, 1000);
    nx_perf_stat_add(&m->swap, 1000);
    nx_perf_stat_add(&m->finish, 14000);
    nx_perf_stat_add(&m->finish, 0);
    m->present[0] = 250; m->present[1] = 40; m->present[2] = 9; m->present[4] = 1;
    char buf[2048];
    CHECK(nx_perf_mode_lines(&p, 0, buf, sizeof buf) > 0);
    CHECK(HAS(buf, " flip 8.1/15.1 swap 1.0/1.0 finish 7.0/14.0 cmds -/- "));
    CHECK(HAS(buf, "| draws - | present 250/40/9/0/1\n"));
    return 0;
}

static int test_bufring(void)
{
    /* FF7_GL_BUFRING: 0 or 1 (blanks around ignored); anything else is not understood (the caller uses the default) */
    CHECK(nx_perf_bufring_parse("0") == 0 && nx_perf_bufring_parse("1") == 1);
    CHECK(nx_perf_bufring_parse(" 1\r\n") == 1 && nx_perf_bufring_parse("\t0 ") == 0);
    CHECK(nx_perf_bufring_parse("") == -1 && nx_perf_bufring_parse("2") == -1 && nx_perf_bufring_parse("on") == -1);
    CHECK(nx_perf_bufring_parse("10") == -1 && nx_perf_bufring_parse("01") == -1 && nx_perf_bufring_parse(NULL) == -1);
    /* Switch 1's defaults (S1c Task 9): the ring on, glFinish skipped on every frame */
    CHECK(NX_PERF_BUFRING_DEFAULT == 1 && NX_PERF_NOFINISH_DEFAULT == NX_PERF_NOFINISH_ALL);
    CHECK(nx_perf_nofinish_skip(NX_PERF_NOFINISH_DEFAULT, 0, 0) && nx_perf_nofinish_skip(NX_PERF_NOFINISH_DEFAULT, 1, 1));
    return 0;
}

static int test_nofinish(void)
{
    /* the setting */
    CHECK(nx_perf_nofinish_parse("0") == NX_PERF_NOFINISH_OFF);
    CHECK(nx_perf_nofinish_parse("1") == NX_PERF_NOFINISH_ALL);
    CHECK(nx_perf_nofinish_parse("alt") == NX_PERF_NOFINISH_ALT);
    CHECK(nx_perf_nofinish_parse(" ALT\r\n") == NX_PERF_NOFINISH_ALT && nx_perf_nofinish_parse("1 ") == NX_PERF_NOFINISH_ALL);
    CHECK(nx_perf_nofinish_parse("") == -1 && nx_perf_nofinish_parse("2") == -1 && nx_perf_nofinish_parse("yes") == -1);
    CHECK(nx_perf_nofinish_parse("alternate") == -1 && nx_perf_nofinish_parse("10") == -1 && nx_perf_nofinish_parse(NULL) == -1);
    /* 0: never skipped; 1: always; alt: battles 2, 4, ... only, never outside a battle */
    CHECK(!nx_perf_nofinish_skip(NX_PERF_NOFINISH_OFF, 1, 2));
    CHECK(nx_perf_nofinish_skip(NX_PERF_NOFINISH_ALL, 0, 0) && nx_perf_nofinish_skip(NX_PERF_NOFINISH_ALL, 1, 1));
    CHECK(!nx_perf_nofinish_skip(NX_PERF_NOFINISH_ALT, 1, 1) && nx_perf_nofinish_skip(NX_PERF_NOFINISH_ALT, 1, 2));
    CHECK(!nx_perf_nofinish_skip(NX_PERF_NOFINISH_ALT, 1, 3) && nx_perf_nofinish_skip(NX_PERF_NOFINISH_ALT, 1, 4));
    CHECK(!nx_perf_nofinish_skip(NX_PERF_NOFINISH_ALT, 0, 2) && !nx_perf_nofinish_skip(NX_PERF_NOFINISH_ALT, 1, 0));
    /* the battle count drives it as nx_perf_sys_mode does: on each step's frame */
    nx_perf_battle b = { 0, 0, 0 };
    unsigned k = 0;
    int skip = 0, seen_skip = 0;
    static const int modes[] = { 0, 1, 1, 0, 1, 1, 0, 1 };   /* battles 1, 2, 3 with fields between */
    for (size_t i = 0; i < sizeof modes / sizeof modes[0]; i++) {
        const int reps = modes[i] ? 5 : NX_PERF_BATTLE_OUT;
        for (int r = 0; r < reps; r++) {
            const int st = nx_perf_battle_step(&b, modes[i], &k);
            if (st) skip = nx_perf_nofinish_skip(NX_PERF_NOFINISH_ALT, st > 0, k);
            if (modes[i] == 1 && k == 2) { CHECK(skip); seen_skip = 1; }
            if (modes[i] == 1 && k != 2) CHECK(!skip);
        }
        if (!modes[i] && k) CHECK(!skip);   /* a field after a battle: kept */
    }
    CHECK(seen_skip && k == 3);
    /* the windows' tag */
    nx_perf_reset(&p);
    nx_perf_mode *m = &p.m[nx_perf_slot(&p, 1)];
    nx_perf_interval(m, 16700, 0, 0, 0);
    nx_perf_tag_finish(m, 0);
    char buf[2048];
    CHECK(nx_perf_mode_lines(&p, 0, buf, sizeof buf) > 0 && !HAS(buf, "| finish"));
    nx_perf_tag_finish(m, NX_PERF_FINISH_SKIP);
    nx_perf_tag_finish(m, NX_PERF_FINISH_SKIP);
    CHECK(nx_perf_mode_lines(&p, 0, buf, sizeof buf) > 0 && HAS(buf, "| present - | finish skip\n"));
    nx_perf_tag_apm(m, 0x00020003);
    CHECK(nx_perf_mode_lines(&p, 0, buf, sizeof buf) > 0 && HAS(buf, "| present - | apm 0x00020003 | finish skip\n"));
    nx_perf_tag_finish(m, NX_PERF_FINISH_KEEP);
    CHECK(nx_perf_mode_lines(&p, 0, buf, sizeof buf) > 0 && HAS(buf, "| finish mixed\n"));
    nx_perf_reset(&p);
    m = &p.m[nx_perf_slot(&p, 1)];
    nx_perf_tag_finish(m, NX_PERF_FINISH_KEEP);
    CHECK(nx_perf_mode_lines(&p, 0, buf, sizeof buf) > 0 && HAS(buf, "| finish keep\n"));
    return 0;
}

static int test_hitch(void)
{
    static nx_perf_hitch h;
    memset(&h, 0x5a, sizeof h);   /* reset clears what was there */
    nx_perf_hitch_reset(&h);
    CHECK(h.mode == -1 && h.field == -1 && h.nops == 0 && h.rt_n == 0 && h.f[NX_PERF_F_FOPEN].n == 0 && h.timed_us == 0);
    CHECK(!nx_perf_hitch_is(&h));
    /* paths: the game folder's part, the folders beside it, or as given */
    CHECK(!strcmp(nx_perf_hitch_path("sdmc:/switch/ff7/game/data/field/md1_1"), "data/field/md1_1"));
    CHECK(!strcmp(nx_perf_hitch_path("sdmc:/switch/ff7/modcache/echo-s/battle/x.dds"), "modcache/echo-s/battle/x.dds"));
    CHECK(!strcmp(nx_perf_hitch_path("sdmc:/switch/ff7/mods/Textures/a.png"), "mods/Textures/a.png"));
    CHECK(!strcmp(nx_perf_hitch_path("data/battle/battle.lgp"), "data/battle/battle.lgp"));
    CHECK(!strcmp(nx_perf_hitch_path("xmods/a"), "xmods/a"));   /* "mods/" only at a folder's start */
    CHECK(!strcmp(nx_perf_hitch_path(NULL), ""));
    /* the frame: 120 ms, 6 file calls (5 kept, slowest first), a mapping not named */
    h.mode = 1; h.field = 116; h.battle = 324;
    h.interval_us = 120000; h.limit_us = 0; h.frame_us = 10000; h.work_us = 110000; h.timed_us = 70000;
    nx_perf_hitch_file(&h, NX_PERF_F_FOPEN, 41000, 1, "direct/battle/rtaa.p");
    nx_perf_hitch_file(&h, NX_PERF_F_STAT, 2000, 1, "mods/Textures/battle/rtaa_00.dds");
    nx_perf_hitch_file(&h, NX_PERF_F_STAT, 22000, 1, "mods/Textures/battle/rtaa_00.png");
    nx_perf_hitch_file(&h, NX_PERF_F_FOPEN, 3000, 0, "data/battle/battle.lgp");
    nx_perf_hitch_file(&h, NX_PERF_F_SCAN, 5000, 1, "data/battle/RTAA");
    nx_perf_hitch_file(&h, NX_PERF_F_ACCESS, 1000, 0, "a");   /* the fastest: not kept */
    nx_perf_hitch_file(&h, NX_PERF_F_MAP, 90000, 1, "not named");
    /* S1c Task 3: three calls the path index answered "missing" (counted, never named), and its listings (from its
     * stats: one, 2 ms, no entry typed with a stat) */
    for (int k = 0; k < 3; k++) nx_perf_hitch_file(&h, NX_PERF_F_ABSENT, 60000, 0, "absent, not named");
    h.f[NX_PERF_F_LIST].n = 1; h.f[NX_PERF_F_LIST].us = 2000; h.list_untyped = 0;
    CHECK(h.nops == NX_PERF_HITCH_OPS);
    CHECK(h.f[NX_PERF_F_STAT].n == 2 && h.f[NX_PERF_F_STAT].fail == 2 && h.f[NX_PERF_F_STAT].us == 24000);
    CHECK(h.f[NX_PERF_F_ACCESS].n == 1 && h.f[NX_PERF_F_MAP].fail == 1);
    h.map_rel_n = 1; h.map_rel_us = 90000;
    nx_perf_hitch_file(&h, NX_PERF_F_EXTRACT, 500, 0, "modcache/x");   /* slower than none kept: dropped */
    h.extract_bytes = 1u << 20;
    nx_perf_io_add(&h.read, 4000, 600 * 1024);
    nx_perf_io_add(&h.lzss, 38000, 0);
    nx_perf_io_add(&h.tex_game, 7100, 0);
    h.interp_us = 0;
    CHECK(nx_perf_hitch_is(&h));
    /* render frames: the one before its own (its own maxima: a 30 ms flip that is not in next's), its own, then 2 of the
     * next (one with more command time) */
    nx_perf_rtf p1 = { 0 };
    p1.submit_us = 4000; p1.cmds_us = 5000; p1.flip_us = 30000;
    nx_perf_hitch_rt_prev(&h, &p1, -1);
    nx_perf_rtf r = { 0 };
    r.submit_us = 9000; r.cmds_us = 41000; r.flip_us = 17000;
    r.cmd_n[NX_PERF_CMD_TEX] = 12; r.cmd_us[NX_PERF_CMD_TEX] = 30000;
    nx_perf_hitch_rt(&h, &r);
    nx_perf_rtf r2 = { 0 };
    r2.submit_us = 12000; r2.cmds_us = 398000; r2.flip_us = 3000;
    r2.cmd_n[NX_PERF_CMD_TEXDEL] = 40; r2.cmd_us[NX_PERF_CMD_TEXDEL] = 390000;
    nx_perf_hitch_rt(&h, &r2);
    nx_perf_rtf r3 = { 0 };
    r3.submit_us = 1000; r3.cmds_us = 1000; r3.flip_us = 20000;
    nx_perf_hitch_rt(&h, &r3);
    CHECK(h.rt_n == 3 && h.prev_n == 1 && h.most_at == 1 && h.own.cmds_us == 41000 && h.max_flip_us == 20000 &&
          h.max_submit_us == 12000 && h.prev_flip_us == 30000);
    char buf[2048];
    const int n = nx_perf_hitch_text(&h, buf, sizeof buf);
    CHECK(n > 0 && (size_t)n == strlen(buf));
    CHECK(HAS(buf, "nx: perf: hitch mode 1 field 116 battle 324 frame 120.0 ms | work 110.0 limit 0.0 bgfx.frame 10.0 | "
                   "timed 70.0 unattributed 40.0 | boost off 0.0 | after 0 max 0.0\n"));
    CHECK(HAS(buf, "\nnx: perf: hitch files: fopen 2/44.0 (fail 1) stat 2/24.0 (fail 2) access 1/1.0 (fail 0) find 0/0.0 "
                   "(fail 0) scan 1/5.0 (fail 1) write 0/0.0 close 0/0.0 seek 0 absent 3 list 1/2.0 (untyped 0) | map 1/90.0 "
                   "(rel 1/90.0, missing 1) | mod stat 0/0.0 extract 1/1.0/0.5 | pgen 0/0.0 pmem 0/0 | "
                   "reads 1/0.6/4.0 | lzss 1/38.0 | tex game 1/7.1 mod 0/0.0/0.0 (png 0/0.0) | interp 0.0\n"));
    {   /* S1c Task 18: writes and closes (counted, timed, named among the slowest), seeks (counted only, never named), the
         * battle's .p regeneration (pgen: the call at graphics_render_sub_68A638 + 0xD3) and the .p files served from
         * memory (pmem: creates/reads) */
        nx_perf_hitch w = h;
        nx_perf_hitch_file(&w, NX_PERF_F_WRITE, 500, 0, "TF2D.P");
        nx_perf_hitch_file(&w, NX_PERF_F_WRITE, 1500, 1, "TF3D.P");
        nx_perf_hitch_file(&w, NX_PERF_F_CLOSE, 30000, 0, "TF2D.P");   /* slower than the 2 ms stat: named */
        for (int k = 0; k < 7; k++) nx_perf_hitch_file(&w, NX_PERF_F_SEEK, 0, 0, "never named");
        nx_perf_io_add(&w.pgen, 180000, 0);
        w.pmem_create = 16; w.pmem_read = 15;
        CHECK(w.f[NX_PERF_F_SEEK].n == 7 && w.f[NX_PERF_F_SEEK].us == 0 && w.f[NX_PERF_F_WRITE].fail == 1);
        char wb[2048];
        CHECK(nx_perf_hitch_text(&w, wb, sizeof wb) > 0);
        CHECK(HAS(wb, " scan 1/5.0 (fail 1) write 2/2.0 close 1/30.0 seek 7 absent 3 list 1/2.0 (untyped 0) | "));
        CHECK(HAS(wb, " extract 1/1.0/0.5 | pgen 1/180.0 pmem 16/15 | reads 1/0.6/4.0 | "));
        CHECK(HAS(wb, "\nnx: perf: hitch file 30.0 close ok TF2D.P\n"));
        CHECK(!HAS(wb, "never named") && !HAS(wb, " seek ok ") && !HAS(wb, "write ok TF2D.P"));
    }
    {   /* FFNx nx-0024: mod textures taken from the kept ones, right after the mod texture loads */
        nx_perf_hitch k = h;
        nx_perf_io_add(&k.tex_kept, 0, 6u << 20);
        nx_perf_io_add(&k.tex_kept, 0, 0);
        char kb[2048];
        CHECK(nx_perf_hitch_text(&k, kb, sizeof kb) > 0);
        CHECK(HAS(kb, "tex game 1/7.1 mod 0/0.0/0.0 (png 0/0.0) kept 2/6.0 | interp 0.0\n"));
    }
    CHECK(HAS(buf, "\nnx: perf: hitch rt: submit 9.0 cmds 41.0 flip 17.0 | prev 1 max submit 4.0 cmds 5.0 flip 30.0 | "
                   "next 2 max submit 12.0 cmds 398.0 flip 20.0 | cmds by type (+1): tex+ 0/0.0 upd 0/0.0 prog 0/0.0 buf 0/0.0 tex- 40/390.0 fb 0/0.0 read 0/0.0 "
                   "other 0/0.0\n"));
    /* the calls, slowest first; the mapping and the 1 ms access are not named */
    const char *f1 = strstr(buf, "\nnx: perf: hitch file 41.0 fopen fail direct/battle/rtaa.p\n");
    const char *f2 = strstr(buf, "\nnx: perf: hitch file 22.0 stat fail mods/Textures/battle/rtaa_00.png\n");
    const char *f3 = strstr(buf, "\nnx: perf: hitch file 5.0 scan fail data/battle/RTAA\n");
    const char *f4 = strstr(buf, "\nnx: perf: hitch file 3.0 fopen ok data/battle/battle.lgp\n");
    const char *f5 = strstr(buf, "\nnx: perf: hitch file 2.0 stat fail mods/Textures/battle/rtaa_00.dds");
    CHECK(f1 && f2 && f3 && f4 && f5 && f1 < f2 && f2 < f3 && f3 < f4 && f4 < f5);
    CHECK(buf[n - 1] != '\n' && !HAS(buf, "not named") && !HAS(buf, " access ok a"));
    CHECK(h.f[NX_PERF_F_ABSENT].n == 3 && h.f[NX_PERF_F_ABSENT].fail == 0);
    /* too small: 0 */
    CHECK(nx_perf_hitch_text(&h, buf, 200) == 0);
    /* a render-only hitch: a 30 ms frame whose render frame took 60 ms */
    nx_perf_hitch_reset(&h);
    h.interval_us = 30000;
    CHECK(!nx_perf_hitch_is(&h));
    nx_perf_rtf slow = { 0 };
    slow.submit_us = 55000; slow.cmds_us = 3000; slow.flip_us = 2000;
    nx_perf_hitch_rt(&h, &slow);
    CHECK(nx_perf_hitch_is(&h));
    /* the render stall two before its own (a long bgfx.frame's cause): the most command time, at -2 */
    nx_perf_hitch_reset(&h);
    h.interval_us = 406000;
    nx_perf_rtf stall = { 0 }, quick = { 0 };
    stall.cmds_us = 398000; stall.cmd_n[NX_PERF_CMD_TEXDEL] = 1; stall.cmd_us[NX_PERF_CMD_TEXDEL] = 398000;
    quick.cmds_us = 1000; quick.submit_us = 2000; quick.flip_us = 3000;
    nx_perf_hitch_rt_prev(&h, &stall, -2);
    nx_perf_hitch_rt_prev(&h, &quick, -1);
    nx_perf_hitch_rt(&h, &quick);
    nx_perf_hitch_rt(&h, &quick);
    CHECK(h.most_at == -2 && h.prev_n == 2 && h.prev_cmds_us == 398000 && h.max_cmds_us == 1000);
    CHECK(nx_perf_hitch_text(&h, buf, sizeof buf) > 0);
    CHECK(HAS(buf, "\nnx: perf: hitch rt: submit 2.0 cmds 1.0 flip 3.0 | prev 2 max submit 2.0 cmds 398.0 flip 3.0 | "
                   "next 1 max submit 2.0 cmds 1.0 flip 3.0 | cmds by type (-2): tex+ 0/0.0 upd 0/0.0 prog 0/0.0 "
                   "buf 0/0.0 tex- 1/398.0 "));
    /* no render frame, unknown scene */
    nx_perf_hitch_reset(&h);
    h.interval_us = 60000; h.work_us = 60000; h.timed_us = 70000;   /* timed over work: unattributed 0 */
    h.boost_us = 20500;                          /* S1c Task 21: part of it boosted; the two frames after it */
    nx_perf_hitch_after(&h, 18000);
    nx_perf_hitch_after(&h, 16600);
    CHECK(nx_perf_hitch_text(&h, buf, sizeof buf) > 0);
    CHECK(HAS(buf, "nx: perf: hitch mode -1 field - battle - frame 60.0 ms") && HAS(buf, "unattributed 0.0 | boost on 20.5 | after 2 max 18.0\n"));
    CHECK(HAS(buf, "\nnx: perf: hitch rt: - (its render frame was not found)") && !HAS(buf, "hitch file "));
    /* bgfx's command groups */
    CHECK(nx_perf_cmd_group(11) == NX_PERF_CMD_TEX && nx_perf_cmd_group(12) == NX_PERF_CMD_UPD);
    CHECK(nx_perf_cmd_group(9) == NX_PERF_CMD_PROG && nx_perf_cmd_group(29) == NX_PERF_CMD_PROG);
    CHECK(nx_perf_cmd_group(30) == NX_PERF_CMD_TEXDEL && nx_perf_cmd_group(31) == NX_PERF_CMD_FB);
    CHECK(nx_perf_cmd_group(15) == NX_PERF_CMD_FB && nx_perf_cmd_group(33) == NX_PERF_CMD_READ);
    CHECK(nx_perf_cmd_group(4) == NX_PERF_CMD_BUF && nx_perf_cmd_group(32) == NX_PERF_CMD_BUF);
    CHECK(nx_perf_cmd_group(21) == NX_PERF_CMD_OTHER && nx_perf_cmd_group(200) == NX_PERF_CMD_OTHER);
    return 0;
}

/* ---- the battle clock policy (FF7_BATTLE_CLOCK, S1c Task 14) ---- */

static int test_bclk_knob(void)
{
    int from = -1;
    CHECK(nx_bclk_parse("0") == 0 && nx_bclk_parse("1") == 1 && nx_bclk_parse("2") == 2);
    CHECK(nx_bclk_parse(" 2\r\n") == 2 && nx_bclk_parse("\t1 ") == 1);
    CHECK(nx_bclk_parse("3") == -1 && nx_bclk_parse("") == -1 && nx_bclk_parse("on") == -1 && nx_bclk_parse("12") == -1);
    CHECK(nx_bclk_parse("-1") == -1 && nx_bclk_parse(NULL) == -1);
    /* 0, 1 and 2 as given */
    CHECK(nx_bclk_choose("0", NULL, &from) == NX_BCLK_OFF && from == NX_BCLK_FROM_KNOB);
    CHECK(nx_bclk_choose("1", NULL, &from) == NX_BCLK_BATTLE && from == NX_BCLK_FROM_KNOB);
    CHECK(nx_bclk_choose("2", "", &from) == NX_BCLK_BOOST && from == NX_BCLK_FROM_KNOB);
    /* unset or empty: Switch 1's default, the boost */
    CHECK(nx_bclk_choose(NULL, NULL, &from) == NX_BCLK_BOOST && from == NX_BCLK_FROM_UNSET);
    CHECK(nx_bclk_choose("", NULL, &from) == NX_BCLK_BOOST && from == NX_BCLK_FROM_UNSET);
    /* not understood: the default, said */
    CHECK(nx_bclk_choose("yes", NULL, &from) == NX_BCLK_DEFAULT && from == NX_BCLK_FROM_INVALID);
    CHECK(nx_bclk_choose("4", NULL, &from) == NX_BCLK_DEFAULT && from == NX_BCLK_FROM_INVALID);
    /* FF7_PERF_APM_ALT set: the experiment wins, whatever the knob says */
    CHECK(nx_bclk_choose("2", "0x92220008", &from) == NX_BCLK_OFF && from == NX_BCLK_FROM_EXPERIMENT);
    CHECK(nx_bclk_choose(NULL, "20004", &from) == NX_BCLK_OFF && from == NX_BCLK_FROM_EXPERIMENT);
    CHECK(nx_bclk_choose("bad", "x", &from) == NX_BCLK_OFF && from == NX_BCLK_FROM_EXPERIMENT);
    /* the configurations: Nintendo's 384 MHz and 460.8 MHz handheld ones, both on the experiment's allow-list */
    CHECK(nx_bclk_conf(NX_BCLK_W_STOCK, STOCK) == STOCK);
    CHECK(nx_bclk_conf(NX_BCLK_W_BATTLE, STOCK) == 0x00020004u && nx_bclk_conf(NX_BCLK_W_BOOST, STOCK) == 0x92220008u);
    CHECK(nx_perf_apm_find(NX_BCLK_BATTLE_CONF)->alt_ok && !strcmp(nx_perf_apm_find(NX_BCLK_BATTLE_CONF)->clocks,
                                                                    "1020/384/1331.2"));
    CHECK(nx_perf_apm_find(NX_BCLK_BOOST_CONF)->alt_ok && !strcmp(nx_perf_apm_find(NX_BCLK_BOOST_CONF)->clocks,
                                                                   "1020/460.8/1331.2"));
    return 0;
}

static int test_bclk_late(void)
{
    /* a GPU-bound frame: 20 ms between drawn frames, 14 of them in bgfx::frame waiting for the render thread (the game's
     * own work 6 ms), no limiter wait (it had no time left) */
    CHECK(nx_bclk_late(1, 20000, 10, 14000) == 1);
    CHECK(nx_bclk_late(1, 33400, 0, 25000) == 1);
    /* on time: 16.7 ms, or 17.5 */
    CHECK(nx_bclk_late(1, 16700, 8000, 2000) == 0 && nx_bclk_late(1, 17500, 0, 11000) == 0);
    /* the battle's entry load: about 500 ms of the game thread's own work (a clock cannot help) */
    CHECK(nx_bclk_late(1, 505000, 0, 2000) == 0);
    CHECK(nx_bclk_late(1, 30000, 0, 14000) == 0);   /* work 16 ms, at the limit: not late */
    CHECK(nx_bclk_late(1, 30000, 0, 14001) == 1);   /* 15.999 ms */
    /* the limiter waited: a frame paced at 30 or 15 FPS, or in slow motion, is not late */
    CHECK(nx_bclk_late(1, 33400, 24000, 1000) == 0 && nx_bclk_late(1, 66700, 58000, 1000) == 0);
    CHECK(nx_bclk_late(1, 18000, NX_BCLK_LATE_WAIT_US, 12000) == 0 && nx_bclk_late(1, 18000, 499, 12000) == 1);
    /* waits and bgfx::frame over the interval (clock skew): work 0, late on the interval */
    CHECK(nx_bclk_late(1, 18000, 0, 19000) == 1);
    /* the limiter's wait or bgfx::frame's end not seen (the "Original" rate, a movie, a held frame): not judged */
    CHECK(nx_bclk_late(0, 50000, 0, 1000) == -1);
    return 0;
}

#define MS 1000ull
/* n drawn frames of the battle, each dt_ms apart from *t (us), late or not; returns the last want */
static int bclk_frames(nx_bclk *s, unsigned k, int handheld, uint64_t *t, unsigned n, unsigned dt_ms, int late)
{
    int w = s->want;
    for (unsigned i = 0; i < n; i++) {
        *t += dt_ms * MS;
        w = nx_bclk_frame(s, 0, k, handheld, *t, late);
    }
    return w;
}

static int test_bclk_frames(void)
{
    nx_bclk s;
    uint64_t t = 1000000;
    /* outside battles: stock */
    nx_bclk_init(&s, NX_BCLK_BOOST);
    CHECK(nx_bclk_frame(&s, 0, 0, 1, t, 1) == NX_BCLK_W_STOCK);
    CHECK(bclk_frames(&s, 0, 1, &t, 60, 20, 1) == NX_BCLK_W_STOCK);   /* late field frames boost nothing */
    /* battle 1 begins handheld: 384 MHz */
    CHECK(nx_bclk_frame(&s, 1, 1, 1, t, -1) == NX_BCLK_W_BATTLE && s.in && !s.docked && s.k == 1);
    /* the entry's load frame (about 500 ms of work, not late) and some on time: still 384 */
    t += 500 * MS;
    CHECK(nx_bclk_frame(&s, 0, 1, 1, t, nx_bclk_late(1, 505000, 0, 2000)) == NX_BCLK_W_BATTLE && s.nlate == 0);
    CHECK(bclk_frames(&s, 1, 1, &t, NX_BCLK_ENTRY_GRACE, 17, 0) == NX_BCLK_W_BATTLE);   /* past the entry's grace */
    CHECK(s.frames == 1 + NX_BCLK_ENTRY_GRACE && s.judged == 1 + NX_BCLK_ENTRY_GRACE);
    /* 2 late frames in 30: no boost */
    CHECK(bclk_frames(&s, 1, 1, &t, 2, 20, 1) == NX_BCLK_W_BATTLE && s.nlate == 2);
    CHECK(bclk_frames(&s, 1, 1, &t, 28, 17, 0) == NX_BCLK_W_BATTLE && s.nlate == 2);   /* 30 frames: both in */
    /* ... and they leave the window: a third one 30 frames on still does not boost */
    CHECK(bclk_frames(&s, 1, 1, &t, 1, 17, 0) == NX_BCLK_W_BATTLE && s.nlate == 1);
    CHECK(bclk_frames(&s, 1, 1, &t, 1, 17, 0) == NX_BCLK_W_BATTLE && s.nlate == 0);
    CHECK(bclk_frames(&s, 1, 1, &t, 1, 20, 1) == NX_BCLK_W_BATTLE && s.nlate == 1);
    /* not judged frames count as not late */
    CHECK(bclk_frames(&s, 1, 1, &t, 29, 17, -1) == NX_BCLK_W_BATTLE && s.nlate == 1);
    CHECK(bclk_frames(&s, 1, 1, &t, 1, 17, -1) == NX_BCLK_W_BATTLE && s.nlate == 0);
    /* 3 late GPU frames within 30: boost, on the third */
    CHECK(bclk_frames(&s, 1, 1, &t, 1, 20, 1) == NX_BCLK_W_BATTLE);
    CHECK(bclk_frames(&s, 1, 1, &t, 10, 17, 0) == NX_BCLK_W_BATTLE);
    CHECK(bclk_frames(&s, 1, 1, &t, 1, 20, 1) == NX_BCLK_W_BATTLE);
    CHECK(bclk_frames(&s, 1, 1, &t, 10, 17, 0) == NX_BCLK_W_BATTLE);
    CHECK(bclk_frames(&s, 1, 1, &t, 1, 20, 1) == NX_BCLK_W_BOOST && s.nlate == 3);
    const uint64_t boosted = t;
    /* boosted: late frames keep it; 5 s with none returns to 384, not a frame before */
    CHECK(bclk_frames(&s, 1, 1, &t, 50, 17, 0) == NX_BCLK_W_BOOST);
    CHECK(bclk_frames(&s, 1, 1, &t, 1, 20, 1) == NX_BCLK_W_BOOST);
    const uint64_t last_late = t;
    while (t + 17 * MS < last_late + NX_BCLK_QUIET_US) CHECK(bclk_frames(&s, 1, 1, &t, 1, 17, 0) == NX_BCLK_W_BOOST);
    CHECK(t - boosted > NX_BCLK_GAP_US);
    CHECK(bclk_frames(&s, 1, 1, &t, 1, 17, 0) == NX_BCLK_W_BATTLE && t - last_late >= NX_BCLK_QUIET_US);
    /* the gap: 3 late frames at once after the drop back wait until 500 ms after it */
    const uint64_t dropped = t;
    CHECK(bclk_frames(&s, 1, 1, &t, 3, 20, 1) == NX_BCLK_W_BATTLE && s.nlate == 3);
    while (t + 20 * MS < dropped + NX_BCLK_GAP_US) CHECK(bclk_frames(&s, 1, 1, &t, 1, 20, 1) == NX_BCLK_W_BATTLE);
    CHECK(bclk_frames(&s, 1, 1, &t, 1, 20, 1) == NX_BCLK_W_BOOST && t - dropped >= NX_BCLK_GAP_US);
    /* leaving the battle (boosted, inside the gap): stock at once */
    CHECK(nx_bclk_frame(&s, -1, 1, 1, t + MS, 1) == NX_BCLK_W_STOCK && !s.in);
    CHECK(bclk_frames(&s, 1, 1, &t, 60, 20, 1) == NX_BCLK_W_STOCK);
    /* the entry's grace: battle 2 opens with a stall of late frames (its uploads): its first NX_BCLK_ENTRY_GRACE judged
     * frames are never late; frames not judged use none of it */
    CHECK(nx_bclk_frame(&s, 1, 2, 1, t, -1) == NX_BCLK_W_BATTLE && s.k == 2 && s.nlate == 0 && !s.frames && !s.judged);
    CHECK(bclk_frames(&s, 2, 1, &t, 2, 20, -1) == NX_BCLK_W_BATTLE && s.frames == 2 && s.judged == 0);
    CHECK(bclk_frames(&s, 2, 1, &t, NX_BCLK_ENTRY_GRACE, 25, 1) == NX_BCLK_W_BATTLE && s.nlate == 0);
    CHECK(s.judged == NX_BCLK_ENTRY_GRACE);
    /* ... the same stall from the 61st judged frame on counts: 3 late frames boost */
    CHECK(bclk_frames(&s, 2, 1, &t, 2, 25, 1) == NX_BCLK_W_BATTLE && s.nlate == 2);
    CHECK(bclk_frames(&s, 2, 1, &t, 1, 25, 1) == NX_BCLK_W_BOOST && s.judged == NX_BCLK_ENTRY_GRACE + 3);
    /* docked mid-battle: no action (the boost stays; docked frames decide nothing), undocked again it carries on */
    CHECK(bclk_frames(&s, 2, 0, &t, 400, 17, 0) == NX_BCLK_W_BOOST);
    CHECK(bclk_frames(&s, 2, 1, &t, 1, 17, 0) == NX_BCLK_W_BATTLE);
    nx_bclk_frame(&s, -1, 2, 1, t, 0);

    /* a battle that begins docked: nothing set, late frames boost nothing, undocking inside it changes nothing */
    CHECK(nx_bclk_frame(&s, 1, 3, 0, t, -1) == NX_BCLK_W_STOCK && s.docked && !s.in);
    CHECK(bclk_frames(&s, 3, 0, &t, 60, 20, 1) == NX_BCLK_W_STOCK);
    CHECK(bclk_frames(&s, 3, 1, &t, 60, 20, 1) == NX_BCLK_W_STOCK);
    CHECK(nx_bclk_frame(&s, -1, 3, 1, t, 0) == NX_BCLK_W_STOCK && !s.docked);
    /* the next one handheld: 384 again */
    CHECK(nx_bclk_frame(&s, 1, 4, 1, t, -1) == NX_BCLK_W_BATTLE);

    /* an apm call failed: stock for the rest of the run, battles included */
    nx_bclk_stop(&s);
    CHECK(bclk_frames(&s, 4, 1, &t, 60, 20, 1) == NX_BCLK_W_STOCK);
    nx_bclk_frame(&s, -1, 4, 1, t, 0);
    CHECK(nx_bclk_frame(&s, 1, 5, 1, t, -1) == NX_BCLK_W_STOCK);

    /* the gap after a battle's entry: frames past the grace inside 500 ms of it boost only at 500 ms */
    {
        nx_bclk g;
        uint64_t u = 1000000;
        nx_bclk_init(&g, NX_BCLK_BOOST);
        const uint64_t entered = u;
        CHECK(nx_bclk_frame(&g, 1, 1, 1, u, -1) == NX_BCLK_W_BATTLE);
        CHECK(bclk_frames(&g, 1, 1, &u, NX_BCLK_ENTRY_GRACE, 1, 0) == NX_BCLK_W_BATTLE);
        while (u + MS < entered + NX_BCLK_GAP_US) CHECK(bclk_frames(&g, 1, 1, &u, 1, 1, 1) == NX_BCLK_W_BATTLE);
        CHECK(g.nlate >= NX_BCLK_BOOST_LATE && bclk_frames(&g, 1, 1, &u, 1, 1, 1) == NX_BCLK_W_BOOST);
        /* the word published to the pump */
        const nx_bclk_pub w = nx_bclk_unpack(nx_bclk_pack(&g));
        CHECK(w.want == NX_BCLK_W_BOOST && !w.docked && w.nlate == g.nlate && w.frames == g.frames);
        CHECK(w.judged == g.judged && w.k == 1);
        g.k = 70001; g.frames = 0x200000; g.judged = 5; g.nlate = 30; g.docked = 1; g.want = NX_BCLK_W_STOCK;
        const nx_bclk_pub x = nx_bclk_unpack(nx_bclk_pack(&g));
        CHECK(x.k == (70001u & 0xFFFFu) && x.frames == 0xFFFFFu && x.judged == 5 && x.nlate == 30 && x.docked);
        CHECK(x.want == NX_BCLK_W_STOCK);
    }

    /* FF7_BATTLE_CLOCK=1: 384 MHz in battles, never the boost */
    nx_bclk_init(&s, NX_BCLK_BATTLE);
    CHECK(nx_bclk_frame(&s, 1, 1, 1, t, -1) == NX_BCLK_W_BATTLE);
    CHECK(bclk_frames(&s, 1, 1, &t, 300, 25, 1) == NX_BCLK_W_BATTLE);
    CHECK(nx_bclk_frame(&s, -1, 1, 1, t, 0) == NX_BCLK_W_STOCK);
    /* FF7_BATTLE_CLOCK=0: stock everywhere */
    nx_bclk_init(&s, NX_BCLK_OFF);
    CHECK(nx_bclk_frame(&s, 1, 1, 1, t, -1) == NX_BCLK_W_STOCK);
    CHECK(bclk_frames(&s, 1, 1, &t, 300, 25, 1) == NX_BCLK_W_STOCK && !s.docked);
    return 0;
}

/* one pump step and its outcome */
static nx_bclk_action bstep(nx_bclk_apm *s, int want, unsigned k, int docked, int exiting, uint64_t t, int ok)
{
    const nx_bclk_action a = nx_bclk_apm_step(s, want, k, docked, exiting, t);
    nx_bclk_apm_done(s, &a, ok, t);
    return a;
}

static int test_bclk_pump(void)
{
    nx_bclk_apm s;
    nx_bclk_action a;
    char line[160], warn[256];
    uint64_t t = 10000000;
    nx_bclk_apm_init(&s, STOCK);
    /* outside battles: nothing set */
    CHECK(bstep(&s, NX_BCLK_W_STOCK, 0, 0, 0, t, 1).act == NX_BCLK_ACT_NONE && s.set == STOCK);
    /* battle 1: 384 MHz once, the boost, back, the boost again, left: stock, and its line */
    a = bstep(&s, NX_BCLK_W_BATTLE, 1, 0, 0, t, 1);
    CHECK(a.act == NX_BCLK_ACT_SET && a.conf == NX_BCLK_BATTLE_CONF && a.k == 1 && !a.why[0] && s.set == a.conf);
    CHECK(bstep(&s, NX_BCLK_W_BATTLE, 1, 0, 0, t + 10 * MS, 1).act == NX_BCLK_ACT_NONE);
    CHECK(nx_bclk_apm_take_line(&s, line, sizeof line, warn, sizeof warn) == 0);   /* no line before its end */
    a = bstep(&s, NX_BCLK_W_BOOST, 1, 0, 0, t + 2000 * MS, 1);
    CHECK(a.act == NX_BCLK_ACT_SET && a.conf == NX_BCLK_BOOST_CONF && s.set == NX_BCLK_BOOST_CONF);
    CHECK(bstep(&s, NX_BCLK_W_BATTLE, 1, 0, 0, t + 7500 * MS, 1).conf == NX_BCLK_BATTLE_CONF);
    CHECK(bstep(&s, NX_BCLK_W_BOOST, 1, 0, 0, t + 9000 * MS, 1).conf == NX_BCLK_BOOST_CONF);
    nx_bclk_apm_counts(&s, 7, 9, 9);       /* another battle's counts: not this one's */
    nx_bclk_apm_counts(&s, 1, 600, 590);   /* the game thread's last counts for battle 1, before the leave's step */
    a = bstep(&s, NX_BCLK_W_STOCK, 1, 0, 0, t + 10000 * MS, 1);
    CHECK(a.act == NX_BCLK_ACT_SET && a.conf == STOCK && !strcmp(a.why, "left") && a.k == 1 && s.set == STOCK);
    CHECK(nx_bclk_apm_take_line(&s, line, sizeof line, warn, sizeof warn) > 0 && !warn[0]);
    CHECK(!strcmp(line, "nx: battle clock: battle 1: 384 MHz, boosted 2 time(s), 6.5 s at 460.8 MHz, 590 frame(s) "
                        "judged"));
    CHECK(nx_bclk_apm_take_line(&s, line, sizeof line, warn, sizeof warn) == 0);   /* once */
    CHECK(bstep(&s, NX_BCLK_W_STOCK, 1, 0, 0, t + 10100 * MS, 1).act == NX_BCLK_ACT_NONE);
    /* battle 2, no boost */
    t += 20000 * MS;
    bstep(&s, NX_BCLK_W_BATTLE, 2, 0, 0, t, 1);
    bstep(&s, NX_BCLK_W_STOCK, 2, 0, 0, t + 3000 * MS, 1);
    CHECK(nx_bclk_apm_take_line(&s, line, sizeof line, warn, sizeof warn) > 0);
    CHECK(!strcmp(line, "nx: battle clock: battle 2: 384 MHz, boosted 0 time(s), 0.0 s at 460.8 MHz, 0 frame(s) judged"));
    CHECK(!warn[0]);   /* no frames counted: too short to say anything */
    /* a battle of NX_BCLK_BLIND_FRAMES frames or more that judged none: said (the signals are gone) */
    bstep(&s, NX_BCLK_W_BATTLE, 4, 0, 0, t, 1);
    nx_bclk_apm_counts(&s, 4, NX_BCLK_BLIND_FRAMES, 0);
    bstep(&s, NX_BCLK_W_STOCK, 4, 0, 0, t + 6000 * MS, 1);
    CHECK(nx_bclk_apm_take_line(&s, line, sizeof line, warn, sizeof warn) > 0 && HAS(line, "battle 4:"));
    CHECK(HAS(warn, "nx: battle clock: battle 4: no frame judged in 300 frames: ") && HAS(warn, "ff7_platform_window"));
    /* ... one frame judged, or a shorter battle: not said */
    bstep(&s, NX_BCLK_W_BATTLE, 6, 0, 0, t, 1);
    nx_bclk_apm_counts(&s, 6, 5000, 1);
    bstep(&s, NX_BCLK_W_STOCK, 6, 0, 0, t, 1);
    CHECK(nx_bclk_apm_take_line(&s, line, sizeof line, warn, sizeof warn) > 0 && !warn[0]);
    bstep(&s, NX_BCLK_W_BATTLE, 7, 0, 0, t, 1);
    nx_bclk_apm_counts(&s, 7, NX_BCLK_BLIND_FRAMES - 1, 0);
    bstep(&s, NX_BCLK_W_STOCK, 7, 0, 0, t, 1);
    CHECK(nx_bclk_apm_take_line(&s, line, sizeof line, warn, sizeof warn) > 0 && !warn[0]);
    /* a docked battle: said once, nothing set, no line */
    a = bstep(&s, NX_BCLK_W_STOCK, 3, 1, 0, t, 1);
    CHECK(a.act == NX_BCLK_ACT_SAY_DOCKED && a.k == 3 && s.set == STOCK);
    CHECK(bstep(&s, NX_BCLK_W_STOCK, 3, 1, 0, t, 1).act == NX_BCLK_ACT_NONE);
    CHECK(bstep(&s, NX_BCLK_W_STOCK, 5, 1, 0, t, 1).act == NX_BCLK_ACT_NONE);   /* said once only */
    CHECK(nx_bclk_apm_take_line(&s, line, sizeof line, warn, sizeof warn) == 0 && s.set == STOCK);
    /* a missed leave (the pump behind): battle 6 begins while battle 5's clocks are in place: battle 5's line */
    nx_bclk_apm_init(&s, STOCK);
    bstep(&s, NX_BCLK_W_BATTLE, 5, 0, 0, t, 1);
    bstep(&s, NX_BCLK_W_BOOST, 5, 0, 0, t + 1000 * MS, 1);
    a = bstep(&s, NX_BCLK_W_BATTLE, 6, 0, 0, t + 3000 * MS, 1);
    CHECK(a.act == NX_BCLK_ACT_SET && a.conf == NX_BCLK_BATTLE_CONF && a.k == 6);
    CHECK(nx_bclk_apm_take_line(&s, line, sizeof line, warn, sizeof warn) > 0);
    CHECK(!strcmp(line, "nx: battle clock: battle 5: 384 MHz, boosted 1 time(s), 2.0 s at 460.8 MHz, 0 frame(s) judged"));
    bstep(&s, NX_BCLK_W_STOCK, 6, 0, 0, t + 4000 * MS, 1);
    CHECK(nx_bclk_apm_take_line(&s, line, sizeof line, warn, sizeof warn) > 0 && HAS(line, "battle 6: 384 MHz, boosted 0 time(s)"));

    /* the teardown inside a boosted battle: stock, its line */
    nx_bclk_apm_init(&s, STOCK);
    bstep(&s, NX_BCLK_W_BATTLE, 1, 0, 0, t, 1);
    bstep(&s, NX_BCLK_W_BOOST, 1, 0, 0, t + 1000 * MS, 1);
    a = bstep(&s, NX_BCLK_W_BOOST, 1, 0, 1, t + 1500 * MS, 1);
    CHECK(a.act == NX_BCLK_ACT_SET && a.conf == STOCK && !strcmp(a.why, "the game's teardown") && s.set == STOCK);
    CHECK(nx_bclk_apm_take_line(&s, line, sizeof line, warn, sizeof warn) > 0 && HAS(line, "boosted 1 time(s), 0.5 s at 460.8 MHz"));
    CHECK(bstep(&s, NX_BCLK_W_BOOST, 1, 0, 1, t + 1600 * MS, 1).act == NX_BCLK_ACT_NONE);   /* nothing raised again */
    /* an exit path inside a battle: stock back; none when stock is in place */
    nx_bclk_apm_init(&s, STOCK);
    CHECK(nx_bclk_apm_exit(&s, "exit").act == NX_BCLK_ACT_NONE);
    bstep(&s, NX_BCLK_W_BATTLE, 1, 0, 0, t, 1);
    a = nx_bclk_apm_exit(&s, "system exit request");
    CHECK(a.act == NX_BCLK_ACT_SET && a.conf == STOCK && !strcmp(a.why, "system exit request") && a.k == 1);
    nx_bclk_apm_done(&s, &a, 1, t + 100 * MS);
    CHECK(s.set == STOCK && nx_bclk_apm_exit(&s, "exit").act == NX_BCLK_ACT_NONE);

    /* a failed boost: off, stock set back once, nothing raised again (no retry storm) */
    nx_bclk_apm_init(&s, STOCK);
    bstep(&s, NX_BCLK_W_BATTLE, 1, 0, 0, t, 1);
    a = bstep(&s, NX_BCLK_W_BOOST, 1, 0, 0, t + 1000 * MS, 0);
    CHECK(a.conf == NX_BCLK_BOOST_CONF && s.off && s.set == NX_BCLK_BATTLE_CONF);
    a = bstep(&s, NX_BCLK_W_BOOST, 1, 0, 0, t + 1010 * MS, 1);
    CHECK(a.act == NX_BCLK_ACT_SET && a.conf == STOCK && !strcmp(a.why, "off") && s.set == STOCK);
    CHECK(bstep(&s, NX_BCLK_W_BOOST, 1, 0, 0, t + 1020 * MS, 1).act == NX_BCLK_ACT_NONE);
    CHECK(bstep(&s, NX_BCLK_W_BATTLE, 2, 0, 0, t + 9000 * MS, 1).act == NX_BCLK_ACT_NONE && s.set == STOCK);
    /* a failed raise at a battle's entry: stock still in place, nothing else tried */
    nx_bclk_apm_init(&s, STOCK);
    CHECK(bstep(&s, NX_BCLK_W_BATTLE, 1, 0, 0, t, 0).conf == NX_BCLK_BATTLE_CONF && s.off && s.set == STOCK);
    CHECK(bstep(&s, NX_BCLK_W_BATTLE, 1, 0, 0, t, 1).act == NX_BCLK_ACT_NONE);
    CHECK(bstep(&s, NX_BCLK_W_BATTLE, 2, 0, 0, t, 1).act == NX_BCLK_ACT_NONE);
    CHECK(nx_bclk_apm_exit(&s, "exit").act == NX_BCLK_ACT_NONE);
    /* a failed restore: not again on the pump while the game runs; the teardown tries (twice at most); every exit path
     * tries */
    nx_bclk_apm_init(&s, STOCK);
    bstep(&s, NX_BCLK_W_BATTLE, 1, 0, 0, t, 1);
    CHECK(bstep(&s, NX_BCLK_W_STOCK, 1, 0, 0, t, 0).conf == STOCK && s.off && s.restore_tries == 1);
    CHECK(s.set == NX_BCLK_BATTLE_CONF);
    CHECK(bstep(&s, NX_BCLK_W_STOCK, 1, 0, 0, t, 1).act == NX_BCLK_ACT_NONE);
    CHECK(bstep(&s, NX_BCLK_W_BATTLE, 2, 0, 0, t, 1).act == NX_BCLK_ACT_NONE);
    a = bstep(&s, NX_BCLK_W_STOCK, 2, 0, 1, t, 0);
    CHECK(a.act == NX_BCLK_ACT_SET && a.conf == STOCK && s.restore_tries == 2);
    CHECK(bstep(&s, NX_BCLK_W_STOCK, 2, 0, 1, t, 1).act == NX_BCLK_ACT_NONE);
    a = nx_bclk_apm_exit(&s, "exit");
    CHECK(a.act == NX_BCLK_ACT_SET && a.conf == STOCK);
    nx_bclk_apm_done(&s, &a, 1, t);
    CHECK(s.set == STOCK && s.restore_tries == 0 && nx_bclk_apm_exit(&s, "exit").act == NX_BCLK_ACT_NONE);
    CHECK(nx_bclk_apm_take_line(&s, line, 8, warn, sizeof warn) == 0);   /* a line that does not fit: none */
    return 0;
}

/* ---- the CPU boost while a frame is stalled (FF7_LOAD_BOOST) ---- */

static int test_boost_knob(void)
{
    CHECK(nx_boost_parse("0") == NX_BOOST_OFF && nx_boost_parse("1") == NX_BOOST_ALL && nx_boost_parse("alt") == NX_BOOST_ALT);
    CHECK(nx_boost_parse(" ALT\r\n") == NX_BOOST_ALT && nx_boost_parse("\t1 ") == NX_BOOST_ALL);
    CHECK(nx_boost_parse("2") == -1 && nx_boost_parse("on") == -1 && nx_boost_parse("") == -1 && nx_boost_parse(NULL) == -1);
    CHECK(NX_BOOST_DEFAULT == NX_BOOST_OFF);
    return 0;
}

/* the game thread and the pump on one clock, the pump every 10 ms */
typedef struct boost_sim {
    nx_boost b;
    nx_boost_frames f;
    uint64_t word, t, pump_t;        /* us */
    int focus_lost, exiting;         /* the pump's own signals */
    int fail;                        /* this many calls fail from here on */
    unsigned ons, offs;
    uint64_t on_t, off_t;            /* the last calls */
    uint64_t scene;                  /* what the ticks say is on */
    nx_boost_meter m;
    nx_boost_stall rec[16];          /* the stalls measured so far */
    unsigned nrec;
} boost_sim;

static void boost_sim_init(boost_sim *s, int setting)
{
    memset(s, 0, sizeof *s);
    nx_boost_init(&s->b, setting);
    s->t = s->pump_t = 1000 * MS;
}

static void boost_pump(boost_sim *s, uint64_t now)
{
    const int act = nx_boost_step(&s->b, s->word, s->focus_lost, s->exiting, now);
    if (act == NX_BOOST_ACT_ON) { s->ons++; s->on_t = now; }
    if (act == NX_BOOST_ACT_OFF) { s->offs++; s->off_t = now; }
    const int ok = !s->fail;
    if (act != NX_BOOST_ACT_NONE && s->fail) s->fail--;
    nx_boost_done(&s->b, act, ok, now);
    nx_boost_stall out[2];
    const int n = nx_boost_meter_step(&s->m, &s->b, &s->f, s->word, s->focus_lost, out);
    for (int i = 0; i < n && s->nrec < 16; i++) s->rec[s->nrec++] = out[i];
}

/* ms go by with the game thread where it is */
static void boost_pass(boost_sim *s, unsigned ms)
{
    s->t += ms * MS;
    while (s->pump_t < s->t) {
        boost_pump(s, s->pump_t);
        s->pump_t += 10 * MS;
    }
}

/* a drawn frame, from its tick on: bgfx ms in bgfx::frame, then own ms of the game's own work with the limiter's wait
 * in the middle of it (held: a movie or the quick menu at that tick). The next tick ends it. */
static void boost_frame(boost_sim *s, unsigned bgfx, unsigned own, unsigned wait, int held)
{
    s->word = nx_boost_tick(&s->f, s->t, held, s->scene);
    boost_pass(s, bgfx);
    s->word = nx_boost_work(&s->f, s->t, 1);
    boost_pass(s, own / 2);
    s->word = nx_boost_work(&s->f, s->t, 0);
    boost_pass(s, wait);
    s->word = nx_boost_work(&s->f, s->t, 1);
    boost_pass(s, own - own / 2);
}

static void boost_busy(boost_sim *s, unsigned ms) { boost_frame(s, 0, ms, 0, 0); }   /* all its own work: a load */
static void boost_good(boost_sim *s, unsigned n) { while (n--) boost_frame(s, 0, 8, 9, 0); }   /* 60 FPS */

static int test_boost_rules(void)
{
    /* the numbers: 40 ms of own work, and only while the game thread is at it */
    nx_boost b;
    nx_boost_frames f;
    memset(&f, 0, sizeof f);
    nx_boost_init(&b, NX_BOOST_ALL);
    const uint64_t t = 5000 * MS;
    CHECK(nx_boost_step(&b, 0, 0, 0, t) == NX_BOOST_ACT_NONE);         /* no drawn frame yet */
    CHECK(nx_boost_work(&f, t - MS, 1) == 0 && nx_boost_undrawn(&f, t - MS) == 0);   /* nor any word before one */
    uint64_t w = nx_boost_tick(&f, t, 0, 0);
    CHECK(w && nx_boost_step(&b, w, 0, 0, t + 900 * MS) == NX_BOOST_ACT_NONE);   /* 900 ms inside bgfx::frame */
    w = nx_boost_work(&f, t + 900 * MS, 1);
    CHECK(nx_boost_step(&b, w, 0, 0, t + 930 * MS) == NX_BOOST_ACT_NONE);
    w = nx_boost_work(&f, t + 930 * MS, 0);                               /* 30 ms, then the limiter's wait */
    CHECK(nx_boost_step(&b, w, 0, 0, t + 1500 * MS) == NX_BOOST_ACT_NONE);
    w = nx_boost_work(&f, t + 1500 * MS, 1);                              /* the 30 ms go on */
    CHECK(nx_boost_step(&b, w, 0, 0, t + 1500 * MS + 9999) == NX_BOOST_ACT_NONE && !b.stalls);
    CHECK(nx_boost_step(&b, w, 0, 0, t + 1499 * MS) == NX_BOOST_ACT_NONE);   /* a clock read before the word: nothing */
    /* 40 ms done, but in the limiter again: not now */
    uint64_t v = nx_boost_work(&f, t + 1512 * MS, 0);
    CHECK(nx_boost_step(&b, v, 0, 0, t + 1520 * MS) == NX_BOOST_ACT_NONE && !b.stalls);
    CHECK(nx_boost_step(&b, w, 0, 0, t + 1510 * MS) == NX_BOOST_ACT_ON && b.stalls == 1 && b.own_us == 40 * MS);
    CHECK(!nx_boost_holds(&b));
    nx_boost_done(&b, NX_BOOST_ACT_ON, 1, t + 1511 * MS);
    CHECK(nx_boost_holds(&b) && b.boosted == 1);
    /* the stalled frame itself does not end it; the next drawn one under 25 ms of own work does, 25 does not */
    w = nx_boost_tick(&f, t + 1600 * MS, 0, 0);
    CHECK(nx_boost_step(&b, w, 0, 0, t + 1601 * MS) == NX_BOOST_ACT_NONE);
    nx_boost_work(&f, t + 1700 * MS, 1);
    w = nx_boost_tick(&f, t + 1725 * MS, 0, 0);
    CHECK(nx_boost_step(&b, w, 0, 0, t + 1726 * MS) == NX_BOOST_ACT_NONE);
    nx_boost_work(&f, t + 1800 * MS, 1);
    w = nx_boost_tick(&f, t + 1825 * MS - 1, 0, 0);
    CHECK(nx_boost_step(&b, w, 0, 0, t + 1826 * MS) == NX_BOOST_ACT_OFF);
    CHECK(NX_BOOST_OFF_FRAMES == 1);
    return 0;
}

static int test_boost_stall(void)
{
    boost_sim s;
    /* steady 60 and 30 FPS: never on */
    boost_sim_init(&s, NX_BOOST_ALL);
    boost_good(&s, 300);
    for (int i = 0; i < 100; i++) boost_frame(&s, 0, 8, 25, 0);
    CHECK(!s.ons && !s.b.stalls);
    /* a battle entry (Q-S1c-9: 478 + 75 + 123 ms, about 10 ms of the first in bgfx::frame): one stretch, on 40 ms into
     * the own work, over at the end of the first good frame */
    const uint64_t entry = s.t;
    boost_frame(&s, 10, 468, 0, 0);
    CHECK(s.ons == 1 && s.on_t >= entry + 50 * MS && s.on_t < entry + 60 * MS);
    boost_busy(&s, 75);
    boost_busy(&s, 123);
    CHECK(s.ons == 1 && !s.offs);
    /* ... which is as good at the boost's 76.8 MHz: 8 ms of own work, 50 ms in all */
    boost_frame(&s, 42, 8, 0, 0);
    CHECK(!s.offs);                              /* it ends at the next tick */
    const uint64_t one = s.t;
    for (int i = 0; i < 20; i++) boost_frame(&s, 42, 8, 0, 0);
    CHECK(s.ons == 1 && s.offs == 1 && s.off_t >= one && s.off_t < one + 10 * MS);   /* and none of these starts another */
    CHECK(s.b.stalls == 1 && s.b.boosted == 1 && s.b.boosted_us == s.off_t - s.on_t);
    /* a GPU-late frame is no load, however late */
    boost_sim_init(&s, NX_BOOST_ALL);
    boost_good(&s, 10);
    for (int i = 0; i < 50; i++) boost_frame(&s, 60, 8, 0, 0);
    boost_frame(&s, 900, 8, 0, 0);
    CHECK(!s.ons && !s.b.stalls);
    return 0;
}

/* FFNx's catch-up runs up to 3 game frames undrawn before the next drawn one (Q-S1c-9's battle entries were followed by
 * 3): each game frame's own work counts for itself, so their sum neither starts a boost nor holds one on */
static int test_boost_undrawn(void)
{
    boost_sim s;
    boost_sim_init(&s, NX_BOOST_ALL);
    boost_good(&s, 10);
    for (int n = 0; n < 20; n++) {   /* four game frames of 12 ms an interval, 48 ms of own work in all */
        boost_frame(&s, 22, 12, 0, 0);
        for (int k = 0; k < 3; k++) {
            s.word = nx_boost_undrawn(&s.f, s.t);
            boost_pass(&s, 12);
        }
    }
    CHECK(!s.ons);
    boost_good(&s, 1);
    boost_busy(&s, 123);
    CHECK(s.ons == 1 && !s.offs);
    boost_frame(&s, 40, 9, 0, 0);
    for (int k = 0; k < 3; k++) {
        s.word = nx_boost_undrawn(&s.f, s.t);
        boost_pass(&s, 9);
    }
    const uint64_t drawn = s.t;
    CHECK(!s.offs);                              /* only a drawn frame ends it */
    boost_good(&s, 1);
    CHECK(s.offs == 1 && s.off_t < drawn + 10 * MS);
    /* a load inside an undrawn frame is a load */
    boost_frame(&s, 0, 8, 0, 0);
    s.word = nx_boost_undrawn(&s.f, s.t);
    boost_pass(&s, 60);
    CHECK(s.ons == 2);
    return 0;
}

static int test_boost_cap(void)
{
    boost_sim s;
    /* one 5 s frame: off at the cap, and not on again in it, nor in busy frames after it, until a good one was drawn */
    boost_sim_init(&s, NX_BOOST_ALL);
    boost_good(&s, 10);
    boost_busy(&s, 5000);
    CHECK(s.ons == 1 && s.offs == 1 && s.off_t - s.on_t == NX_BOOST_MAX_MS * MS && s.b.caps == 1);
    for (int i = 0; i < 5; i++) boost_busy(&s, 100);
    CHECK(s.ons == 1 && s.b.caps == 1);          /* counted once */
    boost_good(&s, 1);
    boost_busy(&s, 100);
    CHECK(s.ons == 2 && s.offs == 1 && s.b.stalls == 2);
    /* a steady 30 FPS (the limiter's) ends a stall at its first frame, and re-arms after the cap, as 60 does */
    boost_sim_init(&s, NX_BOOST_ALL);
    boost_good(&s, 10);
    boost_busy(&s, 200);
    boost_frame(&s, 0, 8, 25, 0);
    const uint64_t one = s.t;
    for (int i = 0; i < 30; i++) boost_frame(&s, 0, 8, 25, 0);
    CHECK(s.ons == 1 && s.offs == 1 && s.off_t < one + 10 * MS);
    boost_busy(&s, 5000);
    boost_frame(&s, 0, 8, 25, 0);
    boost_busy(&s, 200);
    CHECK(s.ons == 3 && s.offs == 2);
    /* the game's own code at 30 ms a frame, no load: no boost of its own; after a load, up to the cap and no more */
    boost_sim_init(&s, NX_BOOST_ALL);
    boost_good(&s, 10);
    for (int i = 0; i < 100; i++) boost_busy(&s, 30);
    CHECK(!s.ons);
    boost_busy(&s, 200);
    for (int i = 0; i < 300; i++) boost_busy(&s, 30);
    CHECK(s.ons == 1 && s.offs == 1 && s.off_t - s.on_t == NX_BOOST_MAX_MS * MS);
    return 0;
}

static int test_boost_alt(void)
{
    boost_sim s;
    boost_sim_init(&s, NX_BOOST_ALT);
    for (unsigned k = 1; k <= 6; k++) {   /* stalls 2, 4, 6 are boosted; each is one stretch in both arms */
        boost_good(&s, 10);
        const uint64_t before = nx_boost_total(nx_boost_word(&s.b), s.t);
        boost_busy(&s, 478);
        boost_busy(&s, 75);
        CHECK(s.b.stalls == k && s.b.boosted == k / 2 && s.ons == k / 2);
        const uint64_t share = nx_boost_total(nx_boost_word(&s.b), s.t) - before;
        CHECK(k & 1 ? share == 0 : share > 500 * MS && share <= 513 * MS);
    }
    boost_good(&s, 10);
    CHECK(s.offs == 3 && !nx_boost_holds(&s.b));
    /* the unboosted stalls have the cap too: a 5 s one is one stall */
    boost_busy(&s, 5000);
    for (int i = 0; i < 3; i++) boost_busy(&s, 100);
    CHECK(s.b.stalls == 7 && s.ons == 3 && !s.b.caps);   /* no boost was stopped: nothing to say */
    /* off: no stall is even counted */
    boost_sim_init(&s, NX_BOOST_OFF);
    for (int i = 0; i < 5; i++) boost_busy(&s, 478);
    CHECK(!s.ons && !s.b.stalls);
    return 0;
}

static int test_boost_holds(void)
{
    boost_sim s;
    /* the focus park lies between a tick and its bgfx::frame: never on, nor in what is left of that frame once the
     * focus is back (the park looks every 50 ms) */
    boost_sim_init(&s, NX_BOOST_ALL);
    boost_good(&s, 10);
    s.word = nx_boost_tick(&s.f, s.t, 0, 0);
    s.focus_lost = 1;
    boost_pass(&s, 4000);
    s.focus_lost = 0;
    boost_pass(&s, 60);
    s.word = nx_boost_work(&s.f, s.t, 1);
    boost_pass(&s, 8);
    boost_good(&s, 5);
    CHECK(!s.ons && !s.b.stalls);
    boost_busy(&s, 100);                         /* the next stall is one */
    CHECK(s.ons == 1);
    /* the focus lost while boosted: off at once, and none while it is away */
    s.focus_lost = 1;
    boost_pass(&s, 200);
    CHECK(s.ons == 1 && s.offs == 1 && !nx_boost_holds(&s.b));
    /* a movie's frames, or the quick menu's (held at the tick): never on; off when one starts inside a stall */
    boost_sim_init(&s, NX_BOOST_ALL);
    for (int i = 0; i < 50; i++) boost_frame(&s, 0, 66, 0, 1);
    CHECK(!s.ons && !s.b.stalls);
    boost_busy(&s, 200);
    CHECK(s.ons == 1);
    boost_frame(&s, 0, 66, 0, 1);
    CHECK(s.offs == 1 && s.off_t < s.t);
    return 0;
}

/* the "Original" rate: the limiter's stamp begins and never ends, and the game's own wait after it looks like work. Such
 * a frame starts no boost, and a run of them is said */
static int test_boost_blind(void)
{
    boost_sim s;
    boost_sim_init(&s, NX_BOOST_ALL);
    for (int i = 0; i < NX_BOOST_BLIND_FRAMES + 1; i++) {
        CHECK(!nx_boost_blind(s.word));
        s.word = nx_boost_tick(&s.f, s.t, 0, 0);
        s.word = nx_boost_work(&s.f, s.t, 1);
        s.word = nx_boost_work(&s.f, s.t, 0);
        boost_pass(&s, 66);
    }
    s.word = nx_boost_tick(&s.f, s.t, 0, 0);
    CHECK(!s.ons && nx_boost_blind(s.word));
    /* not for a movie's frames, which have no limiter either; one good frame starts the count over */
    boost_sim_init(&s, NX_BOOST_ALL);
    for (int i = 0; i < 2 * NX_BOOST_BLIND_FRAMES; i++) {
        s.word = nx_boost_tick(&s.f, s.t, i != NX_BOOST_BLIND_FRAMES, 0);
        s.word = nx_boost_work(&s.f, s.t, 1);
        s.word = nx_boost_work(&s.f, s.t, 0);
        boost_pass(&s, 66);
    }
    CHECK(!nx_boost_blind(s.word));
    boost_good(&s, 2);
    CHECK(!nx_boost_blind(s.word) && !s.f.blind);
    /* a limiter that never waits (no begin, no end: the quick menu's held frames) is not blind */
    for (int i = 0; i < 2 * NX_BOOST_BLIND_FRAMES; i++) {
        s.word = nx_boost_tick(&s.f, s.t, 0, 0);
        s.word = nx_boost_work(&s.f, s.t, 1);
        boost_pass(&s, 17);
    }
    CHECK(!nx_boost_blind(s.word));
    return 0;
}

static int test_boost_exit(void)
{
    boost_sim s;
    /* the teardown begins while boosted: off, and never on again */
    boost_sim_init(&s, NX_BOOST_ALL);
    boost_good(&s, 10);
    boost_busy(&s, 100);
    CHECK(nx_boost_holds(&s.b));
    s.exiting = 1;
    boost_busy(&s, 2000);
    CHECK(s.ons == 1 && s.offs == 1 && nx_boost_exit(&s.b) == NX_BOOST_ACT_NONE);
    s.exiting = 0;
    boost_good(&s, 10);
    boost_busy(&s, 100);
    CHECK(s.ons == 1);
    /* an exit path while boosted: off; without one: nothing; no pump step turns it on after it */
    boost_sim_init(&s, NX_BOOST_ALL);
    boost_good(&s, 10);
    CHECK(nx_boost_exit(&s.b) == NX_BOOST_ACT_NONE);
    boost_sim_init(&s, NX_BOOST_ALL);
    boost_good(&s, 10);
    boost_busy(&s, 100);
    CHECK(nx_boost_exit(&s.b) == NX_BOOST_ACT_OFF);
    nx_boost_done(&s.b, NX_BOOST_ACT_OFF, 1, s.t);
    CHECK(!nx_boost_holds(&s.b) && nx_boost_exit(&s.b) == NX_BOOST_ACT_NONE);
    boost_good(&s, 10);
    boost_busy(&s, 100);
    CHECK(s.ons == 1 && s.b.boosted_us > 0);
    return 0;
}

static int test_boost_failed(void)
{
    boost_sim s;
    /* a failed on: off for the rest of the run, nothing in place, one call */
    boost_sim_init(&s, NX_BOOST_ALL);
    s.fail = 99;
    boost_good(&s, 10);
    boost_busy(&s, 478);
    boost_good(&s, 10);
    boost_busy(&s, 478);
    CHECK(s.ons == 1 && !s.offs && s.b.off && !nx_boost_holds(&s.b) && !s.b.boosted && !s.b.boosted_us);
    CHECK(nx_boost_exit(&s.b) == NX_BOOST_ACT_NONE);
    /* a failed off: the battle clock no longer waits for it (holds 0); once more on the pump, then the exit path */
    boost_sim_init(&s, NX_BOOST_ALL);
    boost_good(&s, 10);
    boost_busy(&s, 100);
    CHECK(nx_boost_holds(&s.b));
    s.fail = 99;
    boost_good(&s, 30);
    CHECK(s.ons == 1 && s.offs == 2 && s.b.off && !nx_boost_holds(&s.b));
    CHECK(nx_boost_exit(&s.b) == NX_BOOST_ACT_OFF);
    /* the retry works: Normal is back, still off for the run */
    boost_sim_init(&s, NX_BOOST_ALL);
    boost_good(&s, 10);
    boost_busy(&s, 100);
    s.fail = 1;
    boost_good(&s, 10);
    boost_busy(&s, 478);
    CHECK(s.ons == 1 && s.offs == 2 && nx_boost_exit(&s.b) == NX_BOOST_ACT_NONE);
    return 0;
}

/* the length of each stall, boosted or not: from the tick the stalled frame began at to the tick of the first good drawn
 * frame, whatever the pump's timing, and the longest of the 5 frames after that */
static int test_boost_meter(void)
{
    boost_sim s;
    char line[200];
    boost_sim_init(&s, NX_BOOST_ALT);
    boost_good(&s, 10);
    /* stall 1, not boosted: an entry of 10 + 468, 75 and 123 ms, then 17 ms frames */
    s.scene = nx_boost_scene(1, 322, 3);
    uint64_t t0 = s.t;
    boost_frame(&s, 10, 468, 0, 0);
    boost_busy(&s, 75);
    boost_busy(&s, 123);
    boost_good(&s, 1);
    uint64_t len = s.t - t0;                     /* the first good frame's tick: 478 + 75 + 123 + 17 */
    CHECK(len == 693 * MS);
    boost_frame(&s, 0, 8, 22, 0);                /* the first of the five after */
    boost_good(&s, 3);
    CHECK(s.nrec == 0);                          /* not before the five are drawn */
    s.scene = nx_boost_scene(0, 322, 3);         /* what comes later is not what was loaded */
    boost_good(&s, 3);
    CHECK(s.nrec == 1 && s.rec[0].n == 1 && !s.rec[0].boosted && !s.rec[0].cut && !s.rec[0].capped);
    CHECK(s.rec[0].len_us == len && s.rec[0].gap_us == -1 && s.rec[0].after_n == 5 && s.rec[0].after_us == 30 * MS);
    CHECK(s.rec[0].mode == 1 && s.rec[0].battle == 322 && s.rec[0].k == 3);
    CHECK(nx_boost_stall_line(&s.rec[0], line, sizeof line) > 0);
    CHECK(!strcmp(line, "nx: load boost: stall 1: length 693.0 ms, not boosted, mode 1 battle 322 #3, gap -, after 5 max "
                        "30.0 ms"));
    CHECK(nx_boost_stall_line(&s.rec[0], line, 20) == 0);
    /* stall 2, boosted: shorter frames, the good one 50 ms long at the low GPU clock; the pump stuck on the card from
     * before the end until 4 frames after it. The same two ticks */
    s.scene = nx_boost_scene(1, 324, 4);
    const uint64_t prev = t0 + len;
    t0 = s.t;
    boost_frame(&s, 10, 268, 0, 0);
    boost_busy(&s, 70);
    s.pump_t = s.t + 42 * MS + 4 * 50 * MS;
    boost_frame(&s, 42, 8, 0, 0);
    len = s.t - t0;
    CHECK(len == 398 * MS);
    for (int i = 0; i < 8; i++) boost_frame(&s, 42, 8, 0, 0);
    CHECK(s.nrec == 2 && s.rec[1].n == 2 && s.rec[1].boosted && s.rec[1].len_us == len && s.rec[1].k == 4);
    CHECK(s.rec[1].gap_us == (int64_t)(t0 - prev) && s.rec[1].after_n == 5 && s.rec[1].after_us == 50 * MS);
    CHECK(nx_boost_stall_line(&s.rec[1], line, sizeof line) > 0 && HAS(line, "stall 2: length 398.0 ms, boosted, mode 1 "
          "battle 324 #4, gap ") && HAS(line, ", after 5 max 50.0 ms"));
    /* an entry in two: the middle frame good. The second begins at the tick the first ends at: gap 0, so that the two
     * lengths add up to the whole; the first is out as soon as the second ends, with the frames it had */
    boost_good(&s, 10);
    t0 = s.t;
    boost_busy(&s, 300);
    boost_busy(&s, 20);
    boost_busy(&s, 70);
    boost_good(&s, 8);
    CHECK(s.nrec == 4 && s.rec[2].n == 3 && s.rec[3].n == 4 && !s.rec[2].boosted && s.rec[3].boosted);
    CHECK(s.rec[2].len_us == 320 * MS && s.rec[3].gap_us == 0 && s.rec[3].len_us == 87 * MS);
    CHECK(s.rec[2].after_n == 2 && s.rec[2].after_us == 70 * MS && s.rec[3].after_n == 5);
    return 0;
}

static int test_boost_meter_ends(void)
{
    boost_sim s;
    char line[200];
    /* the cap ends the boost, not the stall: its length goes on to the good frame */
    boost_sim_init(&s, NX_BOOST_ALL);
    boost_good(&s, 10);
    boost_busy(&s, 5000);
    boost_busy(&s, 100);
    boost_good(&s, 1);
    boost_busy(&s, 200);                         /* and the next stall begins at that good frame's tick */
    boost_good(&s, 7);
    CHECK(s.nrec == 2 && s.rec[0].capped && s.rec[0].boosted && s.rec[0].len_us == 5117 * MS && !s.rec[1].capped);
    CHECK(s.rec[1].boosted && s.rec[1].gap_us == 0 && s.rec[1].len_us == 217 * MS);
    CHECK(nx_boost_stall_line(&s.rec[0], line, sizeof line) > 0 && HAS(line, " ms, boosted, at the cap, mode "));
    /* a movie, the focus lost, the teardown: no length, and none for the next gap */
    boost_sim_init(&s, NX_BOOST_ALL);
    boost_good(&s, 10);
    boost_busy(&s, 200);
    boost_frame(&s, 0, 66, 0, 1);
    CHECK(s.nrec == 1 && s.rec[0].cut && s.rec[0].boosted && s.rec[0].after_n == 0);
    CHECK(nx_boost_stall_line(&s.rec[0], line, sizeof line) > 0 && HAS(line, "stall 1: cut short, boosted, mode "));
    boost_good(&s, 5);
    boost_busy(&s, 200);
    boost_good(&s, 7);
    CHECK(s.nrec == 2 && !s.rec[1].cut && s.rec[1].gap_us == -1);
    boost_busy(&s, 200);
    boost_good(&s, 2);                           /* over, its five frames not yet drawn */
    boost_busy(&s, 200);
    s.exiting = 1;
    boost_busy(&s, 200);
    CHECK(s.nrec == 4 && !s.rec[2].cut && s.rec[2].after_n >= 1 && s.rec[3].cut);
    /* a boost that failed to come on: that stall is no measure of either arm */
    boost_sim_init(&s, NX_BOOST_ALL);
    s.fail = 1;
    boost_good(&s, 10);
    boost_busy(&s, 200);
    boost_good(&s, 10);
    CHECK(s.nrec == 1 && s.rec[0].cut && !s.rec[0].boosted);
    return 0;
}

/* the battle clock is set again after every off that worked, the retry of a failed one included, and only then */
static int test_boost_again(void)
{
    nx_boost b;
    nx_boost_init(&b, NX_BOOST_ALL);
    CHECK(!nx_boost_done(&b, NX_BOOST_ACT_NONE, 1, 1000 * MS));
    CHECK(!nx_boost_done(&b, NX_BOOST_ACT_ON, 1, 1000 * MS));
    CHECK(nx_boost_done(&b, NX_BOOST_ACT_OFF, 1, 1100 * MS));
    CHECK(!nx_boost_done(&b, NX_BOOST_ACT_ON, 1, 2000 * MS));
    CHECK(!nx_boost_done(&b, NX_BOOST_ACT_OFF, 0, 2100 * MS) && b.off);   /* still on: nothing to put back */
    CHECK(nx_boost_step(&b, 0, 0, 0, 2110 * MS) == NX_BOOST_ACT_OFF);
    CHECK(nx_boost_done(&b, NX_BOOST_ACT_OFF, 1, 2111 * MS));             /* the retry */
    CHECK(b.boosted_us == 200 * MS);
    nx_boost_init(&b, NX_BOOST_ALL);
    CHECK(!nx_boost_done(&b, NX_BOOST_ACT_ON, 0, 1000 * MS));
    return 0;
}

/* the word the pump publishes for the game thread: the boosted time so far, at any later moment */
static int test_boost_total(void)
{
    nx_boost b;
    nx_boost_init(&b, NX_BOOST_ALL);
    CHECK(nx_boost_total(nx_boost_word(&b), 900 * MS) == 0 && nx_boost_total(0, 900 * MS) == 0);
    nx_boost_done(&b, NX_BOOST_ACT_ON, 1, 1000 * MS);
    uint64_t w = nx_boost_word(&b);
    CHECK(nx_boost_total(w, 1000 * MS) == 0 && nx_boost_total(w, 1438 * MS) == 438 * MS);
    CHECK(nx_boost_total(w, 999 * MS) == 0);     /* a frame that ended just before it: none, not a wrap */
    nx_boost_done(&b, NX_BOOST_ACT_OFF, 1, 1700 * MS);
    w = nx_boost_word(&b);
    CHECK(nx_boost_total(w, 1700 * MS) == 700 * MS && nx_boost_total(w, 9000 * MS) == 700 * MS);
    nx_boost_done(&b, NX_BOOST_ACT_ON, 1, 10000 * MS);
    CHECK(nx_boost_total(nx_boost_word(&b), 10050 * MS) == 750 * MS);
    return 0;
}

/* the battle clock beside it: its changes wait while the boost holds, then the wanted configuration is set again */
static int test_boost_bclk(void)
{
    nx_bclk_apm s;
    nx_bclk_action a;
    char line[160], warn[256];
    uint64_t t = 10000000;
    /* the same configuration wanted after the boost: set again, once, and it counts as no change */
    nx_bclk_apm_init(&s, STOCK);
    bstep(&s, NX_BCLK_W_BATTLE, 1, 0, 0, t, 1);
    nx_bclk_apm_again(&s);
    a = bstep(&s, NX_BCLK_W_BATTLE, 1, 0, 0, t + 700 * MS, 1);
    CHECK(a.act == NX_BCLK_ACT_SET && a.conf == NX_BCLK_BATTLE_CONF && a.k == 1 && !strcmp(a.why, NX_BCLK_WHY_AGAIN));
    CHECK(s.set == NX_BCLK_BATTLE_CONF && bstep(&s, NX_BCLK_W_BATTLE, 1, 0, 0, t + 710 * MS, 1).act == NX_BCLK_ACT_NONE);
    /* at 460.8 MHz: its count and its seconds run on */
    bstep(&s, NX_BCLK_W_BOOST, 1, 0, 0, t + 1000 * MS, 1);
    nx_bclk_apm_again(&s);
    a = bstep(&s, NX_BCLK_W_BOOST, 1, 0, 0, t + 2000 * MS, 1);
    CHECK(a.act == NX_BCLK_ACT_SET && a.conf == NX_BCLK_BOOST_CONF);
    /* the battle left meanwhile: the wanted configuration (stock) is an ordinary change, and the only call */
    nx_bclk_apm_again(&s);
    a = bstep(&s, NX_BCLK_W_STOCK, 1, 0, 0, t + 3000 * MS, 1);
    CHECK(a.act == NX_BCLK_ACT_SET && a.conf == STOCK && !strcmp(a.why, "left") && s.set == STOCK);
    CHECK(nx_bclk_apm_take_line(&s, line, sizeof line, warn, sizeof warn) > 0 && HAS(line, "boosted 1 time(s), 2.0 s at 460.8 MHz"));
    CHECK(bstep(&s, NX_BCLK_W_STOCK, 1, 0, 0, t + 3010 * MS, 1).act == NX_BCLK_ACT_NONE);
    /* outside battles the wanted configuration is stock: set again too */
    nx_bclk_apm_again(&s);
    a = bstep(&s, NX_BCLK_W_STOCK, 1, 0, 0, t + 4000 * MS, 1);
    CHECK(a.act == NX_BCLK_ACT_SET && a.conf == STOCK && !strcmp(a.why, NX_BCLK_WHY_AGAIN) && !s.off);
    CHECK(nx_bclk_apm_take_line(&s, line, sizeof line, warn, sizeof warn) == 0);
    CHECK(bstep(&s, NX_BCLK_W_STOCK, 1, 0, 0, t + 4010 * MS, 1).act == NX_BCLK_ACT_NONE);
    /* a failed one turns the policy off, as any failed call; then stock once */
    bstep(&s, NX_BCLK_W_BATTLE, 2, 0, 0, t + 5000 * MS, 1);
    nx_bclk_apm_again(&s);
    a = bstep(&s, NX_BCLK_W_BATTLE, 2, 0, 0, t + 6000 * MS, 0);
    CHECK(a.conf == NX_BCLK_BATTLE_CONF && s.off);
    CHECK(!strcmp(bstep(&s, NX_BCLK_W_BATTLE, 2, 0, 0, t + 6010 * MS, 1).why, "off") && s.set == STOCK);
    nx_bclk_apm_again(&s);                       /* off, stock in place: nothing more is set */
    CHECK(bstep(&s, NX_BCLK_W_BATTLE, 3, 0, 0, t + 7000 * MS, 1).act == NX_BCLK_ACT_NONE);
    /* the teardown: only what is needed for stock */
    nx_bclk_apm_init(&s, STOCK);
    nx_bclk_apm_again(&s);
    CHECK(bstep(&s, NX_BCLK_W_STOCK, 0, 0, 1, t, 1).act == NX_BCLK_ACT_NONE);

    /* frames under a boost are not judged: no late frame, and the entry's grace is not used up by them */
    nx_bclk g;
    nx_bclk_init(&g, NX_BCLK_BOOST);
    nx_bclk_frame(&g, 1, 1, 1, t, -1);
    CHECK(bclk_frames(&g, 1, 1, &t, 100, 60, nx_bclk_late(0, 60000, 0, 55000)) == NX_BCLK_W_BATTLE);
    CHECK(!g.nlate && !g.judged && g.frames == 100);
    CHECK(bclk_frames(&g, 1, 1, &t, NX_BCLK_ENTRY_GRACE, 60, 1) == NX_BCLK_W_BATTLE && !g.nlate);
    CHECK(bclk_frames(&g, 1, 1, &t, NX_BCLK_BOOST_LATE, 60, 1) == NX_BCLK_W_BOOST);
    return 0;
}

int main(void)
{
    int fails = 0;
    fails += test_slots();
    fails += test_split();
    fails += test_res_io_lines();
    fails += test_wmesh_line();
    fails += test_terrain_line();
    fails += test_lit_line();
    fails += test_interp();
    fails += test_apm_tag();
    fails += test_window_fit();
    fails += test_sys_line();
    fails += test_pct_count();
    fails += test_apm_table();
    fails += test_apm_parse();
    fails += test_apm_battles();
    fails += test_apm_machine();
    fails += test_flip_split_present();
    fails += test_nofinish();
    fails += test_bufring();
    fails += test_hitch();
    fails += test_bclk_knob();
    fails += test_bclk_late();
    fails += test_bclk_frames();
    fails += test_bclk_pump();
    fails += test_boost_knob();
    fails += test_boost_rules();
    fails += test_boost_stall();
    fails += test_boost_undrawn();
    fails += test_boost_cap();
    fails += test_boost_alt();
    fails += test_boost_holds();
    fails += test_boost_blind();
    fails += test_boost_exit();
    fails += test_boost_failed();
    fails += test_boost_meter();
    fails += test_boost_meter_ends();
    fails += test_boost_again();
    fails += test_boost_total();
    fails += test_boost_bclk();
    if (fails) { fprintf(stderr, "test_nx_perf: %d failed\n", fails); return 1; }
    printf("test_nx_perf: all passed\n");
    return 0;
}
