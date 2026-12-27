// app.cpp: see app.hpp. The TabFrame activity, the core objects, Play (LauncherActivity.play's UI half: the Java's
// :3415-3420 checks and the relaunch) and the UI's part of the shutdown (M4b-R5).
#include "ui/app.hpp"

#include <borealis.hpp>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <mutex>

#include "cache_count.hpp"
#include "cache_refresh.hpp"
#include "cancel.hpp"
#include "fsutil.hpp"
#include "game_install.hpp"
#include "keep_awake.hpp"
#include "log.hpp"
#include "mod_library.hpp"
#include "mod_trim.hpp"
#include "nx_files.h"
#include "play.hpp"
#include "sfx.hpp"
#include "ui_crumbs.hpp"
#include "ui/launcher_host.hpp"
#include "ui/ui_util.hpp"

using namespace brls::literals;

namespace ff7l::ui {

const Tab kTabs[] = {
    {"home", "launcher/tabs/home", home_tab, home_refresh},
    {"game_files", "launcher/tabs/game_files", game_files_tab, game_files_refresh},
    {"get_mods", "launcher/tabs/get_mods", get_mods_tab, get_mods_refresh},
    {"mods", "launcher/tabs/mods", mods_tab, mods_refresh},
    {"saves", "launcher/tabs/saves", saves_tab, saves_refresh},
    {"settings", "launcher/tabs/settings", settings_tab, settings_refresh},
};
const size_t kTabCount = sizeof(kTabs) / sizeof(kTabs[0]);

// Plain pointers and flags only: nothing here has a destructor to run in the process exit's atexit handlers
namespace {
Core *g_core = nullptr;
void (*g_queue_listener)() = nullptr;
bool g_exited = false;      // on_exit ran
KeepAwake g_awake;          // keep_awake: a plain struct, constant-initialised
unsigned g_play_wait_seq = 0;   // the sounds' wait's number (play_after_sounds): a dropped wait's poll stops
brls::View *g_sidebar = nullptr;   // the TabFrame's sidebar (lives as long as the activity)

Busy *g_busy = nullptr;            // busy(): made by start()
CacheCount *g_cache_count = nullptr;   // show_cache_size, cache_size: made by start()
std::string *g_problems = nullptr;   // catalog_problems(): made by start()
struct Listener { int handle; std::function<void(Change)> fn; };
std::vector<Listener> *g_listeners = nullptr;   // listen(): made by start()
int g_next_listener = 1;

// A catalog mod the queue's worker has installed, waiting for the main thread (OnInstalled's main-thread half)
struct DoneInstall { CatalogMod m; std::string file; bool was_update; };
bool g_warm_running = false;   // warm_mods: a warm-up on the pool
bool g_warm_waiting = false;   // warm_mods: one is wanted, once no trim writes
std::vector<std::function<void()>> *g_warm_then = nullptr;   // warm_mods' callers, for when it ends: made by start()
bool g_sfx_again = false;     // follow_menu_sounds: asked while the bank loaded (check again when it ends)
bool g_sfx_waiting = false;   // follow_menu_sounds: a poll for a trim's run or a cache clear to end is set
std::mutex *g_installed_m = nullptr;              // made by start()
std::vector<DoneInstall> *g_installed = nullptr;    // under *g_installed_m

// The console's own sleep (and the screen's dimming) held off while a dialog with minutes of work is up. On both consoles
// borealis' one public libnx call (appletSetMediaPlaybackState, over the applet session libnx has open anyway): a state of
// this applet, not a session, given back when the dialog closes or in the exit event (on_exit), long before the process exit.
void set_awake(bool on) {
    brls::Application::getPlatform()->disableScreenDimming(on);
    log("launcher: the console %s", on ? "stays awake while this runs" : "may fall asleep again");
}
// UI breadcrumbs in nx.log (R5-3: run 5's data abort came after 18 s of UI actions the launcher did not log, so its last
// line could not say where the user was). borealis' global focus-change event fires on focus changes only (a D-pad
// step, a dialog or Dropdown opening or closing, a page pushed or popped), never per frame; a line is written only when
// the focus has moved into another activity or the activity count changed, so D-pad steps inside one page or dialog
// write nothing. While a closing activity fades it is still counted (borealis erases it at the fade's end). The
// activity is only compared, never followed. Off from on_exit (borealis' teardown gives no focus, but nothing is
// logged from there either way). No toggle: a log line per dialog, read only when something goes wrong.
const void *g_crumb_activity = nullptr;
size_t g_crumb_depth = 0;
bool g_crumbs_off = false;

void hook_breadcrumbs() {
    brls::Application::getGlobalFocusChangeEvent()->subscribe([](brls::View *v) {
        if (g_crumbs_off || !v) return;
        brls::Activity *a = v->getParentActivity();
        const size_t depth = brls::Application::getActivitiesStack().size();
        if (a == g_crumb_activity && depth == g_crumb_depth) return;
        g_crumb_activity = a;
        g_crumb_depth = depth;
        brls::View *top = a ? a->getContentView() : nullptr;
        log("launcher: ui: focus in %s on %s (activities %zu)", top ? top->describe().c_str() : "no activity",
            v->describe().c_str(), depth);
    });
    // borealis nx-0006: a view freed while it had the focus (borealis now clears the focus and gives the top activity's
    // default focus back before the next input; before nx-0006 the next focus change or natural scroll used the freed
    // view: a data abort). One line naming it: the bug that freed it is then a page's to fix.
    brls::Application::setFocusFreedHook([](const char *mangled, const std::string &id) {
        if (!g_crumbs_off) log("%s", freed_focus_line(mangled, id).c_str());
    });
}

// OnInstalled's main-thread half, for every install the worker has finished: as LauncherActivity.queueFor (:284-293), a
// new mod is switched on in the library (ModLibrary::enable_new: load, enable, save; an update keeps its place, state and
// options), then the catalog's record (ModCatalog::mark_installed, which saves catalog_installed.json; DownloadQueue.java:253).
// Both on the main thread: the catalog is the main thread's (its contract), and so is every profile.xml write the pages
// make, so an install cannot save a library over the Mods page's change (or the reverse).
void record_installed() {
    std::vector<DoneInstall> done;
    {
        std::lock_guard<std::mutex> l(*g_installed_m);
        done.swap(*g_installed);
    }
    if (done.empty()) return;
    for (const DoneInstall &d : done) {
        if (!d.was_update) {
            ModLibrary lib(core().paths);
            set_language(lib);
            lib.enable_new(d.file);
        }
        g_core->catalog.mark_installed(d.m, d.file);
        log("launcher: installed %s as %s%s", d.m.id.c_str(), d.file.c_str(), d.was_update ? " (update)" : "");
    }
    if (!g_exited) changed(Change::Library);
}

// DownloadQueue's OnInstalled, on its worker thread: kept for the main thread, which records it at its next frame, or at
// the exit (on_exit, after the worker is joined): an install that finishes just before the launcher leaves is not lost
// with a sync the main loop never ran (Task 7's mark_installed ordering)
void on_installed(const CatalogMod &m, const std::string &file, bool was_update) {
    {
        std::lock_guard<std::mutex> l(*g_installed_m);
        g_installed->push_back({m, file, was_update});
    }
    brls::sync([]() {
        if (!g_exited) record_installed();   // after the exit event, on_exit has recorded it
    });
}

void make_queue() {
    Core &c = core();
    c.queue = new DownloadQueue(c.paths, c.catalog, c.downloader, on_installed);   // never freed (app.hpp)
    c.queue->on_changed([]() {
        brls::sync([]() {
            if (g_exited) return;
            if (g_queue_listener) g_queue_listener();
            changed(Change::Queue);
        });
    });
}

long long now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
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
        // each tab shown asks for the menu sounds of the profile as it is now: the Switch's nearest to the Java's
        // onResume (:422), since the Mods page, which saves profile.xml, has gone when another tab shows
        for (size_t i = 0; i < kTabCount; i++)
            tabs->addTab(brls::getStr(kTabs[i].label), [i]() {
                follow_menu_sounds();
                return kTabs[i].create();
            });
        getContentView()->registerAction("Quit to hbmenu", brls::BUTTON_START, [](brls::View *) {
            log("nx: launcher: Quit to hbmenu (+)");
            host::quit();
            return true;
        });
    }
};

