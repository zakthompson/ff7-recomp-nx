// settings.hpp: config/launcher.json (M4b-R8): one flat JSON object whose keys are the Android pref keys, with their
// Android defaults (kSettingDefaults, each with its Java line). Unknown keys survive a save.
#pragma once
#include <cstddef>
#include <map>
#include <memory>
#include <string>

namespace ff7l {

struct SettingDefault {
    const char *key;
    char kind;      // 'i' int, 'b' bool, 's' string
    int i;          // the int or bool default
    const char *s;  // the string default
    const char *java;
};
extern const SettingDefault kSettingDefaults[];
extern const size_t kSettingDefaultsCount;

class LauncherSettings {
public:
    explicit LauncherSettings(std::string path);   // Paths::config("launcher.json")
    // M4b-R8: a missing file gives the defaults (true, why empty); an unreadable or corrupt one is renamed
    // <path>.bad, the defaults are used, why says what was wrong and the result is false.
    bool load(std::string *why);
    bool save(std::string *err);   // write_atomic; unknown keys kept
    int get_int(const char *key) const;   // the default when absent or not an integer
    bool get_bool(const char *key) const;
    std::string get_string(const char *key) const;
    std::string get_text(const char *key) const;   // a string setting as the file has it: a value of another kind as its JSON
    std::string get_json(const char *key) const;   // the value as the file has it, "" when absent
    bool has(const char *key) const;
    void set_int(const char *key, int v);
    void set_bool(const char *key, bool v);
    void set_string(const char *key, const std::string &v);
    void erase(const char *key);
    // FfnxOptions.chosen (FfnxOptions.java:84): the "ffnx.<name>" keys holding a non-empty string, without the prefix
    std::map<std::string, std::string> ffnx_chosen() const;
    // NX: the "ffnx_extra" object (FFNx keys set last, for console tests), values as strings
    std::map<std::string, std::string> ffnx_extra() const;
    const std::string &path() const;

private:
    struct Impl;
    std::string path_;
    // the parsed document; a pimpl keeps nlohmann's header out of this one
    std::shared_ptr<Impl> impl_;
};

}  // namespace ff7l
