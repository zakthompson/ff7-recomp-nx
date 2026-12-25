# src/launcher: the launcher's core library (M4b): pure C++ logic ported from the Android Java launcher, tested on the
# Mac by tools/test_launcher.sh, whose CORE_SRCS lists the same files (tests/launcher/test_core_sources.py checks both
# lists against src/launcher/core/*.cpp). Added by src/nx/CMakeLists.txt in the --game build; linked into the NRO in both
# launcher modes (FF7NX_LAUNCHER=brls|stub, M4b-R2). Later tasks add their sources to ff7_launcher_core below and
# their libraries to ff7l_link_deps (tools/test_launcher.sh mirrors that list for the Mac).
set(FF7L_CORE "${CMAKE_CURRENT_LIST_DIR}/core")
add_library(ff7_launcher_core STATIC
  "${FF7L_CORE}/log.cpp"
  "${FF7L_CORE}/cancel.cpp"
  "${FF7L_CORE}/paths.cpp"
  "${FF7L_CORE}/fsutil.cpp"
  "${FF7L_CORE}/settings.cpp"
  "${FF7L_CORE}/mod.cpp"
  "${FF7L_CORE}/ffnx_options.cpp"
  "${FF7L_CORE}/game_install.cpp"
  "${FF7L_CORE}/env_file.cpp"
  "${FF7L_CORE}/profile_xml.cpp"
  "${FF7L_CORE}/mod_info.cpp"
  "${FF7L_CORE}/mod_library.cpp"
  "${FF7L_CORE}/conflict_checker.cpp"
  "${FF7L_CORE}/mod_catalog.cpp"
  "${FF7L_CORE}/preview_cache.cpp"
  "${FF7L_CORE}/http.cpp"
  "${FF7L_CORE}/mod_downloader.cpp"
  "${FF7L_CORE}/download_queue.cpp"
  "${FF7L_CORE}/unzip.cpp"
  "${FF7L_CORE}/uninstall.cpp"
  "${FF7L_CORE}/save_states.cpp"
  "${FF7L_CORE}/save_files.cpp"
  "${FF7L_CORE}/psx_saves.cpp"
  "${FF7L_CORE}/file_browser.cpp"
  "${FF7L_CORE}/sfx.cpp"
  "${FF7L_CORE}/mod_trim.cpp"
  "${FF7L_CORE}/mod_trimmer.cpp"
  "${FF7L_CORE}/cache_refresh.cpp"
  "${FF7L_CORE}/text_keyboard_text.cpp"
  "${FF7L_CORE}/play.cpp"
  "${FF7L_CORE}/settings_rows.cpp"
  "${FF7L_CORE}/install_plan.cpp")
target_compile_features(ff7_launcher_core PUBLIC cxx_std_20)
# core/ (own headers), src/host (ff7_rename.h), src/nx (nx_log.h: NX_DIR, nx_logf), and borealis' include folder for the
# one nlohmann header (M4b-R6; core/json.hpp is the only file that names it)
target_include_directories(ff7_launcher_core PUBLIC
  "${FF7L_CORE}" "${CMAKE_CURRENT_LIST_DIR}" "${FF7_ROOT}/src/host" "${FF7_ROOT}/src/nx"
  "${FF7_ROOT}/external/borealis/library/include"
  "${FF7_ROOT}/src/mods")   # modinfo.hpp (OptionValues), header use only
target_include_directories(ff7_launcher_core SYSTEM PRIVATE "${FF7_ROOT}/external/deps/tomlplusplus/include")   # game_install.cpp: FFNx's TOML parser
target_compile_options(ff7_launcher_core PRIVATE -O1 -g -Wall -Werror)

