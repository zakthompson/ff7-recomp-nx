/* nx_launcher_brls.cpp - the borealis launcher (nx_launcher.h; M4b, -DFF7NX_LAUNCHER=brls). nx_launcher_run keeps
 * M4a's contract: on the main thread, the only applet pump (borealis' main loop calls appletMainLoop), it returns
 * NX_NEXT_PLAY or NX_NEXT_NONE and nx_main does the exit. The services it needs are opened here, in launcher mode only
 * (nx_services.h, M4b-R4).
 *
 * The page is the borealis spike (Task 2, console round 1, Q-M4b-3): a list of 20 rows, a toggle, a dialog, the system
 * keyboard, Play and Quit to hbmenu, with the heap logged at start and at idle. Task 14 replaces the page with
 * ff7l_ui_run(); this file stays nx_launcher_run's home. */
#include "nx_launcher.h"
#include "nx_files.h"
#include "nx_heap.h"
#include "nx_log.h"
#include "nx_services.h"
#include "core/log.hpp"
#include "core/paths.hpp"
#include "core/settings.hpp"
#include "core/sfx.hpp"
#include "ui/nx_audio_player.hpp"

#include <borealis.hpp>
#include <borealis/core/thread_pool.hpp>
#include <borealis/platforms/switch/switch_platform.hpp>

#include <SDL3/SDL.h>
#include <switch.h>

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <string>
#include <unistd.h>

