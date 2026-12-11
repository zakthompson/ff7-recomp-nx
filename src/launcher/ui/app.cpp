// app.cpp: see app.hpp. The TabFrame activity, the core objects, Play (LauncherActivity.play's UI half: the Java's
// :3415-3420 checks and the relaunch) and the UI's part of the shutdown (M4b-R5).
#include "ui/app.hpp"

#include <borealis.hpp>

#include "cache_refresh.hpp"
#include "cancel.hpp"
#include "log.hpp"
#include "mod_library.hpp"
#include "nx_files.h"
#include "play.hpp"
#include "ui/launcher_host.hpp"
#include "ui/ui_util.hpp"

using namespace brls::literals;

namespace ff7l::ui {

const Tab kTabs[] = {
    {"home", "launcher/tabs/home", home_tab, home_refresh},
    {"game_files", "launcher/tabs/game_files", game_files_tab, game_files_refresh},
    {"settings", "launcher/tabs/settings", settings_tab, settings_refresh},
};
const size_t kTabCount = sizeof(kTabs) / sizeof(kTabs[0]);

// Plain pointers and flags only: nothing here has a destructor to run in the process exit's atexit handlers
namespace {
Core *g_core = nullptr;
void (*g_queue_listener)() = nullptr;
bool g_play_busy = false;   // Play's engine files are being written (on the pool)
bool g_exited = false;      // on_exit ran
brls::View *g_sidebar = nullptr;   // the TabFrame's sidebar (lives as long as the activity)

// A newly installed catalog mod (DownloadQueue's OnInstalled, on its worker thread): as LauncherActivity.queueFor
// (:284-293), a new mod is switched on in a library of its own (an update keeps its place, state and options); the
// catalog's record is the main thread's (ModCatalog's contract)
void on_installed(const CatalogMod &m, const std::string &file, bool was_update) {
    if (!was_update) {
        ModLibrary l(core().paths);
        l.enable_new(file);
    }
    brls::sync([m, file]() {
        if (!g_core || g_exited) return;
        g_core->catalog.mark_installed(m, file);
        std::string e;
        if (!g_core->catalog.save_installed(&e)) log("launcher: catalog_installed.json not saved: %s", e.c_str());
    });
}

void make_queue() {
    Core &c = core();
    c.queue = new DownloadQueue(c.paths, c.catalog, c.downloader, on_installed);   // never freed (app.hpp)
    c.queue->on_changed([]() {
        brls::sync([]() {
            if (g_queue_listener && !g_exited) g_queue_listener();
        });
    });
}

// The TabFrame (res/xml/launcher/main.xml), its tabs from kTabs[]
class LauncherActivity : public brls::Activity {
public:
    CONTENT_FROM_XML_RES("launcher/main.xml");

