# Headless bring-up runner: the whole lifted ff7_en.exe + win32hle + FF7 glue, as one
# executable on macOS (tools/build_headless_mac.sh: Apple clang, FF7_FLAT_MEMORY=OFF, the guest window).
cmake_minimum_required(VERSION 3.20)
project(FF7Headless C CXX)
get_filename_component(FF7_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
# FF7_HEADLESS_FFNX: build FFNx (cmake/ffnx.cmake, with bgfx and its libraries) and link it into
# ff7_headless, in the platform's default configuration (on the Mac the Switch's: Noop bgfx, null
# SoLoud, FFmpeg stub, no companion, no framegen; tools/build_headless_mac.sh --ffnx).
option(FF7_HEADLESS_FFNX "Build FFNx and link it into ff7_headless" OFF)
set(FF7_WITH_FFNX ${FF7_HEADLESS_FFNX})
include("${FF7_ROOT}/cmake/ff7core.cmake")

# A save state's build id (src/host/ff7_savestate.c): the version, as the Switch's NRO has it (git describe at configure;
# tools/build_headless_mac.sh configures every time), and a hash of the executable's code.
execute_process(COMMAND git -C "${FF7_ROOT}" describe --tags --always --dirty
                OUTPUT_VARIABLE FF7NX_VERSION OUTPUT_STRIP_TRAILING_WHITESPACE RESULT_VARIABLE _rc ERROR_QUIET)
if(NOT _rc AND FF7NX_VERSION)
  set_property(SOURCE "${FF7_ROOT}/src/host/ff7_savestate.c" APPEND PROPERTY COMPILE_DEFINITIONS FF7NX_VERSION="${FF7NX_VERSION}")
else()
  message(STATUS "ff7_headless: git describe failed: save states carry the code hash with the version \"unversioned\"")
endif()

add_executable(ff7_headless "${FF7_ROOT}/src/host/ff7_headless_main.c")
target_link_libraries(ff7_headless PRIVATE ff7_core)

# src/host/ff7_world_native.c against the lifted functions it replaces, on the game's own image (tools/nx_check.sh's
# world_native step): every output byte, the byte checks and their variants, the knob.
add_executable(ff7_world_native_test test_world_native.c)
target_link_libraries(ff7_world_native_test PRIVATE ff7_core)
target_compile_options(ff7_world_native_test PRIVATE -O2 -fno-strict-aliasing)

# src/host/ff7_field_native.c in the same way (the field_native step), on the background tiles of the install's own fields.
add_executable(ff7_field_native_test test_field_native.c)
target_link_libraries(ff7_field_native_test PRIVATE ff7_core)
target_compile_options(ff7_field_native_test PRIVATE -O2 -fno-strict-aliasing)

# src/host/ff7_matrix_native.c in the same way (the matrix_native step), on random matrices and bones.
add_executable(ff7_matrix_native_test test_matrix_native.c)
target_link_libraries(ff7_matrix_native_test PRIVATE ff7_core)
target_compile_options(ff7_matrix_native_test PRIVATE -O2 -fno-strict-aliasing)

# Save states with a mod's file open, on the iro: device or as its copy (docs/SAVESTATES.md; nx_check --full's savestate_files
# step): saved and loaded in one process and in new ones. Without FFNx, whose own records need a running game.
if(NOT FF7_HEADLESS_FFNX)
  add_executable(ff7_savestate_files_test test_savestate_files.cpp "${FF7_ROOT}/src/host/ff7_headless_main.c")
  target_include_directories(ff7_savestate_files_test PRIVATE "${FF7_ROOT}/tests/mods")
  target_compile_definitions(ff7_savestate_files_test PRIVATE $<$<COMPILE_LANGUAGE:C>:main=headless_main>)
  target_compile_features(ff7_savestate_files_test PRIVATE cxx_std_20)
  target_link_libraries(ff7_savestate_files_test PRIVATE ff7_core)
endif()