namespace {

// The launcher's A/B switches (Q-M4b-3: launcher -> Play died, intermittently, before the --play load's main). Read
// from env.txt (nx_startup_ex loads it) in launcher mode only, and logged at the start. Fix round 5 made the
// convergence before exit the default (converge_before_exit, nx_launcher_heap_leases); FF7NX_L_CONVERGE=0 is the
// control that leaves try 3's exit as it was. Nothing here runs after exit()'s atexit handlers.
struct LauncherAB {
    bool stub = false;       // FF7NX_LAUNCHER_UI=stub: M4a's console page, no borealis, no services (the control)
    bool exit_lock = true;   // FF7NX_L_EXITLOCK=0: no appletLockExit
    bool converge = true;    // FF7NX_L_CONVERGE=0: try 3's exit (SDL, the applet modes and the 120 Hz request left
                             // as borealis set them; heap leases only logged, never waited for)
};

bool env_is(const char* name, const char* value)
{
    const char* v = std::getenv(name);
    return v && !std::strcmp(v, value);
}

// FF7NX_L_ROTATE=<variant>,<variant>,...: each launcher start takes the next variant of the list, in turn (the count is
// kept in logs/ab_rotate.txt), so one batched console pass interleaves them with no env.txt edits between. It replaces
// the single switches. Variants: base (the default), legacy (FF7NX_L_CONVERGE=0), stub, exitlock0.
bool rotate_ab(LauncherAB& ab)
{
    const char* list = std::getenv("FF7NX_L_ROTATE");
    if (!list || !*list) return false;
    char names[256];
    std::snprintf(names, sizeof names, "%s", list);
    char* v[16];
    int n = 0;
    for (char* tok = std::strtok(names, ", "); tok && n < 16; tok = std::strtok(nullptr, ", ")) v[n++] = tok;
    if (!n) return false;
    unsigned long count = 0;
    if (FILE* f = std::fopen(NX_LOG_DIR "/ab_rotate.txt", "r")) {
        if (std::fscanf(f, "%lu", &count) != 1) count = 0;
        std::fclose(f);
    }
    if (FILE* f = std::fopen(NX_LOG_DIR "/ab_rotate.txt", "w")) {
        std::fprintf(f, "%lu\n", count + 1);
        std::fflush(f);
        fsync(fileno(f));
        std::fclose(f);
    }
    const char* pick = v[count % (unsigned long)n];
    bool known = true;
    if (!std::strcmp(pick, "base")) {
    } else if (!std::strcmp(pick, "legacy")) {
        ab.converge = false;
    } else if (!std::strcmp(pick, "stub")) {
        ab.stub = true;
    } else if (!std::strcmp(pick, "exitlock0")) {
        ab.exit_lock = false;
    } else {
        known = false;
    }
    nx_logf("nx: launcher A/B: rotation start %lu of '%s' (%d variants): variant '%s'%s", count + 1, list, n, pick,
            known ? "" : " NOT KNOWN: run as base");
    return true;
}

LauncherAB read_ab()
{
    LauncherAB ab;
    if (rotate_ab(ab)) return ab;
    ab.stub = env_is("FF7NX_LAUNCHER_UI", "stub");
    ab.exit_lock = !env_is("FF7NX_L_EXITLOCK", "0");
    ab.converge = !env_is("FF7NX_L_CONVERGE", "0");
    return ab;
}

void log_ab(const LauncherAB& ab)
{
    nx_logf("nx: launcher A/B (env.txt): FF7NX_LAUNCHER_UI=%s FF7NX_L_EXITLOCK=%d FF7NX_L_CONVERGE=%d%s",
            ab.stub ? "stub" : "brls", ab.exit_lock ? 1 : 0, ab.converge ? 1 : 0,
            (!ab.stub && ab.exit_lock && ab.converge) ? ": the default" : "");
}

// borealis', SDL's and Mesa's own output (stdout/stderr) in launcher mode: logs/launcher.log, made new at each launcher
// start (the game mode sends them to ff7.log).
void redirect_stdio()
{
    if (!std::freopen(NX_LOG_DIR "/launcher.log", "w", stdout)) {
        nx_logf("nx: launcher: launcher.log could not be opened (errno %d): stdout/stderr stay where they were", errno);
        return;
    }
    std::setvbuf(stdout, nullptr, _IOLBF, 0);
    const int rc = dup2(fileno(stdout), STDERR_FILENO);
    std::setvbuf(stderr, nullptr, _IONBF, 0);
    nx_logf("nx: launcher: stdout/stderr -> launcher.log (stderr dup2 %s)", rc >= 0 ? "ok" : "FAILED");
}

// M4b fix round 5: the hbloader process outlives this NRO, and the next load (the --play load) inherits what the
// launcher changed in it. Once borealis has gone (its platform deleted: Vulkan, the window, input), and before
// nx_main's exit, the launcher undoes what borealis and SDL set, so it leaves the process as the stub launcher and
// hbmenu leave it:
//   SDL_Quit: SDL video was started by SDL_CreateWindow (borealis' video context) and never quit: its applet hook,
//     psm, hid touch/keyboard/mouse and the inline keyboard if it was opened; it sets the focus handling mode back
//     to SuspendHomeSleep (SDL_switchvideo.c, SWITCH_VideoQuit)
//   the focus handling mode SuspendHomeSleep (libnx's default; borealis' SwitchPlatform set NoSuspend, then SDL
//     SuspendHomeSleepNotify) and the wireless priority Default (SwitchPlatform set OptimizedForWlan)
//   the default window's swap interval 1 (60 Hz): withdraws borealis' 120 Hz request (nwindowSetFrameRates(120, 60))
//     while the launcher still runs, instead of in libnx's __nx_win_exit after the atexit handlers
// Every call is a public libnx/SDL call borealis or SDL made itself; none runs after exit().
void converge_before_exit()
{
    SDL_Quit();
    const Result f = appletSetFocusHandlingMode(AppletFocusHandlingMode_SuspendHomeSleep);
    const Result w = appletSetWirelessPriorityMode(AppletWirelessPriorityMode_Default);
    const Result r = nwindowSetSwapInterval(nwindowGetDefault(), 1);
    nx_logf("nx: launcher exit: SDL_Quit done; focus handling mode SuspendHomeSleep (rc 0x%x), wireless priority "
            "Default (rc 0x%x), swap interval 1, the 120 Hz request withdrawn (rc 0x%x)", (unsigned)f, (unsigned)w,
            (unsigned)r);
}

// How long the launcher waits for heap still lent to a service before it returns (nx_launcher_heap_leases)
constexpr unsigned LEASE_WAIT_MS = 1500;

// How far borealis got, for the failure path's teardown (nx_launcher_run's catch)
enum class Stage {
    None,      // Application::init has not returned true: no worker thread, nothing to undo
    Inited,    // init ran (Threading::start), createWindow did not return: the platform's video context and input
               // manager may be unset (SwitchPlatform leaves them uninitialised), so Application::exit cannot run
    Window,    // createWindow returned: Application::exit can run (quit + one mainLoop pass)
    Exiting,   // Application::exit has started (exitEvent): never run it again
};
Stage g_stage = Stage::None;
bool g_failed_in_exit = false;   // an exception inside borealis' Application::exit (the catch below)

// PROVISIONAL until Q-M4b-3: the spike's state (Task 14 replaces it)
nx_next g_choice = NX_NEXT_NONE;   // PROVISIONAL until Q-M4b-3
bool g_chosen = false;             // PROVISIONAL until Q-M4b-3: Play or Quit to hbmenu was pressed

// PROVISIONAL until Q-M4b-3: the 20 rows of the list
class SpikeRows : public brls::RecyclerDataSource
{
  public:
    int numberOfRows(brls::RecyclerFrame*, int) override { return 20; }   // PROVISIONAL until Q-M4b-3
    brls::RecyclerCell* cellForRow(brls::RecyclerFrame* recycler, brls::IndexPath index) override   // PROVISIONAL until Q-M4b-3
    {
        auto* cell = static_cast<brls::DetailCell*>(recycler->dequeueReusableCell("Row"));   // PROVISIONAL until Q-M4b-3
        cell->setText("Row " + std::to_string(index.row + 1));   // PROVISIONAL until Q-M4b-3
        return cell;   // PROVISIONAL until Q-M4b-3
    }
};

// PROVISIONAL until Q-M4b-3: Play or Quit to hbmenu ends the main loop; the exit itself is nx_main's
void choose(nx_next next)
{
    g_choice = next;       // PROVISIONAL until Q-M4b-3
    g_chosen = true;       // PROVISIONAL until Q-M4b-3
    brls::Application::quit();   // PROVISIONAL until Q-M4b-3
}

template <typename T>
T* view(brls::Activity* a, const char* id)   // PROVISIONAL until Q-M4b-3
{
    T* v = dynamic_cast<T*>(a->getView(id));   // PROVISIONAL until Q-M4b-3
    if (!v) brls::fatal(std::string("spike.xml has no ") + id);   // PROVISIONAL until Q-M4b-3
    return v;   // PROVISIONAL until Q-M4b-3
}

// PROVISIONAL until Q-M4b-3: the spike page (romfs:/xml/spike.xml: createFromXMLResource prepends "xml/")
class SpikeActivity : public brls::Activity
{
  public:
    CONTENT_FROM_XML_RES("spike.xml");   // PROVISIONAL until Q-M4b-3

