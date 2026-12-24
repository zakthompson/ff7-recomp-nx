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
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "busy.hpp"
#include "download_queue.hpp"
#include "mod_catalog.hpp"
#include "mod_downloader.hpp"
#include "paths.hpp"
#include "settings.hpp"

namespace brls { class View; }
namespace ff7l { class ModLibrary; }
namespace ff7l::ConflictChecker { struct Report; }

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
    // The Mods page's latest conflict report (main thread; null: none yet, or the library changed since): kept after that
    // page is freed, so a mod's catalog page lists its notes (LauncherActivity's conflictReport, :1423-1425). Only the Mods
    // page makes one; it tells Change::Conflicts when it does.
    std::shared_ptr<const ConflictChecker::Report> conflicts;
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

// The pages (home_tab.cpp, game_files_tab.cpp, get_mods_tab.cpp, mods_tab.cpp, saves_tab.cpp, settings_tab.cpp)
brls::View *home_tab();
brls::View *game_files_tab();
brls::View *get_mods_tab();
brls::View *mods_tab();
brls::View *saves_tab();
brls::View *settings_tab();
std::string home_refresh();
std::string game_files_refresh();
std::string get_mods_refresh();
std::string mods_refresh();
std::string saves_refresh();
std::string settings_refresh();

// Pages pushed on top of the TabFrame (each an activity of its own; B returns): a catalog mod's page (mod_page.cpp; by id,
// since a catalog refresh frees every CatalogMod) and the download queue (downloads_page.cpp)
void open_mod_page(const std::string &id);
void open_downloads();
// The SD browser (file_browser.cpp; the Java's PICK_PSX picker): folders from sdmc:/ down, never above it. A picked file
// is imported (PsxSaves::import_file, on the pool as a save job: busy().saves) and the result shown; then `imported` runs on
// the main thread (the Save states page reloads: the callback checks that page's own life).
void open_import_browser(std::function<void()> imported);

// LauncherActivity.installMods (:1597-1617; mod_page.cpp): the batch (install_plan's install_batch), then the conflict
// check before an install (a Dialog when it warns: "Install anyway" or Cancel), then the queue. Main thread.
void install_mods(const std::vector<const CatalogMod *> &wanted);
// LauncherActivity.uninstall (:1656-1672; mod_page.cpp): a confirm, then ff7l::uninstall of the mod's installed file
void uninstall_catalog_mod(const std::string &id);
// queueLabel (:1339-1352): "Queued", "Downloading 40%", "Installing…"; long_form: with sizes. version_text: the catalog mod's
// version text for DONE updates ("" when it has left the catalogs).
std::string queue_label(const DownloadQueue::Item &q, bool long_form, const std::string &version_text);
// The queue's item for id that waits or runs (queue.pending, DownloadQueue.java:150), or null
const DownloadQueue::Item *pending_item(const std::vector<DownloadQueue::Item> &items, const std::string &id);

// Pool jobs the pages must not overlap, and the rules for them (busy.hpp; main thread only; made by start(), never freed)
Busy &busy();

// Every installed mod's info read into ModLibrary's in-memory cache, on the pool (ModLibrary::warm; one at a time, counted
// in busy().reading_mods, started once no trim writes), then `then` on the main thread (not after the exit event). Asked
// while one runs: `then` waits for it. start() warms once, so the pages' cached-only loads (ModLibrary::load(true)) find
// the mods' Forbid and Require entries.
void warm_mods(std::function<void()> then);
// A save job (the Save states page and the SD browser's import): fn on the pool, then `then` on the main thread (not after
// the exit event; it checks its own page's life), one at a time (busy().saves). False while another runs: nothing
// started (tell: a toast says so). fn is skipped once shutdown is requested (M4b-R25: each is one short file step).
bool save_job(bool tell, std::function<void()> fn, std::function<void()> then);
// fn on the main thread once no mod reader runs (busy().trim_write_may_start()): the Mod Trimmer's run waits so
void after_mod_readers(std::function<void()> fn);

// The console's own sleep held off (true) and given back (false) around a dialog with minutes of work: Play's, a trim's, a
// long delete's. Counted (keep_awake.hpp); main thread; on_exit gives it back whatever is still up.
void keep_awake(bool on);
// A delete that can take minutes (cache_refresh.hpp), on the pool, behind a dialog: line, hint, and one button, "Finish
// later" (B does the same), which stops it at its next file; so does the exit. busy().cache_clear is set until it has
// ended, so Play and the menu sounds' load wait. fn runs on the pool and asks the function it is given (CacheRefresh::Stop).
void delete_behind_dialog(const std::string &line, const std::string &hint, std::function<void(const std::function<bool()> &)> fn);
// After an uninstall (a mod called title): what it has set aside deleted, behind that dialog. Nothing when there is nothing.
void delete_removed(const std::string &title);

