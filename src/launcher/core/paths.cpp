#include "paths.hpp"

#include "nx_log.h"   // NX_DIR

namespace ff7l {
std::string Paths::at(const char *rel) const { return root + "/" + rel; }
std::string Paths::game() const { return at("game"); }
std::string Paths::saves() const { return at("game/save"); }
std::string Paths::mods() const { return at("mods"); }
std::string Paths::profiles() const { return at("profiles"); }
std::string Paths::downloads() const { return at("downloads"); }
std::string Paths::catalogs() const { return at("catalogs"); }
std::string Paths::modcache() const { return at("modcache"); }
std::string Paths::cache(const char *sub) const { return root + "/cache/" + sub; }
std::string Paths::config(const char *name) const { return root + "/config/" + name; }
std::string Paths::savestates() const { return at("savestates"); }
std::string Paths::trash() const { return at("save-trash"); }
Paths Paths::sd() { return Paths{NX_DIR}; }
}  // namespace ff7l
