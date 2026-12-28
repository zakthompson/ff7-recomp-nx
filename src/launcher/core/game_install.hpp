// game_install.hpp: the engine files the launcher writes at Play, ported from GameInstall.java:383-606 (M4b-R9, R19,
// R20): FFNx.toml (with the NX keys), lighting/config.toml, boosters.txt, modcache.txt and quickboot.txt.
#pragma once
#include <map>
#include <string>
#include <vector>

#include "ff7_hotkeys.h"   // src/host
#include "mod.hpp"
#include "paths.hpp"

namespace ff7l {

struct Boosters {   // writeBoosters' arguments (GameInstall.java:560)
    std::string speed = "1";
    int speed_steps = 0;
    bool no_encounters = false, battle_plus = false, frameskip = true, save_anywhere = false;
    int gil = 1, exp = 1, ap = 1;
    bool autofire = false;
    int rumble = 0;
    bool always_run = false;
    bool catch_up = true;   // GameInstall.java:633, :642 (upstream c8202c6, #124): catchup=; LauncherActivity.java:3690
    unsigned short hotkeys[FF7_HK_N] = {};   // upstream 2.0.57 (#149): each action's button (Play::hotkeys), 0 = off
    bool hotkey_notes = true;
};

struct Language { int code; const char *name; const char *dir; };   // GameInstall.java:395
extern const Language kLanguages[4];

class GameInstall {
public:
    explicit GameInstall(const Paths &p) : paths_(p) {}
    int game_language = 1;   // FFNx game_language (1 English, 2 French, 3 German, 4 Spanish)
    bool crt_filter = false;
    int crt_style = 0;
    int sharpen = 0;   // GameInstall.java:456 (upstream c8202c6, #132): 0 off .. 10 (FFNx sharpen, an FF7Recomp edit)
    bool crt_curvature = false, crt_vignette = false, analog_controls = false;
    int resolution_scale = 0;   // 1-4 times the original, 0 automatic
    std::string renderer_backend = "5";   // FFNx renderer_backend: "5" Vulkan (Switch 2), "1" OpenGL ES (Switch 1): ConsoleTraits
    std::map<std::string, std::string> ffnx_options;   // FfnxOptions.chosen: key -> value
    bool shadow_choice_to_ffnx = false;   // ConsoleTraits small_shadows: a chosen "Shadow detail" also goes to FFNx.toml
    bool automatic_to_ffnx = false;       // ConsoleTraits tells_automatic: whether resolution_scale is 0 also goes to FFNx.toml
    std::map<std::string, std::string> ffnx_extra;     // M4b-R9 (4): FFNx keys set last (console tests)

    bool has_language(int code) const;   // game/data/lang-<dir> is a folder (:424)
    // :468-531, with M4b-R9's departures. Also writes lighting/config.toml, as the Java does.
    bool write_ffnx_toml(int fps_limiter, bool turbo, int aspect_ratio, bool show_fps, const std::vector<Mod> &mods,
                         int scale_cap, std::string *err);
    bool write_lighting_config(std::string *err);                      // :540-551
    bool write_boosters(const Boosters &b, std::string *err);          // :560-571
    bool write_mod_cache_limit(int mb, std::string *err);              // :574
    bool write_quickboot(const std::string &mode, std::string *err);   // :580; empty deletes
    static std::string toml_value(const std::string &v);               // :664-677 (1ab16a5)
    static std::string toml_set(const std::string &toml, const std::string &key, const std::string &value);   // :601-606

private:
    Paths paths_;
};

// The button map (M4b-R12): config/buttons.txt holds "map=i0,...,i9" in ButtonMap's order. Identity, empty or invalid
// deletes the file (no file means M4a behaviour).
extern const char *const kButtonNames[10];   // NX labels: A B X Y L R ZL ZR Minus Plus
bool write_button_map(const Paths &p, const std::string &csv, std::string *err);
// ButtonMap.choose (:31-38): button now acts as `as`, and the button that was `as` takes button's old action. Returns the
// new csv ("0,1,...,9" when csv is empty or invalid and nothing changes).
std::string button_map_choose(const std::string &csv, int button, int as);
}  // namespace ff7l
