// app.hpp: the launcher's UI (M4b Task 14; design §2): one TabFrame, its tabs from kTabs[] (Tasks 15 and 16 add theirs),
// the core objects the pages share, Play and the UI's part of the shutdown (M4b-R5).
//
// How a launcher start runs (ff7l_ui_run's steps; on the Switch the skeleton is nx_launcher_brls.cpp's run_borealis,
// which keeps Task 2's machinery): the launcher services, http::global_init() on the main thread, borealis'
// Application::init and its one window, the menu sounds, then ui::start() (below: the start-up steps, the core objects
// and the TabFrame activity), the main loop, and at its end borealis' exit, whose exit event runs ui::on_exit() first
// (request_shutdown, then DownloadQueue::shutdown, while borealis' pool still runs), then the menu sounds and audren,
// http::global_cleanup() and the services.
#pragma once
#include <cstddef>
#include <string>

#include "download_queue.hpp"
#include "mod_catalog.hpp"
#include "mod_downloader.hpp"
#include "paths.hpp"
#include "settings.hpp"

namespace brls { class View; }

namespace ff7l::ui {

// The objects every page shares, made once by start() and never freed (the process exits right after the launcher;
// no static object with a destructor runs in the exit path)
struct Core {
    Paths paths;
    LauncherSettings settings;
    ModCatalog catalog;
    ModDownloader downloader;
    DownloadQueue *queue = nullptr;
    std::string kit_version;
    Core(const Paths &p, const std::string &kit);
};
Core &core();
bool started();

// One tab of the TabFrame (kTabs[]): its id (smoke runs and logs), its sidebar label, the page it makes each time it is
// shown (TabFrame frees the tab it leaves), and its refresh for FF7L_SMOKE=1 ("" = ok, else the error)
struct Tab {
    const char *id, *label;
    brls::View *(*create)();
    std::string (*refresh)();
};
extern const Tab kTabs[];
extern const size_t kTabCount;

// The pages (home_tab.cpp, game_files_tab.cpp, settings_tab.cpp)
brls::View *home_tab();
brls::View *game_files_tab();
brls::View *settings_tab();
std::string home_refresh();
std::string game_files_refresh();
std::string settings_refresh();

// After borealis' window exists, on the main thread: the start-up steps (ModDownloader::recover_old, M4b-R14;
// CacheRefresh::clear_on_start_if_set, M4b-R21; the catalog from its cache; DownloadQueue::restore), the exit event's
// subscription, then the TabFrame activity. kit_version: the kit's version string (FF7NX_VERSION).
void start(const Paths &p, const std::string &kit_version);
// borealis' exit event (Application::exit's first step, the pool still running): request_shutdown(), then the queue's
// shutdown (M4b-R5). Idempotent.
void on_exit();

// Play (Home's Play and Continue): the missing-file refusal, the host's gate, the download confirm, the engine files
// (Play::write_engine_files) on the pool, then the host's commit. quickboot_override "" = the Start setting.
void play(const std::string &quickboot_override);
// launcher.json written now (M4b-R20); a failure is shown
void save_settings();
// The download queue's line for Home ("" while there is nothing to say), and a hook run on the main thread when it may
// have changed (one at a time: the page that shows it; null clears)
std::string queue_line();
void set_queue_listener(void (*listener)());
bool queue_running();   // an item waits or runs, and the queue is not paused

}  // namespace ff7l::ui
