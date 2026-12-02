// companion_off.cpp - FFNx's dual-screen companion hooks in a build without the companion
// (FF7_COMPANION OFF, cmake/ffnx.cmake: every platform but Android). companion.cpp and
// companion_render.cpp are not compiled; FFNx's renderer and gl.cpp and patch_recomp.cpp still
// call these each frame, and the answer is "there is no bottom screen".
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
extern "C" void ff7_companion_frame() {}
