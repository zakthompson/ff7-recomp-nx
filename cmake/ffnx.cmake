# FFNx compiled for the lifted game (Switch 2, Mac; see docs/FFNX_PORT.md).
#
#   ffnx  STATIC  FFNx's own sources (external/FFNx/src, with tools/ffnx_port.py applied)
#                 against src/ffnx_port/include (Win32/DirectX shims in 32-bit layout)
#
# FFNX_SOURCES is the list of FFNx files ported so far; it grows module by module.
# Set FF7_ROOT and include cmake/bgfx.cmake first.
#
# Options (both OFF by default):
#   FF7_COMPANION  upstream's dual-screen companion (companion.cpp, companion_render.cpp; Android
#                  only, spec 5.6). Removed in this fork (spec 6.1): ON is a configure error.
#                  src/ffnx_port/companion_off.cpp answers FFNx's hooks with "no bottom screen".
#   FF7_FRAMEGEN   lsfg frame generation (framegen*.cpp, ffnx_lsfg; Android's AHardwareBuffer
#                  and Vulkan; kept until the Switch 2 frame-generation decision, M4a-R14).
#                  OFF: src/ffnx_port/framegen_off.cpp's framegen_init says so.
#   FF7_SOLOUD_BACKEND, FF7_BGFX_RENDERERS: cmake/ffnx_audio.cmake, cmake/bgfx.cmake.

option(FF7_COMPANION "Dual-screen companion (upstream's Android app; removed in this fork)" OFF)
if(FF7_COMPANION)
  message(FATAL_ERROR "the companion files are removed in this fork (spec §6.1)")
endif()
option(FF7_FRAMEGEN "lsfg frame generation (Android Vulkan)" OFF)
option(FF7_MAC_FFMPEG "Mac: use the FFmpeg kit of tools/build_ffmpeg_nx.sh --mac (movie player proof)" OFF)
message(STATUS "ffnx: companion ${FF7_COMPANION}, framegen ${FF7_FRAMEGEN}")

set(FFNX_DIR  "${FF7_ROOT}/external/FFNx")
set(FFNX_SRC  "${FFNX_DIR}/src")
set(FFNX_DEPS "${FF7_ROOT}/external/deps")

include("${FFNX_DEPS}/cmrc/CMakeRC.cmake")
cmrc_add_resource_library(ffnx-resources ALIAS ffnx::rc NAMESPACE FFNx WHENCE "${FFNX_DIR}"
  "${FFNX_DIR}/.logo/logo_nobg.png")
set_target_properties(ffnx-resources PROPERTIES POSITION_INDEPENDENT_CODE ON)

# Header layout FFNx expects from vcpkg: <libpng16/png.h>, <libvgmstream/vgmstream.h>.
set(FFNX_GEN_INC "${CMAKE_BINARY_DIR}/ffnx_include")
file(MAKE_DIRECTORY "${FFNX_GEN_INC}/libpng16" "${FFNX_GEN_INC}/libvgmstream")
configure_file("${FFNX_DEPS}/libpng/png.h" "${FFNX_GEN_INC}/libpng16/png.h" COPYONLY)
configure_file("${FFNX_DEPS}/libpng/pngconf.h" "${FFNX_GEN_INC}/libpng16/pngconf.h" COPYONLY)
configure_file("${FFNX_DEPS}/libpng/scripts/pnglibconf.h.prebuilt" "${FFNX_GEN_INC}/libpng16/pnglibconf.h" COPYONLY)
# FFNx's vgmstream port installs the *internal* src/vgmstream.h (VGMSTREAM, sample_t) as
# <libvgmstream/vgmstream.h> (.vcpkg/ports/vgmstream/cmake.patch).
foreach(pair "vgmstream.h=vgmstream.h" "vgmstream_types.h=vgmstream_types.h" "plugins.h=base/plugins.h"
             "util.h=util.h" "util/log.h=util/log.h" "util/reader_get.h=util/reader_get.h"
             "util/reader_put.h=util/reader_put.h" "util/vgmstream_limits.h=util/vgmstream_limits.h"
             "streamtypes.h=streamtypes.h" "streamfile.h=streamfile.h" "coding/g72x_state.h=coding/g72x_state.h")
  string(REPLACE "=" ";" kv "${pair}")
  list(GET kv 0 dst)
  list(GET kv 1 src)
  get_filename_component(dst_dir "${FFNX_GEN_INC}/libvgmstream/${dst}" DIRECTORY)
  file(MAKE_DIRECTORY "${dst_dir}")
  # CONFIGURE, not WRITE: rewritten (and its includers recompiled) only when the content changes
  file(CONFIGURE OUTPUT "${FFNX_GEN_INC}/libvgmstream/${dst}"
       CONTENT "#pragma once\n#include \"${FFNX_DEPS}/vgmstream/src/${src}\"\n" @ONLY)
