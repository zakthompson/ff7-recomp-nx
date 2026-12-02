/* nx_vk_imports.c - bgfx's Vulkan "library" on Switch 2. OunceVK is linked statically (-lvulkan: libouncevk.a, no
 * loader, no dlopen), so patches/bgfx/0010 takes the 6 global entry points of bgfx's VK_IMPORT (renderer_vk.h) from
 * here by name. Built WITHOUT VK_NO_PROTOTYPES, so the names below are OunceVK's own functions.
 * Also ff7_bgfx_vk_trace: patches/bgfx/0004 keeps its trace buffer in Android builds only. */
#include <string.h>
#include <vulkan/vulkan.h>

#define NX_VK_GLOBAL(name) { #name, (PFN_vkVoidFunction)name }

static const struct {
    const char *name;
    PFN_vkVoidFunction fn;
} s_globals[] = {
    NX_VK_GLOBAL(vkCreateInstance),
    NX_VK_GLOBAL(vkGetInstanceProcAddr),
    NX_VK_GLOBAL(vkGetDeviceProcAddr),
    NX_VK_GLOBAL(vkEnumerateInstanceExtensionProperties),
    NX_VK_GLOBAL(vkEnumerateInstanceLayerProperties),
    NX_VK_GLOBAL(vkEnumerateInstanceVersion),
};

/* The entry point called `name`, or NULL when it is not one of bgfx's 6 globals. */
PFN_vkVoidFunction nx_vk_global(const char *name)
{
    if (!name) return NULL;
    for (size_t i = 0; i < sizeof s_globals / sizeof s_globals[0]; i++)
        if (strcmp(s_globals[i].name, name) == 0) return s_globals[i].fn;
    return NULL;
}

/* FFNx's Renderer::init prints this after bgfx starts; NX keeps no trace buffer (BX_TRACE is off in release). */
const char *ff7_bgfx_vk_trace(void)
{
    return "";
}
