/* ff7_boot.h - boot the lifted game; see ff7_boot.c. */
#ifndef FF7_BOOT_H
#define FF7_BOOT_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

/* chdir to game_dir, set up guest memory and shims, map ff7_en.exe and run its lifted
 * entry on this thread. Returns the guest exit code or, when the boot failed before the
 * entry ran, one of the host codes below (ff7_boot_game_started tells the two apart). */
int ff7_boot_and_run(const char *game_dir);

#define FF7_BOOT_ERR_GAME_DIR 66   /* chdir to game_dir failed */
#define FF7_BOOT_ERR_MEMORY 70     /* the guest window, the game's arena or its VirtualAlloc region */
#define FF7_BOOT_ERR_EXE 71        /* ff7_en.exe could not be mapped */
#define FF7_BOOT_ERR_FFNX 72       /* FFNx refused the exe (DllMain: not a version it knows; see FFNx.log) */

/* 1 once ff7_boot_and_run has called the game's lifted entry (its return value is then the
 * game's), 0 before: a return with 0 here is a host code above. */
int ff7_boot_game_started(void);

/* The orderly end of the engine's host threads, before the process exits on a path that skips the game's own
 * shutdown (test_title's exit; on the Switch every exit from the game thread and the game's return: src/nx/nx_exit.c,
 * M2-R34). On the engine (game) thread: the audio output closes (its thread joined), then FFNx stops its multimedia
 * timers (joined, at most 1 s) and runs its cleanup once (ff7sound.cfg, the audio engine, the renderer:
 * bgfx::shutdown joins bgfx's render thread). Once per process; later calls return at once. why goes to the log. */
void ff7_teardown(const char *why);

/* The platform's watch over ff7_teardown (the Switch: nx_main's pump ends the process when a teardown runs too
 * long, M2-R34): begin is called before its first step and end after its last, on every path into it (test_title's
 * own call included). Set once at start, before the game thread runs; NULL (the default) watches nothing. */
void ff7_teardown_set_watch(void (*begin)(void), void (*end)(void));

/* The display the renderer draws into. The Android app provides it (ANativeWindow);
 * the headless runner has none and gets NULL. */
void *ff7_platform_window(int *width, int *height);

/* The renderer, once a frame before presenting: the window to draw into now. While the app
 * has no surface (the device asleep, the app in the background) it waits for one, with the
 * game's sound paused. The headless runner returns NULL at once. */
void *ff7_platform_frame_window(void);

/* The renderer, after a frame it has sent: it then waited `ticks` (ff7r_perf_ticks) for the load's texture uploads
 * (FF7_GL_LOAD_DRAIN). The Switch's frame log counts them to that frame; the headless runner has no such log. */
void ff7_platform_frame_waited(uint64_t ticks);

/* The second (companion) screen -- the AYN Thor's bottom display -- or NULL if the device
 * has none, or before its surface exists. */
void *ff7_platform_companion_window(int *width, int *height);

/* The 256-byte DirectInput keyboard state (DIK_* scan codes, 0x80 = down) built from the
 * device's controls. Returns 0 on success, as IDirectInputDevice::GetDeviceState does. */
int ff7_platform_keyboard_state(unsigned char keys[256]);

/* A controller in XInput's XINPUT_GAMEPAD layout (buttons are XINPUT_GAMEPAD_* bits).
 * On the Thor, pad 0 is the built-in controls (plus any paired pad, merged). */
typedef struct ff7_pad_state {
    unsigned short buttons;
    unsigned char left_trigger, right_trigger;
    short lx, ly, rx, ry;
} ff7_pad_state;

/* Fills *out and returns 1 if pad `index` is connected, else returns 0. */
int ff7_platform_pad_state(unsigned index, ff7_pad_state *out);

/* Rumble, 0..65535 per motor; ignored where the device has none. */
void ff7_platform_pad_rumble(unsigned index, unsigned short left, unsigned short right);

/* The FFNx port's (src/ffnx_port): boosters.cpp turns confirm autofire on and off (1/0) and
 * rumble.cpp plays an effect of `amplitude` for `ms` milliseconds (amplitude 0 stops it). */
void ff7_platform_pad_autofire(int on);
void ff7_platform_rumble(int amplitude, int ms);

/* The soak's per-minute numbers (src/ffnx_port/test_m3.cpp, M3 Task 12): host heap free and used in MB (-1 where the
 * platform has no such figure) and the live thread count (-1 when unknown). Cheap enough for once a minute. */
void ff7_platform_stats(int *heap_free_mb, int *heap_used_mb, int *threads);

/* Free bytes of the host heap, for a frame of play (FF7_WORLDMESH_KEEP): the answer may stop at `enough` or above it, so
 * less than `enough` is exact. -1 where the platform has no such figure. Game thread or any other. */
int64_t ff7_platform_mem_free(int64_t enough);

/* Where the coming exit goes (the quick menu's Quit to launcher / Quit to hbmenu, ruling M4a-R2); the caller then exits
 * as before. The Switch (src/nx/nx_platform.c) asks nx_exit.c for that target: Quit to launcher restarts the NRO into
 * its launcher (a next load), Quit to hbmenu sets none. The headless runner only logs it. */
#define FF7_EXIT_TO_LAUNCHER 1
#define FF7_EXIT_TO_HBMENU 2
void ff7_platform_exit_to(int target);

#ifdef __SWITCH__
/* The Switch's (src/nx/nx_platform.c): called by ff7_boot_and_run once the guest window is mapped (guest_mem_init
 * succeeded), before the game runs. It logs the window's blocks; the window's release is registered with atexit by
 * nx_startup already (after its heap restore and before DirectSoundCreate's audio close, so at exit the audio closes,
 * then the window goes, then the heap), and the call here does nothing more. */
void ff7_platform_guest_window_ready(void);
#endif

#ifdef __cplusplus
}
#endif
#endif
