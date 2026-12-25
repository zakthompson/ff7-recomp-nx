// settings_rows.cpp: see settings_rows.hpp. Line numbers are LauncherActivity.java's (upstream 5e7234a).
//
// Departures from the Java's text, each for a row design §3 drops (no row may mention frame generation, the renderer, the
// performance setting, the second screen or touch): the CRT filter's "(on the second screen too)" is cut; the resolution's
// "Automatic" says what it does on NX (the Java's "As Performance sets it": NX has no Performance setting, its cap is
// 2, M4b-R9); the boosters' in-game hint (bottom-screen buttons) is cut to its first sentence. NX-only rows (no Java):
// frameskip (the Java's Performance "Balanced" sentence on it, M4b-R8), pad_layout (env.txt's FF7NX_PAD_LAYOUT) and
// modcache_prepare_mb (S1c Task 7: Play unpacks the mods' files before the game starts, play.hpp).
// Sharpen (upstream 2.0.37, #132, c8202c6 :2040): the Java's "Works with Vulkan and OpenGL ES; the TV, ..." loses its
// renderer clause (design §3), so its second sentence starts "The TV, ...". catch_up and sharpen cite c8202c6's lines.
// catch_up's place (final review M6): the Java puts it in Performance, after the perf choices (c8202c6 :1860-1892).
// NX has no Performance section (M4b-R8: the frameskip switch stands in for perf), so the row sits in Frame rate,
// right after the frame rate, with the Java's title and detail unchanged.
// A choice shows its name only (a SelectorCell); the Java's per-choice second lines are not shown.
#include "settings_rows.hpp"

#include <cstring>
#include <memory>

#include "ffnx_options.hpp"
#include "fsutil.hpp"
#include "game_install.hpp"
#include "play.hpp"

