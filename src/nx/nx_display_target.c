#include "nx_display_target.h"

nx_dims nx_display_target(int switch2, int docked)
{
    nx_dims d = {0, 0};
    if (switch2) return d;
    d.w = docked ? 1920 : 1280;
    d.h = docked ? 1080 : 720;
    return d;
}