// Play again once the menu sounds' load has ended (polled every 100 ms on the main loop, so the UI stays live). U5:
// Home's Play row says "One moment…" meanwhile (show_play_row); no other load starts while it waits
// (Busy::sfx_load_may_start). Review Minors 1-2 (Busy::sounds_wait_step): the wait is dropped, its mark and play_waits
// cleared, once an exit is chosen or requested (Quit or + may come in the very frame this poll runs:
// host::exit_chosen), once Home is left (HomePage's destructor drops it too), or when the load ends with a dialog,
// keyboard, Dropdown or page on top of the tabs. seq: the wait this poll belongs to (a dropped wait's poll stops
// without touching a later one).
void play_after_sounds(const std::string &override_, unsigned seq) {
    brls::delay(100, [override_, seq]() {
        if (g_exited || seq != g_play_wait_seq) return;
        const bool exit_chosen = host::exit_chosen();
        const bool home = home_shown();
        const bool nothing_on_top = brls::Application::getActivitiesStack().size() == 1;   // the tabs only
        switch (busy().sounds_wait_step(exit_chosen, home, nothing_on_top)) {
        case Busy::SoundsWaitStep::KeepWaiting:
            play_after_sounds(override_, seq);
            return;
        case Busy::SoundsWaitStep::Drop:
            if (busy().play_waits)
                log("nx: launcher: Play's wait for the menu sounds dropped: %s",
                    exit_chosen ? "an exit was chosen" : !home ? "Home was left" : "something is open on top of Home");
            busy().play_waits = false;
            show_play_row();
            return;
        case Busy::SoundsWaitStep::Play:
            busy().play_waits = false;
            show_play_row();
            log("nx: launcher: the menu sounds' load has ended: Play goes on");
            play(override_);
            return;
        }
    });
}

