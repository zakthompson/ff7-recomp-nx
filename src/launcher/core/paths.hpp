// paths.hpp: the launcher's folder layout under one root (M4b-R7). root is "sdmc:/ff7-recomp-nx" on the Switch (Android's
// `files`) and a temp folder in the tests.
#pragma once
#include <string>

namespace ff7l {
struct Paths {
    std::string root;
    std::string game() const;      // root/game
    std::string saves() const;     // root/game/save
    std::string mods() const;      // root/mods
    std::string profiles() const;  // root/profiles
    std::string downloads() const; // root/downloads
    std::string catalogs() const;  // root/catalogs
    std::string modcache() const;  // root/modcache
    std::string cache(const char *sub) const;   // root/cache/<sub>
    std::string config(const char *name) const; // root/config/<name>
    std::string savestates() const; // root/savestates
    std::string trash() const;     // root/save-trash
    std::string at(const char *rel) const;      // root/<rel>
    static Paths sd();             // NX_DIR (nx_log.h)
};
}  // namespace ff7l