    void onContentAvailable() override   // PROVISIONAL until Q-M4b-3
    {
        if (auto* frame = dynamic_cast<brls::AppletFrame*>(getContentView()))   // PROVISIONAL until Q-M4b-3
            frame->setTitle("FF7 Recomp NX - borealis spike");   // PROVISIONAL until Q-M4b-3
        // B at the page's root would end the main loop (AppletFrame pops the last activity and quits): taken here, so
        // the only ways out are Play, Quit to hbmenu and the system's exit request. PROVISIONAL until Q-M4b-3
        view<brls::Box>(this, "spike/root")->registerAction("", brls::BUTTON_B, [](brls::View*) { return true; }, true);

        auto* rows = view<brls::RecyclerFrame>(this, "spike/rows");   // PROVISIONAL until Q-M4b-3
        rows->registerCell("Row", []() { return new brls::DetailCell(); });   // PROVISIONAL until Q-M4b-3
        rows->setDataSource(new SpikeRows());   // PROVISIONAL until Q-M4b-3

        view<brls::BooleanCell>(this, "spike/toggle")->init("Toggle", false, [](bool on) {   // PROVISIONAL until Q-M4b-3
            nx_logf("nx: launcher: toggle %s", on ? "on" : "off");   // PROVISIONAL until Q-M4b-3
        });

        view<brls::DetailCell>(this, "spike/dialog")->registerClickAction([](brls::View*) {   // PROVISIONAL until Q-M4b-3
            auto* dialog = new brls::Dialog("A borealis dialog. OK (A) or B closes it.");   // PROVISIONAL until Q-M4b-3
            dialog->addButton("OK", []() { nx_logf("nx: launcher: dialog OK"); });   // PROVISIONAL until Q-M4b-3
            dialog->open();   // PROVISIONAL until Q-M4b-3
            return true;
        });

        auto* type = view<brls::DetailCell>(this, "spike/type");   // PROVISIONAL until Q-M4b-3
        type->registerClickAction([type](brls::View*) {   // PROVISIONAL until Q-M4b-3
            // swkbdShow blocks this (the main) thread until the keyboard closes; a cancel calls no callback
            const bool done = brls::Application::getImeManager()->openForText(   // PROVISIONAL until Q-M4b-3
                [type](std::string text) {
                    nx_logf("nx: launcher: swkbd done (%zu chars)", text.size());   // PROVISIONAL until Q-M4b-3
                    type->setDetailText(text);   // PROVISIONAL until Q-M4b-3
                },
                "Type", "", 32);   // PROVISIONAL until Q-M4b-3
            if (!done) nx_logf("nx: launcher: swkbd done (0 chars): cancelled, or the keyboard did not open");   // PROVISIONAL until Q-M4b-3
            return true;
        });

        view<brls::DetailCell>(this, "spike/play")->registerClickAction([](brls::View*) {   // PROVISIONAL until Q-M4b-3
            // as M4a's stub: refused while a game file is missing, so a missing file cannot loop the game's fatal and
            // the launcher into each other
            if (const char* missing = nx_first_missing(NX_GAME_DIR))   // PROVISIONAL until Q-M4b-3
                nx_logf("nx: launcher: Play refused: %s missing", missing);   // PROVISIONAL until Q-M4b-3
            else {
                nx_logf("nx: launcher: Play");   // PROVISIONAL until Q-M4b-3
                choose(NX_NEXT_PLAY);   // PROVISIONAL until Q-M4b-3
            }
            return true;
        });

        view<brls::DetailCell>(this, "spike/quit")->registerClickAction([](brls::View*) {   // PROVISIONAL until Q-M4b-3
            choose(NX_NEXT_NONE);   // PROVISIONAL until Q-M4b-3
            return true;
        });
    }
};

// The menu sounds (M4b Task 10): FF7's own, or the mods', decoded on borealis' pool; the player is borealis' AudioPlayer
// (SwitchPlatform::setAudioPlayer, patches/borealis/nx-0002) over audren, opened on the first sound. The launcher owns
// both: the platform does not delete the player, so finish() can close audren after borealis has gone and before the
// heap-lease wait. menu_sounds (config/launcher.json) sets set_enabled; Task 14's settings page calls it for a change.
Sfx::Bank* g_sfx_bank = nullptr;
NxAudioPlayer* g_audio = nullptr;

void install_menu_sounds()
{
    const ff7l::Paths paths = ff7l::Paths::sd();
    ff7l::LauncherSettings settings(paths.config("launcher.json"));
    std::string why;
    settings.load(&why);
    g_sfx_bank = new Sfx::Bank();
    g_audio = new NxAudioPlayer(*g_sfx_bank);
    g_audio->set_enabled(settings.get_bool("menu_sounds"));
    static_cast<brls::SwitchPlatform*>(brls::Application::getPlatform())->setAudioPlayer(g_audio);
    const std::string profile = paths.mods() + "/profile.xml";
    brls::async([paths, profile]() { g_sfx_bank->load(paths, profile); });
}

// Closes audren (the voices, the mempool detached and removed, audrvClose, audrenExit, then the memory freed), on this, the
// main thread. Not from a destructor or an atexit handler: nothing here may be left lent to a service at process exit.
// Borealis' thread pool, which runs the bank's load, is gone by now (Application::exit), so nothing reads the bank.
//
// g_failed_in_exit (set in run_borealis' catch when the failure was inside borealis' own exit): borealis' pool may still
// be running the bank's load. Audren is closed all the same, but the player and the bank are left alive (leaked, on purpose): the
// load and a late play must not find them freed.
void close_menu_sounds()
{
    if (g_audio) g_audio->close();
    if (g_failed_in_exit) return;
    delete g_audio;
    g_audio = nullptr;
    delete g_sfx_bank;
    g_sfx_bank = nullptr;
}

// The end of every borealis path, before nx_main's exit: the convergence, the services closed, then the wait for
// heap still lent to a service (the socket service's transfer memory is handed back to malloc by socketExit before
// bsd has let go of it). Returns next.
nx_next finish(const LauncherAB& ab, nx_next next)
{
    close_menu_sounds();   // first: the audio service lets go of the mempool before anything else is wound down
    if (ab.converge) converge_before_exit();
    nx_launcher_services_exit();
    nx_launcher_heap_leases(ab.converge ? LEASE_WAIT_MS : 0);
    std::fflush(stdout);
    return next;
}

nx_next run_borealis(const LauncherAB& ab);

}  // namespace

