/* FF7_PERF's hitch lines end to end on the host (src/host/ff7_perf.c with src/nx/nx_perf.c): the game thread's nested
 * spans and their union, the file calls, the pairing of a game frame with the render frame bgfx made of it (the frame
 * number bgfx::frame returned, then the submit event's), the next render frames' maxima and the command split, a
 * render-only hitch, and a frame that is not one. And the pairing of a long bgfx.frame with the render stall it waited
 * on (fix round 1): the bgfx::frame that submits render frame N+1 waits for render frame N, and it lies in the
 * interval named N+2, whose hitch shows render frames N and N+1 as "prev". A clock of its own (FF7_PERF_TEST_CLOCK); the render thread's events
 * are sent from this thread. Built by tools/test_nx_pure.sh. */
#include "ff7_perf.h"
#include "ff7_path_index.h"
#include "ff7_pace.h"
#include "ff7_refresh.h"
#include "ff7_shown.h"
#include <stdio.h>
#include <sys/stat.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); return 1; } } while (0)
#define HAS(s, sub) (strstr((s), (sub)) != NULL)

/* what ff7_perf.c reaches: pcrecomp's probes, FFNx's mode and scene hooks, bgfx's frame number */
void (*hle_read_probe)(int phase, uint32_t bytes);
uint64_t (*hle_open_probe)(uint64_t t0, const char *host, int ok);
int ff7_current_mode(void) { return 1; }
void ff7_current_scene(int *field, int *battle) { *field = 116; *battle = 324; }
uint32_t bgfx_nx_frame_num;

static uint64_t g_now;   /* ns */
uint64_t ff7r_perf_ticks(void) { return g_now; }
static void at_ms(double ms) { g_now = (uint64_t)(ms * 1e6); }

static void bgfx_frame(double from_ms, double to_ms, uint32_t frame)
{
    at_ms(from_ms);
    const uint64_t t0 = g_now;
    at_ms(to_ms);
    bgfx_nx_frame_num = frame;
    ff7r_perf_bgfx s;
    memset(&s, 0, sizeof s);
    ff7r_perf_bgfx_frame(t0, &s);
}

/* render frame `frame`: its commands (one DestroyTexture of cmd_ms, then the texture update batch bgfx flushes after
 * the last command, upd_ms; none when 0), submit, then the flip that ends it */
static void render_frame_upd(uint32_t frame, double base_ms, double cmd_ms, double upd_ms, double submit_ms, double flip_ms)
{
    double t = base_ms;
    at_ms(t); ff7r_perf_bgfx_event(FF7R_PERF_RT_CMDS_BEGIN, 0, 0);
    ff7r_perf_bgfx_event(FF7R_PERF_RT_CMD_BEGIN, 30, 0);   /* bgfx CommandBuffer::DestroyTexture */
    t += cmd_ms; at_ms(t);
    ff7r_perf_bgfx_event(FF7R_PERF_RT_CMD_END, 30, 0);
    if (upd_ms > 0) {
        ff7r_perf_bgfx_event(FF7R_PERF_RT_UPD_BEGIN, 0, 0);
        t += upd_ms; at_ms(t);
        ff7r_perf_bgfx_event(FF7R_PERF_RT_UPD_END, 3, 4096);
    }
    ff7r_perf_bgfx_event(FF7R_PERF_RT_CMDS_END, 0, 0);
    ff7r_perf_bgfx_event(FF7R_PERF_RT_SUBMIT_BEGIN, frame, 0);
    t += submit_ms; at_ms(t);
    ff7r_perf_bgfx_event(FF7R_PERF_RT_SUBMIT_END, 0, 0);
    ff7r_perf_bgfx_event(FF7R_PERF_RT_FLIP_BEGIN, 0, 0);
    t += flip_ms; at_ms(t);
    ff7r_perf_bgfx_event(FF7R_PERF_RT_FLIP_END, 0, 0);
}
static void render_frame(uint32_t frame, double base_ms, double cmd_ms, double submit_ms, double flip_ms)
{
    render_frame_upd(frame, base_ms, cmd_ms, 0, submit_ms, flip_ms);
}

