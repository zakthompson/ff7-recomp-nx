// char_picker_text: the text of the launcher's D-pad character picker (ui/nx_char_picker.cpp), M4b Task 2 round 7
// (Q-M4b-3 Fix A: the launcher shows no library applet, so text is typed with one dropdown per character position
// instead of the system keyboard). Pure: no borealis, tested on the Mac (tests/launcher/test_char_picker.cpp).
#pragma once
#include <string>
#include <vector>

namespace ff7l {

// What each position can hold, as its dropdown lists it. Choice 0 is "(none)" (the position is empty), then "space",
// then one character per label: a-z, A-Z, 0-9 and some punctuation.
const std::vector<std::string> &picker_choices();

// The text the positions spell, in order: an empty position (choice 0, or a choice out of range) is skipped, and
// trailing spaces are trimmed (a leading or inner space is kept).
std::string picker_text(const std::vector<int> &choice);

// The positions that spell text: `positions` choices, text cut to fit; a character the picker does not offer, and every
// position past the text, is 0.
std::vector<int> picker_choices_for(const std::string &text, size_t positions);

}  // namespace ff7l
