// mod_library.hpp: the mods the launcher manages (ModLibrary.java:104-702): every .iro archive and folder in mods/, in the
// player's priority order (first wins, as in 7th Heaven), each enabled or not, with its option choices. Saved as
// mods/profile.xml, which the game's mod overlay reads at boot (src/mods/mods.h); disabled mods stay in the file so order
// and options survive. Named profiles are profiles/<name>.xml; the active one is mirrored as profile.xml.
#pragma once
#include <functional>
#include <string>
#include <vector>

#include "mod.hpp"
#include "paths.hpp"

namespace ff7l {

// One line of a profile: an installed mod (path), or one a ready-made setup is still waiting to download (catalog id and
// name, no path yet).   (ModLibrary.java Entry, :447-452)
struct ProfileEntry {
    std::string path, id, name;
    bool enabled = false;
    OptionValues chosen;
    bool waiting() const { return path.empty(); }
};

class ModLibrary {
public:
    static constexpr const char *DEFAULT_PROFILE = "Default";   // :443

    explicit ModLibrary(const Paths &p);

    std::vector<Mod> mods;   // replaced whole on load; workers get copies (:107-110)
    std::string language = "en";   // the game language (en, fr, de, es): mods pick their files for it

    // Re-read the folder and the saved profile. New mods are added at the end, disabled. With only_cached (the UI thread),
    // mods whose info is not cached are listed by file name and marked pending instead of opened; false if any is pending:
    // warm() and load again.   (:161-219)
    bool load(bool only_cached = false);
    // Read every mod in the folder that is not cached yet (on a background thread; stops at shutdown_requested, M4b-R25).   (:146-152)
    void warm();
    // Write profile.xml and the active profile's own copy.
    bool save(std::string *err);

    void move(size_t from, size_t to);   // :351 (a bad index does nothing)
    bool interface_first();              // :341 user interface mods above all others; true if it changed
    // 7th Heaven's Auto-sort (:373-402); catalog_category fills in a category mod.xml lacks. True if the order changed.
    bool auto_sort(const std::function<std::string(const Mod &)> &catalog_category);
    static int category_rank(const std::string &category);   // CATEGORY_ORDER :358-360
    // What changes when a mod is replaced (:125-132): "f<len>/<ms>" for an archive; "d<ms>/<len>/<ms>" for a folder (its
    // own time, then its mod.xml's length and time).
    static std::string stamp(const std::string &path);
    void read_hext_status();   // :223-260
    int enabled_count() const;
    const Mod *by_file(const std::string &file) const;   // case-insensitive
    // by_file(file)'s title, or file itself when the library has no such mod (L6: a row whose file has gone)
    std::string title_of(const std::string &file) const;

    std::string mods_dir() const { return dir_; }
    std::string profile_path() const;   // mods/profile.xml

    // profiles (:443-702)
    std::string active_profile() const;   // profiles/active.txt trimmed, else DEFAULT_PROFILE
    std::vector<std::string> profile_names() const;          // sorted ignoring case, the active one included
    std::string profile_file(const std::string &name) const; // :465-469
    // profileName's text (LauncherActivity.java:3700-3705): the typed name trimmed, each run of white space one space,
    // at most PROFILE_NAME_MAX characters. "" = no name.
    static constexpr size_t PROFILE_NAME_MAX = 40;
    static std::string tidy_profile_name(const std::string &typed);
    static std::vector<ProfileEntry> read_profile(const std::string &path);
    bool write_profile(const std::string &name, const std::vector<ProfileEntry> &entries, std::string *err) const;
    // Switches to another profile (the one left keeps its changes); a name with no file yet starts with every mod off.
    bool switch_profile(const std::string &name, const std::function<std::string(const std::string &)> &id_to_file,
                        std::string *err);
    // A copy of the active profile, or every mod off. Then it is the active one.
    bool new_profile(const std::string &name, bool copy, std::string *err);
    bool rename_profile(const std::string &from, const std::string &to, std::string *err);
    bool delete_profile(const std::string &name, std::string *err);   // the active one: refused
    // The active profile's file from the mod list as it is now; the mods it still waits for keep their place (after the
    // line that was above them).   (:565-584)
    bool save_active_profile(std::string *err);
    std::vector<ProfileEntry> waiting_for(const std::string &name) const;   // the mods a profile still waits for
    // A newly installed mod is switched on (the library lists new files last, off): LauncherActivity.enableNew
    // (LauncherActivity.java:1533-1537): load, enable, save.
    void enable_new(const std::string &file);

private:
    std::string dir_, profiles_dir_;
    bool read_info(Mod &m, bool only_cached);
    bool apply(const std::string &name, std::vector<ProfileEntry> entries,
               const std::function<std::string(const std::string &)> &id_to_file, std::string *err);
    bool set_active(const std::string &name, std::string *err) const;
};

}  // namespace ff7l
