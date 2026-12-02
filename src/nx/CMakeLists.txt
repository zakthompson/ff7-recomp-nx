# ff7-recomp-nx: the Nintendo Switch 2 homebrew (devkitA64 + libounce; tools/nx/build_switch2.sh).
# Configure with $DEVKITPRO/libounce/cmake/Switch2.cmake. This skeleton builds the engine core and
# the lifted game (cmake/ff7core.cmake, as tests/headless does for the Mac); later tasks add the
# bring-up and game executables to it.
cmake_minimum_required(VERSION 3.20)
project(FF7NX C CXX ASM)
get_filename_component(FF7_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
include("${FF7_ROOT}/cmake/ff7core.cmake")
