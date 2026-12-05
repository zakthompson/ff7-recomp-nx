// game_install.hpp: the engine files the launcher writes at Play, ported from GameInstall.java:383-606 (M4b-R9, R19,
// R20): FFNx.toml (with the NX keys), lighting/config.toml, boosters.txt, modcache.txt and quickboot.txt.
#pragma once
#include <map>
#include <string>
#include <vector>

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
};

struct Language { int code; const char *name; const char *dir; };   // GameInstall.java:395
extern const Language kLanguages[4];

class GameInstall {
public:
    explicit GameInstall(const Paths &p) : paths_(p) {}
    int game_language = 1;   // FFNx game_language (1 English, 2 French, 3 German, 4 Spanish)
    bool crt_filter = false;
    int crt_style = 0;
    bool crt_curvature = false, crt_vignette = false, analog_controls = false;
    int resolution_scale = 0;   // 1-4 times the original, 0 automatic
    std::map<std::string, std::string> ffnx_options;   // FfnxOptions.chosen: key -> value
    std::map<std::string, std::string> ffnx_extra;     // M4b-R9 (4): FFNx keys set last (console tests)

    bool has_language(int code) const;   // game/data/lang-<dir> is a folder (:424)
    // :468-531, with M4b-R9's departures. Also writes lighting/config.toml, as the Java does.
    bool write_ffnx_toml(int fps_limiter, bool turbo, int aspect_ratio, bool show_fps, const std::vector<Mod> &mods,
                         int scale_cap, std::string *err);
    bool write_lighting_config(std::string *err);                      // :540-551
    bool write_boosters(const Boosters &b, std::string *err);          // :560-571
    bool write_mod_cache_limit(int mb, std::string *err);              // :574
    bool write_quickboot(const std::string &mode, std::string *err);   // :580; empty deletes
    static std::string toml_value(const std::string &v);               // :588-598
    static std::string toml_set(const std::string &toml, const std::string &key, const std::string &value);   // :601-606

private:
    Paths paths_;
};
}  // namespace ff7l
