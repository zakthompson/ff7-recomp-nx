# ff7-recomp-nx: the Nintendo Switch 2 homebrew (devkitA64 + libounce; tools/nx/build_switch2.sh).
# Configure with $DEVKITPRO/libounce/cmake/Switch2.cmake. This builds the engine core and
# the lifted game (cmake/ff7core.cmake, as tests/headless does for the Mac) and nx_platform, the runtime
# core every NRO needs; later tasks add the bring-up and game executables to it.
cmake_minimum_required(VERSION 3.20)
project(FF7NX C CXX ASM)
get_filename_component(FF7_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
include("${FF7_ROOT}/cmake/ff7core.cmake")

# nx_platform: logging, launch check, erpt readback, heap helpers. The pure parts (nx_pure.c) include no libounce
# headers; tools/test_nx_pure.sh builds them on the Mac.
add_library(nx_platform STATIC nx_pure.c nx_log.c nx_launch.c nx_erpt.c)
target_include_directories(nx_platform PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_options(nx_platform PRIVATE -O1 -g -Wall -Werror)

# nx_entry: main(), __libnx_initheap and __libnx_exception_handler. These must reach the link as object files:
# from an archive, libnx's own definitions could win. Linking nx_platform adds these objects to the executable.
add_library(nx_entry OBJECT nx_main.c nx_heap.c)
target_include_directories(nx_entry PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${FF7_ROOT}/src/host")
target_compile_options(nx_entry PRIVATE -O1 -g -Wall -Werror)
set_target_properties(nx_entry PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_sources(nx_platform INTERFACE $<TARGET_OBJECTS:nx_entry>)
target_link_libraries(nx_platform PUBLIC ff7_core)
