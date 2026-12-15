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
namespace Sfx { class Bank; }

namespace ff7l::host {

// Play's focus-settle gate (Q-M4b-3 Fix B): true = go; false = not now (the host has logged and said why). Asked at
// Play's click, so nothing is written while it says wait; play_commit asks it again.
bool play_gate();
// What play_commit did
enum class Commit {
    Playing,   // Play is chosen: the main loop ends and the launcher returns NX_NEXT_PLAY
    Wait,      // the focus-settle gate said not now (it has said why); nothing was stopped: the downloads may go on
    Refused,   // the fail-safe refused (its dialog shows); Play stays disabled this start. The sockets are open again
               // (L7): the UI withdraws the shutdown request and restores the downloads (Play::resume_after_refusal)
    RefusedOffline,   // refused as above, but the sockets stay closed (fix round 1: the socket's lease still held, or
                      // an exit chosen or asked for): the downloads are restored and held until the next start
};
// The engine files are written. The gate again, at the moment Play is really chosen (Task 14 fix round 1: a HOME
// round trip during the download confirm or the write must be judged), then request_shutdown (M4b-R5's first step)
// and the fail-safe (Play's lease check, M4b fix round 6).
Commit play_commit();
// Quit to hbmenu: the main loop ends and the launcher returns NX_NEXT_NONE.
void quit();
// An exit is chosen (Play or Quit to hbmenu) or the system has asked the program to exit (HOME -> Close): the main loop
// is ending, so nothing new may start (review Minor 1: Play's sounds' wait). Read only.
bool exit_chosen();
// The focus-settle gate told a Play click to wait and would not let it through yet: Home's Play row shows the one mark
// (ui::show_play_row) while it or the sounds' wait waits (review Minor 3). Read only.
bool play_gate_waiting();
// menu_sounds changed in Settings
void set_menu_sounds(bool on);
// The menu sounds' set (Sfx::Bank), or null where there are none (the desktop host). The host owns it and its player and
// frees them after borealis' exit (M4b-R5 as amended at Task 14); the UI loads it, on borealis' pool (app.cpp's
// follow_menu_sounds, Task 16: after the start-up's file steps, and again when profile.xml changes).
Sfx::Bank *menu_sounds_bank();
// Home's Play row, marked "One moment…" through ui::show_play_row while the gate waits (null: Home has gone)
void set_play_row(brls::DetailCell *row);
// Every launcher text entry (M4b-R32): the in-app keyboard (ff7l::open_text_keyboard), or the system keyboard only with
// FF7NX_L_KBD=system. on_ok gets the text; a cancel calls nothing.
void text_input(const std::string &title, const std::string &initial, size_t max_len,
                std::function<void(const std::string &)> on_ok);

}  // namespace ff7l::host