// S1c Task 7: Play's dialog while the engine files are written (the Java's progress("Preparing") toast before). Play's
// "prepare" step (play.hpp) reports on the pool, with the mods' lock held: the numbers go into atomics and at most one
// brls::sync is queued at a time, at most every 250 ms, so the job never waits on this thread (borealis' sync queue
// takes its mutex only to append; the main thread copies the queue out before running it). Every input stays blocked
// (blockInputs, as before); B is read from the controller's state by a poll on this thread and sets the job's cancel
// flag (Skip). The job also stops for shutdown_requested (the exit path: borealis' exit joins the pool).
// S1c Task 15: the line shows the run's phase (Play::prepare_text); the time left is the main thread's PrepareTimeLeft,
// fed at each shown report with the time that the program ran (RunClock). The delete of the old copies after Prepare comes the
// same way, with a hint of its own (Play::prepare_hint). The cache refresh's slow steps
// (write_engine_files' status) show their own line first. The UI thread does none of this work: it only copies numbers and sets text.
struct PlayDialog {
    std::atomic<bool> cancel{false};
    std::atomic<unsigned> files_done{0}, files_total{0}, mods_done{0}, mods_total{0}, extract_files{0},
        extract_files_done{0};
    std::atomic<unsigned long long> bytes_done{0}, bytes_total{0}, extract_done{0}, extract_total{0};
    std::atomic<int> phase{FF7_MODS_PREPARE_CHECKING};
    std::mutex mod_lock;   // mod: the report's mod (its pointer is valid in the callback only), for Removing's line
    std::string mod;
    std::atomic<bool> queued{false};   // a sync with the latest numbers waits in borealis' queue
    std::atomic<bool> began{false};    // the prepare run has begun (its first report)
    const char *hint = nullptr;   // main thread: Play::prepare_hint's text on show
    bool can_skip = false;   // main thread: something B can stop is running (a delete of the cache refresh, or Prepare)
    std::chrono::steady_clock::time_point last_post{};   // Prepare's progress: one thread at a time (mods.h)
    bool done = false;     // main thread: the write has ended (the B poll stops)
    bool b_down = true;    // main thread: B at the last poll (true at first: only a press made after the dialog counts)
    Play::PrepareTimeLeft left;   // main thread
    // PrepareTimeLeft's clock: the time that the program ran, without HOME and sleep. Asked at each B poll and each shown report
    // (the main thread), and at each of Prepare's reports, so that a main thread held up while the unpacking goes on is not
    // taken for a program that stood still. The lock is held for the sum only.
    std::mutex clock_lock;
    Play::RunClock clock;
    double run_s() {
        std::lock_guard<std::mutex> l(clock_lock);
        return clock.tick(std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count());
    }
};

// From Play::write_engine_files' prepare_progress (the pool's job, or one of Prepare's workers; one at a time): never
// blocks, never calls ff7_mods_*
void play_progress(const std::shared_ptr<PlayDialog> &d, std::weak_ptr<bool> box, brls::Label *line, brls::Label *hint,
                   const ff7_mods_prepare_progress &p) {
    d->run_s();
    d->files_done = p.files_done;
    d->files_total = p.files_total;
    d->bytes_done = p.bytes_done;
    d->bytes_total = p.bytes_total;
    d->mods_done = p.mods_done;
    d->mods_total = p.mods_total;
    d->extract_done = p.extract_done;
    d->extract_total = p.extract_total;
    d->extract_files = p.extract_files;
    d->extract_files_done = p.extract_files_done;
    {
        std::lock_guard<std::mutex> l(d->mod_lock);
        d->mod = p.mod ? p.mod : "";
    }
    const int was = d->phase.exchange(p.phase);
    const auto now = std::chrono::steady_clock::now();
    const bool first = !d->began.exchange(true);
    const bool last = p.files_total > 0 && p.files_done == p.files_total;   // the final count is always shown
    // a new phase, or a plan's first count, is shown at once; else at most 4 a second
    const bool turn = was != p.phase || (p.mods_total > 0 && p.mods_done == 0 && p.phase == FF7_MODS_PREPARE_CHECKING);
    if (!first && !last && !turn && now - d->last_post < std::chrono::milliseconds(250)) return;
    if (d->queued.exchange(true)) return;   // the queued one shows these numbers when it runs
    d->last_post = now;
    brls::sync([d, box, line, hint]() {
        d->queued = false;
        auto b = box.lock();
        if (g_exited || d->done || !b || !*b) return;
        ff7_mods_prepare_progress q{};
        q.files_done = d->files_done;
        q.files_total = d->files_total;
        q.bytes_done = d->bytes_done;
        q.bytes_total = d->bytes_total;
        q.phase = d->phase;
        q.mods_done = d->mods_done;
        q.mods_total = d->mods_total;
        q.extract_done = d->extract_done;
        q.extract_total = d->extract_total;
        q.extract_files = d->extract_files;
        q.extract_files_done = d->extract_files_done;
        std::string mod;
        {
            std::lock_guard<std::mutex> l(d->mod_lock);
            mod = d->mod;
        }
        q.mod = mod.c_str();
        d->left.add(d->run_s(), q);
        line->setText(Play::prepare_text(q, d->left.minutes()));
        d->can_skip = true;
        const char *text = Play::prepare_hint(q.phase);
        if (text != d->hint && !d->cancel) hint->setText(d->hint = text);
    });
}

