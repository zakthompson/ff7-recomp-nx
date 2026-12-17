// settings_rows.hpp: the Settings page's table (design §2.5): one row per setting the NX launcher keeps, in the Java page's
// order (LauncherActivity.settingsPage, :1712-2316, with catalogSettings :1675 and modCacheSettings :2336), titles, details
// and choices copied from the Java. Every change goes to config/launcher.json at once (M4b-R20); the engine files are
// written only at Play (play.hpp).
#pragma once
#include <string>
#include <utility>
#include <vector>

#include "console.hpp"
#include "settings.hpp"

namespace ff7l {

struct SettingsRow {
    const char *section, *key, *title, *detail;   // section "" = no heading; detail "" = none
    char kind;   // 't' toggle, 'c' choice, 'a' action (the UI does it: subscriptions, modcache_size, modcache_clear,
                 // button_map)
    std::vector<std::pair<std::string, std::string>> choices;   // value, label ('c' only)
};
const std::vector<SettingsRow> &settings_rows();   // the table for kThisConsole, built once
std::vector<SettingsRow> settings_rows_for(Console c);   // a console's table, by value (Switch 1 has no 120 FPS row value)
const SettingsRow *settings_row(const std::string &key);   // null when no row has that key

// What a row shows, as a string: a toggle "true"/"false" (crt_curvature and crt_vignette derived while unset: play.hpp),
// a choice its stored value (aspect and speed10 as Play reads them: Play::aspect, Play::speed10) (an unset FfnxOptions row gives its default: "-1", Default, or the switch's). The int, bool and string settings
// (settings.hpp's kinds) and the "ffnx.<key>" strings (FfnxOptions.java) are each read their own way.
std::string settings_value(const LauncherSettings &s, const SettingsRow &row);
// The index of the row's current value in its choices (0 when none matches: the Java's RadioGroup shows none; the
// first is every table's default or "Default")
int settings_choice_index(const LauncherSettings &s, const SettingsRow &row);
// Stores a toggle ("true"/"false") or a choice's value under the row's key, as the Java's prefs.edit() does; an
// FfnxOptions choice "-1" (Default) removes the key (ffnxRow, :4193). Not saved: the caller saves (M4b-R20).
void settings_set(LauncherSettings &s, const SettingsRow &row, const std::string &value);

}  // namespace ff7l