// What changed, for the pages that show it (main thread): the queue (any item), the catalog (a refresh replaced its mods:
// every CatalogMod * taken before has gone), the library (a mod was installed, removed or trimmed; the profile changed:
// core().conflicts is dropped first), the conflict report (the Mods page put a new core().conflicts, or none), the mod
// cache's size (cache_size)
enum class Change { Queue, Catalog, Library, Conflicts, CacheSize };
int listen(std::function<void(Change)> fn);   // a handle for unlisten; the listener runs on the main thread
void unlisten(int handle);
void changed(Change c);

// The mod cache's size, for the page that shows it (Settings; cache_count.hpp: one count at a time, on the pool; main
// thread). show_cache_size: that page is made (true: the size is asked for) or gone. count_cache_again: its row pressed.
// cache_size: the total, or -1 while it is counted; Change::CacheSize tells the page to read it again.
void show_cache_size(bool on);
void count_cache_again();
long long cache_size();
// The mod cache's files are about to change (Play, a clear): a running count stops, its total and the last one are dropped.
// follow_cache_count, when that has ended: a page that shows the size gets a new count.
void drop_cache_count();
void follow_cache_count();

// LauncherActivity.loadSounds (:223-232): the menu sounds' bank (the host's, host::menu_sounds_bank) loaded again, on the
// pool, unless it is loaded from profile.xml as it is now (Sfx::Bank::matches). A mod reader (busy().sfx_loading and
// reading_mods): it waits while a trim writes or the mod cache is cleared. Asked by start() (after its file steps), on
// each tab shown and Change::Library (the profile and the mods change there), and when Settings' menu_sounds changes.
void follow_menu_sounds();

// The catalogs re-fetched (ModCatalog::refresh, :160-184) on the pool, into a copy of the subscriptions: the main
// thread's catalog stays as it is meanwhile; then on the main thread its subs and mods are replaced and Change::Catalog
// told. tell: the problems are shown in a dialog afterwards ("Some catalogs could not be checked:"). False when a refresh
// already runs (nothing is started).
bool refresh_catalogs(bool force, bool tell);
// The last refresh's "name: error" lines ("" = none) and whether one runs now
const std::string &catalog_problems();

// After borealis' window exists, on the main thread: the start-up steps (ModDownloader::recover_old, M4b-R14;
// CacheRefresh::clear_on_start_if_set, M4b-R21, on the pool behind a dialog once the main loop runs; the catalog from its cache; DownloadQueue::restore), the exit event's
// subscription, then the TabFrame activity. kit_version: the kit's version string (FF7NX_VERSION).
void start(const Paths &p, const std::string &kit_version);
// borealis' exit event (Application::exit's first step, the pool still running): request_shutdown(), a running trim
// stopped (trim_cancel), then the queue's shutdown (M4b-R5), then the installs it finished that the main loop has not
// recorded yet (OnInstalled's main-thread half: enable_new, mark_installed). Idempotent.
void on_exit();

// Play (Home's Play and Continue): the missing-file refusal, the host's gate, the download confirm, the engine files
// (Play::write_engine_files) on the pool, then the host's commit. quickboot_override "" = the Start setting.
void play(const std::string &quickboot_override);
// #118 Quick Launch, from the host once the first frame has been up (about 1 s): Play::quick_launch_now decides, one log
// line says what happened, and Play goes through play("") (the missing-file check, the gate and the fail-safe apply).
// last_run_unclean: the last game run did not end cleanly (the run marker was left behind); what_showed says how, for the
// log. While the mod cache is cleared at the start it waits for that to end. That start is skipped, with one toast, so a game that crashes at every start cannot trap the player.
void quick_launch(bool cold_start, bool last_run_unclean, const char *what_showed);
// Home's Play row shows its one mark, busy().play_row(host::play_gate_waiting()) (U5 and review Minor 3: "One moment…"
// while a Play waits for the menu sounds' load or the host's focus-settle gate); nothing when Home is not shown
// (home_tab.cpp; Home shows it when it is made). The host calls it too, when its gate starts or stops waiting.
void show_play_row();
// Home is the tab shown (its page exists: TabFrame frees the tab it leaves)
bool home_shown();
// launcher.json written now (M4b-R20); a failure is shown
void save_settings();
// The library's game language (the mods' language-specific files), from the settings, as Play::write_engine_files sets
// it, so a profile.xml the pages save reads as Play's does
void set_language(ModLibrary &lib);
// The download queue's line for Home ("" while there is nothing to say), and a hook run on the main thread when it may
// have changed (one at a time: the page that shows it; null clears)
std::string queue_line();
void set_queue_listener(void (*listener)());
bool queue_running();   // an item waits or runs, and the queue is not paused

}  // namespace ff7l::ui
