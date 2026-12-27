// env_file.cpp: see env_file.hpp (M4b-R11). Lines match as the game's nx_env_load reads them: "KEY=value", key at the
// start of the line.
#include "env_file.hpp"

#include <sys/stat.h>

#include <algorithm>
#include <cerrno>

#include "fsutil.hpp"
#include "log.hpp"

namespace ff7l {

bool EnvFile::load(const std::string &path) {
    path_ = path;
    bool ok = false;
    text_ = read_file(path, &ok);
    if (!ok) text_.clear();
    return ok;
}

void EnvFile::set(const std::string &k, const std::string &v) {
    const std::string want = k + "=";
    size_t pos = 0;
    while (pos < text_.size()) {
        size_t end = text_.find_first_of("\r\n", pos);
        if (end == std::string::npos) end = text_.size();
        if (text_.compare(pos, want.size(), want) == 0) {   // the first line with the key; its terminator stays
            text_.replace(pos + want.size(), end - pos - want.size(), v);
            return;
        }
        pos = end;
        if (pos < text_.size() && text_[pos] == '\r' && pos + 1 < text_.size() && text_[pos + 1] == '\n') pos++;
        if (pos < text_.size()) pos++;
    }
    if (!text_.empty() && text_.back() != '\n' && text_.back() != '\r') text_ += "\n";
    text_ += want + v + "\n";
}

bool EnvFile::save(std::string *err) { return write_atomic(path_, text_, err); }

bool env_file_value(const std::string &path, const std::string &k, std::string *value, bool *ok) {
    bool read = false, found = false;
    const std::string text = read_file(path, &read), want = k + "=";
    struct stat st;
    *ok = read || (::stat(path.c_str(), &st) != 0 && errno == ENOENT);   // any other error: it may be there
    for (size_t pos = 0, nl; pos < text.size(); pos = nl + 1) {
        nl = std::min(text.find('\n', pos), text.size());
        if (nl - pos >= 1023 || text.compare(pos, want.size(), want) != 0) continue;   // nx_env_load drops an overlong line
        const std::string line = text.substr(pos, nl - pos);
        *value = line.substr(want.size(), line.find('\r') - want.size());
        found = true;
    }
    return found;
}

bool write_launcher_env(const Paths &p, int fps, bool xbox_layout, bool debug, std::string *err) {
    EnvFile e;
    const std::string path = p.config("env.txt");
    // final review M2: a file that is there but cannot be read (a transient SD error) is not rewritten with the two keys
    // alone, which would lose the player's other lines for good: Play fails with the reason, and the file stays as it is
    if (!e.load(path) && is_file(path)) {
        log("launcher: env.txt could not be read: kept as it is");
        if (err) *err = "cannot read " + path;
        return false;
    }
    e.set("FF7_BATTLE30", fps == 5 ? "1" : "0");
    e.set("FF7NX_PAD_LAYOUT", xbox_layout ? "xbox" : "nintendo");
    e.set("FF7_DEBUG", debug ? "1" : "0");
    return e.save(err);
}
}  // namespace ff7l
