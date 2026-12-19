// play.hpp: LauncherActivity.play (LauncherActivity.java:3415-3466) and its helpers: every engine file the game reads,
// written from config/launcher.json at Play (M4b-R20), then the relaunch (the UI's part: ui/app.cpp). The Java's
// per-device parts are gone (Steam, cloud saves, frame generation, the renderer, the slang presets, the touch and
// second-screen extras): design §3.
#pragma once
#include <functional>
#include <string>
#include <vector>

#include "console.hpp"
#include "mod_library.hpp"
#include "paths.hpp"
#include "settings.hpp"

namespace ff7l {
class DownloadQueue;
}

namespace ff7l::Play {

// Settings > Frame rate's modes in the order it shows them (LauncherActivity.java:1794-1795): {0,1,2,5,3,4} on Switch 2,
// without 120 FPS (4) on Switch 1. By value: no static.
std::vector<int> fps_modes(Console c);
// A stored frame rate the console does not offer (120 FPS on Switch 1) becomes 60 FPS (3), logged. true if it changed.
bool clamp_to_console(LauncherSettings &s, Console c);
std::string fps_name(int mode);          // :2470-2479
std::string fps_detail(int mode);        // :2481-2490
int speed10(const LauncherSettings &s);  // boosterSpeed10 (:3600): 10, 15, 20 or 30
std::string speed_text(int speed10);     // speedText: "1", "1.5", "2", "3"
bool turbo(const LauncherSettings &s);   // boosterSpeed() > 1: speed10 / 10 > 1
bool crt_curvature(const LauncherSettings &s);   // :3505-3509: unset -> style 1 or 3
bool crt_vignette(const LauncherSettings &s);    // :3512-3515: unset -> style 0
int aspect(const LauncherSettings &s);           // M4b-R10: a stored 3 reads as 2

// Every engine file, from the settings: mods/profile.xml (the library, with the game language), game/FFNx.toml (and
// game/lighting/config.toml), modcache.txt, quickboot.txt, boosters.txt, config/env.txt and config/buttons.txt. The cache
// refresh (CacheRefresh::refresh, keyed on kit_version) runs first. quickboot_override "" = the "quickboot" setting
// (Continue passes "continue", a save-state slot "resume N"). false with *err at the first write that fails.
bool write_engine_files(const Paths &p, LauncherSettings &s, ModLibrary &lib, const std::string &quickboot_override,
                        const std::string &kit_version, std::string *err, Console c = kThisConsole);

// #118: Play at once when Quick Launch is on, this start came from hbmenu (not a return from the game), and the last game
// run ended cleanly (an unclean one, a crash, keeps the launcher up once).
bool quick_launch_now(const LauncherSettings &s, bool cold_start, bool last_run_unclean);

// L7: the host's fail-safe refused a Play (host::Commit::Refused*) after play_commit's request_shutdown, which aborts
// every curl transfer, and after the UI stopped the queue (DownloadQueue::shutdown). The request is withdrawn and
// make() gives a new queue (a stopped one does not start again), which is restored from queue.txt. online (the host
// opened the sockets again): the downloads carry on, as after the gate's Wait. Not online (fix round 1: the sockets
// stay closed): the queue is held for this start (DownloadQueue::hold_offline), its items kept for the next one.
// Returns the new queue.
DownloadQueue &resume_after_refusal(const std::function<DownloadQueue &()> &make, bool online);

// tests: each step's name as write_engine_files reaches it ("load", "refresh", "profile", "ffnx_toml", "modcache",
// "quickboot", "boosters", "env", "buttons"); null removes the hook
void set_trace_for_tests(void (*trace)(const char *step));

}  // namespace ff7l::Play