// From write_engine_files' status (the pool's job): a slow step's line before Prepare's reports (never blocks)
void play_status(std::weak_ptr<bool> box, std::shared_ptr<PlayDialog> d, brls::Label *line, brls::Label *hint, const std::string &text) {
    brls::sync([box, d, line, hint, text]() {
        auto b = box.lock();
        if (g_exited || d->done || !b || !*b) return;
        line->setText(text);
        d->can_skip = true;
        // B stops the preparing that would follow too (play.cpp prepare_mods), where there is any
        const LauncherSettings &s = core().settings;
        const bool prepares = Play::prepare_mb(s, kThisConsole) > 0 && !s.get_bool("modcache_clear_on_close");
        if (!d->cancel)
            hint->setText(prepares ? "This can take a few minutes. Press B to skip this and the preparing: both go on the next "
                                     "time you play."
                                   : "This can take a few minutes. Press B to skip: the rest goes the next time you play.");
    });
}

// B while the dialog is up: Skip (polled each frame or so; blockInputs keeps B from borealis' actions)
void poll_skip(std::shared_ptr<PlayDialog> d, std::weak_ptr<bool> box, brls::Label *hint) {
    brls::delay(16, [d, box, hint]() {
        auto b = box.lock();
        if (g_exited || d->done || !b || !*b) return;
        d->run_s();
        const bool down = brls::Application::getControllerState().buttons[brls::BUTTON_B];
        if (down && !d->b_down && !d->cancel && d->can_skip) {   // else there is nothing to skip yet
            d->cancel = true;
            log("nx: launcher: Play: Skip (B): the old files' removal or the mods' preparing stops at its next file");
            hint->setText("Skipping\xE2\x80\xA6");
        }
        d->b_down = down;
        poll_skip(d, box, hint);
    });
}

// The dialog closed once it is the top activity (a close pops the top one): at once, unless something opened over it
void close_play_dialog(brls::Dialog *dialog, std::weak_ptr<bool> box) {
    auto b = box.lock();
    if (g_exited || !b || !*b) return;
    const std::vector<brls::Activity *> stack = brls::Application::getActivitiesStack();
    if (!stack.empty() && stack.back() == dialog->getParentActivity()) {
        dialog->close();
        return;
    }
    brls::delay(100, [dialog, box]() { close_play_dialog(dialog, box); });
}

// delete_behind_dialog's dialog closed once its job has ended, unless its button (or B) is closing it already
void close_delete_dialog(brls::Dialog *dialog, std::weak_ptr<bool> box) {
    auto b = box.lock();
    if (g_exited || !b || !*b) return;
    if (open_on_top(dialog)) dialog->close();
    else brls::delay(100, [dialog, box]() { close_delete_dialog(dialog, box); });   // something over it, or it is on its way out
}

// The engine files on the pool (the Java's background()), then the host's commit on the main thread
void write_and_commit(const std::string &override_) {
    Core &c = core();
    // busy().play_writing: the menu sounds' load waits while the files are written (fix round 1). Cleared below on every
    // way back (failed write, Wait, Refused; Playing ends the launcher)
    busy().play_writing = true;
    drop_cache_count();   // it stops at its next file: nothing here waits for it. What is written changes the cache
    // a menu sounds' load that started after the click (a Library change during the download confirm) ends first; none
    // starts from here on (sfx_load_may_start)
    if (busy().sfx_loading) {
        brls::delay(100, [override_]() {
            if (!g_exited) write_and_commit(override_);
        });
        return;
    }
    // The confirm's "Downloads pause now": the running download stops and keeps its .part, with no queue.paused, and the
    // worker is joined (M4b-R5's DownloadQueue::shutdown), so no install can change mods/ while the files are written
    c.queue->shutdown();
    // an install the worker finished during the join (placement does not poll the cancel) is recorded now, on the main
    // thread, as on_exit does. Left to its sync at the next frame, its ModLibrary::enable_new (a profile.xml save) would
    // race the pool's write below on the same file (final review I1). The worker is joined, so the list is final.
    record_installed();
    brls::Application::blockInputs(true);   // muted: a press while the files are written is not an error (B: poll_skip)
    // the Java's progress("Preparing"), as a dialog: the mods' preparing (S1c Task 7) can take minutes
    auto *content = new LifeBox(brls::Axis::COLUMN);
    dialog_lines_box(content);
    content->setFocusable(true);   // the focus stays in the dialog, not on the page under it
    content->setHideHighlight(true);
    // S1c Task 16: lines that wrap inside the dialog. The box's width (Task 15) was not what cut them off (Q-S1c-8 boot
    // 0 still did): the focus this box takes made its labels one-line marquees (ui_util.hpp dialog_line)
    // 16: Unpacking's line stays on one line, 659 of the box's 660 px at its longest ("56,624 of 56,624 files (22.4 of 22.4
    // GB), less than a minute left"); a longer one still wraps
    brls::Label *line = dialog_line("Preparing", false, 16);
    brls::Label *hint = dialog_line("", true, 15);
    content->addView(line);
    content->addView(hint);
    auto *dialog = new brls::Dialog(content);
    dialog->setCancelable(false);
    dialog->open();
    keep_awake(true);   // off again below, whichever way the write ends, or in on_exit
    const std::weak_ptr<bool> box = content->life().token();
    auto dlg = std::make_shared<PlayDialog>();
    poll_skip(dlg, box, hint);
    auto err = std::make_shared<std::string>();
    auto ok = std::make_shared<bool>(false);
    brls::async([override_, err, ok, dlg, box, line, hint, dialog]() {
        ModLibrary lib(core().paths);
        *ok = Play::write_engine_files(core().paths, core().settings, lib, override_, core().kit_version, err.get(), kThisConsole,
                                       [dlg, box, line, hint](const ff7_mods_prepare_progress &p) {
                                           play_progress(dlg, box, line, hint, p);
                                       },
                                       &dlg->cancel,
                                       [dlg, box, line, hint](const std::string &text) { play_status(box, dlg, line, hint, text); });
        brls::sync([err, ok, dlg, box, dialog]() {
            dlg->done = true;
            keep_awake(false);
            brls::Application::unblockInputs();
            busy().play_writing = false;
            if (g_exited) return;
            follow_cache_count();   // back here (no Play after all), if Settings is the page under the dialog
            close_play_dialog(dialog, box);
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
            // Refused: the fail-safe's dialog shows and Play stays disabled; the shutdown request is withdrawn and the
            // downloads come back from queue.txt (L7): they carry on when the host opened the sockets again, else they
            // wait for the next start (RefusedOffline, fix round 1), and a toast says so
            if (r == host::Commit::Refused || r == host::Commit::RefusedOffline) {
                const bool online = r == host::Commit::Refused;
                Play::resume_after_refusal([]() -> DownloadQueue & { make_queue(); return *core().queue; }, online);
                if (!online) toast("Downloads are paused until the launcher starts again.");
            }
        });
    });
}
}  // namespace