extern "C" nx_next nx_launcher_run(void)
{
    const LauncherAB ab = read_ab();
    log_ab(ab);
    if (ab.stub) {
        nx_logf("nx: launcher A/B: FF7NX_LAUNCHER_UI=stub: M4a's console page, no borealis and no launcher services");
        return nx_stub_launcher_run();
    }
    redirect_stdio();
    nx_launcher_services_set_exit_lock(ab.exit_lock);
    return run_borealis(ab);
}

namespace {

nx_next run_borealis(const LauncherAB& ab)
{
    nx_launcher_services_init();
    try {
        if (!brls::Application::init()) {
            nx_logf("nx: launcher: borealis could not start (Application::init)");
            return finish(ab, NX_NEXT_NONE);
        }
        g_stage = Stage::Inited;
        brls::Application::getExitEvent()->subscribe([]() { g_stage = Stage::Exiting; });
        brls::Application::createWindow("FF7 Recomp NX");
        g_stage = Stage::Window;
        nx_logf("nx: launcher: borealis up (%ux%u)", brls::Application::windowWidth, brls::Application::windowHeight);
        nx_heap_log_usage();
        install_menu_sounds();

        brls::Application::pushActivity(new SpikeActivity());   // PROVISIONAL until Q-M4b-3
        bool first = true;
        while (brls::Application::mainLoop()) {
            if (first) {   // PROVISIONAL until Q-M4b-3: the idle heap, 3 s after the first frame (borealis' cost)
                first = false;
                brls::delay(3000, []() { nx_heap_log_usage(); });
            }
        }
    } catch (const std::exception& e) {
        // borealis' fatal() throws (a missing XML file or view, a failed window). Its threads must end before the
        // process exit, or nx_exit.c falls to svcExitProcess: the task loop and thread pool (Threading::start), and
        // once the window is up the platform's (the NVK device thread, ended by vkDestroyInstance in the video
        // context; SwitchInputManager's system button thread, joined by its destructor), which only
        // Application::exit's `delete platform` ends. exit() is private: quit() and one mainLoop pass run it, as a
        // normal quit does.
        // PROVISIONAL until Q-M4b-3: the spike shows whether this is ever seen
        nx_logf("nx: launcher: borealis failed: %s", e.what());
        switch (g_stage) {
        case Stage::None:
            break;
        case Stage::Inited:
            // no window: only the workers can be stopped; a half-made video context's threads, if any, remain
            brls::ThreadPool::shutdownGlobal();
            brls::Threading::stop();
            nx_logf("nx: launcher: borealis' worker threads stopped after the failure (no window)");
            break;
        case Stage::Window:
            try {
                brls::Application::quit();
                while (brls::Application::mainLoop()) {
                }
                nx_logf("nx: launcher: borealis shut down after the failure (Application::exit)");
            } catch (const std::exception& e2) {
                nx_logf("nx: launcher: borealis' shutdown after the failure failed too: %s", e2.what());
                g_failed_in_exit = true;   // the second exit threw: the bank and player stay alive (close_menu_sounds)
            }
            break;
        case Stage::Exiting:
            g_failed_in_exit = true;
            nx_logf("nx: launcher: the failure was inside borealis' exit: not run again");
            break;
        }
        return finish(ab, NX_NEXT_NONE);
    }
    // mainLoop returned false: borealis has run Application::exit (its activities, worker threads and platform:
    // Vulkan and the window) before returning
    if (!g_chosen) nx_logf("nx: launcher: the system asked the program to exit");
    else if (g_choice == NX_NEXT_NONE) nx_logf("nx: launcher: Exit");
    return finish(ab, g_choice);
}

}  // namespace
