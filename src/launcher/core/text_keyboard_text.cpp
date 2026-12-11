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
// text_keyboard_text.cpp: see text_keyboard_text.hpp. Layout adapted from Moonlight-Switch (XITRIX), GPL-3.0:
// app/src/keyboards/english_layout.cpp (the key rows) and keyboard_locales.cpp (the English shifted symbols).
#include "text_keyboard_text.hpp"

namespace ff7l {

namespace {

KbKey ch(const char *plain, const char *shifted) { return {KbAction::Char, plain, shifted, 1}; }

std::vector<std::vector<KbKey>> make_layout()
{
    std::vector<std::vector<KbKey>> rows;
    rows.push_back({ch("`", "~"), ch("1", "!"), ch("2", "@"), ch("3", "#"), ch("4", "$"), ch("5", "%"), ch("6", "^"),
                    ch("7", "&"), ch("8", "*"), ch("9", "("), ch("0", ")"), ch("-", "_"), ch("=", "+")});
    rows.push_back({ch("q", "Q"), ch("w", "W"), ch("e", "E"), ch("r", "R"), ch("t", "T"), ch("y", "Y"), ch("u", "U"),
                    ch("i", "I"), ch("o", "O"), ch("p", "P"), ch("[", "{"), ch("]", "}"), ch("\\", "|")});
    rows.push_back({ch("a", "A"), ch("s", "S"), ch("d", "D"), ch("f", "F"), ch("g", "G"), ch("h", "H"), ch("j", "J"),
                    ch("k", "K"), ch("l", "L"), ch(";", ":"), ch("'", "\"")});
    rows.push_back({{KbAction::Shift, "Shift", "Shift", 2}, ch("z", "Z"), ch("x", "X"), ch("c", "C"), ch("v", "V"),
                    ch("b", "B"), ch("n", "N"), ch("m", "M"), ch(",", "<"), ch(".", ">"), ch("/", "?"),
                    {KbAction::Backspace, "Del", "Del", 2}});
    rows.push_back({{KbAction::Space, "Space", "Space", 8}, {KbAction::Ok, "OK", "OK", 3}});
    return rows;
}

// the byte length of the UTF-8 character that starts with `lead`, 0 for a byte that cannot start one
size_t seq_len(unsigned char lead)
{
    if (lead < 0x80) return 1;
    if (lead >= 0xC2 && lead <= 0xDF) return 2;
    if (lead >= 0xE0 && lead <= 0xEF) return 3;
    if (lead >= 0xF0 && lead <= 0xF4) return 4;
    return 0;
}

// the length of the well-formed character at text[i] (continuation bytes checked), 0 if it is not one
size_t char_at(const std::string &text, size_t i)
{
    const size_t n = seq_len((unsigned char)text[i]);
    if (n == 0 || i + n > text.size()) return 0;
    for (size_t k = 1; k < n; k++)
        if (((unsigned char)text[i + k] & 0xC0) != 0x80) return 0;
    return n;
}

}  // namespace

const std::vector<std::vector<KbKey>> &kb_layout()
{
    // leaked on purpose: a function-local static vector would register an atexit destructor (exit-path rule)
    static const auto *const rows = new std::vector<std::vector<KbKey>>(make_layout());
    return *rows;
}

std::string kb_key_label(const KbKey &key, bool shift)
{
    return key.action == KbAction::Char && shift ? key.shifted : key.plain;
}

size_t kb_length(const std::string &text)
{
    size_t n = 0;
    for (size_t i = 0; i < text.size();) {
        const size_t len = char_at(text, i);
        i += len ? len : 1;
        if (len) n++;
    }
    return n;
}

KbState kb_start(const std::string &initial, size_t max_len)
{
    KbState st;
    st.max_len = max_len ? max_len : 1;
    size_t count = 0;
    for (size_t i = 0; i < initial.size() && count < st.max_len;) {
        const size_t len = char_at(initial, i);
        if (!len) { i++; continue; }
        st.text.append(initial, i, len);
        i += len;
        count++;
    }
    return st;
}

bool kb_backspace(KbState &state)
{
    if (state.text.empty()) return false;
    size_t i = state.text.size() - 1;
    while (i > 0 && ((unsigned char)state.text[i] & 0xC0) == 0x80) i--;   // back to the character's first byte
    state.text.erase(i);
    return true;
}

KbPress kb_press(KbState &state, const KbKey &key)
{
    switch (key.action) {
    case KbAction::Ok:
        return KbPress::Ok;
    case KbAction::Shift:
        state.shift = !state.shift;
        return KbPress::Changed;
    case KbAction::Backspace:
        return kb_backspace(state) ? KbPress::Changed : KbPress::Nothing;
    case KbAction::Space:
    case KbAction::Char: {
        if (kb_length(state.text) >= state.max_len) return KbPress::Nothing;
        state.text += key.action == KbAction::Space ? std::string(" ") : kb_key_label(key, state.shift);
        state.shift = false;
        return KbPress::Changed;
    }
    }
    return KbPress::Nothing;
}

}  // namespace ff7l
