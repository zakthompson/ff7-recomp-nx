/* nx_display_target: the window size each console asks for (pure: no Horizon includes). */
#ifndef NX_DISPLAY_TARGET_H
#define NX_DISPLAY_TARGET_H
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct { uint32_t w, h; } nx_dims;

/* switch2 0 (Switch 1, libnx): docked 1920x1080, handheld 1280x720 (libnx's default window is 1280x720, so docked 1080p
 * must be asked for). switch2 1: {0,0}, nothing to set: libounce's nwindowSetModeDimensions(0,0,0,0) lets the console
 * pick each mode's size. */
nx_dims nx_display_target(int switch2, int docked);

#ifdef __cplusplus
}
#endif
#endif
