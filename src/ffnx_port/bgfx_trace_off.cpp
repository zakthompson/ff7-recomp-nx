// bgfx_trace_off.cpp - ff7_bgfx_vk_trace for a bgfx without patches/bgfx/0004's trace buffer,
// which lives in the Android Vulkan renderer (cmake/ffnx.cmake: every build but Android's).
// FFNx's Renderer::init prints it when the renderer it gets is not Vulkan or OpenGL ES.
extern "C" const char *ff7_bgfx_vk_trace() {
    return "(no Vulkan start-up trace: this bgfx has no Android Vulkan renderer)\n";
}
