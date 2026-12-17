# bx, bimg and bgfx as static libraries for the Switch 2, the Switch 1 and the Mac (or any clang/GCC target),
# from FFNx's own forks at the commits FFNx pins (.vcpkg/ports/bgfx/portfile.cmake):
#   julianxhokaxhiu/bx   c99974204c15405b69647d5097af1102e6210c91
#   julianxhokaxhiu/bimg 671fe06dd7012a1ab85aa931019ed16112909756
#   julianxhokaxhiu/bgfx 1f93b90898dcc492587b617b397e2d2285dcd0ec
# FFNx builds them with GENie; here the amalgamated sources are compiled directly.
# BGFX_CONFIG mirrors FFNx's portfile (buffer sizes, Vulkan descriptor pool).
#
# include(cmake/bgfx.cmake) after setting FF7_ROOT; defines targets bx, bimg, bgfx.
#
# FF7_BGFX_RENDERERS, the renderers compiled in:
#   android  Vulkan + OpenGL ES 3.1, as upstream's Android app ships (the GLES path; no platform
#            here defaults to it, and this fork links no EGL/GLES libraries for it)
#   noop     (Mac) every BGFX_CONFIG_RENDERER_* 0: only bgfx's Noop renderer, which needs no
#            platform window or graphics library
#   nx       (Switch 2, devkitA64 + libounce) Vulkan only, on OunceVK linked statically
#            (-lvulkan): bx/bgfx as BX_PLATFORM_NX (-D__NX__), patches/bgfx/0010 takes the global
#            Vulkan entry points from nx_vk (src/nx/nx_vk_imports.c), no dl or pthread
#   nx-gles  (Switch 1, devkitA64 + libnx) OpenGL ES 3.1 only, on switch-mesa's EGL linked statically
#            (GLESv2 EGL glapi drm_nouveau, then libnx; no dlopen: bgfx's EGL context takes eglGetDisplay
#            (EGL_DEFAULT_DISPLAY) and the NWindow* nwh; renderer_gl calls the GL ES 2.0/3.0 core by name,
#            libGLESv2's dispatch into glapi, and the rest through eglGetProcAddress): bx/bgfx as
#            BX_PLATFORM_NX (-D__NX__), patches/bgfx/nx-0003 (a new EGL
#            surface at a new window size, the start-up trace in release builds), no dl or pthread;
#            posix_memalign for astc-encoder from src/nx/nx_posix_memalign.c (libnx has none)
# src/nx/CMakeLists.txt sets FF7NX_CONSOLE (switch1|switch2) before this file: on a Switch toolchain the default is
# nx-gles for switch1 and nx otherwise, and nx on switch1 or nx-gles on switch2 is refused. Without FF7NX_CONSOLE
# (the Mac builds, tests/bgfx_smoke, tests/ffnx_probe) the defaults are noop, or nx on a Switch toolchain.
if(NINTENDO_SWITCH AND FF7NX_CONSOLE STREQUAL "switch1")
  set(_ff7_bgfx_default nx-gles)
elseif(NINTENDO_SWITCH)
  set(_ff7_bgfx_default nx)
else()
  set(_ff7_bgfx_default noop)
endif()
set(FF7_BGFX_RENDERERS "${_ff7_bgfx_default}" CACHE STRING "bgfx renderers: android, noop, nx or nx-gles")
set_property(CACHE FF7_BGFX_RENDERERS PROPERTY STRINGS android noop nx nx-gles)
if(NOT FF7_BGFX_RENDERERS MATCHES "^(android|noop|nx|nx-gles)$")
  message(FATAL_ERROR "FF7_BGFX_RENDERERS must be android, noop, nx or nx-gles, not '${FF7_BGFX_RENDERERS}'")
endif()
if(FF7_BGFX_RENDERERS STREQUAL "nx" AND NOT NINTENDO_SWITCH)
  message(FATAL_ERROR "FF7_BGFX_RENDERERS=nx needs the Switch 2 toolchain ($DEVKITPRO/libounce/cmake/Switch2.cmake)")
