// ffnx_boot.cpp - FFNx's process attach, in a build that links FFNx (cmake/ffnx.cmake).
//
// On Windows FFNx is AF3DN.P and its DllMain runs before the game's WinMain: it detects the
// exe version from code bytes at 0x401004, fills the address tables (externals_102_us.h),
// reads FFNx.toml and installs its hooks (replace_function → recomp entry overrides here,
// src/ffnx_port/patch_recomp.cpp). Here the same DllMain runs from ff7_boot.c once the
// image is mapped and the guest heap is up, before the lifted entry is called.
//
// Both hooks are strong definitions of weak symbols in ff7_core, so the runtime without FFNx
// (the bridge self-test build) keeps working:
//   ffnx_bridge_register  exports FFNx's own new_dll_graphics_driver to the game (the
//                         bridge's stub driver in src/ffnx_bridge/ffnx_driver.cpp is unused)
//   ff7_ffnx_attach       calls DllMain(DLL_PROCESS_ATTACH)
#include <chrono>
#include <cstdio>
#include <string>
#include "guest_abi.h"
#include "ffnx_android.h"
#include "../hle/ff7_probe_skip.h"

void framegen_init();                                                       // framegen.cpp

extern "C" void *new_dll_graphics_driver(void *game_object);               // FFNx common.cpp
extern "C" BOOL WINAPI DllMain(HINSTANCE hinstDLL, DWORD fdwReason, LPVOID lpvReserved); // FFNx common.cpp
extern "C" void ffnx_recomp_report(void);                                   // patch_recomp.cpp

extern "C" void ffnx_bridge_register(void) {
    guest::guest_export<&new_dll_graphics_driver>("new_dll_graphics_driver");
}

extern long ff7_fps_limiter;                                                // FFNx cfg.cpp
// The folders FFNx looks in for loose files before the game's own (FFNx cfg.cpp, after its defaults and suffixes:
// hext_patching_path is "hext/ff7/en" by then).
extern std::string direct_mode_path, mod_path, override_mod_path, override_path, hext_patching_path,
    external_sfx_path, external_voice_path, external_ambient_path;
static bool g_ffnx_config_read;

// ff7_fps_limiter once DllMain has read FFNx.toml, else -1. nx_platform.c reaches it through a weak reference
// (the 120 Hz request, M4b-R13); the bring-up NRO has no FFNx, so there it is absent.
extern "C" long ff7_ffnx_fps_limiter(void) { return g_ffnx_config_read ? ff7_fps_limiter : -1; }

// FFNx.log in the headless runner (src/host/ff7_headless_main.c), as src/nx/nx_log.c does it on the console: in play its lines
// stay in the stream's buffer (FFNx log.cpp, nx-0037) and are written every 5 s (at each drawn frame: is it time?); 0: the way
// out has begun.
extern FILE *app_log;                                                       // FFNx log.cpp
extern "C" int ff7r_applog_in_play;                                         // FFNx log.cpp
extern "C" void ffnx_applog_play(int on) {
    static std::chrono::steady_clock::time_point last;
    __atomic_store_n(&ff7r_applog_in_play, on, __ATOMIC_RELEASE);
    const auto now = std::chrono::steady_clock::now();
    if (on && now - last < std::chrono::seconds(5)) return;
    last = now;
    if (app_log) std::fflush(app_log);
}
// The fault handler's write of what the buffer holds (src/host/ff7_crash.c); not while another thread is inside the stream.
extern "C" size_t ff7r_log_bytes(void);                                     // test_m3.cpp
extern "C" void ffnx_applog_crash(void) {
    if (app_log && ftrylockfile(app_log) == 0) {
        std::fflush(app_log);
        funlockfile(app_log);
    }
    if (const size_t n = ff7r_log_bytes()) std::fprintf(stderr, "[m3-test] FFNx.log: %zu bytes logged\n", n);
}

extern "C" int ff7_ffnx_attach(void) {
    framegen_init();   // before the renderer starts
    std::fprintf(stderr, "[ffnx] DllMain(DLL_PROCESS_ATTACH)\n");
    BOOL ok = DllMain(FFNX_MODULE, DLL_PROCESS_ATTACH, nullptr);
    g_ffnx_config_read = ok;
    if (ok) {
        // S1c Task 0: probes into those folders that neither the card nor a mod has are answered without the card
        // (src/hle/ff7_probe_skip.h; the mods were loaded before the image). DllMain's own probes ran as before.
        const ff7_probe_root roots[] = {
            {"direct_mode_path", direct_mode_path.c_str()}, {"mod_path", mod_path.c_str()},
            {"override_mod_path", override_mod_path.c_str()}, {"override_path", override_path.c_str()},
            {"hext_patching_path", hext_patching_path.c_str()}, {"external_sfx_path", external_sfx_path.c_str()},
            {"external_voice_path", external_voice_path.c_str()}, {"external_ambient_path", external_ambient_path.c_str()},
        };
        ff7_probe_skip_init(roots, (int)(sizeof roots / sizeof roots[0]));
    }
    ffnx_recomp_report();
    std::fprintf(stderr, "[ffnx] DllMain returned %d\n", (int)ok);
    return ok ? 0 : 1;
}
