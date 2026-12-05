// mod_trim.hpp: the Mod Trimmer's native part (mod_trim.cpp, copied from upstream's src/android/mod_trim.cpp, M4b-R27).
#pragma once
#include <functional>
#include <string>

#include "mod.hpp"

namespace ff7l {

// What trimming a mod would remove (run = false: touches nothing) or remove it (run = true), as JSON: {error?, kind, files,
// bytes, keptFiles, keptBytes, dropped:[folder], kept:[folder]}. `path` must be a mod directly inside mods_dir (when
// mods_dir is not empty; it must be when run is true), and not a link. The caller calls trim_begin() first. Slow: call it on a background thread.
std::string run_trim(const std::string &path, const OptionValues &chosen, const std::string &mods_dir, bool run);
// Call when a trim is queued (before anything can cancel it): it resets the cancel flag, which run_trim no longer does, so a
// trim the user backed out of while it was queued (trim_cancel before run_trim) stops at once and deletes nothing.
void trim_begin();
// An archive's trim sets the mod aside as <mod>.iro.bak while the new copy goes in. A stop in between leaves the mod missing
// with <mod>.iro.bak (the original) or a whole <mod>.iro.trimming beside it: this puts the .bak back (else a whole
// .trimming) and removes a .bak once <mod>.iro is there and reads back. Only names in mods_dir are touched. run_trim (run =
// true) and ModLibrary::load call it.
void recover_trim(const std::string &mods_dir);
// The running trim's progress: bytes for an archive (copy, then read back), files for a folder.
void trim_progress(long long *done, long long *total);
// Stops the running trim at its next step; an archive's original is then untouched and its .trimming removed.
void trim_cancel();
// tests: called before every copy step of an archive rewrite; false makes that step's write fail (null removes it)
void set_trim_step_hook_for_tests(std::function<bool()> hook);

}  // namespace ff7l
