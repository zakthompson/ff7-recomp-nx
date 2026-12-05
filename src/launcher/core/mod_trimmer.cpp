// mod_trimmer.cpp: ModTrimmer.java (c5209b6) without its JNI half: mods/trimmed.json, the record of which mods were trimmed.
#include "mod_trimmer.hpp"

#include <chrono>
#include <cmath>
#include <mutex>

#include "fsutil.hpp"
#include "json.hpp"
#include "mod_library.hpp"

namespace ff7l {
namespace ModTrimmer {

using nlohmann::json;

namespace {

std::mutex g_lock;   // mark and forget are synchronized in the Java

std::string store(const std::string &mods_dir) { return mods_dir + "/trimmed.json"; }

json read(const std::string &mods_dir) {   // :40-48: unreadable gives an empty object
    bool ok = false;
    const std::string text = read_file(store(mods_dir), &ok);
    if (!ok) return json::object();
    json j = json::parse(text, nullptr, false);
    return j.is_object() ? j : json::object();
}

bool write(const std::string &mods_dir, const json &j, std::string *err) {   // :50-61 (write_atomic: M4b-R19)
    return write_atomic(store(mods_dir), j.dump(1), err);
}

std::optional<OptionValues> locked_in(const json &all, const std::string &mods_dir, const std::string &file) {   // :74-84
    auto it = all.find(lower_ascii(file));
    if (it == all.end() || !it->is_object()) return std::nullopt;
    auto st = it->find("stamp");
    if (st == it->end() || !st->is_string() || st->get<std::string>() != ModLibrary::stamp(mods_dir + "/" + file))
        return std::nullopt;
    OptionValues out;
    auto o = it->find("options");
    if (o != it->end() && o->is_object())
        for (auto kv = o->begin(); kv != o->end(); ++kv) out[kv.key()] = kv.value().is_number_integer() ? kv.value().get<int>() : 0;   // optInt
    return out;
}

}  // namespace

std::optional<OptionValues> locked(const std::string &mods_dir, const std::string &file) {   // :65
    return locked_in(read(mods_dir), mods_dir, file);
}

void lock_all(const std::string &mods_dir, std::vector<Mod> &mods) {   // :68-72
    if (!is_file(store(mods_dir))) {
        for (Mod &m : mods) m.locked = std::nullopt;
        return;
    }
    const json all = read(mods_dir);
    for (Mod &m : mods) m.lock(locked_in(all, mods_dir, m.file));
}

bool mark(const std::string &mods_dir, const std::string &file, const OptionValues &options, long long bytes, std::string *err) {   // :87-96
    std::lock_guard<std::mutex> g(g_lock);
    json all = read(mods_dir), j = json::object(), o = json::object();
    for (const auto &kv : options) o[lower_ascii(kv.first)] = kv.second;
    j["stamp"] = ModLibrary::stamp(mods_dir + "/" + file);
    j["options"] = o;
    j["bytes"] = bytes;
    j["when"] = (long long)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    all[lower_ascii(file)] = j;
    return write(mods_dir, all, err);
}

void forget(const std::string &mods_dir, const std::string &file) {   // :99-106
    std::lock_guard<std::mutex> g(g_lock);
    json all = read(mods_dir);
    if (all.erase(lower_ascii(file)) == 0) return;
    if (all.empty()) remove_tree(store(mods_dir));
    else write(mods_dir, all, nullptr);
}

// String.format(Locale.ROOT, "%.1f GB" / "%.0f MB" / "%.0f KB"), half up, in integers (printf would round halves to even)
std::string size(long long b) {   // :108-112
    if (b >= 1000000000LL) {
        const long long tenths = (b + 50000000LL) / 100000000LL;
        return std::to_string(tenths / 10) + "." + std::to_string(tenths % 10) + " GB";
    }
    if (b >= 1000000LL) return std::to_string((b + 500000LL) / 1000000LL) + " MB";
    return std::to_string(std::max(1LL, (b + 500LL) / 1000LL)) + " KB";
}

}  // namespace ModTrimmer
}  // namespace ff7l