void keep_awake(bool on) {
    if (on ? g_awake.take() : g_awake.give()) set_awake(on);
}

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

brls::Box *add_row_with_note(brls::Box *col, brls::View *row, brls::Label *note) {
    row->setLineBottom(0);   // the separator goes under the note (a RecyclerCell sets 1; its focus changes only the colour)
    auto *box = new brls::Box(brls::Axis::COLUMN);
    box->setPadding(0, ROW_TEXT_INDENT, ROW_NOTE_GAP, ROW_TEXT_INDENT);
    box->setLineBottom(1);
    box->setLineColor(brls::Application::getTheme().getColor("brls/sidebar/separator"));   // RecyclerCell's line colour
    note->setMarginTop(0);   // the row's title sits mid-row: the row's lower half is the gap above the note
    note->setMarginBottom(0);
    box->addView(note);
    col->addView(row);
    col->addView(box);
    return box;
}

brls::Box *add_note_row(brls::Box *col, brls::Label *note) {
    auto *box = new brls::Box(brls::Axis::COLUMN);
    box->setPadding(ROW_NOTE_GAP, ROW_TEXT_INDENT, ROW_NOTE_GAP, ROW_TEXT_INDENT);
    box->setLineBottom(1);
    box->setLineColor(brls::Application::getTheme().getColor("brls/sidebar/separator"));
    note->setMarginTop(0);
    note->setMarginBottom(0);
    box->addView(note);
    col->addView(box);
    return box;
}

void install_layout_metrics() {
    brls::Style style = brls::Application::getStyle();   // borealis' one style: what the XML's @style/ values read
    style.addMetric("brls/tab_frame/sidebar_width", SIDEBAR_WIDTH);
    style.addMetric("brls/sidebar/padding_left", SIDEBAR_PADDING_LEFT);
    style.addMetric("brls/sidebar/padding_right", SIDEBAR_PADDING_RIGHT);
    style.addMetric("ff7l/page/padding_sides", PAGE_SIDES);
}

Core::Core(const Paths &p, const std::string &kit)
    : paths(p), settings(p.config("launcher.json")), catalog(p, ModDownloader::get), downloader(p), kit_version(kit) {}

Core &core() { return *g_core; }
bool started() { return g_core != nullptr; }

