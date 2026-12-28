// console.hpp: which console the launcher core runs on, and what differs between them (S1b Task 2, spec §6.3.5). Header-only
// and constexpr: no function here is defined twice at link time and no table has a destructor (the exit path's rule).
// The NRO derives its console from the toolchain (libnx's Switch 1 has no __SWITCH2__); the Mac's tests and desktop launcher
// are Switch 2, and a test may force either with -DFF7L_SWITCH1=0|1. The builder stages the same values per console
// (builder/ff7nx/stage.py FFNX_OVERRIDES_FOR; tests/launcher/test_console_traits.py keeps the two in step).
#pragma once

#ifndef FF7L_SWITCH1
#if defined(__SWITCH__) && !defined(__SWITCH2__)
#define FF7L_SWITCH1 1
#else
#define FF7L_SWITCH1 0   // Switch 2, and the Mac's tests and desktop launcher
#endif
#endif
#define FF7L_SWITCH1_SCALE_CAP 2   // = stage.FFNX_OVERRIDES_SWITCH1["internal_resolution_scale"] (a test pins it)

namespace ff7l {

enum class Console { Switch1, Switch2 };

// Settings > Mod cache > Prepare's "Everything that fits": the stored value (Play::kPrepareEverythingMb). Prepare always
// leaves 1 GB of the SD card free, so every byte that fits
constexpr int kPrepareEverythingMb = 2147483647;

struct ConsoleTraits {
    const char *renderer_backend;   // FFNx.toml: "1" (OpenGL ES on switch-mesa) | "5" (Vulkan on OunceVK)
    bool offers_120;                // Settings > Frame rate offers mode 4, "120 FPS (experimental)"
    int scale_cap;                  // Automatic resolution's cap
    int prepare_mb_default;         // S1c Task 7: Settings > Mod cache > Prepare mods before playing, while unset (-1):
                                    // MB of mod files Play unpacks before the game starts (0: off). Switch 1 Everything that fits, Switch 2 off
                                    // (D9: it costs time at Play and card space)
    bool small_shadows;             // S1c Task 24: with no "Shadow detail" chosen the game uses a 1024 shadow map (FF7_LIGHT_LEAN's
                                    // default), not the lighting table's 4096; a chosen size goes to FFNx.toml as well
    bool tells_automatic;           // FFNx.toml says whether Resolution is Automatic: the game then draws handheld battles at the
                                    // screen's own size (FF7_BATTLE_RES, src/host/ff7_battle_res.h)
};

constexpr Console kThisConsole = FF7L_SWITCH1 ? Console::Switch1 : Console::Switch2;

constexpr ConsoleTraits console_traits(Console c) {
    switch (c) {
    case Console::Switch1:
        return {"1", false, FF7L_SWITCH1_SCALE_CAP, kPrepareEverythingMb, true, true};
    case Console::Switch2:
        return {"5", true, 2, 0, false, false};
    }
    return {"5", true, 2, 0, false, false};
}

constexpr const char *console_name(Console c) { return c == Console::Switch1 ? "Switch 1" : "Switch 2"; }

}  // namespace ff7l
