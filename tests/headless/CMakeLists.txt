# Headless bring-up runner: the whole lifted ff7_en.exe + win32hle + FF7 glue, as one
# executable that runs over `adb shell` on the Thor (tools/build_headless.sh: NDK, flat memory)
# and on macOS (tools/build_headless_mac.sh: Apple clang, FF7_FLAT_MEMORY=OFF, the guest window).
cmake_minimum_required(VERSION 3.20)
project(FF7Headless C CXX)
get_filename_component(FF7_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
# FF7_HEADLESS_FFNX: build FFNx (cmake/ffnx.cmake, with bgfx and its libraries) and link it into
# ff7_headless, in the platform's default configuration (on the Mac the Switch's: Noop bgfx, null
# SoLoud, FFmpeg stub, no companion, no framegen; tools/build_headless_mac.sh --ffnx).
option(FF7_HEADLESS_FFNX "Build FFNx and link it into ff7_headless" OFF)
set(FF7_WITH_FFNX ${FF7_HEADLESS_FFNX})
include("${FF7_ROOT}/cmake/ff7core.cmake")

add_executable(ff7_headless "${FF7_ROOT}/src/host/ff7_headless_main.c")
target_link_libraries(ff7_headless PRIVATE ff7_core)