namespace ff7l {

namespace {
using Choices = std::vector<std::pair<std::string, std::string>>;

const char *keep(const std::string &s) { return (new std::string(s))->c_str(); }   // built once, never freed

Choices ints(std::initializer_list<std::pair<int, const char *>> l) {
    Choices c;
    for (auto &e : l) c.emplace_back(std::to_string(e.first), e.second);
    return c;
}

Choices multipliers() {   // multiplierRow (:4614): 1, 2, 5, 10
    Choices c;
    for (int g : {1, 2, 5, 10}) c.emplace_back(std::to_string(g), std::to_string(g) + "\xC3\x97");
    return c;
}

std::vector<SettingsRow> *build(Console c) {
    auto *r = new std::vector<SettingsRow>();
    r->push_back({"", "menu_sounds", "Menu sounds (FF7's own, from your game files)", "", 't', {}});   // :1732
    Choices langs;   // GameInstall.LANGUAGES (:1741): the page offers only those with data/lang-xx
    for (const Language &l : kLanguages) langs.emplace_back(std::to_string(l.code), l.name);
    r->push_back({"Language", "game_language", "Language",
                  "The game's text and menus. Mods that replace text (field scripts, battle commands) keep their own language.",
                  'c', langs});
    Choices fps;   // :1794-1795, fpsName
    for (int m : Play::fps_modes(c)) fps.emplace_back(std::to_string(m), Play::fps_name(m));
    r->push_back({"Frame rate", "fps", "Frame rate", "", 'c', fps});
    r->push_back({"Frame rate", "catch_up", "Skip frames to keep normal speed",   // upstream c8202c6 :1885-1892 (#124)
                  "When the device can't draw every frame, some are left undrawn so the game keeps its speed. Off: every "
                  "frame is drawn, and heavy scenes play slower.", 't', {}});
    Choices speed;   // :1852
    for (int t : {10, 15, 20, 30}) speed.emplace_back(std::to_string(t), Play::speed_text(t) + "\xC3\x97 speed");
    r->push_back({"Game boosters", "speed10", "Speed", "How the game starts.", 'c', speed});
    r->push_back({"Game boosters", "speed_steps", "Speed button", "", 'c',   // :1866
                  ints({{0, "1\xC3\x97 2\xC3\x97 3\xC3\x97"}, {1, "1\xC3\x97 1.5\xC3\x97 2\xC3\x97 3\xC3\x97"},
                        {2, "1.5\xC3\x97 on / off"}, {3, "2\xC3\x97 on / off"}, {4, "3\xC3\x97 on / off"}})});
    r->push_back({"Game boosters", "no_encounters", "No random battles", "Scripted battles and bosses still happen.", 't', {}});
    r->push_back({"Game boosters", "battle_plus", "Battle enhancement",
                  "The party's HP and MP stay full in battle, and the Limit gauge is full.", 't', {}});
    r->push_back({"Game boosters", "save_anywhere", "Save anywhere",
                  "Save from the menu outside save points too. Keep a second save file: a save made in the middle of an event "
                  "can leave you stuck.", 't', {}});
    r->push_back({"Game boosters", "gil", "Gil from battles", "", 'c', multipliers()});
    r->push_back({"Game boosters", "exp", "EXP from battles", "", 'c', multipliers()});
    r->push_back({"Game boosters", "ap", "AP from battles (materia growth)", "", 'c', multipliers()});
    r->push_back({"Game boosters", "frameskip", "Skip frames when sped up",   // NX (M4b-R8)
                  "When the game is sped up, draws only the frames normal speed would.", 't', {}});
    r->push_back({"Display", "aspect", "Aspect ratio", "", 'c',   // M4b-R10 (:1907-1912 without row 3)
                  ints({{0, "4:3, original"}, {2, "16:9 widescreen"}, {1, "Everything stretched to fill"}})});
    r->push_back({"Display", "show_fps", "Show the frame-rate counter", "", 't', {}});
    r->push_back({"Display", "resolution", "Resolution",
                  "What the game is drawn at before it is fitted to the screen. Above the screen's own resolution it is "
                  "sharper (supersampling), but the GPU works harder: 4\xC3\x97 draws about 3 times the pixels of a 1080p "
                  "screen.", 'c',
                  ints({{0, "Automatic (recommended)"}, {1, "Original"}, {2, "2\xC3\x97"}, {3, "3\xC3\x97"}, {4, "4\xC3\x97"}})});
    Choices sharpen;   // upstream c8202c6 :2034-2052 (#132): a 0..10 SeekBar, "off" or progress * 10 + "%"
    sharpen.emplace_back("0", "off");
    for (int v = 1; v <= 10; v++) sharpen.emplace_back(std::to_string(v), std::to_string(v * 10) + "%");
    r->push_back({"Display", "sharpen", "Sharpen",
                  "Makes small details crisper, with hardly any work for the device. The TV, Sharp monitor and Soft TV "
                  "styles below don't use it", 'c', sharpen});
    r->push_back({"Display", "crt_filter", "CRT filter", "Scanlines and a phosphor mask, like an old TV", 't', {}});
    r->push_back({"Display", "crt_style", "CRT style", "", 'c',   // #114
                  ints({{0, "Classic"}, {1, "TV"}, {2, "Sharp monitor"}, {3, "Soft TV"}})});
    r->push_back({"Display", "crt_curvature", "Curvature", "A rounded tube: the picture bulges towards its corners", 't', {}});
    r->push_back({"Display", "crt_vignette", "Vignette", "Darker edges and corners", 't', {}});
    // ffnxSections (:4154-4171): Sound, then Game options, one row per FfnxOptions row
    for (int pass = 0; pass < 2; pass++) {
        const char *section = pass == 0 ? "Sound" : "Game options";
        for (const FfnxOptions::Row &o : pass == 0 ? FfnxOptions::sound() : FfnxOptions::game()) {
            r->push_back({section, keep(std::string(FfnxOptions::PREFIX) + o.key), o.name, o.help ? o.help : "",
                          o.choices.empty() ? 't' : 'c', o.choices});
            if (!std::strcmp(o.key, FfnxOptions::SHADOW_KEY) && console_traits(c).small_shadows)   // S1c Task 24
                r->back().choices.front().second = "Default (Low)";
        }
    }
    r->push_back({"Controller", "analog_controls", "Analog stick",
                  "Tilt the left stick a little to walk, all the way to run. In battles the right stick turns the camera and "
                  "L2/R2 zoom it (FFNx's analogue controls)", 't', {}});
    r->push_back({"Controller", "always_run", "Always run",
                  "Moving runs on its own; hold the run button to walk instead. With the analog stick, a slight tilt still "
                  "walks", 't', {}});
    r->push_back({"Controller", "autofire", "Hold confirm to repeat in battles",
                  "Holding the confirm button keeps picking, about five times a second, like auto-fire. Outside battles it "
                  "presses once, as in the original", 't', {}});
    r->push_back({"Controller", "pad_layout", "Button positions", "", 'c',   // NX: FF7NX_PAD_LAYOUT (nx_platform.c)
                  {{"nintendo", "Nintendo positions"}, {"xbox", "Xbox positions"}}});
    r->push_back({"Controller", "button_map", "Buttons",
                  "What each button of a controller or keyboard does. Choosing one that is in use swaps the two.", 'a', {}});
    r->push_back({"Controller", "rumble", "Rumble", "", 'c',   // :2269-2272
                  ints({{0, "No rumble"}, {1, "Light rumble"}, {2, "Strong rumble"}})});
    // Hotkeys (upstream 2.0.57, #149; LauncherActivity.fillHotkeys): the Java asks for any button of a handheld; here the two a
    // player can spare. Auto battle: NX. What a stick with a hotkey no longer does stands once, in the first row.
    const Choices sticks = {{"off", "Off"}, {"l3", "Press left stick (L3)"}, {"r3", "Press right stick (R3)"}};
    r->push_back({"Hotkeys", ff7_hk_key(FF7_HK_SPEED), "Speed",
                  "Press a stick to change the speed, in the steps of Speed button. Each stick can have one hotkey, and then does "
                  "nothing else in the game when you press it: L3 no longer starts the L3 shortcuts, R3 no longer resets the camera.",
                  'c', sticks});
    r->push_back({"Hotkeys", ff7_hk_key(FF7_HK_SLOW), "Slow motion", "Half speed, then quarter speed, then normal.", 'c', sticks});
    r->push_back({"Hotkeys", ff7_hk_key(FF7_HK_BATTLES), "Random battles", "Turns random battles off and on.", 'c', sticks});
    r->push_back({"Hotkeys", ff7_hk_key(FF7_HK_ENHANCE), "Battle enhancement", "Turns full HP, MP and Limit on and off.", 'c', sticks});
    r->push_back({"Hotkeys", ff7_hk_key(FF7_HK_AUTO), "Auto battle", "The party attacks by itself, until you press it again.", 'c', sticks});
    r->push_back({"Hotkeys", ff7_hk_key(FF7_HK_SAVE), "Save state",
                  "Saves to the current slot, the one the quick menu starts on, over what is in it.", 'c', sticks});
    r->push_back({"Hotkeys", ff7_hk_key(FF7_HK_LOAD), "Load state",
                  "Loads the current slot, the one the quick menu starts on. Press twice: the first press only asks.", 'c', sticks});
    r->push_back({"Hotkeys", "hotkey_notes", "Hotkey notes", "Shows on the screen what a hotkey did.", 't', {}});
    r->push_back({"Start", "quickboot", "Start", "Any button stops the automatic start.", 'c',   // :2290-2296
                  {{"", "Normal"}, {"newgame", "Straight into a new game"}, {"continue", "Continue straight away"},
                   {"resume", "Resume the current save-state slot"}}});
    r->push_back({"Start", "quick_launch", "Quick Launch",   // upstream 6218a39 (#118)
                  "Opening ff7-recomp-nx from the homebrew menu starts the game straight away. Quit to launcher brings you "
                  "back here without starting it again. If the game didn't close properly last time, the launcher stays open instead.", 't', {}});
    r->push_back({"Mod catalogs", "subscriptions", "Mod catalogs",   // catalogSettings (:1675-1710)
                  "Catalogs list mods to install and update, as in 7th Heaven. Checked once a day when the launcher opens.",
                  'a', {}});
    r->push_back({"Mod cache", "modcache_size", "Size",   // modCacheSettings (:2336-2400)
                  "The game unpacks the files it uses from .iro mods here, so they load fast the next time. "
                  "Removing a mod deletes its files here too. Clearing it is safe: the files are unpacked again as the "
                  "game needs them.", 'a', {}});
    r->push_back({"Mod cache", "modcache_clear", "Clear the mod cache", "", 'a', {}});
    r->push_back({"Mod cache", "modcache_limit_mb", "Size limit",
                  "While you play, the files used longest ago are deleted to stay under it.", 'c',   // :2369
                  ints({{0, "No limit"}, {500, "500 MB"}, {1024, "1 GB"}, {2048, "2 GB"}, {4096, "4 GB"}})});
    r->push_back({"Mod cache", "modcache_prepare_mb", "Prepare mods before playing",   // NX (S1c Task 7): Play's "prepare"
                  "Unpacks mod files before the game starts so it doesn't stop to unpack them while you play. The first "
                  "time, and after you change mods, this can take a while for large mods. It always leaves 1 GB of the SD "
                  "card free.", 'c',
                  ints({{0, "Off"}, {512, "512 MB"}, {2048, "2 GB"}, {8192, "8 GB"}, {Play::kPrepareEverythingMb, "Everything that fits"}})});
    r->push_back({"Mod cache", "modcache_clear_on_close", "Clear it when the game closes",
                  "Each time you leave the game, the mod cache is emptied. Places load a little slower the first time in "
                  "each session", 't', {}});   // M4b-R21: done at the launcher's next start
    r->push_back({"Mod cache", "cache_refresh", "Clear it after updates",
                  "After an app update the app's own caches are emptied (the mod cache is kept), and a mod's unpacked files "
                  "are deleted when the mod is updated or replaced", 't', {}});   // #106 (M4b-R22: the kit's version; S1c Task 15)
    r->push_back({"Troubleshooting", "debug_mode", "Debug mode",   // NX: FF7_DEBUG in env.txt (src/host/ff7_crash.c)
                  "Records what the game is doing, so a crash can be traced: logs/trail.txt, kept as logs/trail.crash.txt "
                  "or trail.abort.txt after a crash, and extra lines in logs/ff7.log. The game may run a little slower. Turn it on when you "
                  "are asked to, or to report a crash.", 't', {}});
    return r;
}

// The kind settings.hpp's table gives a key ('i', 'b', 's'); crt_curvature and crt_vignette are bools that are absent by
// default (settings.cpp); "ffnx." keys are strings (FfnxOptions.java)
char kind_of(const char *key) {
    if (!std::strncmp(key, FfnxOptions::PREFIX, std::strlen(FfnxOptions::PREFIX))) return 's';
    if (!std::strcmp(key, "crt_curvature") || !std::strcmp(key, "crt_vignette")) return 'b';
    for (size_t i = 0; i < kSettingDefaultsCount; i++)
        if (!std::strcmp(kSettingDefaults[i].key, key)) return kSettingDefaults[i].kind;
    return 0;
}

const FfnxOptions::Row *ffnx_row(const char *key) {
    const size_t n = std::strlen(FfnxOptions::PREFIX);
    if (std::strncmp(key, FfnxOptions::PREFIX, n)) return nullptr;
    for (const auto *t : {&FfnxOptions::sound(), &FfnxOptions::game()})
        for (const FfnxOptions::Row &o : *t)
            if (!std::strcmp(o.key, key + n)) return &o;
    return nullptr;
}
}  // namespace

const std::vector<SettingsRow> &settings_rows() {
    static const std::vector<SettingsRow> *rows = build(kThisConsole);   // leaked on purpose: no destructor at the process exit
    return *rows;
}

std::vector<SettingsRow> settings_rows_for(Console c) {
    std::unique_ptr<std::vector<SettingsRow>> t(build(c));   // the rows' strings stay leaked (keep()), so the copy is safe
    return *t;
}

const SettingsRow *settings_row(const std::string &key) {
    for (const SettingsRow &r : settings_rows())
        if (key == r.key) return &r;
    return nullptr;
}

std::string settings_value(const LauncherSettings &s, const SettingsRow &row) {
    if (!std::strcmp(row.key, "crt_curvature")) return Play::crt_curvature(s) ? "true" : "false";
    if (!std::strcmp(row.key, "crt_vignette")) return Play::crt_vignette(s) ? "true" : "false";
    // U1 (Task 14 Minor 2): what Play uses. A stored aspect 3 is played as 2 (M4b-R10), and a speed10 that is not one of
    // the four falls back to the older "speed" or "turbo" (boosterSpeed10), so the page shows that, not the first choice
    if (!std::strcmp(row.key, "aspect")) return std::to_string(Play::aspect(s));
    if (!std::strcmp(row.key, "speed10")) return std::to_string(Play::speed10(s));
    // S1c Task 7: unset (-1) is the console's default, shown as the choice Play uses
    if (!std::strcmp(row.key, "modcache_prepare_mb")) return std::to_string(Play::prepare_mb(s, kThisConsole));
    if (const int a = ff7_hk_action(row.key); a >= 0) {   // what the game makes of them all
        unsigned short button[FF7_HK_N];
        Play::hotkeys(s, button, false);
        return ff7_hk_text(button[a]);
    }
    if (const FfnxOptions::Row *o = ffnx_row(row.key)) {   // ffnxRow (:4173-4194): unset is the row's default
        const std::string v = s.has(row.key) ? s.get_string(row.key) : "";
        return v.empty() ? o->def : v;
    }
    switch (kind_of(row.key)) {
    case 'b': return s.get_bool(row.key) ? "true" : "false";
    case 'i': return std::to_string(s.get_int(row.key));
    case 's': return s.get_string(row.key);
    default: return "";
    }
}

int settings_choice_index(const LauncherSettings &s, const SettingsRow &row) {
    const std::string v = settings_value(s, row);
    for (size_t i = 0; i < row.choices.size(); i++)
        if (row.choices[i].first == v) return (int)i;
    return 0;
}

void settings_set(LauncherSettings &s, const SettingsRow &row, const std::string &value) {
    if (ffnx_row(row.key)) {   // FfnxOptions keys are strings; a choice's Default ("-1") removes the key (:4193)
        if (row.kind == 'c' && value == "-1") s.erase(row.key);
        else s.set_string(row.key, value);
        return;
    }
    if (const int a = ff7_hk_action(row.key); a >= 0 && value != "off")   // a button does one thing: whoever had it is off
        for (int i = 0; i < FF7_HK_N; i++)
            if (i != a && s.get_text(ff7_hk_key(i)) == value) s.set_string(ff7_hk_key(i), "off");
    switch (kind_of(row.key)) {
    case 'b': s.set_bool(row.key, value == "true"); break;
    case 'i': {
        int v = 0;
        if (jparse_int(value, &v)) s.set_int(row.key, v);
        break;
    }
    case 's': s.set_string(row.key, value); break;
    default: break;
    }
}

}  // namespace ff7l
