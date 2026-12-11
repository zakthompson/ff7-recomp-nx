// launcher_host.hpp: what the launcher's pages (src/launcher/ui, the ff7_launcher_ui library) ask of the program that runs
// them. On the Switch that is nx_launcher_brls.cpp, which owns borealis' start, the main loop and the exit (Task 2's
// machinery, console-proven in Q-M4b-3 and pinned by tests/nx/test_launcher_no_libapplet.py and test_exit_path_guard.py):
// the Play gate, the fail-safe, the menu sounds and the keyboard switch stay there. The Mac desktop build
// (tools/build_launcher_mac.sh, M4b-R28) has its own, ui/desktop_main.cpp.
#pragma once
#include <cstddef>
#include <functional>
#include <string>

namespace brls { class DetailCell; }

namespace ff7l::host {

// Play's focus-settle gate (Q-M4b-3 Fix B): true = go; false = not now (the host has logged and said why).
bool play_gate();
// The engine files are written: the fail-safe (Play's lease check, M4b fix round 6), then the main loop ends and the
// launcher returns NX_NEXT_PLAY. When the fail-safe refuses, the host shows its dialog and Play stays disabled.
void play_commit();
// Quit to hbmenu: the main loop ends and the launcher returns NX_NEXT_NONE.
void quit();
// menu_sounds changed in Settings
void set_menu_sounds(bool on);
// The row the Play gate marks "one moment" while it waits (null: the page that held it has gone)
void set_play_row(brls::DetailCell *row);
// Every launcher text entry (M4b-R32): the in-app keyboard (ff7l::open_text_keyboard), or the system keyboard only with
// FF7NX_L_KBD=system. on_ok gets the text; a cancel calls nothing.
void text_input(const std::string &title, const std::string &initial, size_t max_len,
                std::function<void(const std::string &)> on_ok);

}  // namespace ff7l::host