void start(const Paths &p, const std::string &kit_version) {
    ModDownloader::recover_old(p);   // M4b-R14: a .old left by a placement cut short
    g_core = new Core(p, kit_version);   // never freed (app.hpp)
    // final review M1: on_exit is subscribed before anything below can start the download worker (make_queue,
    // restore): a throw later in start() reaches run_borealis' catch and Application::exit's event, so on_exit still
    // joins the worker (an unjoined one sends nx_exit.c to svcExitProcess). on_exit tolerates what is not made yet.
    brls::Application::getExitEvent()->subscribe([]() { on_exit(); });
    g_busy = new Busy();                     // these too: leaked, so no destructor runs at the process exit
    g_cache_count = new CacheCount();
    g_problems = new std::string();
    g_listeners = new std::vector<Listener>();
    g_installed_m = new std::mutex();
    g_installed = new std::vector<DoneInstall>();
    g_warm_then = new std::vector<std::function<void()>>();
    std::string why;
    const bool settings_ok = g_core->settings.load(&why);
    if (settings_ok && Play::clamp_to_console(g_core->settings, kThisConsole)) {   // 120 FPS stored, not offered here
        std::string serr;
        if (!g_core->settings.save(&serr)) log("launcher: could not save the frame rate clamp: %s", serr.c_str());
    }
    // M4b-R21: "Clear it when the game closes" is done now, but not here: a prepared cache is tens of thousands of files,
    // minutes with nothing on the screen. The clear runs on the pool behind a dialog, from the main loop's first pass
    // (below); cache_clear is set from here on, so the menu sounds' load and Play (a Quick Launch too) wait for it.
    const bool clear_first = CacheRefresh::clear_on_start_wanted(p, g_core->settings);
    g_busy->cache_clear = clear_first;
    g_core->catalog.load_subs();
    g_core->catalog.load_installed();
    g_core->catalog.rebuild();   // the cached catalogs; the network is Get mods' (Task 15)
    make_queue();
    g_core->queue->restore();
    // Task 16 (Task 14 review Minor 1): the menu sounds' first load comes after the file steps above (a placement cut
    // short recovered; the mod cache cleared, which it waits for), so it reads the mods as they are. No toggle: an order fix.
    follow_menu_sounds();
    listen([](Change c) { if (c == Change::Library) follow_menu_sounds(); });   // an install, remove or trim
    install_layout_metrics();   // before the TabFrame is inflated: its sidebar reads them
    hook_breadcrumbs();   // before the first activity: its first focus is logged too
    brls::Application::pushActivity(new LauncherActivity());
    // the mod-info cache is in memory only: read every installed mod now, on the pool, so an Install's conflict warnings
    // (install_warnings) and the Mods page have the mods' Forbid and Require entries without a wait (review Important 2)
    warm_mods(nullptr);
    log("launcher: UI up (kit %s): %zu tab(s), %zu catalog mod(s), %zu download(s) restored%s", kit_version.c_str(),
        kTabCount, g_core->catalog.mods.size(), g_core->queue->snapshot().size(), g_core->queue->paused() ? " (paused)" : "");
    if (!settings_ok) toast(why);   // M4b-R8: the defaults are used, the bad file kept as launcher.json.bad
    if (clear_first)
        brls::sync([]() {
            delete_behind_dialog("Clearing the mod cache\xE2\x80\xA6",
                                 "You chose to clear it when the game closes. This can take a few minutes. If you finish later, "
                                 "the rest goes the next time you open the launcher.",
                                 [](const CacheRefresh::Stop &stop) {
                                     CacheRefresh::clear_on_start_if_set(core().paths, core().settings, stop);
                                 });
        });
}

void on_exit() {
    if (g_exited) return;
    g_exited = true;
    g_crumbs_off = true;
    g_queue_listener = nullptr;
    if (g_awake.end()) set_awake(false);   // a dialog's work was still running: the platform is still there (the exit event)
    request_shutdown();   // M4b-R5: every curl progress callback aborts from here on
    // a Mod Trimmer run on the pool stops at its next step (the original untouched), so the pool can be joined
    if (g_busy && !g_busy->trimming.empty()) trim_cancel();
    if (g_core && g_core->queue) g_core->queue->shutdown();
    // the worker is joined: what it installed and the main loop has not recorded yet is recorded now, before borealis'
    // exit goes on (this is the exit event, not the process exit: nothing here runs after the atexit handlers)
    if (g_installed_m && g_installed) record_installed();
    log("launcher: exit: shutdown requested, the download queue stopped (M4b-R5)");
}

void quick_launch(bool cold_start, bool last_run_unclean, const char *what_showed) {
    const LauncherSettings &s = core().settings;
    if (!s.get_bool("quick_launch") || g_exited) return;
    if (busy().quick_launch_waits()) {   // the mod cache is cleared first, behind its dialog: asked again until it is
        const std::string showed = what_showed ? what_showed : "";
        brls::delay(250, [cold_start, last_run_unclean, showed]() {
            quick_launch(cold_start, last_run_unclean, showed.empty() ? nullptr : showed.c_str());
        });
        return;
    }
    if (Play::quick_launch_now(s, cold_start, last_run_unclean)) {
        log("nx: launcher: Quick Launch: Play (a start from the homebrew menu)");
        play("");
    } else if (!cold_start) {
        log("nx: launcher: Quick Launch: not this start (back from the game)");
    } else {
        log("nx: launcher: Quick Launch: skipped: the last game run did not end cleanly (%s)", what_showed ? what_showed : "no detail");
        toast("Quick Launch was skipped because the game didn't close properly last time.");
    }
}

