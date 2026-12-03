# The lifted game plus everything it runs on, shared by the headless runner and the app.
#   ff7_guest  OBJECT  generated/recomp/*.c (the lift)
#   ff7_core   STATIC  win32hle + FF7 HLE + host glue + FFNx bridge
# Set FF7_ROOT first. Options: FF7_TRACE (entry ring), FF7_WITH_BGFX (bring-up display),
# FF7_FLAT_MEMORY (guest memory model), FF7_AUDIO_OUT (sound output backend).

set(RT     "${FF7_ROOT}/external/pcrecomp/runtime")
set(GEN    "${FF7_ROOT}/generated/recomp")
set(HOST   "${FF7_ROOT}/src/host")
set(FF7HLE "${FF7_ROOT}/src/hle")
set(BRIDGE "${FF7_ROOT}/src/ffnx_bridge")
set(MODS   "${FF7_ROOT}/src/mods")
set(FF7_DEPS "${FF7_ROOT}/external/deps")

# FF7_NO_GUEST: the runtime alone, without the lift (the APK's on-device kit: the player's
# device lifts and compiles its own exe and links it with these archives; tools/build_device_kit.sh).
option(FF7_NO_GUEST "Build the runtime without generated/recomp (on-device kit)" OFF)
if(NOT FF7_NO_GUEST)
  if(NOT EXISTS "${GEN}/recomp_dispatch.c")
    message(FATAL_ERROR "generated/recomp is empty: run tools/run_lift.py lift first")
  endif()
  if(NOT EXISTS "${GEN}/recomp_variants.c")
    message(FATAL_ERROR "generated/recomp predates the variant table: re-run tools/run_lift.py lift")
  endif()
  if(NOT EXISTS "${GEN}/recomp_extents.c")
    message(FATAL_ERROR "generated/recomp has no function extents: run py tools/gen_extents.py generated/recomp")
  endif()
endif()

# Guest memory. Flat (Android): a guest VA is the host address of the same byte, the guest
# mapped below 2 GB. Base (Switch, macOS: nothing can be mapped that low): the guest's 2 GB
# live in one host window reserved above 4 GB, every crossing through G2H/H2G
# (external/pcrecomp/runtime/recomp32/guest_mem.h).
if(ANDROID)
  set(_ff7_flat_default ON)
else()
  set(_ff7_flat_default OFF)
endif()
option(FF7_FLAT_MEMORY "Flat guest memory (guest VA == host address; Android)" ${_ff7_flat_default})
if(FF7_FLAT_MEMORY)
  set(FF7_GUEST_DEFS RECOMP_FLAT_MEMORY RECOMP_STRICT_ICALL)
  message(STATUS "ff7_core: flat guest memory")
else()
  set(FF7_GUEST_DEFS RECOMP_STRICT_ICALL)
  message(STATUS "ff7_core: base-offset guest memory (guest window)")
endif()

# Where the DirectSound mixer's stream goes (src/hle/ff7_audio_out.h): aaudio (Android), audren
# (Switch 2: 48 kHz s16 stereo through aud:u) or null (no device: mixed and discarded on a 10 ms
# timer; the Mac). null and audren also mix a second source, FFNx's SoLoud on its null driver
# (ff7_audio_out_mix.c; patches/ffnx/nx-0005).
if(ANDROID)
  set(_ff7_audio_default aaudio)
elseif(NINTENDO_SWITCH)
  set(_ff7_audio_default audren)
else()
  set(_ff7_audio_default null)
endif()
set(FF7_AUDIO_OUT "${_ff7_audio_default}" CACHE STRING "Audio output backend: aaudio, audren or null")
set_property(CACHE FF7_AUDIO_OUT PROPERTY STRINGS aaudio audren null)
if(NOT FF7_AUDIO_OUT MATCHES "^(aaudio|audren|null)$")
  message(FATAL_ERROR "FF7_AUDIO_OUT must be aaudio, audren or null, not '${FF7_AUDIO_OUT}'")
endif()
if(FF7_AUDIO_OUT STREQUAL "audren" AND NOT NINTENDO_SWITCH)
  message(FATAL_ERROR "FF7_AUDIO_OUT=audren needs the Switch toolchain (libounce's audren); use null here")
endif()
if(NINTENDO_SWITCH AND NOT FF7_AUDIO_OUT STREQUAL "audren")
  # e.g. a build directory configured before audren existed keeps its cached null
  message(WARNING "FF7_AUDIO_OUT=${FF7_AUDIO_OUT} on the Switch: the console plays no sound (-DFF7_AUDIO_OUT=audren)")
endif()
message(STATUS "ff7_core: audio output ${FF7_AUDIO_OUT}")
option(FF7_TRACE "Lifted-function entry ring (src/host/ff7_trace.c)" OFF)
if(FF7_TRACE)
  list(APPEND FF7_GUEST_DEFS RECOMP_TRACE)
endif()

