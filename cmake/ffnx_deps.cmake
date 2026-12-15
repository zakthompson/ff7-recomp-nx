# Third-party libraries FFNx links against, built from source for Android at the versions
# FFNx pins (external/deps; see tools/fetch_deps.sh). zlib comes from the platform: the NDK's,
# macOS's libz, or the Switch portlib (ffnx_zlib).
#   ffnx_zlib, ffnx_png, ffnx_imgui, ffnx_pugixml, ffnx_xxhash (and ffnx_lsfg with FF7_FRAMEGEN)
set(FFNX_DEPS "${FF7_ROOT}/external/deps")

add_library(ffnx_zlib INTERFACE)
if(NINTENDO_SWITCH)
  # the Switch 1 portlib the Switch 2 toolchain finds second (as ff7_core, cmake/ff7core.cmake)
  find_path(FF7_ZLIB_INCLUDE zlib.h REQUIRED)
  target_include_directories(ffnx_zlib INTERFACE "${FF7_ZLIB_INCLUDE}")
endif()
target_link_libraries(ffnx_zlib INTERFACE z)

# libpng 1.6.59 with NEON filters; pnglibconf.h is the stock prebuilt config.
set(PNG_DIR "${FFNX_DEPS}/libpng")
add_library(ffnx_png STATIC
  ${PNG_DIR}/png.c ${PNG_DIR}/pngerror.c ${PNG_DIR}/pngget.c ${PNG_DIR}/pngmem.c
  ${PNG_DIR}/pngpread.c ${PNG_DIR}/pngread.c ${PNG_DIR}/pngrio.c ${PNG_DIR}/pngrtran.c
  ${PNG_DIR}/pngrutil.c ${PNG_DIR}/pngset.c ${PNG_DIR}/pngtrans.c ${PNG_DIR}/pngwio.c
  ${PNG_DIR}/pngwrite.c ${PNG_DIR}/pngwtran.c ${PNG_DIR}/pngwutil.c
  ${PNG_DIR}/arm/arm_init.c ${PNG_DIR}/arm/filter_neon_intrinsics.c ${PNG_DIR}/arm/palette_neon_intrinsics.c)
target_include_directories(ffnx_png PUBLIC "${FFNX_GEN_INC}/libpng16" "${PNG_DIR}")
target_compile_definitions(ffnx_png PRIVATE PNG_ARM_NEON_OPT=2)
target_compile_options(ffnx_png PRIVATE -w)
target_link_libraries(ffnx_png PUBLIC ffnx_zlib)
set_target_properties(ffnx_png PROPERTIES POSITION_INDEPENDENT_CODE ON)

# imgui 1.92.9 (FFNx's overlay/devtools; later the dual-screen companion panels)
set(IMGUI_DIR "${FFNX_DEPS}/imgui")
add_library(ffnx_imgui STATIC
  ${IMGUI_DIR}/imgui.cpp ${IMGUI_DIR}/imgui_draw.cpp ${IMGUI_DIR}/imgui_tables.cpp
  ${IMGUI_DIR}/imgui_widgets.cpp ${IMGUI_DIR}/imgui_demo.cpp)
target_include_directories(ffnx_imgui PUBLIC "${IMGUI_DIR}")
if(NINTENDO_SWITCH)
  # imgui's default "open in shell" (fork/execvp/waitpid) has no Horizon equivalent; FFNx never opens a URL
  target_compile_definitions(ffnx_imgui PRIVATE IMGUI_DISABLE_DEFAULT_SHELL_FUNCTIONS)
endif()
target_compile_options(ffnx_imgui PRIVATE -w)
set_target_properties(ffnx_imgui PROPERTIES POSITION_INDEPENDENT_CODE ON)

# pugixml 1.16
add_library(ffnx_pugixml STATIC "${FFNX_DEPS}/pugixml/src/pugixml.cpp")
target_include_directories(ffnx_pugixml PUBLIC "${FFNX_DEPS}/pugixml/src")
set_target_properties(ffnx_pugixml PROPERTIES POSITION_INDEPENDENT_CODE ON)

# xxHash 0.8.3
add_library(ffnx_xxhash STATIC "${FFNX_DEPS}/xxhash/xxhash.c")
target_include_directories(ffnx_xxhash PUBLIC "${FFNX_DEPS}/xxhash")
set_target_properties(ffnx_xxhash PROPERTIES POSITION_INDEPENDENT_CODE ON)

# lsfg-vk's frame generation engine, the performance variant (src/ffnx_port/framegen.cpp).
if(FF7_FRAMEGEN)
set(LSFG_DIR "${FFNX_DEPS}/lsfg-vk-android/framegen")
file(GLOB LSFG_SOURCES "${LSFG_DIR}/src/common/*.cpp" "${LSFG_DIR}/src/core/*.cpp" "${LSFG_DIR}/src/pool/*.cpp"
  "${LSFG_DIR}/v3.1p_src/*.cpp" "${LSFG_DIR}/v3.1p_src/shaders/*.cpp")
add_library(ffnx_lsfg STATIC ${LSFG_SOURCES} "${FFNX_DEPS}/volk/volk.c")
target_include_directories(ffnx_lsfg PUBLIC "${LSFG_DIR}/public" PRIVATE "${LSFG_DIR}/include" "${LSFG_DIR}/v3.1p_include" "${FFNX_DEPS}/volk")
target_compile_definitions(ffnx_lsfg PRIVATE VK_USE_PLATFORM_ANDROID_KHR=1 VK_NO_PROTOTYPES)
target_compile_options(ffnx_lsfg PRIVATE -w -O2 $<$<COMPILE_LANGUAGE:CXX>:-fexceptions> $<$<COMPILE_LANGUAGE:CXX>:-frtti>)
set_target_properties(ffnx_lsfg PROPERTIES POSITION_INDEPENDENT_CODE ON CXX_STANDARD 20)
endif()
