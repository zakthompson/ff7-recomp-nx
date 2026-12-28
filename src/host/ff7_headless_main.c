/*
 * ff7_headless_main.c - the bring-up runner: boots the lifted game with no display.
 * The run ends at the first gap (a named STOP); that gap is the next thing to implement.
 *
 * usage: ff7_headless <game dir containing ff7_en.exe and data/>
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef __APPLE__
#include <mach/mach.h>
#endif
#include "ff7_boot.h"
#include "ff7_pad_common.h"
#include "ff7_savestate.h"
#include "ff7_perf.h"

/* No display: FFNx's renderer runs bgfx's Noop backend on a nominal 1280x720 surface. FF7_TEST_DOCK_FRAMES=N makes it 1920x1080 and back every
 * N frames, as a dock and an undock do on Switch 1. */
void *ff7_platform_window(int *width, int *height) {
    static int every = -1;
    static unsigned calls;
    if (every < 0) { const char *e = getenv("FF7_TEST_DOCK_FRAMES"); every = e ? atoi(e) : 0; }
    const int docked = every > 0 && (calls++ / (unsigned)every) % 2;
    if (width) *width = docked ? 1920 : 1280;
    if (height) *height = docked ? 1080 : 720;
    return NULL;
}

/* FFNx.log's lines are written every 5 s in play, as on the console (src/ffnx_port/ffnx_boot.cpp; absent without FFNx). */
extern void ffnx_applog_play(int on) __attribute__((weak));
static void teardown_begin(void) { if (ffnx_applog_play) ffnx_applog_play(0); }
/* What FFNx has logged in a --m3 run: tools/run_headless_mac.sh compares it with FFNx.log. Here, not in the fixture's own exit: a run
 * can also leave by the quick menu's Quit, and every way out goes through the teardown. */
extern size_t ff7r_log_bytes(void) __attribute__((weak));   /* src/ffnx_port/test_m3.cpp; 0 when no script runs */
static void teardown_end(void) {
    const size_t n = ff7r_log_bytes ? ff7r_log_bytes() : 0;
    if (n) fprintf(stderr, "[m3-test] FFNx.log: %zu bytes logged\n", n);
}

/* Once per drawn frame (FFNx Renderer::ff7rFrame): FF7_PERF=1's 5 s windows go to stderr here (src/host/ff7_perf.h). */
void *ff7_platform_frame_window(void) {
    if (ffnx_applog_play) ffnx_applog_play(1);
    ff7r_perf_headless_frame();
    return NULL;
}

void ff7_platform_frame_waited(uint64_t ticks) { (void)ticks; }

void *ff7_platform_companion_window(int *width, int *height) {
    if (width) *width = 0;
    if (height) *height = 0;
    return NULL;
}

int ff7_platform_keyboard_state(unsigned char keys[256]) {
    for (int i = 0; i < 256; i++) keys[i] = 0;
    return 0;
}

/* The M3 fixture's hand on the controller (src/ffnx_port/test_m3.cpp): what a player holds, as the hardware would say it. */
static ff7_pad_state g_hand;
void ff7_test_hand(const ff7_pad_state *st) { g_hand = *st; }
/* `fn` runs once, at the next read of the pad in which auto battle has a button down, before the game sees that button: such a
 * press is over as soon as the game took it, so no frame of the fixture falls into it. */
extern unsigned short ff7_bm_pressed(void) __attribute__((weak));   /* src/ffnx_port/battle_menu.cpp */
static void (*g_at_press)(void);
void ff7_test_at_press(void (*fn)(void)) { g_at_press = fn; }

/* Pad 0 is a controller nobody holds (but for the hand above): it carries only the presses injected for the player
 * (src/ffnx_port/test_title.cpp, quickboot.cpp), finished as on Android and the Switch
 * (src/host/ff7_pad_common.c: the game's button mapping applied). */
