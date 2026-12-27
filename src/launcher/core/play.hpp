// play.hpp: LauncherActivity.play (LauncherActivity.java:3415-3466) and its helpers: every engine file the game reads,
// written from config/launcher.json at Play (M4b-R20), then the relaunch (the UI's part: ui/app.cpp). The Java's
// per-device parts are gone (Steam, cloud saves, frame generation, the renderer, the slang presets, the touch and
// second-screen extras): design §3.
#pragma once
#include <atomic>
#include <functional>
#include <string>
#include <vector>

#include "console.hpp"
#include "ff7_hotkeys.h"   // src/host
#include "mod_library.hpp"
#include "mods.h"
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
// Hotkeys (upstream 2.0.57, #149; src/host/ff7_hotkeys.h): each action's button as the game will have it: what is not understood is
// off, and of two with the same button the first has it. say: a log line for each such one (Play's).
void hotkeys(const LauncherSettings &s, unsigned short button[FF7_HK_N], bool say);

// S1c Task 7: Settings > Mod cache > Prepare mods before playing ("modcache_prepare_mb"): Everything's stored value
constexpr int kPrepareEverythingMb = ff7l::kPrepareEverythingMb;
// The setting's MB as Play uses it: unset or -1 is the console's default (ConsoleTraits::prepare_mb_default); 0 is off
int prepare_mb(const LauncherSettings &s, Console c);
// ff7_mods_prepare's budget for it: 0 for off, every byte (ULLONG_MAX) for Everything, else mb MB. The mod cache's size
// limit still caps it (0.8 x the limit: mods.h)
unsigned long long prepare_budget_bytes(int mb);
// The Play dialog's line for a progress report (S1c Task 15). Checking (the plan): "Checking mods: 2 of 6" (mods_done of
// mods_total); before the plan's first report (the load runs), "Preparing mods…". Unpacking: "Unpacking mods: 1,840 of
// 14,015 files (0.4 of 3.6 GB)": files and stored bytes, only what is being unpacked (files already there do not count).
// left_min (PrepareTimeLeft::minutes; negative: none) adds the time left while unpacking: ", less than a minute left" (0) or
// ", about N min left". Removing (a stale cache folder emptied inside the plan): "Removing old files of <mod>…" (mod: the
// archive's file name).
// Old copies (CacheRefresh::remove_unused_copies): "Looking for old mod files…", then "Removing old mod files: 12,000 of
// 48,000".
std::string prepare_text(const ff7_mods_prepare_progress &p, int left_min = -1);
// The line under it, for a report's phase: how often this comes, and what B does
const char *prepare_hint(int phase);

// The time left while Prepare unpacks (S1c Task 15, fix G). Measured in work, not bytes: a file costs time of its own (its
// create, close and rename), so thousands of files of a few hundred bytes are no small part of a run. The work still to do
// over the rate of the last kTimeLeftWindowS seconds of unpacking, smoothed (kTimeLeftSmoothS: how fast a new rate comes
// through). Shown from kTimeLeftAfterS seconds of unpacking and 1% of its work done; nothing before, nothing while no work is
// done. Only Unpacking reports count: the load and the plan (Checking) before it, however long, and files already there do
// not enter the rate. Pure: the caller gives each report with its time (RunClock's, below).
//
// One file's own cost as work, in bytes. Measured on a Switch 1 (its card, the default pace): 25 to 37 ms a file and 0.18 to
// 0.33 s a MB, so a file costs as much as 0.1 to 0.2 MB.
constexpr unsigned long long kWorkPerFile = 128ull << 10;
constexpr double kTimeLeftWindowS = 60;
constexpr double kTimeLeftAfterS = 10;
constexpr double kTimeLeftSmoothS = 20;
// The clock for PrepareTimeLeft: seconds that the program ran. HOME and sleep stop all of it, the workers too, and must not
// count as unpacking. Asked many times a second for as long as the dialog is up; a step of over kStoodStillS between two
// calls is time it stood still, and left out. now_s: any steady clock. Pure, no lock of its own.
constexpr double kStoodStillS = 2;
class RunClock {
public:
    double tick(double now_s) {
        const double step = last_ < 0 ? 0 : now_s - last_;
        last_ = now_s;
        if (step <= kStoodStillS) run_ += step;
        return run_;
    }
private:
    double last_ = -1, run_ = 0;
};
class PrepareTimeLeft {
public:
    void add(double now_s, const ff7_mods_prepare_progress &p);
    double seconds() const { return left_; }   // smoothed, at the last report added; negative: none
    // What the dialog shows: -1 none, 0 less than a minute, else minutes, in steps of 5 from 20 up. It goes down as soon as
    // the seconds round lower, and up only once they are a whole step and 15% higher, so it does not go to and fro.
    int minutes() const { return shown_; }
private:
    struct Sample { double t; unsigned long long work; };
    void show();
    std::vector<Sample> window_;   // the reports since the window's start, and the last one before it (oldest first)
    unsigned long long total_ = 0;
    double left_ = -1;
    int shown_ = -1;
};

// Every engine file, from the settings: mods/profile.xml (the library, with the game language), game/FFNx.toml (and
// game/lighting/config.toml), modcache.txt, quickboot.txt, boosters.txt, config/env.txt and config/buttons.txt. The cache
// refresh (CacheRefresh::refresh, keyed on kit_version) runs first. quickboot_override "" = the "quickboot" setting
// (Continue passes "continue", a save-state slot "resume N"). false with *err at the first write that fails.
// S1c Task 7, step "prepare" (after modcache.txt, which it reads): the enabled mods' files the game would unpack at first
// use are unpacked into the game's mod cache now (ff7_mods_prepare), up to prepare_mb(s, c). Skipped, with one line,
// when the setting is off, no mod is on, or the mod cache is cleared when the game closes. prepare_progress (may be
// null) is called on this thread with the mods' lock held: once when the run begins (all zero), then at most every
// 250 ms and at the end; for the old copies (below) after every file, without that lock. It must not call ff7_mods_* nor
// wait on the UI thread. The run stops at the next entry or MB once *cancel (may be null) is set or
// shutdown_requested(); Play goes on either way (a cancelled run, a stop for space or a failure costs only the up-front
// unpacking: the game unpacks the rest at first use). Callers: the pool (the UI) or a test, never the UI thread (it holds
// overlay_mutex for the whole run, possibly minutes). status (may be null): a line for the dialog from a slow step before
// Prepare's own reports (the cache refresh's, CacheRefresh::refresh), on this
// thread; the same rules as prepare_progress.
// The same step then deletes the copies in the mod cache that no open uses any more (CacheRefresh::remove_unused_copies),
// reported through prepare_progress as FF7_MODS_PREPARE_OLD_COPIES; *cancel and the exit stop it too. Also with the
// setting off, when a folder has not been looked at (the mods are then loaded for it). Not when no mod is on, the cache is
// cleared when the game closes, Prepare was cancelled, or FF7_MODS_DIRECT=0 (env.txt as it is now).
bool write_engine_files(const Paths &p, LauncherSettings &s, ModLibrary &lib, const std::string &quickboot_override,
                        const std::string &kit_version, std::string *err, Console c = kThisConsole,
                        const std::function<void(const ff7_mods_prepare_progress &)> &prepare_progress = nullptr,
                        const std::atomic<bool> *cancel = nullptr,
                        const std::function<void(const std::string &)> &status = nullptr);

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
// "prepare", "quickboot", "boosters", "env", "buttons"); null removes the hook
void set_trace_for_tests(void (*trace)(const char *step));

}  // namespace ff7l::Play