endforeach()

if(NOT DEFINED FFNX_SOURCES)
  # All of FFNx's FF7 side. Left out: FF8-only code (ff8 is a runtime flag, always false
  # here), FFNx's own patch.cpp (replaced by src/ffnx_port/patch_recomp.cpp), the Windows
  # crash dialog (crashdump.cpp; crashes are reported by src/host/ff7_crash.c), DirectInput/
  # WMI joystick enumeration (joystick.cpp; controllers come through XInput here), and the
  # FFmpeg movie player (video/*) until FFmpeg is built. Their symbols are named stops
  # (tools/ffnx_link_stubs.py).
  file(GLOB_RECURSE FFNX_SOURCES RELATIVE "${FFNX_SRC}" "${FFNX_SRC}/*.cpp" "${FFNX_SRC}/*.c")
  list(FILTER FFNX_SOURCES EXCLUDE REGEX "^(ff8/|ff8_|fake_dd\\.cpp$|patch\\.cpp$|crashdump\\.cpp$|joystick\\.cpp$|video/)")
endif()

# FFmpeg (tools/build_ffmpeg_nx.sh): FFNx's movie player and NTSC-J gamut code.
# A Switch build when its console's kit is built: build/ffmpeg-${FF7NX_CONSOLE} (switch1 or switch2, which
# src/nx/CMakeLists.txt sets; build/ffmpeg-switch2 without it); the Mac only with -DFF7_MAC_FFMPEG=ON and
# tools/build_ffmpeg_nx.sh --mac (to prove the player without a console). Otherwise the stub headers and
# movies_no_ffmpeg.cpp.
set(FF7_FFMPEG_DIR "")
if(NINTENDO_SWITCH AND FF7NX_CONSOLE)
  set(FF7_FFMPEG_DIR "${FF7_ROOT}/build/ffmpeg-${FF7NX_CONSOLE}")
elseif(NINTENDO_SWITCH)
  set(FF7_FFMPEG_DIR "${FF7_ROOT}/build/ffmpeg-switch2")
elseif(APPLE AND FF7_MAC_FFMPEG)
  set(FF7_FFMPEG_DIR "${FF7_ROOT}/build/ffmpeg-mac")
endif()
if(FF7_FFMPEG_DIR AND EXISTS "${FF7_FFMPEG_DIR}/lib/libavcodec.a")
  set(FF7_HAVE_FFMPEG ON)
  message(STATUS "ffnx: FFmpeg ${FF7_FFMPEG_DIR}")
  list(APPEND FFNX_SOURCES "video/movies.cpp" "video/ntscj.cpp")
  set(FF7_FFMPEG_INC "${FF7_FFMPEG_DIR}/include")
else()
  set(FF7_HAVE_FFMPEG OFF)
  set(FF7_FFMPEG_INC "${FF7_ROOT}/src/ffnx_port/include_stub_ffmpeg")
  if(FF7_FFMPEG_DIR)
    message(STATUS "ffnx: FFmpeg stub (movies are named stops): no ${FF7_FFMPEG_DIR}/lib/libavcodec.a")
  else()
    message(STATUS "ffnx: FFmpeg stub (movies are named stops)")
  endif()
endif()
list(TRANSFORM FFNX_SOURCES PREPEND "${FFNX_SRC}/")