# Generated code: -O1 keeps compile time sane; no FP contraction so x87 results round
# like the original.
if(FF7_NO_GUEST)
  set(FF7_GEN_SOURCES "${FF7_ROOT}/src/host/ff7_no_guest.c")
else()
  file(GLOB FF7_GEN_SOURCES CONFIGURE_DEPENDS "${GEN}/recomp_*.c")
endif()
add_library(ff7_guest OBJECT ${FF7_GEN_SOURCES})
target_include_directories(ff7_guest PRIVATE "${RT}/recomp32" "${GEN}")
target_compile_definitions(ff7_guest PRIVATE ${FF7_GUEST_DEFS})
target_compile_options(ff7_guest PRIVATE -O1 -w -fno-strict-aliasing -ffp-contract=off
                       -include "${HOST}/portable_guest.h")
set_target_properties(ff7_guest PROPERTIES POSITION_INDEPENDENT_CODE ON)

add_library(ff7_core STATIC
  "${RT}/win32hle/host_lite.c"
  "${RT}/win32hle/host.c"
  "${RT}/win32hle/pe_loader.c"
  "${RT}/win32hle/guest_alloc.c"
  "${RT}/win32hle/kernel32.c"
  "${RT}/win32hle/kernel32_ext.c"
  "${RT}/win32hle/kernel32_crt.c"
  "${RT}/win32hle/gdi32.c"
  "${RT}/win32hle/user32.c"
  "${HOST}/ff7_boot.c"
  "${HOST}/ff7_runtime_hooks.c"
  "${HOST}/ff7_crash.c"
  "${HOST}/ff7_trace.c"
  "${HOST}/ff7_overrides.c"
  "${FF7HLE}/ff7_hle.c"
  "${FF7HLE}/ff7_kernel32.c"
  "${FF7HLE}/ff7_paths.c"
  "${FF7HLE}/ff7_virtual.c"
  "${FF7HLE}/ff7_af3dn.c"
  "${FF7HLE}/ff7_user32.c"
  "${FF7HLE}/ff7_winmm.c"
  "${FF7HLE}/ff7_com.c"
  "${FF7HLE}/ff7_ddraw.c"
  "${FF7HLE}/ff7_dsound.c"
  "${FF7HLE}/ff7_audio_out_${FF7_AUDIO_OUT}.c"
  "${FF7HLE}/ff7_msacm.c"
  "${FF7HLE}/ff7_dinput.c"
  "${BRIDGE}/ffnx_driver.cpp"
  "${BRIDGE}/ffnx_display.cpp"
  # 7th Heaven mod overlay (IRO archives, mod.xml, the profile; src/mods/mods.h)
  "${MODS}/lzs.c"
  "${MODS}/iro.cpp"
  "${MODS}/modinfo.cpp"
  "${MODS}/mods.cpp"
  "${MODS}/runtimevar.cpp"
  "${MODS}/hext.cpp"
  "${HOST}/ff7_hext.cpp"
  "${HOST}/ff7_savestate.c"
  "${HOST}/ff7_pad_common.c"
  "${FF7_ROOT}/src/interp/x86_interp.c"
  "${FF7_DEPS}/lzma/LzmaDec.c"
  "${FF7_DEPS}/pugixml/src/pugixml.cpp"
  $<TARGET_OBJECTS:ff7_guest>)
# Guest memory in both models: guest_mem.c holds the one g_mem_base (0 when flat) and the
# commit/committed bookkeeping; guest_mem_posix.c is the POSIX window layer (empty when flat);
# guest_mem_pick.c is the pure address picker (every platform, so the Mac tests it).
target_sources(ff7_core PRIVATE "${RT}/recomp32/guest_mem.c" "${RT}/recomp32/guest_mem_pick.c")
if(NINTENDO_SWITCH)
  # Horizon has no mmap: the window layer (the guest_mem_os_* functions) is guest_mem_horizon.c (R20).
  target_sources(ff7_core PRIVATE "${RT}/recomp32/guest_mem_horizon.c")
else()
  target_sources(ff7_core PRIVATE "${RT}/recomp32/guest_mem_posix.c")
endif()
target_include_directories(ff7_core PUBLIC "${RT}/recomp32" "${RT}/win32hle" "${GEN}" "${HOST}" "${FF7HLE}" "${BRIDGE}" "${MODS}"
  PRIVATE "${FF7_DEPS}/lzma" "${FF7_DEPS}/pugixml/src")
