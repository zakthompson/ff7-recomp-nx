# borealis.cmake: the launcher's UI toolkit for the game NRO (src/nx/CMakeLists.txt, the --game build with
# FF7NX_LAUNCHER=brls). Borealis is zakthompson/borealis at Moonlight-Switch's commit, and SDL3 the XITRIX fork its
# submodule names, both pinned by tools/setup.sh (M4b-R1) into external/borealis and external/sdl3-brls.
#
# ff7nx_add_borealis(<target>)  (M4b-R2) builds borealis with its own library/CMakeLists.txt for Switch 2
#   (PLATFORM_SWITCH, PLATFORM_SWITCH2, USE_SDL3, BOREALIS_USE_VULKAN: native Vulkan over OunceVK, SDL3 for the window
#   and input) with Moonlight's definitions, and links <target> to `borealis` and `SDL3::SDL3`. SDL3 is added first,
#   so borealis' `if(NOT TARGET SDL3::SDL3)` skips its submodule path (empty: setup.sh fetches no submodules).
#   switch_wrapper.c is not compiled (borealis globs only lib/platforms/switch/*.cpp): its userAppInit would run in
#   game mode too. src/launcher/nx_services.c opens those services in launcher mode instead (M4b-R4).
# ff7nx_launcher_romfs(<dir>)  makes <dir> the NRO's romfs: the borealis resources the launcher uses on Switch
#   (FF7NX_BOREALIS_ROMFS, an allow-list: BRLS_RESOURCES is romfs:/) and the launcher's own src/launcher/res over them.
#   Borealis' fonts (switch_font.ttf, switch_icons.ttf: Nintendo's and Morisawa's, desktop_font.cpp only; on Switch
#   switch_font.cpp loads the system's shared fonts) and its demo assets (img/pokemon, demo XML and strings, the
#   borealis logos, the GLFW window icon) are not the project's to ship (R30), and tools/nx/kit_gate.py refuses the
#   fonts and img/pokemon in a kit's romfs. Copied at configure time
#   (nx_create_nro needs the folder then); each source file is a configure dependency. It also makes the asset target
#   ff7nx_romfs (devkitPro's DKP_ASSET_FOLDER/DKP_ASSET_FILES), which nx_create_nro(... ROMFS ff7nx_romfs) turns into
#   --romfsdir=<dir> with every copied file an input of the NRO.
set(FF7NX_BOREALIS_DIR "${FF7_ROOT}/external/borealis" CACHE PATH "borealis (tools/setup.sh pins it, M4b-R1)")
set(FF7NX_SDL3_DIR "${FF7_ROOT}/external/sdl3-brls" CACHE PATH "borealis' SDL3 (tools/setup.sh pins it, M4b-R1)")