# rcheevos (RetroAchievements' evaluation library, MIT; tools/fetch_deps.sh): the runtime only,
# offline (src/ffnx_port/achievements.cpp)
set(FF7_RC_DIR "${FFNX_DEPS}/rcheevos")
file(GLOB FF7_RC_SOURCES "${FF7_RC_DIR}/src/rcheevos/*.c")
add_library(ff7_rcheevos STATIC ${FF7_RC_SOURCES} "${FF7_RC_DIR}/src/rc_compat.c" "${FF7_RC_DIR}/src/rc_util.c"
            "${FF7_RC_DIR}/src/rhash/md5.c")
target_include_directories(ff7_rcheevos PUBLIC "${FF7_RC_DIR}/include")
target_compile_definitions(ff7_rcheevos PUBLIC RC_DISABLE_LUA)
set_target_properties(ff7_rcheevos PROPERTIES POSITION_INDEPENDENT_CODE ON)

add_library(ffnx STATIC ${FFNX_SOURCES}
  # 32-bit layout proof for every game struct (tools/ffnx_layout_check.py)
  "${FF7_ROOT}/src/ffnx_port/layout_asserts.cpp"
  # FFNx's patch API with recomp semantics (replaces FFNx's patch.cpp)
  "${FF7_ROOT}/src/ffnx_port/patch_recomp.cpp"
  "${FF7_ROOT}/src/ffnx_port/shader_gles_mods.cpp"
  "${FF7_ROOT}/src/ffnx_port/pipeline_cache.cpp"
  "${FF7_ROOT}/src/ffnx_port/quickboot.cpp"
  # FF7_TEST_TITLE=1: the automatic title-screen check (M2 Task 9)
  "${FF7_ROOT}/src/ffnx_port/test_title.cpp"
  "${FF7_ROOT}/src/ffnx_port/test_m3.cpp"
  "${FF7_ROOT}/src/ffnx_port/mode_hook.cpp"
  "${FF7_ROOT}/src/ffnx_port/savestate_ffnx.cpp"
  "${FF7_ROOT}/src/ffnx_port/shim_ids.cpp"
  "${FF7_ROOT}/src/ffnx_port/battle_menu.cpp"
  "${FF7_ROOT}/src/ffnx_port/boosters.cpp"
  "${FF7_ROOT}/src/ffnx_port/rumble.cpp"
  "${FF7_ROOT}/src/ffnx_port/achievements.cpp"
  # the Steam client FFNx's achievement code talks to, as files shared with the app
  "${FF7_ROOT}/src/ffnx_port/steam_android.cpp"
  # platform helpers for FFNx's Android branches; FFNx's own Win32 calls
  "${FF7_ROOT}/src/ffnx_port/android_window.cpp"
  "${FF7_ROOT}/src/ffnx_port/win32_compat.cpp"
  "${FF7_ROOT}/src/ffnx_port/ffnx_hash.cpp"
  # SDL3 gamepads and DirectInput joystick as "no device" (pads come through XInput)
  "${FF7_ROOT}/src/ffnx_port/input_android.cpp"
  # DllMain at boot; FFNx's new_dll_graphics_driver exported to the game
  "${FF7_ROOT}/src/ffnx_port/ffnx_boot.cpp"
  # fixed guest block for FFNx globals the game reads
  "${FF7_ROOT}/src/ffnx_port/ffnx_guest_static.cpp")
# without the companion: the in-game quick menu, booster icons and achievement banner (M3 Task 11)
target_sources(ffnx PRIVATE "${FF7_ROOT}/src/ffnx_port/companion_off.cpp" "${FF7_ROOT}/src/ffnx_port/quickmenu.cpp")
if(FF7_FRAMEGEN)
  target_sources(ffnx PRIVATE "${FF7_ROOT}/src/ffnx_port/framegen.cpp" "${FF7_ROOT}/src/ffnx_port/framegen_game.cpp")
else()
  target_sources(ffnx PRIVATE "${FF7_ROOT}/src/ffnx_port/framegen_off.cpp")
endif()
# ff7_bgfx_vk_trace (FFNx's renderer.cpp) comes from patches/bgfx/0004, in bgfx's Android
# Vulkan renderer (and Switch 2's: patches/bgfx/0011 extends 0004's guard to NX); any other
# bgfx build gets the "no trace" answer.
if(NOT FF7_BGFX_RENDERERS STREQUAL "nx")
  target_sources(ffnx PRIVATE "${FF7_ROOT}/src/ffnx_port/bgfx_trace_off.cpp")
