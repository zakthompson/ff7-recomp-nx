// companion_off.cpp - FFNx's dual-screen companion hooks in a build without the companion
// (FF7_COMPANION OFF, cmake/ffnx.cmake: every build of this fork). Upstream's Android-only
// companion.cpp and companion_render.cpp are removed here (spec 6.1); FFNx's renderer and gl.cpp
// and patch_recomp.cpp still call these each frame, and the answer is "there is no bottom screen".
#include <cstdint>
#include <cstdio>

struct nvertex;

void ffnx_companion_frame_begin() {
    static bool said = false;
    if (!said) { said = true; std::fprintf(stderr, "[ffnx] companion: not in this build (FF7_COMPANION OFF)\n"); }
}
bool ffnx_companion_take_draw(uint16_t *) { return false; }        // nothing is routed to a second view
bool ffnx_companion_extra_view(uint16_t *) { return false; }
void ffnx_companion_route_2d(const struct nvertex *, uint32_t) {}   // battle windows stay on the one screen
// The per-frame engine features that are not companion UI (src/ffnx_port/boosters.cpp, battle_menu.cpp's auto
// battle, achievements.cpp): Android's ff7_companion_frame (companion.cpp) also ticks the bottom-screen
// state, which has no place in this build. Then the in-game quick menu, booster icons and
// achievement banner that stand in for that UI here (quickmenu.cpp, M3 Task 11).
extern "C" void ff7_boosters_frame();
extern "C" void ff7_bm_tick();
extern "C" void ff7_achievements_frame();
extern "C" void ff7_quickmenu_frame(void);
extern "C" void ff7_field_native_frame(void);   // src/host/ff7_field_native.c: FF7_FIELD_NATIVE=alt's turn
extern "C" void ff7_companion_frame() {
    ff7_field_native_frame();
    ff7_boosters_frame();
    ff7_bm_tick();
    ff7_achievements_frame();
    ff7_quickmenu_frame();
}
