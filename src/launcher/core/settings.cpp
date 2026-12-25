#include "settings.hpp"

#include "fsutil.hpp"
#include "json.hpp"
#include "log.hpp"

#include <cstdint>
#include <cstring>

namespace ff7l {

using nlohmann::json;

// Key, kind, int/bool default, string default, Java line (LauncherActivity.java unless named). crt_curvature and
// crt_vignette (:2014, :2021) are absent by default: derived (:3505-3515).
const SettingDefault kSettingDefaults[] = {
    {"menu_sounds", 'b', 1, "", "LauncherActivity.java:225"},
    {"game_language", 'i', 1, "", "LauncherActivity.java:1741"},
    {"fps", 'i', 3, "", "LauncherActivity.java:1794"},
    {"speed10", 'i', 10, "", "LauncherActivity.java:1852"},
    {"speed_steps", 'i', 0, "", "LauncherActivity.java:1866"},
    {"no_encounters", 'b', 0, "", "LauncherActivity.java:1883"},
    {"battle_plus", 'b', 0, "", "LauncherActivity.java:1890"},
    {"save_anywhere", 'b', 0, "", "LauncherActivity.java:1898"},
    {"gil", 'i', 1, "", "LauncherActivity.java:1901"},
    {"exp", 'i', 1, "", "LauncherActivity.java:1902"},
    {"ap", 'i', 1, "", "LauncherActivity.java:1903"},
    {"aspect", 'i', 2, "", "LauncherActivity.java:1913"},
    {"show_fps", 'b', 0, "", "LauncherActivity.java:1930"},
    {"resolution", 'i', 0, "", "LauncherActivity.java:1945"},
    {"crt_filter", 'b', 0, "", "LauncherActivity.java:1981"},
    {"crt_style", 'i', 0, "", "LauncherActivity.java:1992"},
    {"analog_controls", 'b', 0, "", "LauncherActivity.java:2220"},
    {"always_run", 'b', 0, "", "LauncherActivity.java:2228"},
    {"autofire", 'b', 0, "", "LauncherActivity.java:2236"},
    {"rumble", 'i', 0, "", "LauncherActivity.java:2274"},
    {"quickboot", 's', 0, "", "LauncherActivity.java:2296"},
    {"quick_launch", 'b', 0, "", "LauncherActivity.java (upstream 6218a39, #118)"},
    {"modcache_limit_mb", 'i', 0, "", "LauncherActivity.java:2369"},
    {"cache_refresh", 'b', 1, "", "LauncherActivity.java:2394"},
    {"cache_app_version", 's', 0, "", "LauncherActivity.java:2411 (NX: a string, M4b-R22)"},
    {"modcache_format", 'i', 0, "", "NX (S1c Task 15): the mod cache's format (CacheRefresh::kModCacheFormat); absent: this build's"},
    {"modcache_clear_on_close", 'b', 0, "", "LauncherActivity.java:2457"},
    {"modcache_prepare_mb", 'i', -1, "", "NX (S1c Task 7): -1 = the console's (console.hpp prepare_mb_default)"},
    {"button_map", 's', 0, "", "ButtonMap.java:17"},
    {"frameskip", 'b', 1, "", "NX (M4b-R8)"},
    {"catch_up", 'b', 1, "", "LauncherActivity.java:1890 (upstream c8202c6, #124)"},
    {"sharpen", 'i', 0, "", "LauncherActivity.java:2038 (upstream c8202c6, #132)"},
    {"hotkey_speed", 's', 0, "off", "Hotkeys.java (upstream a8ffbbb, #149); NX: a key per action, \"off\", \"l3\" or \"r3\""},
    {"hotkey_slow", 's', 0, "off", "Hotkeys.java"},
    {"hotkey_battles", 's', 0, "off", "Hotkeys.java"},
    {"hotkey_battle_plus", 's', 0, "off", "Hotkeys.java"},
    {"hotkey_auto", 's', 0, "off", "NX (upstream has no hotkey for auto battle)"},
    {"hotkey_save", 's', 0, "off", "Hotkeys.java"},
    {"hotkey_load", 's', 0, "off", "Hotkeys.java"},
    {"hotkey_notes", 'b', 1, "", "LauncherActivity.java (upstream 16c5a1e, #149): hotkey_note"},
    {"pad_layout", 's', 0, "nintendo", "NX"},
    {"debug_mode", 'b', 0, "", "NX (FF7_DEBUG in env.txt)"},
    {"catalog_view", 's', 0, "all", "NX (UI state)"},
};
const size_t kSettingDefaultsCount = sizeof(kSettingDefaults) / sizeof(kSettingDefaults[0]);

static const SettingDefault *find_default(const char *key) {
    for (size_t i = 0; i < kSettingDefaultsCount; i++)
        if (!strcmp(kSettingDefaults[i].key, key)) return &kSettingDefaults[i];
    return nullptr;
}

struct LauncherSettings::Impl {
    json doc = json::object();
};

LauncherSettings::LauncherSettings(std::string path) : path_(std::move(path)), impl_(std::make_shared<Impl>()) {}

const std::string &LauncherSettings::path() const { return path_; }

bool LauncherSettings::load(std::string *why) {
    if (why) why->clear();
    impl_->doc = json::object();
    if (!is_file(path_)) return true;   // missing: the defaults (no first-run import, design 6.3a)
    bool ok = false;
    const std::string text = read_file(path_, &ok);
    std::string problem;
    if (!ok) {
        problem = "cannot read " + path_;
    } else {
        json parsed;
        try {
            parsed = json::parse(text);
        } catch (const json::exception &e) {
            problem = std::string("corrupt ") + path_ + ": " + e.what();
        }
        if (problem.empty() && !parsed.is_object()) problem = "corrupt " + path_ + ": not a JSON object";
        if (problem.empty()) {
            impl_->doc = std::move(parsed);
            return true;
        }
    }
    const std::string bad = path_ + ".bad";
    if (rename_replace(path_, bad)) problem += " (kept as " + bad + ")";
    else problem += " (could not rename it to " + bad + ")";
    log("launcher: settings: %s", problem.c_str());
    if (why) *why = problem;
    return false;
}

bool LauncherSettings::save(std::string *err) { return write_atomic(path_, impl_->doc.dump(2) + "\n", err); }

int LauncherSettings::get_int(const char *key) const {
    auto it = impl_->doc.find(key);
    if (it != impl_->doc.end() && it->is_number_integer() && !it->is_number_unsigned()) {
        const long long v = it->get<long long>();
        if (v >= INT32_MIN && v <= INT32_MAX) return (int)v;
    } else if (it != impl_->doc.end() && it->is_number_unsigned()) {
        const unsigned long long v = it->get<unsigned long long>();
        if (v <= INT32_MAX) return (int)v;
    }
    const SettingDefault *d = find_default(key);
    return d && d->kind == 'i' ? d->i : 0;
}

bool LauncherSettings::get_bool(const char *key) const {
    auto it = impl_->doc.find(key);
    if (it != impl_->doc.end() && it->is_boolean()) return it->get<bool>();
    const SettingDefault *d = find_default(key);
    return d && d->kind == 'b' ? d->i != 0 : false;
}

std::string LauncherSettings::get_string(const char *key) const {
    auto it = impl_->doc.find(key);
    if (it != impl_->doc.end() && it->is_string()) return it->get<std::string>();
    const SettingDefault *d = find_default(key);
    return d && d->kind == 's' ? d->s : std::string();
}

std::string LauncherSettings::get_text(const char *key) const {
    auto it = impl_->doc.find(key);
    return it == impl_->doc.end() || it->is_string() ? get_string(key) : it->dump();
}

std::string LauncherSettings::get_json(const char *key) const {
    auto it = impl_->doc.find(key);
    return it == impl_->doc.end() ? "" : it->dump();
}

bool LauncherSettings::has(const char *key) const { return impl_->doc.contains(key); }
void LauncherSettings::set_int(const char *key, int v) { impl_->doc[key] = v; }
void LauncherSettings::set_bool(const char *key, bool v) { impl_->doc[key] = v; }
void LauncherSettings::set_string(const char *key, const std::string &v) { impl_->doc[key] = v; }
void LauncherSettings::erase(const char *key) { impl_->doc.erase(key); }

std::map<std::string, std::string> LauncherSettings::ffnx_chosen() const {
    std::map<std::string, std::string> out;
    static const char kPrefix[] = "ffnx.";
    const size_t plen = sizeof(kPrefix) - 1;
    for (auto it = impl_->doc.begin(); it != impl_->doc.end(); ++it) {
        const std::string &k = it.key();
        if (k.compare(0, plen, kPrefix) != 0 || k.size() == plen) continue;
        if (it->is_string() && !it->get<std::string>().empty()) out[k.substr(plen)] = it->get<std::string>();
    }
    return out;
}

std::map<std::string, std::string> LauncherSettings::ffnx_extra() const {
    std::map<std::string, std::string> out;
    auto it = impl_->doc.find("ffnx_extra");
    if (it == impl_->doc.end() || !it->is_object()) return out;
    for (auto e = it->begin(); e != it->end(); ++e) out[e.key()] = e->is_string() ? e->get<std::string>() : e->dump();
    return out;
}

}  // namespace ff7l