endif()
# FFNx code left out of this build (FF8-only, crash dialog): named stops, generated by
# tools/ffnx_link_stubs.py from the link census (which is taken without them).
if(EXISTS "${FF7_ROOT}/src/ffnx_port/link_stubs.cpp" AND NOT FFNX_LINK_PROBE)
  target_sources(ffnx PRIVATE "${FF7_ROOT}/src/ffnx_port/link_stubs.cpp")
  if(APPLE)   # the stops whose symbols mangle differently on macOS (int64_t is long long)
    target_sources(ffnx PRIVATE "${FF7_ROOT}/src/ffnx_port/link_stubs_macos.cpp")
  endif()
  if(NINTENDO_SWITCH)   # and with GCC/libstdc++ (std::string's [abi:cxx11] tag)
    target_sources(ffnx PRIVATE "${FF7_ROOT}/src/ffnx_port/link_stubs_switch.cpp")
  endif()
endif()
if(NOT FF7_HAVE_FFMPEG)   # the movie player and NTSC-J gamut code as named stops
  target_sources(ffnx PRIVATE "${FF7_ROOT}/src/ffnx_port/movies_no_ffmpeg.cpp")
endif()
target_include_directories(ffnx BEFORE PUBLIC
  "${FF7_ROOT}/src/ffnx_port/include"           # Win32/DirectX shims first
  "${FF7_FFMPEG_INC}"
  "${FF7_ROOT}/src/ffnx_bridge"
  "${FFNX_SRC}"
  "${FFNX_DEPS}/tomlplusplus/include"
  "${FFNX_DEPS}/imgui"
  "${FFNX_DEPS}/xxhash"
  "${FFNX_GEN_INC}"
  "${FFNX_DEPS}/SDL3/include"
  "${FFNX_DEPS}/pugixml/src"
  "${FFNX_DEPS}/soloud/include")
target_compile_definitions(ffnx PUBLIC
  VERSION="1.25.2-ff7recomp"
  DIRECTINPUT_VERSION=0x0800
  NOMINMAX
  FFNX_ANDROID=1)
# The SDL clash (M4b-R3): the game NRO also links the real SDL3 (borealis', launcher mode), so FFNx's SDL calls and
# their "no device" stubs (src/ffnx_port/input_android.cpp) take ffnx_SDL_* names, one per function the stubs define.
# Every build (the Mac and the console share the code path); private, so only FFNx's own sources are renamed.
# tests/nx/test_sdl_names.sh checks that libffnx.a defines no SDL_* symbol. No toggle: a link fix, no behaviour change.
target_compile_definitions(ffnx PRIVATE
  SDL_SetHint=ffnx_SDL_SetHint
  SDL_InitSubSystem=ffnx_SDL_InitSubSystem
  SDL_QuitSubSystem=ffnx_SDL_QuitSubSystem
  SDL_AddGamepadMappingsFromFile=ffnx_SDL_AddGamepadMappingsFromFile
  SDL_PollEvent=ffnx_SDL_PollEvent
  SDL_OpenGamepad=ffnx_SDL_OpenGamepad
  SDL_CloseGamepad=ffnx_SDL_CloseGamepad
  SDL_GetGamepadName=ffnx_SDL_GetGamepadName
  SDL_GetGamepadType=ffnx_SDL_GetGamepadType
  SDL_GetGamepadButton=ffnx_SDL_GetGamepadButton
  SDL_GetGamepadProperties=ffnx_SDL_GetGamepadProperties
  SDL_GetBooleanProperty=ffnx_SDL_GetBooleanProperty
  SDL_RumbleGamepad=ffnx_SDL_RumbleGamepad)
target_compile_options(ffnx PRIVATE
  "SHELL:-include ${FF7_ROOT}/src/ffnx_port/include/ffnx_prelude.h"
  # MSVC semantics FFNx relies on: null checks after arithmetic on possibly-null game
  # pointers (&p->array[i] then `if (ptr)`) and type punning between game structs.
  -fno-delete-null-pointer-checks -fno-strict-aliasing
  # char is signed on x86 and unsigned on arm64: game structs hold signed bytes as `char`
  # (field shake offsets: -1 read as 255 moved the background 256 px every other frame, #20)
  -fsigned-char
  -Wno-invalid-offsetof -Wno-unused-value -Wno-format)