# un7z: the .7z unpacker (un7z.c, no file mapping since M4b-R15) with the LZMA SDK's 7z reader (external/deps/lzma,
# public domain; tools/fetch_deps.sh). Its hooks are weak there and defined by the core (mod_downloader.cpp). LzmaDec.c is
# in ff7_core as well (the game's .iro reader): the same source, so whichever archive member the link takes first serves
# both. The decoder runs at -O2 (a 2 GB mod decodes for minutes).
set(FF7L_LZMA "${FF7_ROOT}/external/deps/lzma")
add_library(ff7_un7z STATIC
  "${CMAKE_CURRENT_LIST_DIR}/un7z.c"
  "${FF7L_LZMA}/7zArcIn.c" "${FF7L_LZMA}/7zBuf.c" "${FF7L_LZMA}/7zCrc.c" "${FF7L_LZMA}/7zCrcOpt.c" "${FF7L_LZMA}/7zDec.c"
  "${FF7L_LZMA}/7zStream.c" "${FF7L_LZMA}/7zAlloc.c" "${FF7L_LZMA}/7zFile.c" "${FF7L_LZMA}/Bcj2.c" "${FF7L_LZMA}/Bra.c"
  "${FF7L_LZMA}/Bra86.c" "${FF7L_LZMA}/BraIA64.c" "${FF7L_LZMA}/CpuArch.c" "${FF7L_LZMA}/Delta.c"
  "${FF7L_LZMA}/Lzma2Dec.c" "${FF7L_LZMA}/LzmaDec.c")
target_include_directories(ff7_un7z PUBLIC "${CMAKE_CURRENT_LIST_DIR}" PRIVATE "${FF7L_LZMA}")
target_compile_options(ff7_un7z PRIVATE -O2 -g)
set_source_files_properties("${CMAKE_CURRENT_LIST_DIR}/un7z.c" PROPERTIES COMPILE_OPTIONS "-Wall;-Werror")

# The launcher's whole NX dependency list, in one place. Later tasks add to this function only.
#  - PL1 (devkitPro's Switch 1 portlibs) curl 7.69.1, TLS through libnx's ssl service (ssl, nifm and csrng come with
#    libounce's libnx, as the bring-up NRO links it: FF7NX_TLS=libnx), minizip and zlib
#  - pugixml and the ogg/vorbis targets, which the game's build already defines (cmake/ffnx_deps.cmake, ffnx_audio.cmake)
#  - ff7_un7z (above), before minizip and zlib
function(ff7l_link_deps target)
  set(_pl1 "$ENV{DEVKITPRO}/portlibs/switch")
  foreach(_lib libcurl.a libminizip.a libz.a)
    if(NOT EXISTS "${_pl1}/lib/${_lib}")
      message(FATAL_ERROR "ff7l_link_deps: ${_pl1}/lib/${_lib} is missing (dkp-pacman: switch-curl, switch-zlib; libminizip.a is switch-zlib's)")
    endif()
  endforeach()
  target_include_directories(${target} PRIVATE "${_pl1}/include")
  target_link_libraries(${target} PUBLIC
    ffnx_pugixml ffnx_ogg ffnx_vorbis ff7_un7z
    "${_pl1}/lib/libcurl.a" "${_pl1}/lib/libminizip.a" "${_pl1}/lib/libz.a")
endfunction()
ff7l_link_deps(ff7_launcher_core)

# ff7_launcher_ui: the launcher's pages (M4b Task 14; ui/app.hpp): the TabFrame and its tabs over borealis, the core
# objects they share, Play and the UI's part of the shutdown. The borealis build only (FF7NX_LAUNCHER=brls): its host,
# nx_launcher_brls.cpp (in nx_game_main), runs it; the Mac desktop build (tools/build_launcher_mac.sh) compiles the same
# files with its own host. Linked before the core it calls (src/nx/CMakeLists.txt); make_kit.py's REQUIRED_RT_BRLS names
# libff7_launcher_ui.a.
if(FF7NX_LAUNCHER STREQUAL "brls")
  set(FF7L_UI "${CMAKE_CURRENT_LIST_DIR}/ui")
  add_library(ff7_launcher_ui STATIC
    "${FF7L_UI}/app.cpp"
    "${FF7L_UI}/home_tab.cpp"
    "${FF7L_UI}/game_files_tab.cpp"
    "${FF7L_UI}/get_mods_tab.cpp"
    "${FF7L_UI}/mod_page.cpp"
    "${FF7L_UI}/downloads_page.cpp"
    "${FF7L_UI}/mods_tab.cpp"
    "${FF7L_UI}/saves_tab.cpp"
    "${FF7L_UI}/file_browser.cpp"
    "${FF7L_UI}/settings_tab.cpp")
  target_link_libraries(ff7_launcher_ui PUBLIC ff7_launcher_core)
  target_compile_options(ff7_launcher_ui PRIVATE -O1 -g -Wall -Werror)
  ff7nx_add_borealis(ff7_launcher_ui)   # borealis' headers and definitions (the NRO links borealis itself)
endif()