function(ff7nx_add_borealis target)
  if(NOT TARGET borealis)
    foreach(_d "${FF7NX_BOREALIS_DIR}/library" "${FF7NX_SDL3_DIR}")
      if(NOT EXISTS "${_d}/CMakeLists.txt")
        message(FATAL_ERROR "ff7nx_add_borealis: ${_d}/CMakeLists.txt is missing (run bash tools/setup.sh)")
      endif()
    endforeach()
    # these variables live in this function's scope, which both subdirectories inherit
    set(CMAKE_POLICY_VERSION_MINIMUM 3.5)   # tweeny asks for CMake 3.0 (Moonlight's configure passes the same)
    set(PLATFORM_SWITCH ON)
    set(PLATFORM_SWITCH2 ON)
    set(USE_SDL3 ON)
    set(BOREALIS_USE_VULKAN ON)
    set(BRLS_UNITY_BUILD OFF)   # borealis' commonOption.cmake (not included here) gives it a value
    # SDL3: static, no tests; the GL/EGL/Vulkan/GPU paths off on Switch 2 (borealis owns the Vulkan renderer: the
    # values borealis' CMakeLists sets before it would add its own SDL3)
    set(SDL_SHARED OFF CACHE BOOL "Build a shared SDL3 library" FORCE)
    set(SDL_STATIC ON CACHE BOOL "Build a static SDL3 library" FORCE)
    set(SDL_TEST_LIBRARY OFF CACHE BOOL "Build the SDL3 test library" FORCE)
    set(SDL_TESTS OFF CACHE BOOL "Build the SDL3 tests" FORCE)
    set(SDL_EXAMPLES OFF CACHE BOOL "Build the SDL3 examples" FORCE)
    set(SDL_INSTALL OFF CACHE BOOL "Enable installation of SDL3" FORCE)
    foreach(_f OPENGL OPENGLES OPENGL_EGL VULKAN GPU RENDER_GPU)
      set(SDL_${_f} OFF CACHE BOOL "Disabled for the native Borealis backend" FORCE)
    endforeach()
    set(CMAKE_DISABLE_PRECOMPILE_HEADERS ON)
    add_subdirectory("${FF7NX_SDL3_DIR}" "${CMAKE_BINARY_DIR}/sdl3-brls" EXCLUDE_FROM_ALL)
    if(NOT TARGET SDL3::SDL3)   # SDL3's CMake names its static build SDL3::SDL3 itself when no shared one is built
      add_library(SDL3::SDL3 ALIAS SDL3-static)
    endif()
    add_subdirectory("${FF7NX_BOREALIS_DIR}/library" "${CMAKE_BINARY_DIR}/borealis" EXCLUDE_FROM_ALL)
    # Moonlight's Switch 2 definitions (its toolchain.cmake adds them to every target), here on these two only
    target_compile_definitions(SDL3-static PRIVATE PLATFORM_SWITCH PLATFORM_SWITCH2 HAS_SOCKLEN_T=1)
    target_compile_definitions(borealis PRIVATE PLATFORM_SWITCH PLATFORM_SWITCH2 HAS_SOCKLEN_T=1)
    message(STATUS "ff7-recomp-nx: borealis (${FF7NX_BOREALIS_DIR}) and SDL3 (${FF7NX_SDL3_DIR}) for Switch 2 (M4b-R2)")
  endif()
  target_link_libraries(${target} PRIVATE borealis SDL3::SDL3)
endfunction()

# what the NRO takes from borealis' resources (paths relative to resources/, regexes), each from a reference in
# borealis' Switch code: material/ (core/font.cpp: the Material icons, Apache-2.0, with their LICENSE.txt), img/sys/
# (switch_input.cpp's cursor, widgets/battery.cpp, widgets/wireless.cpp) and the i18n strings borealis reads
# ("hints/..."_i18n: hints.json; brls.json, its translations)
set(FF7NX_BOREALIS_ROMFS "^material/" "^img/sys/[^/]+\\.png$" "^i18n/[^/]+/(hints|brls)\\.json$")

function(ff7nx_launcher_romfs dir)
  file(REMOVE_RECURSE "${dir}")
  foreach(_src "${FF7NX_BOREALIS_DIR}/resources" "${FF7_ROOT}/src/launcher/res")
    if(NOT IS_DIRECTORY "${_src}")
      message(FATAL_ERROR "ff7nx_launcher_romfs: ${_src} is missing")
    endif()
    file(GLOB_RECURSE _files LIST_DIRECTORIES false RELATIVE "${_src}" "${_src}/*")
    list(FILTER _files EXCLUDE REGEX "(^|/)\\.gitignore$")
    if(_src STREQUAL "${FF7NX_BOREALIS_DIR}/resources")
      set(_keep "")
      foreach(_f IN LISTS _files)
        foreach(_re IN LISTS FF7NX_BOREALIS_ROMFS)
          if(_f MATCHES "${_re}")
            list(APPEND _keep "${_f}")
            break()
          endif()
        endforeach()
      endforeach()
      set(_files ${_keep})
    endif()
    foreach(_f IN LISTS _files)
      # file(COPY) keeps each file's time, so the NRO is remade when a source file changes
      get_filename_component(_sub "${_f}" DIRECTORY)
      file(COPY "${_src}/${_f}" DESTINATION "${dir}/${_sub}")
      set_property(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_src}/${_f}")
    endforeach()
  endforeach()
  file(GLOB_RECURSE _out LIST_DIRECTORIES false "${dir}/*")
  list(LENGTH _out _n)
  if(NOT TARGET ff7nx_romfs)
    add_custom_target(ff7nx_romfs)
  endif()
  set_target_properties(ff7nx_romfs PROPERTIES DKP_ASSET_FOLDER "${dir}" DKP_ASSET_FILES "${_out}")
  message(STATUS "ff7-recomp-nx: launcher romfs ${dir} (${_n} files: borealis' Switch resources, src/launcher/res)")
endfunction()
