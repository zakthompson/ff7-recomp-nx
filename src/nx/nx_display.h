/* nx display-size and focus steps (pure: no Horizon includes). */
#ifndef NX_DISPLAY_H
#define NX_DISPLAY_H
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct { uint32_t w, h; int changed; } nx_display;

/* Feed the window's current size: returns 1 (and sets d->changed, d->w, d->h) on the first poll and whenever the
 * size differs from the last one, else 0. A zeroed nx_display is "before the first poll", so a 0x0 size on the first poll is not a change. */
int nx_display_poll(nx_display *d, uint32_t w, uint32_t h);

typedef enum { NX_RUN, NX_PARK, NX_RESUME } nx_focus_action;

/* One focus poll. focus_state is libnx's AppletFocusState (1 InFocus, 2 OutOfFocus, 3 Background). *parked is the
 * caller's state. Only Background parks (the HOME menu is open or the console sleeps); OutOfFocus (a library applet
 * over the game) keeps running. NX_PARK once on entering Background, NX_RESUME once on leaving it, else NX_RUN. */
nx_focus_action nx_focus_step(int *parked, int focus_state);

/* The frame rate ceiling to ask the window for (M4b-R13): 120 when FFNx's ff7_fps_limiter is 4 (FPS_LIMITER_120FPS) and
 * allow is set (FF7NX_120HZ is not 0), else 60. */
int nx_frame_rate_max(long fps_limiter, int allow);

/* The display rate boosters.cpp's catch-up banks owed time at (M4b-R35): 120.0f only while the window's accepted ceiling
 * is 120 AND the console is handheld (docked, the TV shows 60 though the request returns rc 0), else 60.0f (0 = unknown
 * included). */
float nx_catch_up_hz(int fr_max, int handheld);

/* 1 when the frame-rate request should be made: want differs from the value last attempted (whether it succeeded or
 * failed), so a failing call is logged once per change, not every frame. */
int nx_frame_rate_should_apply(int want, int last_attempted);

/* Game NRO only (nx_platform.c): sets the window back to 60 if a 120 request was applied, and logs it. Called on the
 * main thread before exit() (nx_main.c), never from the atexit handlers or a wrap. A no-op when 120 was never asked. */
void nx_display_withdraw_120hz(void);

#ifdef __cplusplus
}
#endif
#endif
