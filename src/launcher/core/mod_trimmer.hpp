// mod_trimmer.hpp: ModTrimmer.java (c5209b6): which mods were trimmed, and the options they were trimmed with. A trimmed
// mod's options are locked to those values; they are kept in mods/trimmed.json with the mod's stamp, so a mod installed
// again (updated, or replaced by hand) is no longer marked trimmed. The native trim itself is run_trim (mod_trim.hpp).
#pragma once
#include <optional>
#include <string>
#include <vector>

#include "mod.hpp"

namespace ff7l {
namespace ModTrimmer {

// The option values the mod was trimmed with, or nullopt if it is not trimmed (or was installed again since).   (:65-84)
std::optional<OptionValues> locked(const std::string &mods_dir, const std::string &file);
// locked() for every mod of the list, reading trimmed.json once; Mod::lock sets each mod's `locked` and `chosen`.   (:68-72)
void lock_all(const std::string &mods_dir, std::vector<Mod> &mods);
// Marks the mod trimmed with these (full: every option's value) options. false with *err when trimmed.json cannot be written.   (:87-96)
bool mark(const std::string &mods_dir, const std::string &file, const OptionValues &options, long long bytes, std::string *err);
// Drops the mod's mark (it was removed); trimmed.json goes with its last entry.   (:99-106)
void forget(const std::string &mods_dir, const std::string &file);
// "1.5 GB", "2 MB", "1 KB": decimal units, as the Java's String.format.   (:108-112)
std::string size(long long bytes);

}  // namespace ModTrimmer
}  // namespace ff7l
