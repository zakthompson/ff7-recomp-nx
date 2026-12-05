// profile_xml.hpp: mods/profile.xml for the game's ff7_mods_load (ModLibrary.writeMods, ModLibrary.java:425-440).
#pragma once
#include <string>
#include <vector>

#include "mod.hpp"

namespace ff7l {
// Atomic (<path>.part, then replace: M4b-R19). The bytes are the Java's.
bool write_mods(const std::string &profile_path, const std::string &language, const std::vector<Mod> &mods,
                std::string *err);
std::string xml_escape(const std::string &s);   // ModLibrary.java:704: & " < > only
}  // namespace ff7l
