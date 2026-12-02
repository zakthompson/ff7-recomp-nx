# ff7-recomp-nx: the Nintendo Switch 2 homebrew (devkitA64 + libounce; tools/nx/build_switch2.sh).
# Configure with $DEVKITPRO/libounce/cmake/Switch2.cmake. This builds the engine core and
# the lifted game (cmake/ff7core.cmake, as tests/headless does for the Mac) and nx_platform, the runtime
# core every NRO needs; with -DFF7NX_BRINGUP=ON also the bring-up NRO (below); a later task adds the game executable.
cmake_minimum_required(VERSION 3.20)
project(FF7NX C CXX ASM)
get_filename_component(FF7_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
include("${FF7_ROOT}/cmake/ff7core.cmake")

# FF7NX_HOST_HEAP_MB: the host's share of the loader's heap (the rest goes back to the kernel for the guest window).
# A build setting: the heap is split in __libnx_initheap, before env.txt can be read.
set(FF7NX_HOST_HEAP_MB 3072 CACHE STRING "host heap share in MB (nx_heap_split)")

# nx_platform: self-contained static library every NRO links: logging, launch check, erpt readback, heap helpers and
# nx_startup(). The pure parts (nx_pure.c) include no libounce headers; tools/test_nx_pure.sh builds them on the Mac.
add_library(nx_platform STATIC nx_pure.c nx_log.c nx_launch.c nx_erpt.c nx_heap.c nx_startup.c)
target_include_directories(nx_platform PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_options(nx_platform PRIVATE -O1 -g -Wall -Werror)

# nx_entry: __libnx_initheap and __libnx_exception_handler. They must reach the link as object files (libnx also
# defines them, and an archive member could lose), so each NRO executable lists $<TARGET_OBJECTS:nx_entry> itself.
add_library(nx_entry OBJECT nx_initheap.c)
target_include_directories(nx_entry PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_definitions(nx_entry PRIVATE NX_HOST_HEAP_MB=${FF7NX_HOST_HEAP_MB})
target_compile_options(nx_entry PRIVATE -O1 -g -Wall -Werror)

# nx_game_platform: the ff7_platform_* functions (nx_platform.c) plus the pure pad/display steps. A separate library
# so the bring-up NRO (nx_platform only) never pulls ff7_core's ff7_pad_finish; only the game executable links it.
# It takes ff7_boot.h and ff7_pad_common.h by include path and calls into ff7_core's symbols, which the game link
# resolves (nx_platform.c declares the ff7_dsound/FFNx/HLE hooks it uses itself).
add_library(nx_game_platform STATIC nx_platform.c nx_pad_map.c nx_display.c)
target_include_directories(nx_game_platform PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}" PRIVATE "${FF7_ROOT}/src/host")
target_link_libraries(nx_game_platform PRIVATE nx_platform)
target_compile_options(nx_game_platform PRIVATE -O1 -g -Wall -Werror)

# nx_game_main: main() of the game NRO (Task 15 links $<TARGET_OBJECTS:nx_game_main> with nx_game_platform, nx_platform, nx_entry
# and ff7_core). Compiled here so --core keeps it honest; nothing else links it.
add_library(nx_game_main OBJECT nx_main.c)
target_include_directories(nx_game_main PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${FF7_ROOT}/src/host")
target_compile_options(nx_game_main PRIVATE -O1 -g -Wall -Werror)

# ff7nx-bringup (tools/nx/build_switch2.sh --bringup): tests/nx/bringup/main.cpp, nx_startup and then bgfx Vulkan on
# OunceVK (FF7_BGFX_RENDERERS=nx, cmake/bgfx.cmake) clearing the default window. Its own main, so no nx_game_main.
option(FF7NX_BRINGUP "Build the bring-up NRO (bgfx Vulkan clear)" OFF)
if(FF7NX_BRINGUP)
  if(NOT TARGET bgfx)
    include("${FF7_ROOT}/cmake/bgfx.cmake")
  endif()
  if(NOT FF7_BGFX_RENDERERS STREQUAL "nx")
    message(FATAL_ERROR "FF7NX_BRINGUP needs FF7_BGFX_RENDERERS=nx, not '${FF7_BGFX_RENDERERS}'")
  endif()
  add_executable(ff7nx-bringup "${FF7_ROOT}/tests/nx/bringup/main.cpp" $<TARGET_OBJECTS:nx_entry>)
  target_compile_options(ff7nx-bringup PRIVATE -O1 -g -Wall -Werror)
  target_link_libraries(ff7nx-bringup PRIVATE nx_platform bgfx)
  set_target_properties(ff7nx-bringup PROPERTIES SUFFIX ".elf")
  nx_generate_nacp(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/ff7nx-bringup.nacp"
                   NAME "ff7-recomp-nx bring-up" AUTHOR "ff7-recomp-nx" VERSION "0.2.0")
  nx_create_nro(ff7nx-bringup NACP "${CMAKE_CURRENT_BINARY_DIR}/ff7nx-bringup.nacp"
                OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/ff7nx-bringup.nro")
endif()
