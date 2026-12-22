// mode_hook.cpp - the game driver mode for the platform layer (built with the other ffnx_port files).
#include "common.h"
#include "globals.h"
#include "cfg.h"

// The game's current driver mode for the platform layer's frame-time log (src/nx/nx_frames.c, one histogram per mode);
// -1 before the first mode. A plain C hook so src/nx includes nothing from FFNx.
extern "C" int ff7_current_mode(void)
{
    struct game_mode *m = getmode_cached();
    return m ? (int)m->driver_mode : -1;
}

// Advanced lighting draws the world map: for Switch 1's clock there (src/nx/nx_perf_sys.c, FF7_MAP_CLOCK). With "off in
// battles", FFNx (common_flip) turns enable_lighting back on only after the first frame behind a battle, so that setting,
// which is set only when Advanced lighting is on, counts too: the map is lit from its second frame, and the answer is
// right at the first.
extern bool ff7r_lighting_off_in_battle;   // FFNx cfg.cpp
extern "C" int ff7_map_lit(void) { return !ff8 && (enable_lighting || ff7r_lighting_off_in_battle); }

// The field and the battle formation the game has loaded, for FF7_PERF's hitch lines (src/host/ff7_perf.c): -1 when not
// known yet. Two loads of the game's own variables (FFNx's addresses for them).
extern "C" void ff7_current_scene(int *field, int *battle)
{
    *field = common_externals.current_field_id ? (int)*common_externals.current_field_id : -1;
    *battle = ff7_externals.battle_formation_id ? (int)*ff7_externals.battle_formation_id : -1;
}
