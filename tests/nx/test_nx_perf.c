/* FF7_PERF's pure aggregator (src/nx/nx_perf.c): mode slots, the frame split, the interpreter's top functions, the
 * lines' format and their fit, the sys line, the percentage helper. Built by tools/test_nx_pure.sh. */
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
    CHECK(HAS(buf, "| rt submit -/- flip -/- cmds -/- waitSubmit - | gpu 19.6/22.8 | draws 412"));
    CHECK(!HAS(buf, "apm"));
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
    nx_perf_io_add(&m->stat, 4100, 0);
    nx_perf_io_add(&m->extract, 120000, 1887437);   /* 1.8 MB */
    nx_perf_io_add(&m->read, 6000, 1u << 20);
    nx_perf_io_add(&m->read, 8000, 1258291);         /* 1.2 MB */
    nx_perf_io_add(&m->prog_rt, 2000, 0);
    nx_perf_io_add(&m->shader_rt, 1000, 100);
    char buf[2048];
    CHECK(nx_perf_mode_lines(&p, 0, buf, sizeof buf) > 0);
    CHECK(HAS(buf, "\nnx: perf: mode 0 res: tex+ 2 9.0MB 31ms (rt 12ms) upd 0 0.0MB 0ms prog+ 1 shader+ 1 3ms | io open 1 3.0ms "
                   "stat 1 4.1ms extract 1 1.8MB 120ms reads 2 2.2MB 14ms max 8ms decode 1 26ms\n"));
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
    CHECK(HAS(buf, "| draws - | apm 0x92220008\n"));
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
    CHECK(!strcmp(buf, "nx: perf: sys 1020/307/1331 MHz apm conf 0x00020003 handheld | cpu% game 61 render 74 main 2 feeder 9 | "
                       "idle% c0 18 c1 35 c2 88 | audio mix 1.3/2.4 ms per 10 ms block, underruns 0"));
    s.clk_mhz[1] = -1; s.apm_conf = 0; s.docked = -1; s.cpu_pct[1] = -1; s.idle_pct[0] = -1; s.underruns = 3;
    memset(&s.audio, 0, sizeof s.audio);
    CHECK(nx_perf_sys_line(&s, buf, sizeof buf) > 0);
    CHECK(!strcmp(buf, "nx: perf: sys 1020/-/1331 MHz apm conf - - | cpu% game 61 render - main 2 feeder 9 | "
                       "idle% c0 - c1 35 c2 88 | audio mix -/- ms per 10 ms block, underruns 3"));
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

int main(void)
{
    int fails = 0;
    fails += test_slots();
    fails += test_split();
    fails += test_res_io_lines();
    fails += test_interp();
    fails += test_apm_tag();
    fails += test_window_fit();
    fails += test_sys_line();
    fails += test_pct_count();
    fails += test_apm_table();
    fails += test_apm_parse();
    fails += test_apm_battles();
    fails += test_apm_machine();
    if (fails) { fprintf(stderr, "test_nx_perf: %d failed\n", fails); return 1; }
    printf("test_nx_perf: all passed\n");
    return 0;
}