static char text[16384];
static const char *take(void)
{
    text[0] = 0;
    if (ff7r_perf_hitch_pending()) ff7r_perf_hitch_take(text, sizeof text);
    return text;
}

int main(void)
{
    char root[512];
    if (!getcwd(root, sizeof root)) return 1;
    setenv("FF7_PERF", "1", 1);
    at_ms(1000);
    if (!ff7r_perf_init()) { fprintf(stderr, "FAIL: FF7_PERF=1 not on\n"); return 1; }
    ff7r_perf_frame(1, g_now, 0, 0);   /* the first boundary */
    bgfx_frame(1000, 1001, 6);         /* bgfx.frame 1 ms in the interval */
    render_frame(6, 1001, 1, 2, 3);
    /* the freeze watcher's counters (S1c Task 27): a frame, a present, no round of the mixer yet; the mode */
    uint32_t beats[FF7R_BEAT_N], steps, steps0;
    int beat_mode;
    ff7r_perf_beats(beats, &steps0, &beat_mode);
    CHECK(beats[FF7R_BEAT_GAME] == 1 && beats[FF7R_BEAT_RENDER] == 1 && beats[FF7R_BEAT_MIXER] == 0 && beat_mode == 1);
    ff7r_perf_beat_mixer();
    ff7r_perf_undrawn();   /* a frame left out is one: the game goes on */
    ff7r_perf_beats(beats, &steps, &beat_mode);
    CHECK(beats[FF7R_BEAT_GAME] == 2 && beats[FF7R_BEAT_RENDER] == 1 && beats[FF7R_BEAT_MIXER] == 1 && steps == steps0);

    /* a 200 ms interval: an fopen (10 ms) holding its mapping (5 ms) holding a directory scan (3 ms); a read; a game
     * texture load (50 ms) holding a mod texture file (20 ms); the field file's decompression */
    char host[700];
    snprintf(host, sizeof host, "%s/direct/battle/rtaa.p", root);
    at_ms(1010); const uint64_t fopen0 = g_now;
    at_ms(1011); const uint64_t map0 = g_now;
    at_ms(1012); const uint64_t scan0 = g_now;
    at_ms(1015); ff7r_perf_scan(scan0, 0, ".", "DIRECT");
    at_ms(1016); ff7r_perf_open(map0, host, FF7R_PERF_OPEN_REL | FF7R_PERF_OPEN_MISSING);
    at_ms(1020); ff7r_perf_file(FF7R_PERF_FILE_FOPEN, fopen0, 0, host);
    /* S1c Task 3: an fopen the path index answered "missing" (counted as absent, not as an fopen), and the
     * index's listings in the interval (from its stats: a folder with a file, a folder and a symlink, which readdir
     * does not type, so one stat; then its sub-folder) */
    char pi_root[] = "/tmp/ff7_perf_hitch_XXXXXX";
    if (!mkdtemp(pi_root)) return 1;
    char p[600];
    snprintf(p, sizeof p, "%s/a", pi_root); mkdir(p, 0755);
    snprintf(p, sizeof p, "%s/f", pi_root); fclose(fopen(p, "w"));
    snprintf(p, sizeof p, "%s/l", pi_root); if (symlink("a", p) != 0) return 1;
    ff7_pathindex_init(1, pi_root, NULL);
    ff7r_perf_file(FF7R_PERF_FILE_ABSENT, g_now, 0, host);   /* from memory: no time of its own here */
    /* S1c Task 4: the game's CreateFileA of a file the index says is missing: pcrecomp's open probe told -1 (no fopen
     * tried) is an absent answer, not a failed fopen */
    hle_open_probe(hle_open_probe(0, NULL, 0), host, -1);
    CHECK(ff7_pathindex_lookup("a/x") == FF7PI_ABSENT);
    at_ms(1030); const uint64_t read0 = g_now;
    at_ms(1040); ff7r_perf_read(read0, 65536);
    at_ms(1050); const uint64_t texg0 = g_now;
    at_ms(1060); const uint64_t texm0 = g_now;
    at_ms(1080); ff7r_perf_tex(texm0, 1u << 20, 1);
    /* load steps: the fopen, the read, the texture; not a lookup answered from memory, a mapping or a scan */
    ff7r_perf_beats(beats, &steps, &beat_mode);
    CHECK(steps == steps0 + 3 && beats[FF7R_BEAT_GAME] == 2);
    at_ms(1100); ff7r_perf_tex_game(texg0);
    const uint64_t lz0 = g_now;
    at_ms(1110); ff7r_perf_lzss(lz0);
    ff7r_perf_tex_kept(2u << 20);                   /* FFNx nx-0024: two mod textures taken from the kept ones */
    ff7r_perf_tex_kept(1u << 20);
    ff7r_perf_tex_aside(5u << 20);
    at_ms(1200); ff7r_perf_frame(1, g_now, 0, 0);   /* ends the 200 ms interval */
    CHECK(!ff7r_perf_hitch_pending());
    bgfx_frame(1200, 1201, 7);                      /* it became render frame 7 */
    render_frame(7, 1201, 4, 9, 17);
    /* the next ten render frames, one per 16 ms boundary; frame 9 has a 398 ms command, and the bgfx::frame that
     * submits frame 10 waits 390 ms for it (bgfx's renderSemWait): that wait lies in the interval named 11 (406 ms).
     * Frame 9 also flushes a 2 ms texture update batch after its last command: cmds 400, upd's time 2 */
    double t = 1216;
    for (uint32_t f = 8; f <= 17; f++) {
        at_ms(t); ff7r_perf_frame(1, g_now, 0, 0);
        CHECK(!ff7r_perf_hitch_pending());   /* logged once the ten are in */
        const double wait = f == 10 ? 390 : 1;
        bgfx_frame(t, t + wait, f);
        render_frame_upd(f, t + wait, f == 9 ? 398 : 1, f == 9 ? 2 : 0, 2, f == 12 ? 25 : 3);
        t += f == 10 ? 406 : 16;
    }
    at_ms(t); ff7r_perf_frame(1, g_now, 0, 0);
    const char *h = take();
    CHECK(HAS(h, "nx: perf: hitch mode 1 field 116 battle 324 frame 200.0 ms | work 199.0 limit 0.0 bgfx.frame 1.0 | "
                 "timed 80.0 unattributed 119.0\n"));
    CHECK(HAS(h, "\nnx: perf: hitch files: fopen 1/10.0 (fail 1) stat 0/0.0 (fail 0) access 0/0.0 (fail 0) find 0/0.0 "
                 "(fail 0) scan 1/3.0 (fail 1) write 0/0.0 close 0/0.0 seek 0 absent 2 list 2/"));
    CHECK(HAS(h, " (untyped 1) | map 1/5.0 (rel 1/5.0, missing 1) | mod stat 0/0.0 extract 0/0.0/0.0 | pgen 0/0.0 pmem 0/0 | "
                 "reads 1/0.1/10.0 | lzss 1/10.0 | tex game 1/30.0 mod 1/1.0/20.0 (png 1/20.0) kept 2/3.0 | interp 0.0\n"));
    CHECK(!HAS(h, " absent ok ") && !HAS(h, " list ok "));   /* counted, never named */
    /* prev: render frame 6 (5 never came) */
    CHECK(HAS(h, "\nnx: perf: hitch rt: submit 9.0 cmds 4.0 flip 17.0 | prev 1 max submit 2.0 cmds 1.0 flip 3.0 | next 10 "
                 "max submit 9.0 cmds 400.0 flip 25.0 | cmds by type (+2): tex+ 0/0.0 upd 0/2.0 prog 0/0.0 buf 0/0.0 "
                 "tex- 1/398.0 fb 0/0.0 read 0/0.0 other 0/0.0\n"));
    CHECK(HAS(h, "\nnx: perf: hitch file 10.0 fopen fail direct/battle/rtaa.p\nnx: perf: hitch file 3.0 scan fail ./DIRECT"));
    CHECK(!HAS(h, "frame 16.0 ms"));   /* render frame 9's game frame: logged later, once its own next ten are in */
    CHECK(!HAS(h, "frame 406.0 ms"));
    /* render-only hitches: the 16 ms game frame of render frame 9 (a 398 ms command), and game frame 18 (its render
     * frame's submit 80 ms); and the 406 ms interval named 11, whose bgfx.frame waited on render frame 9 */
    for (uint32_t f = 18; f <= 30; f++, t += 16) {
        bgfx_frame(t, t + 1, f);
        render_frame(f, t + 1, 1, f == 18 ? 80 : 2, 3);
        at_ms(t + 16); ff7r_perf_frame(1, g_now, 0, 0);
    }
    h = take();
    CHECK(HAS(h, "nx: perf: hitch mode 1 field 116 battle 324 frame 16.0 ms | work 15.0 limit 0.0 bgfx.frame 1.0 | "
                 "timed 0.0 unattributed 15.0\n"));
    CHECK(HAS(h, "\nnx: perf: hitch rt: submit 2.0 cmds 400.0 flip 3.0 | prev 2 max submit 9.0 cmds 4.0 flip 17.0 | next 10 "
                 "max submit 80.0 cmds 400.0 flip 25.0 | cmds by type (+0): tex+ 0/0.0 upd 0/2.0 prog 0/0.0 buf 0/0.0 "
                 "tex- 1/398.0 "));
    /* the pairing: the 390 ms wait sits next to render frame 9's 398 ms command, two before its own (-2) */
    const char *w = strstr(h, "nx: perf: hitch mode 1 field 116 battle 324 frame 406.0 ms | work 16.0 limit 0.0 "
                              "bgfx.frame 390.0 | timed 0.0 unattributed 16.0\n");
    CHECK(w);
    static const char want_rt[] = "\nnx: perf: hitch rt: submit 2.0 cmds 1.0 flip 3.0 | prev 2 max submit 2.0 cmds 400.0 "
                                  "flip 3.0 | next 10 max submit 80.0 cmds 1.0 flip 25.0 | cmds by type (-2): tex+ 0/0.0 "
                                  "upd 0/2.0 prog 0/0.0 buf 0/0.0 tex- 1/398.0 ";
    const char *wrt = strstr(w, "\nnx: perf: hitch rt: ");   /* the 406 ms hitch's own rt line, the first after it */
    CHECK(wrt && !strncmp(wrt, want_rt, sizeof want_rt - 1));
    CHECK(HAS(h, "\nnx: perf: hitch rt: submit 80.0 cmds 1.0 flip 3.0 | prev 2 max submit 2.0 cmds 1.0 flip 3.0 | next 10 "
                 "max submit 80.0 cmds 1.0 flip 3.0 | "));
    CHECK(!HAS(h, "frame 200.0"));
    /* nothing over 50 ms: no line */
    for (uint32_t f = 31; f <= 45; f++, t += 16) {
        bgfx_frame(t, t + 1, f);
        render_frame(f, t + 1, 1, 2, 3);
        at_ms(t + 16); ff7r_perf_frame(1, g_now, 0, 0);
    }
    CHECK(!ff7r_perf_hitch_pending());
    /* S1c Task 18: a battle's .p regeneration (pgen, 250 ms) holding a generated file served from memory (pmem create,
     * then read), its writes and its close (timed, named among the slowest), and seeks (counted only); the span
     * holds them, so the timed union is pgen's 250 ms */
    {
        const uint32_t f = 46;
        at_ms(t + 10); const uint64_t gen0 = g_now;
        ff7r_perf_pmem(0);
        at_ms(t + 20); const uint64_t w0 = g_now;
        at_ms(t + 21); ff7r_perf_file(FF7R_PERF_FILE_WRITE, w0, 1, "TF2D.P");
        const uint64_t w1 = g_now;
        at_ms(t + 23); ff7r_perf_file(FF7R_PERF_FILE_WRITE, w1, 1, "TF2D.P");
        for (int k = 0; k < 3; k++) ff7r_perf_seek();
        at_ms(t + 30); const uint64_t c0 = g_now;
        at_ms(t + 70); ff7r_perf_file(FF7R_PERF_FILE_CLOSE, c0, 1, "TF2D.P");
        ff7r_perf_pmem(1);
        at_ms(t + 260); ff7r_perf_pgen(gen0);
        t += 300;
        at_ms(t); ff7r_perf_frame(1, g_now, 0, 0);
        bgfx_frame(t, t + 1, f);
        render_frame(f, t + 1, 1, 2, 3);
        for (uint32_t g = f + 1; g <= f + 11; g++) {
            t += 16;
            at_ms(t); ff7r_perf_frame(1, g_now, 0, 0);
            bgfx_frame(t, t + 1, g);
            render_frame(g, t + 1, 1, 2, 3);
        }
        t += 16;
        at_ms(t); ff7r_perf_frame(1, g_now, 0, 0);
        h = take();
        CHECK(HAS(h, "frame 300.0 ms | work 300.0 limit 0.0 bgfx.frame 0.0 | timed 250.0 unattributed 50.0\n") ||
              HAS(h, "frame 300.0 ms | work 299.0 limit 0.0 bgfx.frame 1.0 | timed 250.0 unattributed 49.0\n"));
        CHECK(HAS(h, " scan 0/0.0 (fail 0) write 2/3.0 close 1/40.0 seek 3 absent 0 list 0/0.0 (untyped 0) | "));
        CHECK(HAS(h, " | pgen 1/250.0 pmem 1/1 | reads 0/0.0/0.0 | "));
        CHECK(HAS(h, "\nnx: perf: hitch file 40.0 close ok TF2D.P"));
        CHECK(HAS(h, "\nnx: perf: hitch file 2.0 write ok TF2D.P") && !HAS(h, " seek ok "));
    }
    /* bgfx nx-0008: a frame's transient buffer updates (events 22, 23; end: a buffers made, b their bytes) reach the
     * window's res line as "tbuf+ N MB ms": here a stock-like pair (2 made, 8 MB, 3 ms of updates) and a ring's update
     * (none made, 0.5 ms); the update without its begin is dropped */
    {
        char win[8192];
        ff7r_perf_bgfx_event(FF7R_PERF_RT_TBUF_END, 7, 7);   /* no begin: dropped */
        at_ms(t); ff7r_perf_bgfx_event(FF7R_PERF_RT_TBUF_BEGIN, 0, 0);
        at_ms(t + 2); ff7r_perf_bgfx_event(FF7R_PERF_RT_TBUF_END, 1, 6u << 20);
        at_ms(t + 2); ff7r_perf_bgfx_event(FF7R_PERF_RT_TBUF_BEGIN, 0, 0);
        at_ms(t + 3); ff7r_perf_bgfx_event(FF7R_PERF_RT_TBUF_END, 1, 2u << 20);
        at_ms(t + 3); ff7r_perf_bgfx_event(FF7R_PERF_RT_TBUF_BEGIN, 0, 0);
        at_ms(t + 3.5); ff7r_perf_bgfx_event(FF7R_PERF_RT_TBUF_END, 0, 0);
        CHECK(ff7r_perf_window_text(win, sizeof win) > 0);
        CHECK(HAS(win, " | tbuf+ 2 8.0MB 3.5ms") || HAS(win, " | tbuf+ 2 8.0MB 3.4ms"));
        CHECK(ff7r_perf_window_text(win, sizeof win) >= 0 && !HAS(win, "tbuf+"));   /* taken: the next window has none */
    }
    /* S1c Task 32: the OpenGL driver's buffers, out of the pool, made and deleted, each by its own time; a call that began
     * while perf was off (t0 0) is dropped */
    {
        char win[8192];
        at_ms(t + 4); uint64_t t0 = ff7r_perf_bo_begin();
        at_ms(t + 5); ff7r_perf_bo(FF7R_PERF_BO_MISS, t0, 1u << 20); t0 = ff7r_perf_bo_begin();
        at_ms(t + 5.5); ff7r_perf_bo(FF7R_PERF_BO_HIT, t0, 2u << 20); t0 = ff7r_perf_bo_begin();
        at_ms(t + 7.5); ff7r_perf_bo(FF7R_PERF_BO_DEL, t0, 0);
        ff7r_perf_bo(FF7R_PERF_BO_DEL, 0, 0);
        CHECK(ff7r_perf_window_text(win, sizeof win) > 0);
        CHECK(HAS(win, " | bo hit 1 2.0MB 0.5ms made 1 1.0MB 1.0ms del 1 2.0ms\n") || HAS(win, " | bo hit 1 2.0MB 0.5ms made 1 1.0MB 1.0ms del 1 1.9ms\n"));
        CHECK(ff7r_perf_window_text(win, sizeof win) >= 0 && !HAS(win, " | bo hit"));
    }
    /* S1c Task 33 (FFNx nx-0032, bgfx nx-0009): a load frame that waits for its texture uploads. The wait comes after the
     * bgfx::frame that sent it: it is added to the load's own frame, and the next frame begins after it. The empty render
     * frame sent for the wait is never presented: it is known, with nothing in it, so the hitch does not wait for it.
     * The glFinish (events 24, 25) runs inside the load's submit. */
    for (int again = 0; again < 2; again++) {   /* second time: a frame that is no hitch but for the wait */
        const double load = again ? 45 - 16 : 200;   /* t is 16 ms past the last frame then */
        t += load;
        const uint32_t f = 100 + 40u * (uint32_t)again;
        at_ms(t); ff7r_perf_frame(1, g_now, 0, 0);
        bgfx_frame(t, t + 1, f);
        at_ms(t + 1); ff7r_perf_bgfx_event(FF7R_PERF_RT_CMDS_BEGIN, 0, 0);
        ff7r_perf_bgfx_event(FF7R_PERF_RT_CMD_BEGIN, 11, 0);   /* bgfx CommandBuffer::CreateTexture */
        at_ms(t + 41); ff7r_perf_bgfx_event(FF7R_PERF_RT_CMD_END, 11, 0);
        ff7r_perf_bgfx_event(FF7R_PERF_RT_CMDS_END, 0, 0);
        ff7r_perf_bgfx_event(FF7R_PERF_RT_SUBMIT_BEGIN, f, 0);
        ff7r_perf_bgfx_event(FF7R_PERF_RT_DRAIN_BEGIN, 0, 0);
        at_ms(t + 45); ff7r_perf_bgfx_event(FF7R_PERF_RT_DRAIN_END, 0, 0);
        at_ms(t + 50); ff7r_perf_bgfx_event(FF7R_PERF_RT_SUBMIT_END, 0, 0);
        at_ms(t + 51);
        bgfx_nx_frame_num = f + 1;                             /* the empty frame's number */
        ff7r_perf_drain(50 * 1000000ull, 25, 18u << 20);
        ff7r_perf_bgfx_event(FF7R_PERF_RT_FLIP_BEGIN, 0, 0);   /* the load is presented */
        at_ms(t + 52); ff7r_perf_bgfx_event(FF7R_PERF_RT_FLIP_END, 0, 0);
        ff7r_perf_bgfx_event(FF7R_PERF_RT_CMDS_BEGIN, 0, 0);
        ff7r_perf_bgfx_event(FF7R_PERF_RT_CMDS_END, 0, 0);
        ff7r_perf_bgfx_event(FF7R_PERF_RT_SUBMIT_BEGIN, f + 1, 0);
        ff7r_perf_bgfx_event(FF7R_PERF_RT_SUBMIT_END, 0, 0);
        t += 51 + 16;                                          /* the next frame: 16 ms after the wait's end, and 1 before it */
        for (uint32_t g = f + 2; g <= f + 13; g++, t += 16) {
            CHECK(g > f + 11 || !ff7r_perf_hitch_pending());   /* the empty one counts among its next ten */
            at_ms(t); ff7r_perf_frame(1, g_now, 0, 0);
            bgfx_frame(t, t + 1, g);
            render_frame(g, t + 1, 1, 2, 3);
        }
        h = take();
        CHECK(HAS(h, again ? "frame 95.0 ms | work 44.0 limit 0.0 bgfx.frame 1.0 | timed 0.0 unattributed 44.0 | drain 25/18.0/50.0 finish 4.0\n"
                           : "frame 250.0 ms | work 200.0 limit 0.0 bgfx.frame 0.0 | timed 0.0 unattributed 200.0 | drain 25/18.0/50.0 finish 4.0\n"));
        CHECK(HAS(h, "hitch rt: submit 9.0 cmds 40.0 flip 1.0 | prev ") && HAS(h, " | next 10 max submit 9.0 cmds 40.0 flip 3.0 | cmds by type (+0): tex+ 1/40.0 "));
        CHECK(strstr(h, "hitch mode") && !strstr(strstr(h, "hitch mode") + 1, "hitch mode"));   /* the frame after it is none */
    }
    /* S1c Task 34: a field's frame split. Two undrawn frames between two drawn ones: each one's work is the time since the
     * frame before it, drawn or not, less the limiter's wait and bgfx::frame in it. In a model's call, FFNx's draws are taken
     * out; outside of one they are nobody's */
    {
        static char w[16384];
        t += 100;
        at_ms(t); ff7r_perf_frame(0, g_now, 0, 0);
        ff7r_perf_window_text(w, sizeof w);              /* the windows so far, emptied */
        bgfx_frame(t, t + 2, 9000);
        at_ms(t + 5); ff7r_perf_limit_begin();
        at_ms(t + 8); ff7r_perf_limit_end();
        CHECK(ff7r_perf_part_begin() == 0);
        const uint64_t tile0 = g_now;
        at_ms(t + 10); ff7r_perf_field_tiles(tile0, 1500);
        const uint64_t m0 = ff7r_perf_model_begin();
        for (int k = 0; k < 4; k++) {
            at_ms(t + 10.5 + k); const uint64_t p0 = ff7r_perf_part_begin();
            CHECK(p0 && ff7r_perf_part_begin() == 0);    /* a draw inside a draw: the outer one's */
            ff7r_perf_part_end(0);
            at_ms(t + 11 + k); ff7r_perf_part_end(p0);
        }
        ff7r_perf_model_end(m0);                         /* 4 ms, 2 of them draws */
        ff7r_perf_native(1);
        at_ms(t + 15); ff7r_perf_undrawn();              /* 15 - 2 (bgfx::frame) - 3 (the limiter) = 10 */
        at_ms(t + 17); ff7r_perf_limit_begin();
        at_ms(t + 18); ff7r_perf_limit_end();
        at_ms(t + 24); ff7r_perf_undrawn();              /* 9 - 1 = 8 */
        at_ms(t + 40); ff7r_perf_frame(0, g_now, 0, 0);  /* the drawn one: not an undrawn frame's work */
        at_ms(t + 41); ff7r_perf_undrawn();              /* 1 */
        at_ms(t + 56); ff7r_perf_frame(0, g_now, 0, 0);
        CHECK(ff7r_perf_window_text(w, sizeof w) > 0);
        CHECK(HAS(w, "mode 0 n 2 undrawn 3 | work "));
        CHECK(HAS(w, "| field tiles 300 0.4 models 0/1 0.4 draw 0.4 undrawn 6.3 | native on\n"));   /* over 5 game frames */
    }
    /* S1c Tasks 37 and 38, from end to end without FF7_PACE: bgfx's two calls, the pump's two clocks, the limiter's pace. 100 frames of 60
     * FPS, queued 4 ms after a refresh, the GPU done 9 ms later; one takes 8 ms more, and the results come two frames late */
    {
        static char w[16384];
        const double f = 1000.0 / 60.0;
        const uint64_t gpu0 = 1ull << 50;
        t += 1000;
        const double t0 = t;
        uint32_t n = 0;
        double ends[8] = { 0 };
        for (int on = 0; on < 3; on++) {                 /* without a clock nothing is counted, and nothing said; nor without the GPU's */
            const ff7_rf_clock k = { FF7_RF_GOOD, 0, (uint64_t)(t0 * 1e6), f * 1e6 };
            const ff7_rf_gpu g = { FF7_RF_GPU_READ, (uint64_t)(t0 * 1e6), gpu0 };
            if (on) ff7r_refresh_put(&k);
            if (on == 2) ff7r_gpu_clock_put(&g);
            at_ms(t); ff7r_perf_frame(2, g_now, 0, 0);
            ff7r_perf_window_text(w, sizeof w);
            CHECK(!HAS(w, "shown"));
            for (int i = 0; i < 102; i++, n++) {
                at_ms(t + 0.2); ff7r_shown_pictures();
                at_ms(t + 0.5); ff7r_refresh_pace(1, 0);
                at_ms(t + 1); ff7r_perf_frame(2, g_now, 0, 0);
                if (n >= 2) ff7r_gpu_done(n - 2, gpu0 + (uint64_t)((ends[(n - 2) % 8] - 9.3 - t0) * 32e6), gpu0 + (uint64_t)((ends[(n - 2) % 8] - t0) * 32e6));
                ff7r_perf_bgfx_event(FF7R_PERF_RT_SWAP_BEGIN, 0, 0);
                at_ms(t + 4); ff7r_queue_stamp(n, i == 70);
                ff7r_perf_bgfx_event(FF7R_PERF_RT_SWAP_END, 1, 0);
                ends[n % 8] = t + 13 + (i == 50 ? 8 : 0);
                t += f;
            }
            const unsigned before = ff7r_perf_windows();
            CHECK(ff7r_perf_window_text(w, sizeof w) > 0 && ff7r_perf_windows() == before + 1);
            if (on < 2) CHECK(!HAS(w, "shown"));
        }
        /* all but the first two; the two results still out stand against the second round's last two */
        CHECK(HAS(w, "| shown ok 98 repeat 1 lost 1 room 3.8/3.7 early 12.9/4.3 queue 4.0 start -0.2 two 1 gpu late 1\n"));
        /* frames without the limiter (the quick menu holds the game): not counted */
        ff7r_shown_pictures();
        ff7r_perf_window_text(w, sizeof w);
        for (int i = 0; i < 20; i++, t += f, n++) {
            at_ms(t + 1); ff7r_perf_frame(2, g_now, 0, 0);
            ff7r_gpu_done(n - 2, 1, 2);
            at_ms(t + 4); ff7r_queue_stamp(n, 0);
            ff7r_shown_pictures();
        }
        CHECK(ff7r_perf_window_text(w, sizeof w) > 0 && !HAS(w, "shown"));

        /* with FF7_PACE on its line for a minute says how long a picture took: bgfx's number, known after bgfx::frame, ties the limiter's end to
         * the picture whose times come two frames later. Queued 4 ms after a refresh, the GPU done 9 later: seen 16.2 after the limiter let go */
        FILE *said = tmpfile();
        const int err = dup(2);
        CHECK(said && err >= 0 && dup2(fileno(said), 2) == 2);
        ff7r_pace_set(1, 60);
        for (int i = 0; i < 61 * 60; i++, t += f, n++) {
            at_ms(t + 0.2); ff7r_shown_pictures(); ff7r_pace_shift(1, 1);
            at_ms(t + 0.5); ff7r_refresh_pace(1, 0); ff7r_pace_waited(g_now, 0);
            at_ms(t + 1); ff7r_perf_frame(2, g_now, 0, 0);
            if (i >= 2) ff7r_gpu_done(n - 2, gpu0 + (uint64_t)((ends[(n - 2) % 8] - 9.3 - t0) * 32e6), gpu0 + (uint64_t)((ends[(n - 2) % 8] - t0) * 32e6));
            bgfx_frame(t + 1.1, t + 1.2, n);
            at_ms(t + 4); ff7r_queue_stamp(n, 0);
            ends[n % 8] = t + 13;
        }
        ff7r_pace_set(0, 0);
        fflush(stderr);
        dup2(err, 2);
        close(err);
        rewind(said);
        double seen = 0;
        while (fgets(w, sizeof w, said)) sscanf(w, "[pace] 60 s: a picture is seen %lf ms after its frame began;", &seen);
        fclose(said);
        CHECK(seen > 16.1 && seen < 16.3);
    }
    ff7_pathindex_init(0, pi_root, NULL);
    const char *const made[] = { "l", "f", "a" };
    for (int k = 0; k < 3; k++) { snprintf(p, sizeof p, "%s/%s", pi_root, made[k]); remove(p); }
    rmdir(pi_root);
    printf("test_ff7_perf_hitch: all passed\n");
    return 0;
}
