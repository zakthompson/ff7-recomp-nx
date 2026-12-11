//
//  english_layout.cpp
//  Moonlight
//
//  Created by Даниил Виноградов on 22.06.2021.
//
//
//  keyboard_locales.cpp
//  Moonlight
//
//  Created by Даниил Виноградов on 09.01.2022.
//
// ---- the header above is Moonlight-Switch's, kept verbatim (GPL-3.0). This file is adapted from keyboards/english_layout.cpp and keyboard_locales.cpp. ----
// text_keyboard_text: the text logic of the launcher's in-app keyboard (ui/nx_text_keyboard.cpp), M4b Task 2 round 9
// (Q-M4b-3: the system keyboard is a library applet and costs the next load, so the launcher types in its own view).
// Adapted from Moonlight-Switch (XITRIX), GPL-3.0 (app/src/keyboards/english_layout.cpp, keyboard_locales.cpp): its
// compact English layout and its shifted symbols, with each key producing text instead of a PC key code. Pure: no
// borealis, tested on the Mac (tests/launcher/test_text_keyboard.cpp).
#pragma once
#include <cstddef>
#include <string>
#include <vector>

namespace ff7l {

enum class KbAction { Char, Shift, Space, Backspace, Ok };

struct KbKey
{
    KbAction action;
    const char *plain;     // Char: the text the key adds unshifted (one UTF-8 character); the other actions: their label
    const char *shifted;   // Char: the text it adds while Shift is on
    int width;             // the key's width in the view, in layout units (Char keys are 1)
};

// The layout, row by row: digits, QWERTY, home row, Shift + bottom row + Backspace, Space + OK.
const std::vector<std::vector<KbKey>> &kb_layout();

// What a key shows now: a Char key's plain or shifted text; an action key's label.
std::string kb_key_label(const KbKey &key, bool shift);

struct KbState
{
    std::string text;       // UTF-8, at most max_len characters
    size_t max_len = 32;    // in characters (code points), at least 1
    bool shift = false;     // one-shot: the next character typed clears it (Moonlight's Shift is a toggle; one-shot is
                            // what a text field wants, and a second press while on turns it off)
};

// The state for editing `initial` (cut to max_len characters, never in the middle of one; invalid UTF-8 bytes dropped).
KbState kb_start(const std::string &initial, size_t max_len);

// Characters (code points) in a UTF-8 string.
size_t kb_length(const std::string &text);

enum class KbPress { Nothing, Changed, Ok };

// Presses a key: Char appends (nothing at max_len; clears Shift), Space appends a space, Shift toggles, Backspace removes
// the last character (Nothing on empty text), Ok returns Ok (the caller hands state.text on).
KbPress kb_press(KbState &state, const KbKey &key);

// Backspace as a button (B): removes the last character and returns true; false when there was none (B on empty text
// is the page's cancel).
bool kb_backspace(KbState &state);

}  // namespace ff7l
