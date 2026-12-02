# ff7-recomp-nx: the Nintendo Switch 2 homebrew (devkitA64 + libounce; tools/nx/build_switch2.sh).
# Configure with $DEVKITPRO/libounce/cmake/Switch2.cmake. This builds the engine core and
# the lifted game (cmake/ff7core.cmake, as tests/headless does for the Mac) and nx_platform, the runtime
# core every NRO needs; later tasks add the bring-up and game executables to it.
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

# nx_game_main: main() of the game NRO (Task 15 links $<TARGET_OBJECTS:nx_game_main> with nx_platform, nx_entry and
# ff7_core). Compiled here so --core keeps it honest; nothing else links it.
add_library(nx_game_main OBJECT nx_main.c)
target_include_directories(nx_game_main PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${FF7_ROOT}/src/host")
target_compile_options(nx_game_main PRIVATE -O1 -g -Wall -Werror)
