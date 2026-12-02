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

#ifdef __cplusplus
}
#endif
#endif
