// desktop_main.cpp: the launcher's pages on the Mac (M4b-R28; tools/build_launcher_mac.sh), borealis' desktop platform over
// SDL3 and OpenGL. The host (ui/launcher_host.hpp) is a plain one: no applet, no fail-safe, no relaunch; Play writes the
// engine files under --root and ends the program. Never part of the NRO (the Switch's host is nx_launcher_brls.cpp).
//
// usage: ff7-launcher-mac --root <dir>
//   FF7L_SMOKE=1: makes each tab's page and runs its refresh, logs "smoke: <tab> ok" or "FAIL: <error>", then quits;
//   exit status 1 on any failure.
#include <borealis.hpp>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <string>

#include "http.hpp"
#include "log.hpp"
#include "paths.hpp"
#include "ui/app.hpp"
#include "ui/launcher_host.hpp"
#include "ui/nx_text_keyboard.hpp"

namespace {
bool g_played = false;
bool g_quit = false;   // Quit to hbmenu chosen (host::exit_chosen)
}

namespace ff7l::host {
bool play_gate() { return true; }   // no focus to settle on the desktop
Commit play_commit() {
    g_played = true;
    log("desktop: Play: the engine files are written; the desktop build has no game to start");
    brls::Application::quit();
    return Commit::Playing;
}
void quit() {
    g_quit = true;
    brls::Application::quit();
}
bool exit_chosen() { return g_quit || g_played; }
bool play_gate_waiting() { return false; }   // no gate on the desktop
void set_menu_sounds(bool) {}   // no menu sounds on the desktop
Sfx::Bank *menu_sounds_bank() { return nullptr; }
void set_play_row(brls::DetailCell *) {}
void text_input(const std::string &title, const std::string &initial, size_t max_len,
                std::function<void(const std::string &)> on_ok) {
    ff7l::open_text_keyboard(title, initial, max_len, std::move(on_ok));
}
}  // namespace ff7l::host

// FF7L_SMOKE=1: every tab's page made (its XML and views) and freed, and its refresh run
static int smoke() {
    int fails = 0;
    for (size_t i = 0; i < ff7l::ui::kTabCount; i++) {
        const ff7l::ui::Tab &t = ff7l::ui::kTabs[i];
        std::string err;
        try {
            brls::View *v = t.create();
            if (!v) err = "the page was not made";
            delete v;
            if (err.empty()) err = t.refresh();
        } catch (const std::exception &e) {
            err = e.what();
        }
        if (err.empty()) {
            std::printf("smoke: %s ok\n", t.id);
        } else {
            std::printf("FAIL: %s: %s\n", t.id, err.c_str());
            fails++;
        }
    }
    std::fflush(stdout);
    return fails;
}

int main(int argc, char **argv) {
    std::string root;
    for (int i = 1; i < argc; i++)
        if (!std::strcmp(argv[i], "--root") && i + 1 < argc) root = argv[++i];
    if (root.empty()) {
        std::fprintf(stderr, "usage: %s --root <dir>\n", argv[0]);
        return 64;
    }
    const bool smoking = getenv("FF7L_SMOKE") && !std::strcmp(getenv("FF7L_SMOKE"), "1");
    const bool http_ok = ff7l::http::global_init();
    int fails = 0;
    try {
        if (!brls::Application::init()) {
            std::printf("FAIL: borealis could not start (Application::init)\n");
            return 1;
        }
        brls::Application::createWindow("FF7 Recomp NX (desktop)");
        ff7l::ui::start(ff7l::Paths{root}, "desktop");
        if (smoking) {
            fails = smoke();
            brls::Application::quit();
        }
        while (brls::Application::mainLoop()) {
        }
    } catch (const std::exception &e) {
        std::printf("FAIL: %s\n", e.what());
        fails++;
    }
    if (http_ok) ff7l::http::global_cleanup();
    if (smoking) std::printf("smoke: %s\n", fails ? "FAILED" : "all tabs ok");
    (void)g_played;
    return fails ? 1 : 0;
}