endif()
if(FF7_BGFX_RENDERERS STREQUAL "nx-gles" AND NOT NINTENDO_SWITCH)
  message(FATAL_ERROR "FF7_BGFX_RENDERERS=nx-gles needs the Switch 1 toolchain ($DEVKITPRO/cmake/Switch.cmake)")
endif()
if(FF7_BGFX_RENDERERS STREQUAL "nx" AND FF7NX_CONSOLE STREQUAL "switch1")
  message(FATAL_ERROR "FF7_BGFX_RENDERERS=nx is Switch 2's (Vulkan on OunceVK): FF7NX_CONSOLE is switch1 (libnx), use nx-gles")
endif()
if(FF7_BGFX_RENDERERS STREQUAL "nx-gles" AND FF7NX_CONSOLE STREQUAL "switch2")
  message(FATAL_ERROR "FF7_BGFX_RENDERERS=nx-gles is Switch 1's: FF7NX_CONSOLE is switch2 (libounce), use nx")
endif()
message(STATUS "bgfx: renderers ${FF7_BGFX_RENDERERS}")

set(BX_DIR   "${FF7_ROOT}/external/bx")
set(BIMG_DIR "${FF7_ROOT}/external/bimg")
set(BGFX_DIR "${FF7_ROOT}/external/bgfx")

math(EXPR FF7_BGFX_DYNAMIC_INDEX_BUFFER_SIZE  "10 << 20")
math(EXPR FF7_BGFX_DYNAMIC_VERTEX_BUFFER_SIZE "30 << 20")
math(EXPR FF7_BGFX_MAX_RECT_CACHE             "8 << 10")

set(FF7_BX_DEFS BX_CONFIG_DEBUG=0 __STDC_LIMIT_MACROS __STDC_FORMAT_MACROS __STDC_CONSTANT_MACROS)

add_library(bx STATIC "${BX_DIR}/src/amalgamated.cpp")
target_include_directories(bx PUBLIC "${BX_DIR}/include" "${BX_DIR}/3rdparty")
target_compile_definitions(bx PUBLIC ${FF7_BX_DEFS})
target_compile_features(bx PUBLIC cxx_std_20)
target_compile_options(bx PRIVATE -w)
if(APPLE)
  target_include_directories(bx PRIVATE "${FF7_ROOT}/src/ffnx_port/include_macos")   # <malloc.h>
  # bx's macOS threads/semaphores and debug output (CFRunLoop, NSLog), bgfx's autorelease pool
  target_link_libraries(bx PUBLIC "-framework CoreFoundation" "-framework Foundation" objc)
endif()
if(FF7_BGFX_RENDERERS MATCHES "^nx(-gles)?$")
  # devkitA64 predefines no OS macro; bx picks BX_PLATFORM_NX from __NX__ (bx, bimg, bgfx and their users)
  target_compile_definitions(bx PUBLIC __NX__)
endif()

