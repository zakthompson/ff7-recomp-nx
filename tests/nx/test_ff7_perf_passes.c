/* FF7_GPU_PASSES and FF7_SCENE_FORMAT end to end on the host (src/host/ff7_perf.c with src/nx/nx_perf.c): the game thread names the views
 * of the frame it makes, the renderer's results arrive two frames later through the queue, and the window's lines book them to the mode
 * and the format of the frame they belong to. What must not show in the averages: a frame whose results were lost in a full queue, one
 * longer than any frame. And with both settings off, the line as it was. A clock of its own; the render thread's calls are made from this
 * thread. Built by tools/test_nx_pure.sh. */
#include "ff7_perf.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n%s\n", __FILE__, __LINE__, #c, text); return 1; } } while (0)
#define HAS(s, sub) (strstr((s), (sub)) != NULL)

void (*hle_read_probe)(int phase, uint32_t bytes);
uint64_t (*hle_open_probe)(uint64_t t0, const char *host, int ok);
int ff7_current_mode(void) { return 1; }
void ff7_current_scene(int *field, int *battle) { *field = 116; *battle = 324; }
uint32_t bgfx_nx_frame_num;
static uint64_t g_now = 1000000000;   /* ns */
uint64_t ff7r_perf_ticks(void) { return g_now; }

static char text[16384];
static uint64_t gpu = 5000000000ull;  /* the GPU's stamps, 614.4 MHz */
static uint64_t ticks(double ms) { return (uint64_t)(ms * 614400 + 0.5); }

static void pass(uint32_t frame, uint32_t view, double ms)
{
    ff7r_perf_gpu_view(frame, view, gpu, gpu + ticks(ms));
    gpu += ticks(ms);
}

/* a frame's end: its views were named before; then the render thread's results of the frame two before */
static uint32_t g_frame = 100;
static void frame(int mode, uint32_t prims)
{
    g_now += 16700000;
    ff7r_perf_frame(mode, g_now, 0, 0);
    const uint64_t t0 = g_now;
    g_now += 100000;
    bgfx_nx_frame_num = ++g_frame;
    ff7r_perf_bgfx s;
    memset(&s, 0, sizeof s);
    s.prims = prims;
    ff7r_perf_bgfx_frame(t0, &s);
}
static void views(void)
{
    FF7R_PASS(0, FF7R_PASS_SHADOW);
    FF7R_PASS(1, FF7R_PASS_SCENE);
    FF7R_PASS(2, FF7R_PASS_POST);
}
static void results(uint32_t f, double shadow, double scene, double post)
{
    pass(f, 0, shadow);
    pass(f, 1, scene);
    pass(f, 2, post);
    gpu += ticks(2);
}
static const char *window(void) { ff7r_perf_window_text(text, sizeof text); return text; }

int main(void)
{
    setenv("FF7_PERF", "1", 1);
    if (!ff7r_perf_init()) { fprintf(stderr, "FAIL: FF7_PERF=1 not on\n"); return 1; }
    /* both off: nothing new in the line, and a result that comes all the same is left alone */
    for (int i = 0; i < 4; i++) { views(); frame(1, 40000); results(g_frame, 1, 6, 4); }
    window();
    CHECK(HAS(text, "nx: perf: mode 1 n 3 ") && !HAS(text, "pass") && !HAS(text, "| scene") && !HAS(text, "prims"));

    ff7r_perf_passes_on();
    /* rgba16's turn, then rgb10a2's in the middle of the window: two lines, each frame's times under its own format though its results
     * come when the other's turn has begun */
    ff7r_perf_scene(1);
    for (int i = 0; i < 4; i++) { views(); frame(1, 40000); if (i >= 2) results(g_frame - 2, 1, 6, 4); }
    ff7r_perf_scene(2);
    for (int i = 0; i < 4; i++) { views(); frame(1, 42000); results(g_frame - 2, 1, i < 2 ? 6 : 3, 4); }
    results(g_frame - 1, 1, 3, 4);
    results(g_frame, 1, 3, 4);
    views(); frame(1, 42000);
    window();
    CHECK(HAS(text, "nx: perf: mode 1 n 4 ") && HAS(text, "nx: perf: mode 1 n 5 "));
    CHECK(HAS(text, " | scene rgba16 | pass n 4 shadow 1.00/1.00 scene 6.00/6.00 menu -/- post 4.00/4.00 over -/- other -/- sum 11.00 prims 40000\n"));
    CHECK(HAS(text, " | scene rgb10a2 | pass n 3 shadow 1.00/1.00 scene 3.00/3.00 menu -/- post 4.00/4.00 over -/- other -/- sum 8.00 prims 42000\n"));

    /* the queue is full (the game thread stands still in a load): the frames that lost results are not counted, the next ones are */
    ff7r_perf_scene(0);
    frame(1, 0);
    window();
    for (int i = 0; i < 6; i++) { views(); frame(1, 0); }
    const uint32_t last = g_frame;
    for (int i = 0; i < 400; i++) results(last - 5, 0.01, 0.01, 0.01);
    results(last - 4, 9, 99, 9);
    views(); frame(1, 0);
    results(last - 4, 9, 99, 9);          /* the rest of a frame that began in the full queue */
    results(last - 3, 1, 5, 4);
    /* a night's sleep inside a pass; after it all is well */
    results(last - 2, 1, 30000000, 4);
    results(last - 1, 1, 7, 4);
    results(last, 1, 5, 4);
    views(); frame(1, 0);
    window();
    CHECK(HAS(text, " | present - | pass n 2 shadow 1.00/1.00 scene 6.00/7.00 menu -/- post 4.00/4.00 over -/- other -/- sum 11.00 prims 0\n"));
    /* nothing measured: the renderer gave no results */
    frame(1, 10);
    window();
    CHECK(HAS(text, "| pass n 0 shadow -/- scene -/- menu -/- post -/- over -/- other -/- sum - prims 10\n"));
    printf("test_ff7_perf_passes: all passed\n");
    return 0;
}
