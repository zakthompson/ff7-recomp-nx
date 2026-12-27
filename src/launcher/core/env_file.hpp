// env_file.hpp: config/env.txt (M4b-R11). The launcher rewrites only FF7_BATTLE30, FF7NX_PAD_LAYOUT and FF7_DEBUG; every other
// line, comments included, is kept byte for byte. A missing key is appended; a missing file is created; a file that is
// there but cannot be read is left alone and the write fails ("cannot read <path>").
#pragma once
#include <string>

#include "paths.hpp"

namespace ff7l {
class EnvFile {
public:
    bool load(const std::string &path);   // false when the file is missing or unreadable (the text is then empty)
    void set(const std::string &k, const std::string &v);
    std::string text() const { return text_; }
    bool save(std::string *err);          // write_atomic to the loaded path
private:
    std::string path_, text_;
};
// k's value for a game started now, as nx_env_load (src/nx/nx_pure.c) reads path: the last "k=value" line. false: none
// (also: no such file). *ok false: the file cannot be read, and the card does not say that there is none.
bool env_file_value(const std::string &path, const std::string &k, std::string *value, bool *ok);
// FF7_BATTLE30 = 1 when fps is 5, else 0 (GameActivity.java:1255); FF7NX_PAD_LAYOUT = xbox | nintendo; FF7_DEBUG = 1
// with Settings > Troubleshooting > Debug mode, else 0 (the game's crash diagnostics: src/host/ff7_crash.c).
bool write_launcher_env(const Paths &p, int fps, bool xbox_layout, bool debug, std::string *err);
}  // namespace ff7l
