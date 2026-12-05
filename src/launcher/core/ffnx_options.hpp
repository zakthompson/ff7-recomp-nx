// ffnx_options.hpp: Settings > Sound and Game options (FfnxOptions.java): FFNx.toml keys a player would otherwise edit by
// hand. Each is kept as "ffnx.<key>" in launcher.json once changed; a changed one wins over the mods (GameInstall).
#pragma once
#include <string>
#include <utility>
#include <vector>

namespace ff7l::FfnxOptions {
constexpr const char *PREFIX = "ffnx.";                          // FfnxOptions.java:15
constexpr const char *SHADOW_KEY = "ff7r_shadowmap_resolution";   // :17, lighting/config.toml's, not an FFNx.toml key

// A choice row has `choices` (value, name), def "-1"; a switch has no choices and def "true"/"false" (the template's).
struct Row {
    const char *key, *name;
    std::vector<std::pair<std::string, std::string>> choices;
    const char *def;
    const char *help = nullptr;   // the Java's help text (nullptr = none)
};
const std::vector<Row> &sound();   // :43-52
const std::vector<Row> &game();    // :54-72
}  // namespace ff7l::FfnxOptions