target_compile_definitions(ff7_core PUBLIC ${FF7_GUEST_DEFS})
target_compile_options(ff7_core PRIVATE -O1 -g -Wall -Wno-unused-function -Wno-unused-but-set-variable)
target_include_directories(ff7_core PRIVATE "${FF7_ROOT}/src/interp")
# The interpreter runs on the lifted code's machine state: same aliasing and x87 rounding
# rules as the generated code (ff7_guest above).
set_source_files_properties("${FF7_ROOT}/src/interp/x86_interp.c" PROPERTIES COMPILE_OPTIONS "-fno-strict-aliasing;-ffp-contract=off;-O2")
target_compile_features(ff7_core PUBLIC cxx_std_17)
set_target_properties(ff7_core PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(NINTENDO_SWITCH)
  # Static libounce: no dl, no pthread to name. zlib (save states, ff7_savestate.c) is a Switch 1
  # portlib the Switch 2 toolchain finds second.
  find_path(FF7_ZLIB_INCLUDE zlib.h REQUIRED)
  target_include_directories(ff7_core PRIVATE "${FF7_ZLIB_INCLUDE}")
  target_link_libraries(ff7_core PUBLIC m z)
else()
  target_link_libraries(ff7_core PUBLIC m z)    # z: save states (ff7_savestate.c)
endif()
if(FF7_AUDIO_OUT STREQUAL "aaudio")
  target_link_libraries(ff7_core PUBLIC aaudio)    # ff7_audio_out_aaudio.c (ff7_dsound.c mixer)
else()
  # null and audren pull their sources themselves: the DirectSound mix plus one added source
  target_sources(ff7_core PRIVATE "${FF7HLE}/ff7_audio_out_mix.c")
endif()
if(ANDROID)
  target_link_libraries(ff7_core PUBLIC log)       # ff7_crash.c: __android_log_assert (the headless runner too)
endif()
if(NOT ANDROID AND NOT NINTENDO_SWITCH)
  target_link_libraries(ff7_core PUBLIC pthread)
endif()

option(FF7_WITH_BGFX "Bring-up display through bgfx (needs a platform window)" OFF)
if(FF7_WITH_BGFX)
  include("${FF7_ROOT}/cmake/bgfx.cmake")
  target_compile_definitions(ff7_core PRIVATE FF7_WITH_BGFX=1)
  target_link_libraries(ff7_core PUBLIC bgfx)
endif()

# FFNx as the game's renderer and patch set (cmake/ffnx.cmake; src/ffnx_port/ffnx_boot.cpp):
# boot runs FFNx's DllMain, and the game's new_dll_graphics_driver is FFNx's own.
option(FF7_WITH_FFNX "Link FFNx (renderer, audio, movies, hooks)" OFF)
if(FF7_WITH_FFNX)
  if(NOT FF7_WITH_BGFX)
    include("${FF7_ROOT}/cmake/bgfx.cmake")
  endif()
  include("${FF7_ROOT}/cmake/ffnx.cmake")
  target_compile_definitions(ff7_core PRIVATE FF7_WITH_FFNX=1)
  target_link_libraries(ff7_core PUBLIC ffnx)    # cyclic with ffnx -> ff7_core; CMake repeats the pair
endif()
# Mach-O (macOS): an undefined weak reference must still be named at link time, where ELF makes
# it 0. Without FFNx these are absent: ld leaves them to dyld, which binds a missing weak import
# to NULL, so the `&sym ?` / `if (fn)` tests in ff7_af3dn.c, ff7_dsound.c, ff7_crash.c, ff7_boot.c hold.
if(APPLE AND NOT FF7_WITH_FFNX)
  foreach(s external_sfx_volume external_music_volume ff7r_sfx_boost ffnx_recomp_write_manifest ffnx_recomp_report
            ff7_ffnx_teardown)
    target_link_options(ff7_core INTERFACE "LINKER:-U,_${s}")
  endforeach()
endif()

# The renderer, its libraries and the runtime are optimised in every build type (a debug
# APK at -O0 runs FFNx/bgfx far below the game's frame rate). The lift keeps its own -O1.
foreach(t ff7_core ffnx bgfx bx bimg bimg_decode astcenc ffnx_png ffnx_imgui ffnx_pugixml ffnx_xxhash
          ffnx_ogg ffnx_vorbis ffnx_vgmstream ffnx_soloud ffnx_openpsf ffnx_lz4)
  if(TARGET ${t})
    target_compile_options(${t} PRIVATE -O2)
  endif()
endforeach()

# AddressSanitizer for the runtime (FF7_ASAN, gradle -Pasan=ON with -PbundleGame=ON): FFNx, bgfx,
# the port and the HLE, not the lift (its writes stay in the guest's own memory). The APK then
# carries the NDK's wrap.sh and ASan runtime (tools/asan/setup.sh, build.gradle).
option(FF7_ASAN "Build the native runtime with AddressSanitizer (development)" OFF)
if(FF7_ASAN)
  foreach(t ff7_core ffnx bgfx bx bimg bimg_decode astcenc ffnx_png ffnx_imgui ffnx_pugixml ffnx_xxhash
            ffnx_ogg ffnx_vorbis ffnx_vgmstream ffnx_soloud ffnx_openpsf ffnx_lz4 ffnx_spirv ffnx_lsfg ff7_rcheevos)
    if(TARGET ${t})
      target_compile_options(${t} PRIVATE -fsanitize=address -fno-omit-frame-pointer)
    endif()
  endforeach()
endif()
