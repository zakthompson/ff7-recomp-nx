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

#include <borealis.hpp>
#include <borealis/core/thread_pool.hpp>

#include <exception>
#include <string>

namespace {

// true from a successful Application::init (it starts borealis' task loop thread) until Application::exit has stopped
// its workers (exitDoneEvent): Threading::stop joins without checking, so the failure path must not run it twice
bool g_workers = false;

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

// PROVISIONAL until Q-M4b-3: the spike page (romfs:/xml/spike.xml)
class SpikeActivity : public brls::Activity
{
  public:
    CONTENT_FROM_XML_RES("xml/spike.xml");   // PROVISIONAL until Q-M4b-3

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

}  // namespace

extern "C" nx_next nx_launcher_run(void)
{
    nx_launcher_services_init();
    try {
        if (!brls::Application::init()) {
            nx_logf("nx: launcher: borealis could not start (Application::init)");
            nx_launcher_services_exit();
            return NX_NEXT_NONE;
        }
        g_workers = true;
        brls::Application::getExitDoneEvent()->subscribe([]() { g_workers = false; });
        brls::Application::createWindow("FF7 Recomp NX");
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
        // borealis' fatal() and a failed window throw, before its exit has run: its worker threads are stopped here,
        // so the process exit finds every thread ended (no svcExitProcess); the rest (Vulkan, the window) ends with the
        // process. PROVISIONAL until Q-M4b-3: the spike shows whether this is ever seen
        nx_logf("nx: launcher: borealis failed: %s", e.what());
        if (g_workers) {
            brls::ThreadPool::shutdownGlobal();
            brls::Threading::stop();
            nx_logf("nx: launcher: borealis' worker threads stopped after the failure");
        }
        nx_launcher_services_exit();
        return NX_NEXT_NONE;
    }
    // mainLoop returned false: borealis has run Application::exit (its activities, worker threads and platform:
    // Vulkan and the window) before returning
    if (!g_chosen) nx_logf("nx: launcher: the system asked the program to exit");
    else if (g_choice == NX_NEXT_NONE) nx_logf("nx: launcher: Exit");
    nx_launcher_services_exit();
    return g_choice;
}
