/* nx_launcher_brls.cpp - the borealis launcher (nx_launcher.h; M4b, -DFF7NX_LAUNCHER=brls). nx_launcher_run keeps
 * M4a's contract: on the main thread, the only applet pump (borealis' main loop calls appletMainLoop), it returns
 * NX_NEXT_PLAY or NX_NEXT_NONE and nx_main does the exit. The services it needs are opened here, in launcher mode only
 * (nx_services.h, M4b-R4).
 *
 * The page is the borealis spike (Task 2, console round 1, Q-M4b-3): a list of 20 rows, a toggle, a dialog, the system
 * keyboard, Play and Quit to hbmenu, with the heap logged at start and at idle. Task 14 replaces the page with
 * ff7l_ui_run(); this file stays nx_launcher_run's home. */
#include "nx_launcher.h"
#include "nx_boot_stage.h"
#include "nx_files.h"
#include "nx_heap.h"
#include "nx_log.h"
#include "nx_services.h"

#include <borealis.hpp>
#include <borealis/core/thread_pool.hpp>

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

// The A/B switches of Task 2's fix round 4 (Q-M4b-3 try 4: launcher -> Play dies, intermittently, before the --play
// load's first log line). Each reverts one thing the launcher leaves behind in the hbloader process, or probes a
// stronger suspect; read from env.txt (nx_startup_ex loads it) in launcher mode only, and logged at the start.
// PROVISIONAL until Q-M4b-3 try 4 is read: the defaults are the try-3 behaviour (the baseline).
struct LauncherAB {
    bool stub = false;            // FF7NX_LAUNCHER_UI=stub: M4a's console page, no borealis, no services (the control)
    bool exit_lock = true;        // FF7NX_L_EXITLOCK=0: no appletLockExit
    bool sdl_quit = false;        // FF7NX_L_SDLQUIT=1: SDL_Quit() after borealis (psm, hid touch/keyboard/mouse,
                                  // swkbd, SDL's applet hook, the focus handling mode back to SuspendHomeSleep)
    bool applet_restore = false;  // FF7NX_L_APPLET=restore: focus handling mode SuspendHomeSleep and wireless priority
                                  // Default (borealis' SwitchPlatform set NoSuspend and OptimizedForWlan)
    bool gpu_early = false;       // FF7NX_L_GPUEXIT=early: __nx_gpu_exit and __nx_win_exit with nx.log open
    unsigned settle_ms = 0;       // FF7NX_L_SETTLE_MS=<n>: a pause at the very end of the exit (0-5000)
    bool all = false;             // FF7NX_L_ALL=1: EXITLOCK=0, SDLQUIT=1 and APPLET=restore together
};

bool env_is(const char* name, const char* value)
{
    const char* v = std::getenv(name);
    return v && !std::strcmp(v, value);
}

// FF7NX_L_ROTATE=<variant>,<variant>,...: each launcher start takes the next variant of the list, in turn (the count is
// kept in logs/ab_rotate.txt), so one batched console pass interleaves them with no env.txt edits between. It replaces
// the single switches. Variants: base, all, stub, exitlock0, sdlquit, applet, gpuearly, settle<ms>.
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
    } else if (!std::strcmp(pick, "all")) {
        ab.all = true, ab.exit_lock = false, ab.sdl_quit = true, ab.applet_restore = true;
    } else if (!std::strcmp(pick, "stub")) {
        ab.stub = true;
    } else if (!std::strcmp(pick, "exitlock0")) {
        ab.exit_lock = false;
    } else if (!std::strcmp(pick, "sdlquit")) {
        ab.sdl_quit = true;
    } else if (!std::strcmp(pick, "applet")) {
        ab.applet_restore = true;
    } else if (!std::strcmp(pick, "gpuearly")) {
        ab.gpu_early = true;
    } else if (!std::strncmp(pick, "settle", 6) && pick[6]) {
        const long ms = std::strtol(pick + 6, nullptr, 10);
        ab.settle_ms = ms < 0 ? 0 : ms > 5000 ? 5000 : (unsigned)ms;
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
    ab.all = env_is("FF7NX_L_ALL", "1");
    ab.exit_lock = !(ab.all || env_is("FF7NX_L_EXITLOCK", "0"));
    ab.sdl_quit = ab.all || env_is("FF7NX_L_SDLQUIT", "1");
    ab.applet_restore = ab.all || env_is("FF7NX_L_APPLET", "restore");
    ab.gpu_early = env_is("FF7NX_L_GPUEXIT", "early");
    if (const char* v = std::getenv("FF7NX_L_SETTLE_MS")) {
        const long ms = std::strtol(v, nullptr, 10);
        ab.settle_ms = ms < 0 ? 0 : ms > 5000 ? 5000 : (unsigned)ms;
    }
    return ab;
}

