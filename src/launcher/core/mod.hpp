// mod.hpp: ff7l::Mod and ff7l::ModOption, ported from ModLibrary.java:49-101 (the Java's Option and Mod classes). Used
// by the engine-file writers (game_install, profile_xml) and by the mod library (Task 5).
#pragma once
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "modinfo.hpp"

namespace ff7l {

using OptionValues = ff7mods::OptionValues;   // option id (lower case) -> value; src/mods/modinfo.hpp's

struct ModOption {
    std::string id, name, type, description;
    int default_value = 0;
    std::vector<std::pair<int, std::string>> values;   // (value id, name)
    std::vector<std::string> previews;                 // each choice's picture ("" = none)
};

struct FfnxSetting {   // [key, value, "id=v;id=v"]
    std::string key, value, when;
};

struct Mod {   // ModLibrary.java:49-101
    std::string file;   // name in mods/ (archive or folder)
    bool enabled = false;
    OptionValues chosen;   // option id (lower case) -> value
    std::string name, author, version, category, description, kind, error;   // error empty = none
    std::vector<ModOption> options;
    std::vector<std::string> unsupported;
    std::vector<FfnxSetting> ffnx;
    std::string id;   // mod.xml ID (lower case)
    // <Compatibility>: [mod id, why]. (`requires` is a C++20 keyword, hence requires_.)
    std::vector<std::pair<std::string, std::string>> requires_, forbids;
    std::vector<std::string> order_before, order_after;                   // lower case
    std::string hext;   // hext status as the last run applied it ("" = none)
    bool hext_problem = false;
    bool pending = false;                 // mod.xml not read yet
    std::optional<OptionValues> locked;   // the Mod Trimmer's lock (ModTrimmer::lock_all)

    // ModLibrary.java:75-78 (c5209b6): a trimmed mod's options are the values it was trimmed with
    void lock(const std::optional<OptionValues> &v) {
        locked = v;
        if (v) chosen = *v;
    }
    bool is_ui() const;                                                // :55
    std::string title() const;                                         // :82
    int value(const ModOption &o) const;                               // :83-86
    bool options_match(const std::string &when) const;                 // :87-100
};

}  // namespace ff7l