# MSVC dialect FFNx is written in (anonymous structs, __declspec). Its truncating (uint32_t)pointer
# casts are gone (patches/ffnx/nx-0004, M2 Task 7; tools/ffnx_cast_census.sh counts them): clang
# reports one under -fms-extensions as a warning (an error in base memory, below), and GCC (the
# Switch's devkitA64) rejects it outright in C++, so GCC builds FFNx without -fpermissive (which
# would turn that error back into a warning). The MSVC keywords GCC lacks (__int16, _inline...)
# are macros in ffnx_prelude.h.
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")   # Clang, AppleClang
  target_compile_options(ffnx PRIVATE -ferror-limit=0 -fms-extensions -Wno-microsoft -Wno-writable-strings
    -Wno-c++11-narrowing-const-reference)
elseif(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
  target_compile_options(ffnx PRIVATE -fms-extensions -Wno-write-strings)
else()
  message(FATAL_ERROR "ffnx: no flags for the ${CMAKE_CXX_COMPILER_ID} compiler (Clang, AppleClang or GNU)")
endif()
# Base memory (no FF7_FLAT_MEMORY: Mac, Switch): a guest VA is not a host address, so FFNx's own
# sources (external/FFNx/src, patches/ffnx/nx-0004; tools/ffnx_cast_census.sh counts 0) and the
# port's (src/ffnx_port, M2 Task 7; tools/lint_guest_casts.py counts 0) must not cast between
# 32-bit integers and pointers at all. Source properties.
if(NOT FF7_FLAT_MEMORY)
  if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    # A gptr<T> (a guest pointer member: 4 bytes holding a VA) passed through "..." reaches the
    # callee as the VA, not the host pointer: a printf "%s" of it faults (M2 Task 9). Clang reports
    # it as -Wclass-varargs, or as -Wformat where the callee has a format attribute (snprintf).
    set(_ffnx_cast_errors -Werror=int-to-pointer-cast -Werror=pointer-to-int-cast -Werror=class-varargs -Werror=format
        -Wno-error=format-truncation)   # FFNx's 16-byte version buffer for the window title
  else()   # GCC: -Wpointer-to-int-cast is C only (C++ rejects a narrowing pointer cast: no -fpermissive above)
    set(_ffnx_cast_errors -Werror=int-to-pointer-cast)
  endif()
  file(GLOB _ffnx_port_sources "${FF7_ROOT}/src/ffnx_port/*.cpp")
  set_property(SOURCE ${FFNX_SOURCES} ${_ffnx_port_sources} APPEND PROPERTY COMPILE_OPTIONS ${_ffnx_cast_errors})
  list(JOIN _ffnx_cast_errors " " _ffnx_cast_errors_text)
  message(STATUS "ffnx: base memory, FFNx and port sources build with ${_ffnx_cast_errors_text}")
endif()
if(APPLE)
  target_include_directories(ffnx PRIVATE "${FF7_ROOT}/src/ffnx_port/include_macos")   # <malloc.h>
  # the Switch's save-state shim keys (offsets from a linker symbol; src/ffnx_port/shim_ids.cpp) in the headless tests
  set_property(SOURCE "${FF7_ROOT}/src/ffnx_port/shim_ids.cpp" APPEND PROPERTY COMPILE_DEFINITIONS
               FF7_SHIM_BASE_SYMBOL=_mh_execute_header)
endif()
if(NINTENDO_SWITCH)
  # newlib declares strcasestr (StrStrIA) and FNM_CASEFOLD (FindFirstFileA) only for _GNU_SOURCE, which g++ for
  # aarch64-none-elf does not define (g++ for Linux and the NDK's clang do)
  set_property(SOURCE "${FF7_ROOT}/src/ffnx_port/win32_compat.cpp" APPEND PROPERTY COMPILE_DEFINITIONS _GNU_SOURCE)
endif()
target_compile_features(ffnx PUBLIC cxx_std_20)
set_target_properties(ffnx PROPERTIES POSITION_INDEPENDENT_CODE ON)
include("${FF7_ROOT}/cmake/ffnx_deps.cmake")
include("${FF7_ROOT}/cmake/ffnx_audio.cmake")
target_include_directories(ffnx PRIVATE "${FFNX_DEPS}/cgltf" "${FF7_ROOT}/src/interp" "${FF7_ROOT}/src/host")
# FF7_PERF=1 probes (src/host/ff7_perf.h): compiled in, off unless env.txt sets FF7_PERF (one load and a branch each)
target_compile_definitions(ffnx PRIVATE FF7_PERF_PROBES=1)
# Mods' Vulkan shaders on OpenGL ES (GitHub #89): bgfx's copy of SPIRV-Cross, without FFNx's prelude
set(FFNX_SPIRV "${BGFX_DIR}/3rdparty/spirv-cross")
add_library(ffnx_spirv STATIC "${FF7_ROOT}/src/ffnx_port/shader_gles.cpp" "${FFNX_SPIRV}/spirv_cross.cpp"
  "${FFNX_SPIRV}/spirv_glsl.cpp" "${FFNX_SPIRV}/spirv_parser.cpp" "${FFNX_SPIRV}/spirv_cfg.cpp"
  "${FFNX_SPIRV}/spirv_cross_parsed_ir.cpp")
target_include_directories(ffnx_spirv PRIVATE "${FFNX_SPIRV}")
target_compile_features(ffnx_spirv PUBLIC cxx_std_17)
target_compile_options(ffnx_spirv PRIVATE -w -fexceptions -O2)
set_target_properties(ffnx_spirv PROPERTIES POSITION_INDEPENDENT_CODE ON)
set(_ffnx_lsfg_lib)
if(FF7_FRAMEGEN)
  set(_ffnx_lsfg_lib ffnx_lsfg)
endif()
target_link_libraries(ffnx PUBLIC ff7_core bgfx ff7_rcheevos ffnx::rc ffnx_png ffnx_imgui ffnx_pugixml ffnx_xxhash
  ffnx_soloud ffnx_vgmstream ffnx_openpsf ffnx_lz4 ${_ffnx_lsfg_lib} ffnx_spirv)
if(FF7_HAVE_FFMPEG)
  target_compile_definitions(ffnx PRIVATE FF7_HAVE_FFMPEG=1)
  foreach(lib avformat avcodec swscale swresample avutil)
    target_link_libraries(ffnx PUBLIC "${FF7_FFMPEG_DIR}/lib/lib${lib}.a")
  endforeach()
  if(NOT NINTENDO_SWITCH)
    target_link_libraries(ffnx PUBLIC z)   # libounce has no zlib; the kit is built without it
  endif()
  target_link_libraries(ffnx PUBLIC m)
endif()
# FFNx defines globals in headers and links with /FORCE:MULTIPLE (its CMakeLists.txt):
# one definition is kept and every reference binds to it. lld's equivalent
# (ELF linkers). Apple's ld64 has none; it reports a duplicate only between two object files it
# actually loads, so on the Mac the link itself shows that none is left on the path.
if(NOT APPLE)
  target_link_options(ffnx INTERFACE "-Wl,--allow-multiple-definition")
endif()

# Link check: an executable over the FFNx core, to list what the unported modules still
# owe (tools/ffnx_link_stubs.py turns the undefined symbols into named stops).
if(FFNX_LINK_PROBE)
  add_executable(ffnx_link_probe "${FF7_ROOT}/src/host/ff7_headless_main.c")
  # Whole archive: nothing in main references FFNx, so the linker would drop it all.
  target_link_libraries(ffnx_link_probe PRIVATE "-Wl,--whole-archive" ffnx "-Wl,--no-whole-archive" ff7_core bgfx ffnx_png ffnx_imgui ffnx_pugixml ffnx_xxhash ffnx-resources)
  # lld only reports undefined symbols in live sections; keep everything for the census.
  target_link_options(ffnx_link_probe PRIVATE "-Wl,--no-gc-sections" "-Wl,--error-limit=0" "-Wl,--no-demangle")
endif()
