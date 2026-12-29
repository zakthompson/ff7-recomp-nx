// mod_info.hpp: what a mod is, read with the game's own code (src/mods), as the Android launcher's native side did
// (src/android/ff7_launcher_jni.cpp: nativeModInfo, nativeModFile, Sfx_nativeModFiles).
#pragma once
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace ff7l {

// The mod's info JSON: keys kind, hasModXml, files, id, name, author, version, category, description, link, options,
// ffnx, requires, forbids, before, after, unsupported; or {"error": "..."}.
std::string mod_json(const std::string &path);

// One file from inside a mod (an IRO entry, or a file under a mod folder: "\" read as "/"), e.g. an option's preview
// picture. False when it is not there, is empty, is larger than 32 MB, or the name is empty or has "..".
bool read_mod_file(const std::string &mod_path, const std::string &name, std::vector<uint8_t> &out);

// The mod overlay is one global set (src/mods/mods.cpp): the conflict report, ModOverlay and Play each load it, one at a
// time. Whoever loads it unloads it (ff7_mods_load(nullptr, nullptr)) before letting go of this mutex: a loaded overlay has
// every enabled archive open, and Horizon neither renames nor deletes an open file, so no mod could be updated, trimmed or
// removed. ModDownloader's swap takes it too.
std::mutex &overlay_mutex();

// ff7_mods_cache_sync(1) for a scope: the overlay's cache prune (and the game cache's size-limit scan and eviction) run
// on this thread, so none is left running after it; the previous setting comes back at the scope's end, an exception
// included. Taken after overlay_mutex(), so one launcher caller sets and restores it at a time. That work stops at its next
// file once *cancel (may be null) is set or shutdown_requested() (ff7_mods_cache_stop); a later load goes on with it.
class ModsCacheSyncScope {
  public:
    explicit ModsCacheSyncScope(const std::atomic<bool> *cancel = nullptr);
    ~ModsCacheSyncScope();
    ModsCacheSyncScope(const ModsCacheSyncScope &) = delete;
    ModsCacheSyncScope &operator=(const ModsCacheSyncScope &) = delete;
  private:
    static int stop(void *cancel);
    int was_;
};

// The profile's enabled mods, loaded (into cache_dir) for a scope that holds overlay_mutex.
class ModOverlay {
  public:
    ModOverlay(const std::string &profile, const std::string &cache_dir);
    ~ModOverlay();
    ModOverlay(const ModOverlay &) = delete;
    ModOverlay &operator=(const ModOverlay &) = delete;
    // Where the game would read each of `rels` (paths relative to the game folder): the replacing file (an IRO entry is
    // extracted into cache_dir, or named in place, "iro:/...", which can be opened only while this lives), or "" where no
    // mod replaces it.
    std::vector<std::string> files(const std::vector<std::string> &rels) const;
  private:
    std::lock_guard<std::mutex> lk_;
    // the load's prune of cache_dir (a mod's folder no mod in the profile uses) before the constructor returns: on the pool
    // (the menu sounds' load), and nothing of it left running when Play starts the game
    ModsCacheSyncScope sync_;
};

// ModOverlay::files, for paths that are only looked at
std::vector<std::string> mod_files(const std::string &profile, const std::string &cache_dir,
                                   const std::vector<std::string> &rels);

}  // namespace ff7l