void play(const std::string &quickboot_override) {
    if (busy().play_writing || busy().play_waits || g_exited) return;
    // the engine files' cache refresh deletes in the folders a mod cache clear is emptying (and a trim rewrites a mod
    // Play's profile reads): Play waits for them. No toggle: two pool jobs on the same files is never wanted.
    // Task 16 adds the menu sounds' load (it unpacks into the cache the refresh deletes in) and a save job (the relaunch
    // would cut it short; the Java's background() disabled Play the same way, :4240-4241). Busy::play_wait_reason.
    // Fix round 1 (review Minor 1) and U5: the menu sounds' load (a start's first, short) unpacks into cache/modfiles,
    // which the engine files' cache refresh deletes in: Play waits for it to end, with "One moment…" on its row, then goes
    // on (asked again from the top), so a Play pressed just after start is delayed, never refused for it. One wait at a
    // time; a press meanwhile is dropped. Busy::play_now.
    switch (busy().play_now()) {
    case Busy::PlayNow::Refused:
        toast(busy().play_wait_reason());
        return;
    case Busy::PlayNow::WaitForSounds:
        log("nx: launcher: Play waits for the menu sounds' load");
        busy().play_waits = true;
        show_play_row();
        play_after_sounds(quickboot_override, ++g_play_wait_seq);
        return;
    case Busy::PlayNow::Go:
        break;
    }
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

void set_language(ModLibrary &lib) {   // play.cpp write_engine_files' rule
    GameInstall install(core().paths);
    install.game_language = core().settings.get_int("game_language");
    lib.language = "en";
    for (const Language &l : kLanguages)
        if (l.code == install.game_language && install.has_language(l.code)) lib.language = l.dir;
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

Busy &busy() { return *g_busy; }

void warm_mods(std::function<void()> then) {
    if (g_exited) return;
    if (then) g_warm_then->push_back(std::move(then));
    if (g_warm_running) return;   // the running one calls it
    if (!busy().reading_may_start()) {   // a trim writes: the warm-up starts after it (one poll chain)
        if (g_warm_waiting) return;
        g_warm_waiting = true;
        brls::delay(250, []() {
            g_warm_waiting = false;
            warm_mods(nullptr);
        });
        return;
    }
    g_warm_running = true;
    busy().reading_mods++;
    const Paths paths = core().paths;
    brls::async([paths]() {
        ModLibrary w(paths);
        w.warm();   // stops at shutdown_requested (M4b-R25)
        brls::sync([]() {
            g_warm_running = false;
            busy().reading_mods--;
            std::vector<std::function<void()>> then;
            then.swap(*g_warm_then);
            if (g_exited) return;
            for (auto &f : then) f();
        });
    });
}

bool save_job(bool tell, std::function<void()> fn, std::function<void()> then) {
    if (g_exited) return true;   // nothing starts after the exit event; nothing to ask again either
    if (busy().saves) {
        if (tell) toast(SAVES_BUSY);
        return false;
    }
    busy().saves = true;
    run_always([fn]() {
        if (!shutdown_requested()) fn();
    }, [then]() {
        busy().saves = false;
        if (!g_exited && then) then();
    });
    return true;
}

void follow_menu_sounds() {
    Sfx::Bank *bank = host::menu_sounds_bank();
    if (!bank || !g_core || g_exited) return;
    if (busy().sfx_loading) {   // the running load checks again when it ends
        g_sfx_again = true;
        return;
    }
    const std::string profile = core().paths.mods() + "/profile.xml";
    // No toggle: the Java's loadSounds (Sfx.java:44, LauncherActivity.java:223-232), a stat of profile.xml when unchanged
    if (bank->matches(mtime_ms(profile))) return;
    if (!busy().sfx_load_may_start()) {   // a trim writes or the mod cache is cleared: after it (one poll chain)
        if (g_sfx_waiting) return;
        g_sfx_waiting = true;
        brls::delay(250, []() {
            g_sfx_waiting = false;
            follow_menu_sounds();
        });
        return;
    }
    busy().sfx_loading = true;
    busy().reading_mods++;
    g_sfx_again = false;
    const Paths paths = core().paths;
    brls::async([bank, paths, profile]() {
        bank->load(paths, profile);   // stops at shutdown_requested (M4b-R25)
        brls::sync([]() {
            busy().sfx_loading = false;
            busy().reading_mods--;
            if (g_sfx_again && !g_exited) {
                g_sfx_again = false;
                follow_menu_sounds();
            }
        });
    });
}

void follow_cache_count() {
    CacheCount *const c = g_cache_count;   // never freed: the pool reads its stop
    if (g_exited || !c->start(CacheRefresh::changes(), !busy().cache_clear && !busy().play_writing && !shutdown_requested())) return;
    changed(Change::CacheSize);   // "counting..."
    auto n = std::make_shared<long long>(-1);
    run_always([c, n]() { *n = CacheRefresh::cache_bytes(core().paths, [c]() { return c->stop.load(); }); }, [c, n]() {
        c->ended(*n);
        if (g_exited) return;
        changed(Change::CacheSize);
        follow_cache_count();   // stopped for a change meanwhile, and a page still shows it
    });
}

void show_cache_size(bool on) {
    g_cache_count->shown += on ? 1 : -1;
    if (!on) return;
    g_cache_count->ask(CacheRefresh::changes(), false);
    follow_cache_count();
}

void count_cache_again() {
    g_cache_count->ask(CacheRefresh::changes(), true);
    follow_cache_count();
}

long long cache_size() { return g_cache_count->bytes; }

void drop_cache_count() { g_cache_count->drop(); }

void after_mod_readers(std::function<void()> fn) {
    if (g_exited) return;
    if (busy().trim_write_may_start()) { fn(); return; }
    brls::delay(250, [fn]() { after_mod_readers(fn); });
}

void delete_behind_dialog(const std::string &line, const std::string &hint, std::function<void(const std::function<bool()> &)> fn) {
    if (g_exited) return;
    busy().cache_clear = true;
    drop_cache_count();
    auto stop = std::make_shared<std::atomic<bool>>(false);
    auto *content = new LifeBox(brls::Axis::COLUMN);
    dialog_lines_box(content);
    content->addView(dialog_line(line, false, 18));
    content->addView(dialog_line(hint, true, 15));
    auto *dialog = new brls::Dialog(content);
    dialog->setCancelable(false);   // B is ours (below)
    auto later = [stop]() {
        *stop = true;
        log("launcher: the delete is stopped by the player (Finish later)");
    };
    dialog->addButton("Finish later", later);
    dialog->getAppletFrame()->registerAction("Finish later", brls::BUTTON_B, [dialog, later](brls::View *) {
        later();
        dialog->close();
        return true;
    }, false, false, brls::SOUND_BACK);
    dialog->open();
    keep_awake(true);
    const std::weak_ptr<bool> box = content->life().token();
    run_always([fn = std::move(fn), stop]() { fn([stop] { return stop->load(); }); }, [dialog, box]() {
        busy().cache_clear = false;
        follow_cache_count();
        keep_awake(false);
        close_delete_dialog(dialog, box);
    });
}

void delete_removed(const std::string &title) {
    if (!CacheRefresh::has_set_aside(core().paths)) return;
    delete_behind_dialog("Removing the files of " + title + "\xE2\x80\xA6",
                         "This can take a few minutes for a big mod. If you finish later, the rest goes the next time you play.",
                         [](const CacheRefresh::Stop &stop) { CacheRefresh::remove_set_aside(core().paths, stop); });
}

int listen(std::function<void(Change)> fn) {
    const int h = g_next_listener++;
    g_listeners->push_back({h, std::move(fn)});
    return h;
}

void unlisten(int handle) {
    if (!g_listeners) return;
    for (size_t i = 0; i < g_listeners->size(); i++)
        if ((*g_listeners)[i].handle == handle) { g_listeners->erase(g_listeners->begin() + (long)i); return; }
}

void changed(Change c) {
    if (!g_listeners || g_exited) return;
    if (c == Change::Library && g_core) g_core->conflicts.reset();   // made for the mods as they were (the Mods page checks again)
    const std::vector<Listener> now = *g_listeners;   // a listener may unlisten (or listen) while it runs
    for (const Listener &l : now) {
        bool still = false;
        for (const Listener &x : *g_listeners) still = still || x.handle == l.handle;
        if (still) l.fn(c);
    }
}

bool refresh_catalogs(bool force, bool tell) {
    if (!g_core || g_exited || busy().catalog) return false;
    busy().catalog = true;
    changed(Change::Catalog);   // the pages show "Checking the mod catalogs"
    // the pool works on its own ModCatalog (the subscriptions copied here): the main thread's stays whole meanwhile,
    // and every CatalogMod * the pages hold stays valid until the result is applied below, on the main thread
    auto subs = std::make_shared<std::vector<Subscription>>(g_core->catalog.subs);
    auto mods = std::make_shared<std::vector<CatalogMod>>();
    auto problems = std::make_shared<std::string>();
    const long long now = now_ms();
    log("launcher: catalog refresh started%s", force ? " (forced)" : "");
    brls::async([force, tell, now, subs, mods, problems]() {
        ModCatalog tmp(core().paths, ModDownloader::get);   // curl aborts at request_shutdown (M4b-R25)
        tmp.subs = *subs;
        *problems = tmp.refresh(force, now);
        *subs = std::move(tmp.subs);
        *mods = std::move(tmp.mods);
        brls::sync([tell, subs, mods, problems]() {
            busy().catalog = false;
            if (g_exited) return;
            ModCatalog &c = g_core->catalog;
            c.subs = std::move(*subs);
            c.mods = std::move(*mods);   // ModCatalog::rebuild's result: every CatalogMod * taken before has gone
            *g_problems = *problems;
            changed(Change::Catalog);
            if (tell && !problems->empty()) message("Some catalogs could not be checked:\n" + *problems);   // :1122
        });
    });
    return true;
}

const std::string &catalog_problems() { return *g_problems; }

const DownloadQueue::Item *pending_item(const std::vector<DownloadQueue::Item> &items, const std::string &id) {
    return DownloadQueue::pending(items, id);
}

std::string queue_label(const DownloadQueue::Item &q, bool long_form, const std::string &version_text) {   // :1339-1352
    switch (q.state) {
    case DownloadQueue::State::QUEUED: return "Queued";
    case DownloadQueue::State::RUNNING: {
        if (q.phase != "Downloading") return q.phase + "\xE2\x80\xA6";
        const int pc = DownloadQueue::percent(q);
        if (!long_form) return pc >= 0 ? "Downloading " + std::to_string(pc) + "%" : "Downloading\xE2\x80\xA6";
        return "Downloading " + ModDownloader::human(q.have) + (q.total > 0 ? " of " + ModDownloader::human(q.total) : "") +
               (pc >= 0 ? "  (" + std::to_string(pc) + "%)" : "");
    }
    case DownloadQueue::State::DONE: return q.update ? "Updated to " + version_text : "Installed";
    case DownloadQueue::State::CANCELLED: return "Cancelled";
    default: return "Failed: " + q.error;
    }
}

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
    if (auto *scroll = page->getView("launcher/page/scroll")) back_to_sidebar(scroll);
    return col;
}

void back_to_sidebar(brls::View *v) {
    v->registerAction("Back", brls::BUTTON_B, [](brls::View *) {
        if (g_sidebar) brls::Application::giveFocus(g_sidebar);
        return true;
    }, false, false, brls::SOUND_BACK);
}

}  // namespace ff7l::ui
