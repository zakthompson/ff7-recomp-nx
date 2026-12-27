# ff7-recomp-nx: the Nintendo Switch homebrew, for Switch 2 (devkitA64 + libounce; tools/nx/build_switch2.sh) and
# Switch 1 (devkitA64 + libnx; tools/nx/build_switch1.sh), both through tools/nx/build_nx.sh --console.
# Configure with $DEVKITPRO/libounce/cmake/Switch2.cmake (Switch 2) or $DEVKITPRO/cmake/Switch.cmake (Switch 1). This
# builds the engine core and the lifted game (cmake/ff7core.cmake, as tests/headless does for the Mac) and nx_platform,
# the runtime core every NRO needs; with -DFF7NX_BRINGUP=ON also the bring-up NRO, with -DFF7NX_GAME=ON the game NRO
# (below).
cmake_minimum_required(VERSION 3.20)
project(FF7NX C CXX ASM)
get_filename_component(FF7_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
# FF7NX_CONSOLE (switch1|switch2): the console this configure builds for, from the toolchain's platform root (libounce's
# Switch2.cmake sets NX_ROOT to $DEVKITPRO/libounce, devkitPro's Switch.cmake to $DEVKITPRO/libnx; the match is anchored
# to the path's last part, so a path that merely contains "libounce" elsewhere cannot flip the console). Set before
# ff7core.cmake (and cmake/bgfx.cmake) read it; every console difference in CMake keys on it, in C on __SWITCH2__.
if(NOT NINTENDO_SWITCH OR NOT NX_ROOT)
  message(FATAL_ERROR "src/nx needs a Switch toolchain file: $DEVKITPRO/libounce/cmake/Switch2.cmake or $DEVKITPRO/cmake/Switch.cmake")
endif()
if(NX_ROOT MATCHES "/libounce/?$")
  set(FF7NX_CONSOLE switch2)
else()
  set(FF7NX_CONSOLE switch1)
endif()
message(STATUS "ff7-recomp-nx: console ${FF7NX_CONSOLE} (FF7NX_CONSOLE, from NX_ROOT ${NX_ROOT})")
# compile_commands.json: tests/nx/test_console_flags.sh checks each console's CPU flags on every compile line
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
# FF7NX_KIT: the engine kit's build (tools/nx/build_kit.sh, build/nx-kit): the game NRO's configuration without the lift
# (FF7_NO_GUEST: ff7_core holds src/host/ff7_no_guest.c in its place). The ELF is not built (the player's builder links
# it from the kit); tools/nx/make_kit.py reads its link line from Ninja and the version from ff7nx_version.txt.
option(FF7NX_KIT "Build the engine kit's libraries and objects (no lift, no NRO)" OFF)
if(FF7NX_KIT)
  set(FF7NX_GAME ON CACHE BOOL "Build the game NRO (ff7-recomp-nx.nro)" FORCE)
  set(FF7_NO_GUEST ON CACHE BOOL "Build the runtime without generated/recomp (on-device kit)" FORCE)
  message(STATUS "ff7-recomp-nx: engine kit build (FF7NX_KIT: FF7NX_GAME and FF7_NO_GUEST on)")
endif()
# FF7NX_PREFIX_MAP: compile options that map the build machine's paths away (tools/nx/build_kit.sh passes tools/env.sh's
# FF7_PREFIX_MAP: -ffile-prefix-map/-fmacro-prefix-map of the repo root), on every target this configure makes. Empty:
# off (paths stay; tools/nx/kit_gate.py refuses such a kit). make_kit.py drops them from the kit's compile.args.
set(FF7NX_PREFIX_MAP "" CACHE STRING "path-strip compile options for shipped objects (space-separated; empty = off)")
if(FF7NX_PREFIX_MAP)
  separate_arguments(_ff7nx_prefix_map UNIX_COMMAND "${FF7NX_PREFIX_MAP}")
  add_compile_options(${_ff7nx_prefix_map})
  message(STATUS "ff7-recomp-nx: path strip on: ${FF7NX_PREFIX_MAP}")
else()
  message(STATUS "ff7-recomp-nx: path strip off (FF7NX_PREFIX_MAP empty): objects name this machine's paths")
endif()
# FF7NX_GAME: the game NRO (tools/nx/build_switch2.sh --game): the lift, the engine core and FFNx (cmake/ffnx.cmake, with
# bgfx on OunceVK), so FF7_WITH_FFNX is on before ff7core.cmake reads it.
option(FF7NX_GAME "Build the game NRO (ff7-recomp-nx.nro)" OFF)
if(FF7NX_GAME)
  set(FF7_WITH_FFNX ON)
endif()
include("${FF7_ROOT}/cmake/ff7core.cmake")

# FF7NX_HOST_HEAP_MB: the host's share of the loader's heap (the rest goes back to the kernel for the guest window).
# A build setting: the heap is split in __libnx_initheap, before env.txt can be read.
# 0 = the console's default from nx_heap_limits_for (nx_pure.c, the single source); build_nx.sh passes the value on
# every configure, so a cached value cannot outlive a change of the default.
set(FF7NX_HOST_HEAP_MB 0 CACHE STRING "host heap share in MB (0: the console's default, nx_heap_limits_for)")

# nx_platform: self-contained static library every NRO links: logging, launch check, erpt readback, heap helpers and
# nx_startup(). The pure parts (nx_pure.c, nx_display_target.c) include no libounce headers; tools/test_nx_pure.sh builds
# them on the Mac.
# nx_perf.c: FF7_PERF's pure aggregator (S1c), which ff7_core's probes (src/host/ff7_perf.c) add to; the Mac's
# ff7_core compiles it itself (cmake/ff7core.cmake).
add_library(nx_platform STATIC nx_pure.c nx_display_target.c nx_files.c nx_exit_handoff.c nx_thread_reg.c nx_log.c nx_launch.c nx_erpt.c nx_heap.c nx_startup.c
            nx_perf.c)
target_include_directories(nx_platform PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_options(nx_platform PRIVATE -O1 -g -Wall -Werror)

# nx_entry: __libnx_initheap and __libnx_exception_handler. They must reach the link as object files (libnx also
# defines them, and an archive member could lose), so each NRO executable lists $<TARGET_OBJECTS:nx_entry> itself.
add_library(nx_entry OBJECT nx_initheap.c)
target_include_directories(nx_entry PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_definitions(nx_entry PRIVATE NX_HOST_HEAP_MB=${FF7NX_HOST_HEAP_MB})
target_compile_options(nx_entry PRIVATE -O1 -g -Wall -Werror)

# nx_game_platform: the ff7_platform_* functions (nx_platform.c), the pure pad/display steps and the guest window's
# logged release at exit (nx_guest_window.c), and the GPU teardown's check (nx_gpu_teardown.c). It takes ff7_boot.h, ff7_pad_common.h and guest_mem.h by include path
# and calls symbols it does not define: ff7_pad_finish/ff7_pad_set_* (src/host/ff7_pad_common.c), guest_mem's
# g_mem_base/guest_mem_window_size/guest_mem_os_release (pcrecomp), and the weak ff7_dsound_suspend /
# ff7r_ffnx_audio_suspend. The game NRO gets them from ff7_core (which calls back into this library: a link group);
# the bring-up NRO from nx_bringup_rt below.
add_library(nx_game_platform STATIC nx_platform.c nx_frames.c nx_rumble.c nx_pad_map.c nx_display.c nx_guest_window.c
            nx_gpu_teardown.c)
target_include_directories(nx_game_platform PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}"
                           PRIVATE "${FF7_ROOT}/src/host" "${RT}/recomp32")
target_compile_definitions(nx_game_platform PRIVATE ${FF7_GUEST_DEFS})
target_link_libraries(nx_game_platform PRIVATE nx_platform)
target_compile_options(nx_game_platform PRIVATE -O1 -g -Wall -Werror)

# FF7NX_LAUNCHER (M4b-R2): the game NRO's launcher mode (nx_launcher.h). brls: borealis (src/launcher/
# nx_launcher_brls.cpp, with the launcher-only services of nx_services.c; cmake/borealis.cmake), in the --game build;
# stub: M4a's libnx console screen (nx_stub_launcher.c). Builds without the game NRO (--core) always take the stub.
set(FF7NX_LAUNCHER "brls" CACHE STRING "the game NRO's launcher: brls (borealis) | stub (M4a's console screen)")
set_property(CACHE FF7NX_LAUNCHER PROPERTY STRINGS brls stub)
if(NOT FF7NX_LAUNCHER MATCHES "^(brls|stub)$")
  message(FATAL_ERROR "FF7NX_LAUNCHER must be brls or stub, not '${FF7NX_LAUNCHER}'")
endif()
# nx_stub_launcher.c is in both: the brls build's FF7NX_LAUNCHER_UI=stub control (env.txt) runs it instead of borealis
# (M4b fix round 4), and there it defines nx_stub_launcher_run only (FF7NX_LAUNCHER_BRLS).
if(FF7NX_GAME AND FF7NX_LAUNCHER STREQUAL "brls")
  set(_ff7nx_launcher_src nx_stub_launcher.c "${FF7_ROOT}/src/launcher/nx_launcher_brls.cpp" "${FF7_ROOT}/src/launcher/nx_services.c"
      "${FF7_ROOT}/src/launcher/ui/nx_audio_player.cpp" "${FF7_ROOT}/src/launcher/ui/nx_text_keyboard.cpp")
else()
  set(_ff7nx_launcher_src nx_stub_launcher.c)
endif()

# nx_game_main: main() of the game NRO (ff7-recomp-nx below links $<TARGET_OBJECTS:nx_game_main>), its exit routing
# (nx_exit.c: __wrap_exit/__wrap__exit/__wrap_abort, which call __real_*: only a link with --wrap resolves them, so
# no other NRO takes this object) and its launcher mode (FF7NX_LAUNCHER, above: nx_launcher.h). Compiled in every
# configuration so --core keeps it honest.
# nx_boot_stage.c: logs/boot_stage.txt, "load: main" at main's first line (M4b fix rounds 4-5; nothing in libnx's
# start-up or exit).
# nx_perf_sys.c: FF7_PERF's sys line and the pump's 5 s reads (S1c); it calls into ff7_core, so the game NRO only.
# nx_freeze.c, nx_cardtime.c: FF7_PERF's freeze watcher and its timer on the card's calls (S1c Task 27).
# nx_refresh.c: when Switch 1's display refreshes, from the pump (S1c Task 37); ff7_core and bgfx, so the game NRO only.
add_library(nx_game_main OBJECT nx_main.c nx_exit.c nx_boot_stage.c nx_perf_sys.c nx_refresh.c nx_freeze.c nx_cardtime.c
            ${_ff7nx_launcher_src})
target_include_directories(nx_game_main PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${FF7_ROOT}/src/host" "${FF7_ROOT}/src/mods"
                           "${FF7_ROOT}/src/launcher" "${FF7_ROOT}/src/launcher/core")   # the launcher core's headers include each other by name
target_compile_options(nx_game_main PRIVATE -O1 -g -Wall -Werror)
if(FF7NX_GAME AND FF7NX_LAUNCHER STREQUAL "brls")
  target_compile_definitions(nx_game_main PRIVATE FF7NX_LAUNCHER_BRLS=1)
endif()
if(FF7NX_GAME)
  include("${FF7_ROOT}/cmake/borealis.cmake")
  if(FF7NX_LAUNCHER STREQUAL "brls")
    ff7nx_add_borealis(nx_game_main)   # borealis' headers and definitions for the launcher; the NRO links it below
    ff7nx_launcher_romfs("${CMAKE_BINARY_DIR}/romfs")
  endif()
  message(STATUS "ff7-recomp-nx: launcher ${FF7NX_LAUNCHER} (FF7NX_LAUNCHER)")
  # the launcher's core library (curl, minizip, ...), linked in both launcher modes (M4b-R2)
  add_subdirectory("${FF7_ROOT}/src/launcher" "${CMAKE_BINARY_DIR}/launcher")
endif()

# nx_thread_detach: libsysbase's weak __syscall_thread_detach (pthread_detach, std::thread::detach). A weak reference
# pulls no archive member in, so each NRO executable lists $<TARGET_OBJECTS:nx_thread_detach> itself.
add_library(nx_thread_detach OBJECT nx_thread_detach.c)
target_compile_options(nx_thread_detach PRIVATE -O1 -g -Wall -Werror)

# nx_drm_nouveau (Switch 1's game NRO, S1c Task 32): our changed copy of the file of libdrm_nouveau that makes the OpenGL
# driver's buffers, with their pool (FF7_GL_BOCACHE, nx_gl_bocache.h). It must reach the link as an object file: it defines
# every symbol of the archive's nouveau.o, so the linker has no reason to take that one (tests/nx/test_gl_driver_object.py
# reads the link map). The archive's other objects share its structures, so the archive must be the version the copy was
# made from: another one stops here. The bring-up NRO keeps the archive's own.
set(_ff7nx_drm_obj)
if(FF7NX_CONSOLE STREQUAL "switch1")
  set(_drm "${DEVKITPRO}/portlibs/switch/lib/libdrm_nouveau.a")
  set(_drm_sha 2ee6a72d62c9ef28510572c897afd55f71f505309b58adeb2a94fd67176195e6)   # switch-libdrm_nouveau 1.0.1-2
  if(NOT EXISTS "${_drm}")
    message(FATAL_ERROR "${_drm} is missing (dkp-pacman -S switch-mesa)")
  endif()
  file(SHA256 "${_drm}" _drm_got)
  if(NOT _drm_got STREQUAL _drm_sha)
    message(FATAL_ERROR "${_drm} is not switch-libdrm_nouveau 1.0.1-2 (sha256 ${_drm_got}, not ${_drm_sha}): "
            "src/nx/libdrm_nouveau/source/nouveau.c is that version's file with our changes. Make the changes again on the "
            "new version's file, check the structures it shares with the archive's other objects, then change the sum here")
  endif()
  add_library(nx_drm_nouveau OBJECT libdrm_nouveau/source/nouveau.c nx_gl_bocache.c)
  target_include_directories(nx_drm_nouveau PRIVATE libdrm_nouveau/include libdrm_nouveau/source
                             "${CMAKE_CURRENT_SOURCE_DIR}" "${FF7_ROOT}/src/host")
  target_compile_options(nx_drm_nouveau PRIVATE -O2 -g -Wall -Werror)   # the library's own level
  set(_ff7nx_drm_obj $<TARGET_OBJECTS:nx_drm_nouveau>)
endif()

# The build's version, for the game NRO and the bring-up: FFNx's pipeline cache key (src/ffnx_port/pipeline_cache.cpp: a
# cache written by another build is not reused), the NRO's version, and the bring-up's HTTPS lines. This fork's own line:
# cmake/ff7nx_version.cmake's git describe (a release tag nx-v<V> on the commit itself first, even beside its candidate's
# nx-v<V>-rc<N>; else `git describe --tags --match "nx-v*" --dirty`: nx-v0.1.0 -> 0.1.0, after it 0.1.0-3-gabc1234;
# with no nx-v tag yet, the abbreviated hash gives 0.0.0-g<hash>). tools/nx/make_kit.py --version-names turns the
# describe into VERSION;NACP_VERSION (the one place the rule lives; the NACP field holds 15 characters). Upstream's v*
# tags play no part. Read at configure time (touch this file for a fresh one).
option(FF7NX_BRINGUP "Build the bring-up NRO (console platform checks)" OFF)
if(FF7NX_GAME OR FF7NX_BRINGUP)
  find_package(Python3 REQUIRED COMPONENTS Interpreter)
  include("${FF7_ROOT}/cmake/ff7nx_version.cmake")
  ff7nx_git_describe("${FF7_ROOT}" _describe)
  execute_process(COMMAND "${Python3_EXECUTABLE}" "${FF7_ROOT}/tools/nx/make_kit.py" --version-names "${_describe}"
                  OUTPUT_VARIABLE _names OUTPUT_STRIP_TRAILING_WHITESPACE RESULT_VARIABLE _rc ERROR_VARIABLE _err)
  if(_rc OR NOT _names MATCHES ";")
    message(FATAL_ERROR "make_kit.py --version-names '${_describe}' failed (${_rc}): ${_err}")
  endif()
  list(GET _names 0 FF7NX_VERSION)
  list(GET _names 1 FF7NX_NACP_VERSION)
  message(STATUS "ff7-recomp-nx: version ${FF7NX_VERSION} (NACP ${FF7NX_NACP_VERSION})")
  if(FF7NX_KIT)   # the kit's VERSION and NACP_VERSION: the version compiled into its objects (ruling M4a-R8)
    file(WRITE "${CMAKE_BINARY_DIR}/ff7nx_version.txt" "version=${FF7NX_VERSION}\nnacp=${FF7NX_NACP_VERSION}\n")
  endif()
endif()

# ff7nx-bringup (tools/nx/build_switch2.sh or build_switch1.sh --bringup): tests/nx/bringup/main.cpp, the console
# bring-up: nx_startup, the guest window (1 GB committed and checked), the core mask, audren, bgfx on
# ff7_platform_window (the console's renderer set, cmake/bgfx.cmake: Vulkan on OunceVK with FF7_BGFX_RENDERERS=nx on
# Switch 2, OpenGL ES on switch-mesa with nx-gles on Switch 1), the game's pad path, display and focus. Its own main,
# so no nx_game_main.
# It does not link ff7_core (the lift is ~146 MB of .text): nx_bringup_rt compiles only the runtime files the
# platform layer needs, so nx_game_platform resolves against them with no cycle.
#
# FF7NX_TLS (bring-up only): M4a's HTTPS check, tests/nx/bringup/tls_check.c, five HTTPS GETs with certificate checks
# (two must succeed; an expired certificate, an untrusted root and a wrong host name must be refused). off: not built
# in. libnx (--bringup): the route Q-M4a-2 chose (ruling M4a-R4; NX_NOTES "TLS (M4a)"), devkitPro's switch-curl
# 7.69.1 and zlib from the Switch 1 portlibs, TLS by the system's ssl service and its CA store; their include path is
# given to tls_check.c alone (the Switch 1 portlibs also hold an mbedTLS and zlib headers).
set(FF7NX_TLS "off" CACHE STRING "bring-up HTTPS check: off | libnx")
set_property(CACHE FF7NX_TLS PROPERTY STRINGS off libnx)
if(NOT FF7NX_TLS MATCHES "^(off|libnx)$")
  message(FATAL_ERROR "FF7NX_TLS must be off or libnx, not '${FF7NX_TLS}' (route 2, mbedtls, was removed by Q-M4a-2)")
endif()
if(FF7NX_BRINGUP)
  if(NOT TARGET bgfx)
    include("${FF7_ROOT}/cmake/bgfx.cmake")
  endif()
  if(NOT FF7_BGFX_RENDERERS MATCHES "^nx(-gles)?$")
    message(FATAL_ERROR "FF7NX_BRINGUP needs FF7_BGFX_RENDERERS=nx or nx-gles, not '${FF7_BGFX_RENDERERS}'")
  endif()
  # The runtime files nx_game_platform calls into (the same sources ff7_core compiles): guest memory (pcrecomp's
  # guest_mem + the Horizon window layer), the audren output and its mixer, and the pad's common steps.
  add_library(nx_bringup_rt STATIC
    "${RT}/recomp32/guest_mem.c" "${RT}/recomp32/guest_mem_pick.c" "${RT}/recomp32/guest_mem_horizon.c"
    "${FF7HLE}/ff7_audio_out_audren.c" "${FF7HLE}/ff7_audio_out_mix.c"
    "${HOST}/ff7_pad_common.c" "${HOST}/ff7_trail.c")   # ff7_trail.c: the audren feeder's FF7_TRAIL probes
  target_include_directories(nx_bringup_rt PUBLIC "${RT}/recomp32" "${FF7HLE}" "${HOST}")
  target_compile_definitions(nx_bringup_rt PUBLIC ${FF7_GUEST_DEFS})
  target_compile_options(nx_bringup_rt PRIVATE -O1 -g -Wall -Wno-unused-function -Wno-unused-but-set-variable)
  add_executable(ff7nx-bringup "${FF7_ROOT}/tests/nx/bringup/main.cpp" $<TARGET_OBJECTS:nx_entry> $<TARGET_OBJECTS:nx_thread_detach>)
  target_include_directories(ff7nx-bringup PRIVATE "${FF7_ROOT}/tests/nx/bringup")
  target_compile_options(ff7nx-bringup PRIVATE -O1 -g -Wall -Werror)
  # order matters for static archives: nx_game_platform before what it calls (nx_bringup_rt, nx_platform)
  target_link_libraries(ff7nx-bringup PRIVATE nx_game_platform nx_bringup_rt nx_platform bgfx m)
  if(FF7_BGFX_RENDERERS STREQUAL "nx-gles")
    # one glGetString (GL_VENDOR, GL_RENDERER, GL_VERSION) after bgfx::init: switch-mesa's GLES headers for main.cpp
    # alone (the Switch 1 portlibs also hold zlib and mbedTLS headers), its libGLESv2 (bgfx links it too, with EGL,
    # glapi, drm_nouveau and libnx: cmake/bgfx.cmake)
    set_source_files_properties("${FF7_ROOT}/tests/nx/bringup/main.cpp" PROPERTIES
                                INCLUDE_DIRECTORIES "${DEVKITPRO}/portlibs/switch/include")
    target_link_libraries(ff7nx-bringup PRIVATE "${DEVKITPRO}/portlibs/switch/lib/libGLESv2.a")
  endif()
  set_target_properties(ff7nx-bringup PROPERTIES SUFFIX ".elf")
  if(FF7NX_TLS STREQUAL "libnx")
    set(_tls_c "${FF7_ROOT}/tests/nx/bringup/tls_check.c")
    set(_tls_dir "${DEVKITPRO}/portlibs/switch")
    set(_tls_libs "${_tls_dir}/lib/libcurl.a" "${_tls_dir}/lib/libz.a")
    foreach(_lib ${_tls_libs})
      if(NOT EXISTS "${_lib}")
        message(FATAL_ERROR "FF7NX_TLS=libnx: ${_lib} is missing (dkp-pacman: switch-curl, switch-zlib)")
      endif()
    endforeach()
    message(STATUS "ff7nx-bringup: HTTPS check (libnx ssl): ${_tls_libs}")
    target_sources(ff7nx-bringup PRIVATE "${_tls_c}")
    set_source_files_properties("${_tls_c}" PROPERTIES INCLUDE_DIRECTORIES "${_tls_dir}/include"
                                COMPILE_DEFINITIONS "FF7NX_VERSION=\"${FF7NX_VERSION}\"")
    target_compile_definitions(ff7nx-bringup PRIVATE FF7NX_TLS_CHECK)
    target_link_libraries(ff7nx-bringup PRIVATE ${_tls_libs})
  endif()
  nx_generate_nacp(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/ff7nx-bringup.nacp"
                   NAME "ff7-recomp-nx bring-up" AUTHOR "ff7-recomp-nx" VERSION "0.2.0")
  nx_create_nro(ff7nx-bringup NACP "${CMAKE_CURRENT_BINARY_DIR}/ff7nx-bringup.nacp"
                OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/ff7nx-bringup.nro")
endif()

# ff7-recomp-nx (tools/nx/build_switch2.sh or build_switch1.sh --game): the game NRO. nx_main.c's main (nx_startup, the
# game files check, the game thread, the only applet pump: M2-R25), the lift and the engine core (ff7_core, its guest
# objects at -O1, cmake/ff7core.cmake), FFNx (cmake/ffnx.cmake) and bgfx: on OunceVK (FF7_BGFX_RENDERERS=nx) on Switch 2,
# OpenGL ES 3.1 on switch-mesa (nx-gles; cmake/bgfx.cmake refuses the other console's set) on Switch 1. The launcher
# (FF7NX_LAUNCHER, above) is borealis on both consoles by default: Vulkan with SDL3 on Switch 2, deko3d on Switch 1
# (S1b D1, cmake/borealis.cmake); the stub stays a control on both.
if(FF7NX_GAME)
  if(NOT FF7_BGFX_RENDERERS MATCHES "^nx(-gles)?$")
    message(FATAL_ERROR "FF7NX_GAME needs FF7_BGFX_RENDERERS=nx (switch2) or nx-gles (switch1), not '${FF7_BGFX_RENDERERS}'")
  endif()
  if(NOT FF7_AUDIO_OUT STREQUAL "audren")
    message(FATAL_ERROR "FF7NX_GAME needs FF7_AUDIO_OUT=audren, not '${FF7_AUDIO_OUT}' (the console would play no sound)")
  endif()
  # The version (FF7NX_VERSION, above) on the files that read it: a new commit recompiles these, not all of FFNx. ff7_savestate.c: a save state's build id
  # (the version and a hash of the NRO's code; a state from another build is refused, M3 Task 6); nx_stub_launcher.c:
  # the stub launcher's title line; nx_launcher_brls.cpp: the kit's version on the borealis launcher's Home (ui::start)
  set_property(SOURCE "${FF7_ROOT}/src/ffnx_port/pipeline_cache.cpp" "${FF7_ROOT}/src/host/ff7_savestate.c"
               "${CMAKE_CURRENT_SOURCE_DIR}/nx_stub_launcher.c" "${FF7_ROOT}/src/launcher/nx_launcher_brls.cpp" APPEND PROPERTY
               COMPILE_DEFINITIONS FF7NX_VERSION="${FF7NX_VERSION}")

  add_executable(ff7-recomp-nx $<TARGET_OBJECTS:nx_game_main> $<TARGET_OBJECTS:nx_entry> $<TARGET_OBJECTS:nx_thread_detach>
                 ${_ff7nx_drm_obj})
  # ff7_core, ffnx and nx_game_platform call each other (ff7_core -> ff7_platform_* -> ff7_pad_finish, guest_mem and
  # the audio hooks; ff7_core <-> ffnx): one link group, scanned until nothing new resolves.
  # FFmpeg's libraries (when tools/build_ffmpeg_nx.sh has made the console's kit: FF7_HAVE_FFMPEG) go inside the group too, so
  # nothing they and FFNx's movie player resolve between each other is order-dependent.
  set(_ff7nx_av)
  if(FF7_HAVE_FFMPEG)
    foreach(_lib avformat avcodec swscale swresample avutil)
      list(APPEND _ff7nx_av "${FF7_FFMPEG_DIR}/lib/lib${_lib}.a")
    endforeach()
  endif()
  target_link_libraries(ff7-recomp-nx PRIVATE
    "-Wl,--start-group" nx_game_platform ff7_core ffnx nx_platform ${_ff7nx_av} "-Wl,--end-group" bgfx m)
  # the core, after the group (nothing in it calls the core), in both launcher modes and in the kit's link line
  # (M4b-R2, R30): its curl, minizip and zlib are PL1 libraries the kit pins (make_kit.py PINS)
  target_link_libraries(ff7-recomp-nx PRIVATE ff7_launcher_core)
  if(FF7NX_LAUNCHER STREQUAL "brls")   # the launcher's objects (in nx_game_main) call borealis (and SDL3 on Switch 2)
    # the launcher's pages (M4b Task 14), before the core they call: nx_launcher_brls.o calls ui::start, they call ff7l::host
    target_link_libraries(ff7-recomp-nx PRIVATE ff7_launcher_ui)
    # host::text_input (every launcher text entry, M4b-R32) has no caller until Get mods: kept through --gc-sections by its
    # root pointer (nx_launcher_brls.cpp), so the ELF check still sees the keyboard's one allowed branch
    target_link_options(ff7-recomp-nx PRIVATE "LINKER:--require-defined=ff7l_text_input_root")
    ff7nx_add_borealis(ff7-recomp-nx)
  endif()
  # nx_platform.c reaches the game's audio-suspend hooks through weak references, which pull no archive member in:
  # named here, their objects are linked (or the link fails), so the focus park never finds them missing.
  target_link_options(ff7-recomp-nx PRIVATE
    "LINKER:--require-defined=ff7_dsound_suspend"
    "LINKER:--require-defined=ff7r_ffnx_audio_suspend"
    # ff7_current_mode (src/ffnx_port/mode_hook.cpp) feeds nx_frames_tick's per-mode histogram from nx_platform.c
    "LINKER:--require-defined=ff7_current_mode"
    # FF7_PERF (S1c): nx_frames.c reaches ff7_perf.c and nx_perf_sys.c through weak references (the bring-up has neither)
    "LINKER:--require-defined=ff7r_perf_window_text"
    "LINKER:--require-defined=nx_perf_sys_put"
    "LINKER:-Map=${CMAKE_CURRENT_BINARY_DIR}/ff7-recomp-nx.map")
  # Every process exit runs on the main thread (M2-R30): exit, _exit and abort, from any object or archive member,
  # reach nx_exit.c's __wrap_* first; off the main thread they are handed to nx_main's pump. Every thread is
  # registered (M2-R34): threadCreate and threadClose (libounce's pthread calls them from its newlib glue, so
  # std::thread, bx::Thread and Mesa's threads are seen too) and pthread_create (its start routine and caller).
  target_link_options(ff7-recomp-nx PRIVATE "LINKER:--wrap=exit" "LINKER:--wrap=_exit" "LINKER:--wrap=abort"
    "LINKER:--wrap=threadCreate" "LINKER:--wrap=threadClose" "LINKER:--wrap=pthread_create")
  # No --wrap of a libnx start-up or exit symbol (__appInit, __appExit, __libnx_exit and what they call): M4b fix
  # round 5, after try 4's exit-path wraps crashed every Play. tests/nx/test_exit_path_guard.py enforces it.
  set_target_properties(ff7-recomp-nx PROPERTIES SUFFIX ".elf")
  if(FF7NX_KIT)   # no lift to link: the target stays for its link line (make_kit.py), and no NRO is made
    set_target_properties(ff7-recomp-nx PROPERTIES EXCLUDE_FROM_ALL ON)
    return()
  endif()
  # FF7NX_ICON: a 256x256 baseline JPEG (build_switch2.sh makes it from docs/images/icon.svg, tools/make_icon.py's
  # picture); without one, libounce's default icon.
  set(FF7NX_ICON "" CACHE FILEPATH "NRO icon (256x256 JPEG); empty: libounce's default_icon.jpg")
  if(FF7NX_ICON AND EXISTS "${FF7NX_ICON}")
    set(_icon "${FF7NX_ICON}")
  else()
    set(_icon "${NX_DEFAULT_ICON}")
  endif()
  message(STATUS "ff7-recomp-nx: icon ${_icon}")
  nx_generate_nacp(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/ff7-recomp-nx.nacp"
                   NAME "FF7 Recomp NX" AUTHOR "ff7-recomp-nx" VERSION "${FF7NX_NACP_VERSION}")
  # the launcher's romfs (brls: ${CMAKE_BINARY_DIR}/romfs, ff7nx_launcher_romfs above); the stub needs none
  set(_romfs)
  if(TARGET ff7nx_romfs)
    set(_romfs ROMFS ff7nx_romfs)
  endif()
  nx_create_nro(ff7-recomp-nx ICON "${_icon}" NACP "${CMAKE_CURRENT_BINARY_DIR}/ff7-recomp-nx.nacp" ${_romfs}
                OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/ff7-recomp-nx.nro")
endif()
