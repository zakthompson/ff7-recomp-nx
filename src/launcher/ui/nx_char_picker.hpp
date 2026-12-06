// nx_char_picker: the launcher's D-pad character picker (M4b Task 2 round 7, Q-M4b-3 Fix A). The plan's swkbd fallback
// (plan line 359, ruling M4b-R17): one brls::Dropdown per character position, OK and back. It is how the launcher
// types text by default, because the system keyboard is a library applet and Play after one died 7 times in 16
// (q-m4b-3-focus-investigation.md). FF7NX_L_KBD=system (env.txt) keeps the system keyboard for the console's control
// arm; that branch is the caller's (nx_launcher_brls.cpp), never this file's. Reusable: the spike's Type row now, mod
// search, the catalog URL and profile names later. Borealis only (the Switch build); its text logic is
// core/char_picker_text, tested on the Mac.
#pragma once
#include <cstddef>
#include <functional>
#include <string>

namespace ff7l {

// Pushes the picker page on top of the current activity, on borealis' (the main) thread. title: the page's title;
// initial: the text the positions start with (cut to max_len; characters the picker does not offer start empty);
// max_len: how many positions (1 or more). OK calls on_ok with the text (empty positions skipped, trailing spaces
// trimmed) and closes the page; B closes it and calls on_cancel (may be empty). Exactly one of the two is called, once.
void open_char_picker(const std::string &title, const std::string &initial, size_t max_len,
                      std::function<void(std::string)> on_ok, std::function<void()> on_cancel = {});

}  // namespace ff7l
