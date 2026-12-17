#include "nx_display.h"

int nx_display_poll(nx_display *d, uint32_t w, uint32_t h)
{
    /* a zeroed nx_display is the state before the first poll */
    const int first = d->w == 0 && d->h == 0;
    d->changed = (first && (w || h)) || (!first && (w != d->w || h != d->h));
    d->w = w;
    d->h = h;
    return d->changed;
}

nx_focus_action nx_focus_step(int *parked, int focus_state)
{
    const int bg = focus_state == 3;   /* AppletFocusState_Background */
    if (bg && !*parked) { *parked = 1; return NX_PARK; }
    if (!bg && *parked) { *parked = 0; return NX_RESUME; }
    return NX_RUN;
}

int nx_frame_rate_max(long fps_limiter, int allow)
{
    return fps_limiter == 4 && allow ? 120 : 60;   /* 4: FPS_LIMITER_120FPS (external/FFNx/src/cfg.h) */
}

float nx_catch_up_hz(int fr_max, int handheld)
{
    return fr_max == 120 && handheld ? 120.0f : 60.0f;
}

int nx_frame_rate_should_apply(int want, int last_attempted)
{
    return want != last_attempted;
}
