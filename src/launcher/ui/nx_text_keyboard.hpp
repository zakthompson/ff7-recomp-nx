//
//  keyboard_view.hpp
//  Moonlight
//
//  Created by Даниил Виноградов on 14.06.2021.
//
// ---- the header above is Moonlight-Switch's, kept verbatim (GPL-3.0). This file is adapted from keyboard_view.hpp. ----
// nx_text_keyboard: the launcher's in-app on-screen keyboard (M4b Task 2 round 9, M4b-R32; Q-M4b-3). It replaces the
// system keyboard (swkbd, a library applet: any focus loss under borealis + SDL3 can kill the NEXT NRO load before its
// main) and round 7's D-pad picker (too clunky). A borealis page of keys, drawn and driven by borealis alone: no library
// applet, no swkbd, no IME manager. FF7NX_L_KBD=system (env.txt) keeps the system keyboard for the console's control
// arm; that branch is the caller's (nx_launcher_brls.cpp), never this file's. Reusable: the Type row now, mod search,
// the catalog URL and profile names later.
// Adapted from Moonlight-Switch (XITRIX), GPL-3.0: app/include/keyboard_view.hpp, app/src/keyboard_view.cpp (the key
// view, the row navigation) and app/src/keyboards/ (the layout, in core/text_keyboard_text). Borealis only (the Switch
// build); its text logic is core/text_keyboard_text, tested on the Mac.
#pragma once
#include <cstddef>
#include <functional>
#include <string>

namespace ff7l {

// Pushes the keyboard page on top of the current activity, on borealis' (the main) thread. title: the page's title;
// initial: the text to edit (cut to max_len characters); max_len: the most characters (1 or more). OK (the key, or +)
// closes the page, then calls on_ok with the text (after the page is popped, so on_ok may push a dialog or another page).
// B is Backspace (held B clears the text and stops); a fresh B press on empty text closes the page without calling on_ok. Controls: D-pad/stick move, A or a touch presses a key, B backspace, X space, Y shift, + OK.
void open_text_keyboard(const std::string &title, const std::string &initial, size_t max_len,
                        std::function<void(const std::string &)> on_ok);

}  // namespace ff7l