    void onContentAvailable() override {
        if (auto *frame = dynamic_cast<brls::AppletFrame *>(getContentView())) frame->setTitle("FF7 Recomp NX");
        auto *tabs = dynamic_cast<brls::TabFrame *>(getView("launcher/tabs"));
        if (!tabs) brls::fatal("launcher/main.xml has no TabFrame launcher/tabs");
        g_sidebar = tabs->getView("brls/tab_frame/sidebar");
        // B on the sidebar would reach the AppletFrame, which pops the last activity and quits: taken here (hidden), so
        // the only ways out stay Play, Quit to hbmenu (+) and the system's exit request, as in Task 2's spike
        if (g_sidebar) g_sidebar->registerAction("", brls::BUTTON_B, [](brls::View *) { return true; }, true);
        for (size_t i = 0; i < kTabCount; i++) tabs->addTab(brls::getStr(kTabs[i].label), kTabs[i].create);
        getContentView()->registerAction("Quit to hbmenu", brls::BUTTON_START, [](brls::View *) {
            log("nx: launcher: Quit to hbmenu (+)");
            host::quit();
            return true;
        });
    }
};

// The engine files on the pool (the Java's background()), then the host's commit on the main thread
void write_and_commit(const std::string &override_) {
    Core &c = core();
    g_play_busy = true;
    // The confirm's "Downloads pause now": the running download stops and keeps its .part, with no queue.paused, and the
    // worker is joined (M4b-R5's DownloadQueue::shutdown), so no install can change mods/ while the files are written
    c.queue->shutdown();
    brls::Application::blockInputs(true);   // muted: a press while the files are written is not an error
    toast("Preparing");                     // the Java's progress("Preparing")
    auto err = std::make_shared<std::string>();
    auto ok = std::make_shared<bool>(false);
    brls::async([override_, err, ok]() {
        ModLibrary lib(core().paths);
        *ok = Play::write_engine_files(core().paths, core().settings, lib, override_, core().kit_version, err.get());
        brls::sync([err, ok]() {
            brls::Application::unblockInputs();
            g_play_busy = false;
            if (g_exited) return;
            if (!*ok) {
                log("nx: launcher: Play: the engine files were not written: %s; no relaunch", err->c_str());
                toast(*err);
                make_queue();   // the downloads carry on: a new queue from queue.txt (the old one has stopped)
                core().queue->restore();
                return;
            }
            // the gate again, request_shutdown and the fail-safe: the host's (launcher_host.hpp)
            const host::Commit r = host::play_commit();
            if (r == host::Commit::Wait) {
                // not now (the gate has said why); the files written stay (Play writes them all again): the downloads
                // carry on, as after a failed write
                log("nx: launcher: Play: the gate said wait after the engine files were written; no relaunch yet");
                make_queue();
                core().queue->restore();
            }
            // Refused: the fail-safe's dialog shows; the sockets are closed, so the downloads stay stopped
        });
    });
}
}  // namespace

brls::Label *text_line(const std::string &text, bool dim, float size) {
    auto *l = new brls::Label();
    l->setText(text);
    l->setSingleLine(false);
    if (size > 0) l->setFontSize(size);
    if (dim) l->setTextColor(brls::Application::getTheme().getColor("brls/header/subtitle"));
    l->setMarginTop(6);
    l->setMarginBottom(6);
    return l;
}

Core::Core(const Paths &p, const std::string &kit)
    : paths(p), settings(p.config("launcher.json")), catalog(p, ModDownloader::get), downloader(p), kit_version(kit) {}

Core &core() { return *g_core; }
bool started() { return g_core != nullptr; }

void start(const Paths &p, const std::string &kit_version) {
    ModDownloader::recover_old(p);   // M4b-R14: a .old left by a placement cut short
    g_core = new Core(p, kit_version);   // never freed (app.hpp)
    std::string why;
    const bool settings_ok = g_core->settings.load(&why);
    CacheRefresh::clear_on_start_if_set(p, g_core->settings);   // M4b-R21
    g_core->catalog.load_subs();
    g_core->catalog.load_installed();
    g_core->catalog.rebuild();   // the cached catalogs; the network is Get mods' (Task 15)
    make_queue();
    g_core->queue->restore();
    brls::Application::getExitEvent()->subscribe([]() { on_exit(); });
    brls::Application::pushActivity(new LauncherActivity());
    log("launcher: UI up (kit %s): %zu tab(s), %zu catalog mod(s), %zu download(s) restored%s", kit_version.c_str(),
        kTabCount, g_core->catalog.mods.size(), g_core->queue->snapshot().size(), g_core->queue->paused() ? " (paused)" : "");
    if (!settings_ok) toast(why);   // M4b-R8: the defaults are used, the bad file kept as launcher.json.bad
}

void on_exit() {
    if (g_exited) return;
    g_exited = true;
    g_queue_listener = nullptr;
    request_shutdown();   // M4b-R5: every curl progress callback aborts from here on
    if (g_core && g_core->queue) g_core->queue->shutdown();
    log("launcher: exit: shutdown requested, the download queue stopped (M4b-R5)");
}

void play(const std::string &quickboot_override) {
    if (g_play_busy || g_exited) return;
    Core &c = core();
    const std::string game = c.paths.game();
    // as M4a's stub: refused while a game file is missing, so a missing file cannot loop the game's fatal and the
    // launcher into each other
    if (const char *missing = nx_first_missing(game.c_str())) {
        log("nx: launcher: Play refused: %s missing", missing);
        toast("Missing game file: " + game + "/" + missing + ". Run the builder again.");
        return;
    }
    log("nx: launcher: Play");
    if (!quickboot_override.empty()) log("nx: launcher: Play starts with '%s' (this start only)", quickboot_override.c_str());
    if (!host::play_gate()) return;   // Q-M4b-3 Fix B: the host logs and says why
    if (queue_running()) {
        confirm("Downloads pause now and continue when you come back to the launcher.", "Play",
                [quickboot_override]() { write_and_commit(quickboot_override); });
        return;
    }
    write_and_commit(quickboot_override);
}

void save_settings() {
    std::string e;
    if (core().settings.save(&e)) return;
    log("launcher: settings not saved: %s", e.c_str());
    toast("Settings not saved: " + e);
}

std::string queue_line() {
    if (!g_core || !g_core->queue) return "";
    int waiting = 0, failed = 0;
    const DownloadQueue::Item *run = nullptr;
    const std::vector<DownloadQueue::Item> items = g_core->queue->snapshot();
    for (const DownloadQueue::Item &it : items) {
        if (it.state == DownloadQueue::State::QUEUED) waiting++;
        else if (it.state == DownloadQueue::State::RUNNING) run = &it;
        else if (it.state == DownloadQueue::State::FAILED) failed++;
    }
    std::string line;
    if (g_core->queue->paused() && (run || waiting)) {
        line = "Downloads paused (" + std::to_string(waiting + (run ? 1 : 0)) + ")";
    } else if (run) {
        const CatalogMod *m = g_core->catalog.by_id(run->id);
        line = (m ? m->name : run->id) + ": " + run->phase;
        const int pct = DownloadQueue::percent(*run);
        if (pct >= 0) line += " " + std::to_string(pct) + "%";
        if (waiting) line += ", " + std::to_string(waiting) + " more waiting";
    } else if (waiting) {
        line = std::to_string(waiting) + " download(s) waiting";
    }
    if (failed) line += std::string(line.empty() ? "" : "; ") + std::to_string(failed) + " download(s) failed";
    return line;
}

void set_queue_listener(void (*listener)()) { g_queue_listener = listener; }

bool queue_running() {
    if (!g_core || !g_core->queue || g_core->queue->paused()) return false;
    for (const DownloadQueue::Item &it : g_core->queue->snapshot())
        if (it.state == DownloadQueue::State::QUEUED || it.state == DownloadQueue::State::RUNNING) return true;
    return false;
}

// The pages' shared frame (res/xml/launcher/page.xml): a scrolling column. B inside a page goes to the sidebar, whatever
// the input type: TabFrame's own B (registered on the page itself, after it is made) dismisses the frame after a touch,
// which would quit the launcher; this one sits on the page's child, so it is asked first.
brls::Box *page_column(brls::Box *page) {
    page->addView(brls::View::createFromXMLResource("launcher/page.xml"));
    auto *col = dynamic_cast<brls::Box *>(page->getView("launcher/page/column"));
    if (!col) brls::fatal("launcher/page.xml has no Box launcher/page/column");
    if (auto *scroll = page->getView("launcher/page/scroll"))
        scroll->registerAction("Back", brls::BUTTON_B, [](brls::View *) {
            if (g_sidebar) brls::Application::giveFocus(g_sidebar);
            return true;
        }, false, false, brls::SOUND_BACK);
    return col;
}

}  // namespace ff7l::ui
