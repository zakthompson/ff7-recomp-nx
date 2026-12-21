// mode_hook.cpp - the game driver mode for the platform layer (built with the other ffnx_port files).
#include "common.h"
#include "globals.h"

// The game's current driver mode for the platform layer's frame-time log (src/nx/nx_frames.c, one histogram per mode);
// -1 before the first mode. A plain C hook so src/nx includes nothing from FFNx.
extern "C" int ff7_current_mode(void)
{
    struct game_mode *m = getmode_cached();
    return m ? (int)m->driver_mode : -1;
}

// 1 while a movie plays, for Switch 1's CPU boost on stalled frames (src/nx/nx_perf_sys.c): a movie's own pace is no load.
extern "C" int ff7r_movie_playing(void)
{
    return ff7_externals.movie_object && ff7_externals.movie_object->is_playing ? 1 : 0;
}

// The field and the battle formation the game has loaded, for FF7_PERF's hitch lines (src/host/ff7_perf.c): -1 when not
// known yet. Two loads of the game's own variables (FFNx's addresses for them).
extern "C" void ff7_current_scene(int *field, int *battle)
{
    *field = common_externals.current_field_id ? (int)*common_externals.current_field_id : -1;
    *battle = ff7_externals.battle_formation_id ? (int)*ff7_externals.battle_formation_id : -1;
}