int ff7_platform_pad_state(unsigned index, ff7_pad_state *out) {
    if (index != 0) return 0;
    if (g_at_press && ff7_bm_pressed && ff7_bm_pressed()) {
        void (*const fn)(void) = g_at_press;
        g_at_press = NULL;
        fn();
    }
    *out = g_hand;
    ff7_pad_finish(out, 0);
    return 1;
}
void ff7_platform_pad_rumble(unsigned index, unsigned short l, unsigned short r) { (void)index; (void)l; (void)r; }
void ff7_platform_pad_inject(unsigned short buttons) { ff7_pad_set_inject(buttons); }
float ff7r_display_hz = 0.0f;   /* src/ffnx_port/boosters.cpp: no screen here */
/* The player's own buttons: the fixture's hand, as on the Switch (an injected press is not the player's, and quickboot.cpp
 * stops at the player's first press). */
int ff7_platform_pad_buttons(void) { return ff7_pad_captured() ? 0 : g_hand.buttons; }
void ff7_platform_pad_autofire(int on) { ff7_pad_set_autofire(on); }
void ff7_platform_rumble(int amplitude, int ms) { (void)amplitude; (void)ms; }
/* The Mac has no "free heap": the process's physical footprint stands in for the used heap, the task's thread count for
 * the threads. */
void ff7_platform_stats(int *heap_free_mb, int *heap_used_mb, int *threads) {
    *heap_free_mb = -1;
    *heap_used_mb = -1;
    *threads = -1;
#ifdef __APPLE__
    task_vm_info_data_t vi;
    mach_msg_type_number_t n = TASK_VM_INFO_COUNT;
    if (task_info(mach_task_self(), TASK_VM_INFO, (task_info_t)&vi, &n) == KERN_SUCCESS) *heap_used_mb = (int)(vi.phys_footprint >> 20);
    thread_act_array_t list;
    mach_msg_type_number_t cnt;
    if (task_threads(mach_task_self(), &list, &cnt) == KERN_SUCCESS) {
        *threads = (int)cnt;
        for (mach_msg_type_number_t i = 0; i < cnt; i++) mach_port_deallocate(mach_task_self(), list[i]);
        vm_deallocate(mach_task_self(), (vm_address_t)list, cnt * sizeof *list);
    }
#endif
}

/* FF7_TEST_HEAP_MB: a heap of that size for the tests of what gives memory back; the physical footprint is its used part. */
int64_t ff7_platform_mem_free(int64_t enough) {
    (void)enough;
    const char *e = getenv("FF7_TEST_HEAP_MB");
    if (!e || !*e) return -1;
#ifdef __APPLE__
    task_vm_info_data_t vi;
    mach_msg_type_number_t n = TASK_VM_INFO_COUNT;
    if (task_info(mach_task_self(), TASK_VM_INFO, (task_info_t)&vi, &n) == KERN_SUCCESS) {
        const int64_t left = ((int64_t)atoi(e) << 20) - (int64_t)vi.phys_footprint;
        return left > 0 ? left : 0;
    }
#endif
    return -1;
}

/* No launcher and no hbmenu here: the quick menu's Quit says where it would go, then exits as before. */
void ff7_platform_exit_to(int target) {
    if (target == FF7_EXIT_TO_LAUNCHER || target == FF7_EXIT_TO_HBMENU)
        fprintf(stderr, "[ff7] exit to %s (headless: exit only)\n", target == FF7_EXIT_TO_LAUNCHER ? "launcher" : "hbmenu");
    else
        fprintf(stderr, "[ff7] exit to an unknown target %d (headless: exit only)\n", target);
}

int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "usage: %s <game dir>\n", argv[0]);
        return 64;
    }
    setvbuf(stdout, NULL, _IONBF, 0);
    setvbuf(stderr, NULL, _IONBF, 0);
    /* save states measure the host stack's depth from here, not from the stack's top (which holds
     * argv and the environment): a state loads in a run started with other arguments */
    ff7_savestate_set_stack_top(__builtin_frame_address(0));
    ff7_teardown_set_watch(teardown_begin, teardown_end);
    return ff7_boot_and_run(argv[1]);
}