void log_ab(const LauncherAB& ab)
{
    nx_logf("nx: launcher A/B (env.txt): FF7NX_LAUNCHER_UI=%s FF7NX_L_EXITLOCK=%d FF7NX_L_SDLQUIT=%d FF7NX_L_APPLET=%s "
            "FF7NX_L_GPUEXIT=%s FF7NX_L_SETTLE_MS=%u (FF7NX_L_ALL=%d)%s",
            ab.stub ? "stub" : "brls", ab.exit_lock ? 1 : 0, ab.sdl_quit ? 1 : 0, ab.applet_restore ? "restore" : "leave",
            ab.gpu_early ? "early" : "late", ab.settle_ms, ab.all ? 1 : 0,
            (!ab.stub && ab.exit_lock && !ab.sdl_quit && !ab.applet_restore && !ab.gpu_early && !ab.settle_ms)
                ? ": the baseline (try 3's behaviour)" : "");
}

// borealis', SDL's and Mesa's own output (stdout/stderr) in launcher mode: logs/launcher.log, made new at each launcher
// start (the game mode sends them to ff7.log). Mesa's "Native GPU at exit" lines land here under FF7NX_L_GPUEXIT=early.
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

// What the A/B asks for once borealis has gone (its platform deleted, so SDL's window too), before nx_main's exit.
void finish_ab(const LauncherAB& ab)
{
    if (ab.sdl_quit) {
        SDL_Quit();
        nx_logf("nx: launcher A/B: SDL_Quit() done");
    }
    if (ab.applet_restore) {
        const Result f = appletSetFocusHandlingMode(AppletFocusHandlingMode_SuspendHomeSleep);
        const Result w = appletSetWirelessPriorityMode(AppletWirelessPriorityMode_Default);
        nx_logf("nx: launcher A/B: focus handling mode SuspendHomeSleep (rc 0x%x), wireless priority Default (rc 0x%x)",
                (unsigned)f, (unsigned)w);
    }
}

// How far borealis got, for the failure path's teardown (nx_launcher_run's catch)
enum class Stage {
    None,      // Application::init has not returned true: no worker thread, nothing to undo
    Inited,    // init ran (Threading::start), createWindow did not return: the platform's video context and input
               // manager may be unset (SwitchPlatform leaves them uninitialised), so Application::exit cannot run
    Window,    // createWindow returned: Application::exit can run (quit + one mainLoop pass)
    Exiting,   // Application::exit has started (exitEvent): never run it again
};
Stage g_stage = Stage::None;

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

// The end of every borealis path: the A/B's reverts, the services closed, then the A/B's exit probes. Returns next.
nx_next finish(const LauncherAB& ab, nx_next next)
{
    finish_ab(ab);
    nx_launcher_services_exit();
    if (ab.gpu_early) nx_boot_gpu_exit_early();
    if (ab.settle_ms) {
        nx_boot_set_exit_settle_ms(ab.settle_ms);
        nx_logf("nx: launcher A/B: a %u ms pause at the very end of the exit (before the return to hbloader)", ab.settle_ms);
    }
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
            }
            break;
        case Stage::Exiting:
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
