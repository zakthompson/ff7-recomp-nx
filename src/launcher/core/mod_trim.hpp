// mod_trim.hpp: the Mod Trimmer's native part (mod_trim.cpp, copied from upstream's src/android/mod_trim.cpp, M4b-R27).
#pragma once
#include <functional>
#include <string>

#include "mod.hpp"

namespace ff7l {

// What trimming a mod would remove (run = false: touches nothing) or remove it (run = true), as JSON: {error?, kind, files,
// bytes, keptFiles, keptBytes, dropped:[folder], kept:[folder]}. `path` must be a mod directly inside mods_dir (when
// mods_dir is not empty), and not a link. Slow: call it on a background thread.
std::string run_trim(const std::string &path, const OptionValues &chosen, const std::string &mods_dir, bool run);
// The running trim's progress: bytes for an archive (copy, then read back), files for a folder.
void trim_progress(long long *done, long long *total);
// Stops the running trim at its next step; an archive's original is then untouched and its .trimming removed.
void trim_cancel();
// tests: called before every copy step of an archive rewrite (null removes it)
void set_trim_step_hook_for_tests(std::function<void()> hook);

}  // namespace ff7l