# bimg's core decodes ASTC through the vendored astc-encoder (NEON path on arm64).
file(GLOB FF7_ASTC_SOURCES "${BIMG_DIR}/3rdparty/astc-encoder/source/*.cpp")
add_library(astcenc STATIC ${FF7_ASTC_SOURCES})
target_include_directories(astcenc PUBLIC "${BIMG_DIR}/3rdparty/astc-encoder/include")
target_compile_options(astcenc PRIVATE -w)
if(CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64")
  target_compile_definitions(astcenc PRIVATE ASTCENC_NEON=1 ASTCENC_SSE=0 ASTCENC_AVX=0 ASTCENC_POPCNT=0 ASTCENC_F16C=0)
endif()

add_library(bimg STATIC "${BIMG_DIR}/src/image.cpp")
target_include_directories(bimg PUBLIC "${BIMG_DIR}/include" PRIVATE "${BIMG_DIR}/3rdparty" "${BIMG_DIR}/3rdparty/astc-encoder/include")
target_link_libraries(bimg PUBLIC bx astcenc)
target_compile_options(bimg PRIVATE -w)

# bimg_decode: bimg::imageParse (PNG/DDS/KTX/EXR/WebP/... textures, used by FFNx's texture
# loading and mod textures). AVIF/HEIF are off: FF7 texture packs do not use them, and AVIF
# would pull in dav1d + libavif.
add_library(bimg_decode STATIC "${BIMG_DIR}/src/image_decode.cpp" "${BIMG_DIR}/src/image_decode_wic.cpp")
target_include_directories(bimg_decode PRIVATE "${BIMG_DIR}/3rdparty" "${BIMG_DIR}/3rdparty/tinyexr/deps")
target_compile_definitions(bimg_decode PRIVATE BIMG_CONFIG_PARSE_AVIF=0 BIMG_CONFIG_PARSE_HEIF=0)
target_link_libraries(bimg_decode PUBLIC bimg)
target_compile_options(bimg_decode PRIVATE -w)

add_library(bgfx STATIC "${BGFX_DIR}/src/amalgamated.cpp")
target_include_directories(bgfx
  PUBLIC  "${BGFX_DIR}/include"
  PRIVATE "${BGFX_DIR}/3rdparty" "${BGFX_DIR}/3rdparty/khronos" "${BGFX_DIR}/3rdparty/directx-headers/include/directx")
if(FF7_BGFX_RENDERERS STREQUAL "android")
  target_compile_definitions(bgfx
    PUBLIC  BGFX_CONFIG_RENDERER_VULKAN=1
    PRIVATE BGFX_CONFIG_RENDERER_OPENGLES=31   # FF7Recomp: Settings > Renderer > OpenGL ES
            BGFX_CONFIG_RENDERER_OPENGL=0)
elseif(FF7_BGFX_RENDERERS STREQUAL "nx")
  target_compile_definitions(bgfx
    PUBLIC  BGFX_CONFIG_RENDERER_VULKAN=1
    PRIVATE BGFX_CONFIG_RENDERER_NVN=0 BGFX_CONFIG_RENDERER_OPENGLES=0 BGFX_CONFIG_RENDERER_OPENGL=0
            BGFX_CONFIG_RENDERER_WEBGPU=0)
elseif(FF7_BGFX_RENDERERS STREQUAL "nx-gles")
  # OPENGLES public, as nx's VULKAN: the bring-up keys its renderer on it.
  # BGFX_PLATFORM_SUPPORTS_ESSL: bgfx's embedded_shader.h lists no BX_PLATFORM_NX for ESSL (only SPIR-V and NVN), so
  # without it bgfx.cpp's s_embeddedShaders hold no OpenGL ES shaders: the clear quad's programs (vs_clear, fs_clear0-7)
  # and the debug text's are never made, and the first touched view's submit reads program 0 from an arena never
  # allocated (Q-S1-2 run 1: a data abort in RendererContextGL::submit). Every .bin.h bgfx.cpp embeds has its _essl
  # array. Public, so any user of embedded_shader.h on this renderer set sees the same table.
  target_compile_definitions(bgfx
    PUBLIC  BGFX_CONFIG_RENDERER_VULKAN=0 BGFX_CONFIG_RENDERER_OPENGLES=31 BGFX_PLATFORM_SUPPORTS_ESSL=1
    PRIVATE BGFX_CONFIG_RENDERER_OPENGL=0
            BGFX_CONFIG_RENDERER_AGC=0 BGFX_CONFIG_RENDERER_DIRECT3D11=0 BGFX_CONFIG_RENDERER_DIRECT3D12=0
            BGFX_CONFIG_RENDERER_GNM=0 BGFX_CONFIG_RENDERER_METAL=0 BGFX_CONFIG_RENDERER_NVN=0
            BGFX_CONFIG_RENDERER_WEBGPU=0)
  # switch-mesa's EGL/GLES/KHR headers (bgfx's own khronos eglplatform.h knows no __SWITCH__), first
  target_include_directories(bgfx BEFORE PRIVATE "${DEVKITPRO}/portlibs/switch/include")
else()   # noop
  target_compile_definitions(bgfx
    PUBLIC  BGFX_CONFIG_RENDERER_VULKAN=0
    PRIVATE BGFX_CONFIG_RENDERER_OPENGLES=0 BGFX_CONFIG_RENDERER_OPENGL=0
            BGFX_CONFIG_RENDERER_AGC=0 BGFX_CONFIG_RENDERER_DIRECT3D11=0 BGFX_CONFIG_RENDERER_DIRECT3D12=0
            BGFX_CONFIG_RENDERER_GNM=0 BGFX_CONFIG_RENDERER_METAL=0 BGFX_CONFIG_RENDERER_NVN=0
            BGFX_CONFIG_RENDERER_WEBGPU=0)
endif()
target_compile_definitions(bgfx
  PRIVATE BGFX_CONFIG_PREFER_DISCRETE_GPU=0
          # the profiler scopes go to FFNx's bgfx callback, which feeds FF7_TRAIL (src/host/ff7_trail.h; FFNx nx-0019):
          # with the trail off, each scope is a virtual call and a branch
          BGFX_CONFIG_PROFILER=1
          BGFX_CONFIG_DYNAMIC_INDEX_BUFFER_SIZE=${FF7_BGFX_DYNAMIC_INDEX_BUFFER_SIZE}
          BGFX_CONFIG_DYNAMIC_VERTEX_BUFFER_SIZE=${FF7_BGFX_DYNAMIC_VERTEX_BUFFER_SIZE}
          BGFX_CONFIG_MAX_RECT_CACHE=${FF7_BGFX_MAX_RECT_CACHE}
          # FFNx uses 10240; Adreno's vkResetDescriptorPool clears the whole pool every frame (a
          # quarter of a core at 10240 sets x 16 samplers). bgfx adds 1024-set chunks as needed.
          BGFX_CONFIG_RENDERER_VULKAN_DESCRIPTOR_SETS_PER_POOL=1024)
target_link_libraries(bgfx PUBLIC bimg_decode bimg bx)
target_compile_options(bgfx PRIVATE -w)
if(FF7_BGFX_RENDERERS STREQUAL "nx")
  # nx_vk: the 6 global Vulkan entry points by name (patches/bgfx/0010). Built without
  # VK_NO_PROTOTYPES against OunceVK's headers; vulkan is libouncevk (a linker script: -louncevk -lstdc++ -lm).
  add_library(nx_vk STATIC "${FF7_ROOT}/src/nx/nx_vk_imports.c")
  target_compile_options(nx_vk PRIVATE -Wall -Werror)
  target_link_libraries(nx_vk PUBLIC vulkan)
  target_link_libraries(bgfx PUBLIC nx_vk)
elseif(FF7_BGFX_RENDERERS STREQUAL "nx-gles")
  # switch-mesa (dkp-pacman -S switch-mesa): bgfx's renderer_gl calls the GL ES core by name (GLESv2: the dispatch
  # into glapi; the game NRO has no other link of it), EGL needs glapi and drm_nouveau, and calls libnx (nwindow*);
  # no libdl
  foreach(_lib GLESv2 EGL glapi drm_nouveau)
    if(NOT EXISTS "${DEVKITPRO}/portlibs/switch/lib/lib${_lib}.a")
      message(FATAL_ERROR "FF7_BGFX_RENDERERS=nx-gles: ${DEVKITPRO}/portlibs/switch/lib/lib${_lib}.a is missing (dkp-pacman -S switch-mesa)")
    endif()
  endforeach()
  target_link_libraries(bgfx PUBLIC GLESv2 EGL glapi drm_nouveau nx)
  # libnx's C library has no posix_memalign (libounce has), which bimg's astc-encoder calls (src/nx/nx_posix_memalign.c)
  add_library(nx_posix_memalign STATIC "${FF7_ROOT}/src/nx/nx_posix_memalign.c")
  target_compile_options(nx_posix_memalign PRIVATE -Wall -Werror)
  target_link_libraries(astcenc PUBLIC nx_posix_memalign)
else()
  target_link_libraries(bgfx PUBLIC dl pthread)
endif()
