// conflict_checker.hpp: do mods get in each other's way? (ConflictChecker.java)
//
// Before a download only the catalog is known (no file lists), so before_install guesses from what the mods are: the same
// kind of replacement (two field model packs, two soundtracks, two gameplay overhauls, ...), and the Forbid entries in the
// mod.xml of mods already installed. After a download the real answer comes from report: the profile loaded exactly as the
// game loads it (conflicts_json, src/mods), listing the game files two enabled mods both replace -- the one higher in the
// list wins, as in the game and in 7th Heaven -- and the mods' own Compatibility Require/Forbid declarations.
#pragma once
#include <array>
#include <map>
#include <string>
#include <vector>

#include "catalog_mod.hpp"
#include "mod_library.hpp"

namespace ff7l::ConflictChecker {

struct Warning {
    std::string text;
    bool serious = false;   // declared incompatible, or two gameplay overhauls
};

// Warnings for installing `wanted` (in order; requirements included) next to the enabled mods in `lib`. A new mod goes to
// the bottom of the Mods list, so where files overlap the mods already there win.   (:115-149)
std::vector<Warning> before_install(const CatalogView &cat, const ModLibrary &lib,
                                    const std::vector<const CatalogMod *> &wanted);

// Friendly names for the folders the game's files live in (keys' first part).   (:154-181)
std::string area(const std::string &folder);

struct Report {   // :183-200
    std::vector<Warning> lines;
    int overlaps = 0, problems = 0;
    bool interface_below = false;   // a content mod above a user interface mod hides that mod's menu textures
    // Overlaps by library file: winner, loser (pair_names: their display names), and the friendly areas.
    std::vector<std::array<std::string, 2>> pairs, pair_names;
    std::vector<std::vector<std::string>> pair_areas;
    std::map<std::string, std::vector<std::string>> per_mod;   // lower-case file -> short notes for its row on the Mods page
    void note(const std::string &file, const std::string &s);
};

// :203-240. Options that need another mod, as their description says: an option that is on while that mod is not enabled.
void option_needs(Report &r, const ModLibrary &lib, const CatalogView &cat);
// :242-255. Interface mods belong above a content mod whose menu textures win over theirs (call after the pairs are filled).
void interface_order(Report &r, const ModLibrary &lib);
// The conflicts JSON turned into a Report, then option_needs and interface_order added (the three calls the launcher
// makes in a row, LauncherActivity.java:870-872). An empty or unreadable JSON skips only the JSON part: the other two still run.   (:257-329)
Report report(const std::string &conflicts_json, const CatalogView &cat, const ModLibrary &lib);
// An installed mod's own notes in a report (per_mod, by its library file, case ignored), for its catalog page
// (LauncherActivity.java:1423-1425): none when there is no report yet (r null) or it says nothing of the mod.
std::vector<std::string> notes_of(const Report *r, const std::string &file);

// The saved profile's enabled mods loaded as the game loads them: the game files two of them both replace, and their
// Compatibility declarations (src/mods ff7_mods_conflicts_json), under the overlay mutex. "{}" when the check gave nothing.
std::string conflicts_json(const std::string &profile_path);

}  // namespace ff7l::ConflictChecker
