// test_text_keyboard.cpp: M4b Task 2 round 9: the in-app keyboard's text logic (core/text_keyboard_text), the launcher's
// way to type without the system keyboard (a library applet, Q-M4b-3).
#include "check.hpp"

#include "text_keyboard_text.hpp"

using namespace ff7l;

extern "C" int ff7l_test_rename(const char *a, const char *b) { return rename(a, b); }

static const KbKey *find_char(const std::string &plain) {
    for (const auto &row : kb_layout())
        for (const auto &k : row)
            if (k.action == KbAction::Char && plain == k.plain) return &k;
    return nullptr;
}
static const KbKey *find_action(KbAction a) {
    for (const auto &row : kb_layout())
        for (const auto &k : row)
            if (k.action == a) return &k;
    return nullptr;
}
static void type(KbState &st, const std::string &chars) {
    for (char c : chars) {
        const KbKey *k = find_char(std::string(1, c));
        CHECK(k != nullptr);
        if (k) kb_press(st, *k);
    }
}

TEST(layout_has_letters_digits_punctuation_and_the_action_keys) {
    for (char c = 'a'; c <= 'z'; c++) CHECK(find_char(std::string(1, c)) != nullptr);
    for (char c = '0'; c <= '9'; c++) CHECK(find_char(std::string(1, c)) != nullptr);
    for (const char *s : {"-", "=", ";", "'", ",", ".", "/", "[", "]", "\\", "`"}) CHECK(find_char(s) != nullptr);
    for (KbAction a : {KbAction::Shift, KbAction::Space, KbAction::Backspace, KbAction::Ok}) CHECK(find_action(a) != nullptr);
    CHECK_EQ(kb_layout().size(), (size_t)5);
}

TEST(layout_has_no_repeated_character_and_every_key_is_one_character) {
    std::vector<std::string> seen;
    for (const auto &row : kb_layout())
        for (const auto &k : row) {
            CHECK(k.width >= 1);
            if (k.action != KbAction::Char) continue;
            CHECK_EQ(kb_length(k.plain), (size_t)1);
            CHECK_EQ(kb_length(k.shifted), (size_t)1);
            for (const auto &s : seen) { CHECK(s != k.plain); CHECK(s != k.shifted); }
            seen.push_back(k.plain);
            seen.push_back(k.shifted);
        }
}

TEST(shifted_symbols_follow_the_english_locale) {
    CHECK_EQ(kb_key_label(*find_char("1"), true), std::string("!"));
    CHECK_EQ(kb_key_label(*find_char("0"), true), std::string(")"));
    CHECK_EQ(kb_key_label(*find_char(";"), true), std::string(":"));
    CHECK_EQ(kb_key_label(*find_char("'"), true), std::string("\""));
    CHECK_EQ(kb_key_label(*find_char("a"), true), std::string("A"));
    CHECK_EQ(kb_key_label(*find_char("a"), false), std::string("a"));
    CHECK_EQ(kb_key_label(*find_action(KbAction::Shift), true), std::string("Shift"));
}

TEST(typing_appends_and_shift_is_one_shot) {
    KbState st = kb_start("", 32);
    type(st, "ab");
    CHECK_EQ(st.text, std::string("ab"));
    CHECK(kb_press(st, *find_action(KbAction::Shift)) == KbPress::Changed);
    CHECK(st.shift);
    type(st, "c");
    CHECK_EQ(st.text, std::string("abC"));
    CHECK(!st.shift);
    type(st, "d");
    CHECK_EQ(st.text, std::string("abCd"));
    // Shift twice is off again
    kb_press(st, *find_action(KbAction::Shift));
    kb_press(st, *find_action(KbAction::Shift));
    type(st, "e");
    CHECK_EQ(st.text, std::string("abCde"));
    // Shift then a digit gives the symbol
    kb_press(st, *find_action(KbAction::Shift));
    type(st, "1");
    CHECK_EQ(st.text, std::string("abCde!"));
}

TEST(space_backspace_and_ok) {
    KbState st = kb_start("", 8);
    type(st, "a");
    CHECK(kb_press(st, *find_action(KbAction::Space)) == KbPress::Changed);
    type(st, "b");
    CHECK_EQ(st.text, std::string("a b"));
    CHECK(kb_press(st, *find_action(KbAction::Backspace)) == KbPress::Changed);
    CHECK_EQ(st.text, std::string("a "));
    CHECK(kb_backspace(st));
    CHECK(kb_backspace(st));
    CHECK_EQ(st.text, std::string(""));
    CHECK(!kb_backspace(st));   // B on empty text: the page cancels
    CHECK(kb_press(st, *find_action(KbAction::Backspace)) == KbPress::Nothing);
    CHECK(kb_press(st, *find_action(KbAction::Ok)) == KbPress::Ok);
    CHECK_EQ(st.text, std::string(""));
}

TEST(max_len_is_enforced_and_a_refused_key_keeps_shift) {
    KbState st = kb_start("", 3);
    type(st, "abc");
    CHECK_EQ(st.text, std::string("abc"));
    kb_press(st, *find_action(KbAction::Shift));
    CHECK(kb_press(st, *find_char("d")) == KbPress::Nothing);
    CHECK(kb_press(st, *find_action(KbAction::Space)) == KbPress::Nothing);
    CHECK_EQ(st.text, std::string("abc"));
    CHECK(st.shift);   // nothing typed, so the one shot is not spent
    kb_backspace(st);
    type(st, "d");
    CHECK_EQ(st.text, std::string("abD"));
    // max_len 0 is taken as 1
    CHECK_EQ(kb_start("xyz", 0).text, std::string("x"));
}

TEST(start_cuts_initial_text_on_character_boundaries) {
    CHECK_EQ(kb_start("Cloud", 32).text, std::string("Cloud"));
    CHECK_EQ(kb_start("Cloud", 3).text, std::string("Clo"));
    // e-acute (2 bytes), the euro sign (3), a emoji (4)
    const std::string mix = "a\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80z";
    CHECK_EQ(kb_length(mix), (size_t)5);
    CHECK_EQ(kb_start(mix, 3).text, std::string("a\xC3\xA9\xE2\x82\xAC"));
    CHECK_EQ(kb_start(mix, 4).text, std::string("a\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80"));
    // stray and truncated bytes are dropped, not kept
    CHECK_EQ(kb_start("a\x80" "b\xE2\x82", 8).text, std::string("ab"));
    CHECK_EQ(kb_length("a\x80" "b"), (size_t)2);
}

TEST(backspace_removes_a_whole_multibyte_character) {
    KbState st = kb_start("a\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80", 8);
    CHECK(kb_backspace(st));
    CHECK_EQ(st.text, std::string("a\xC3\xA9\xE2\x82\xAC"));
    CHECK(kb_backspace(st));
    CHECK_EQ(st.text, std::string("a\xC3\xA9"));
    CHECK(kb_backspace(st));
    CHECK_EQ(st.text, std::string("a"));
}

TEST(multibyte_initial_text_counts_toward_max_len) {
    KbState st = kb_start("\xC3\xA9\xC3\xA9", 3);
    type(st, "ab");
    CHECK_EQ(st.text, std::string("\xC3\xA9\xC3\xA9" "a"));
}

TEST(every_layout_output_is_ascii_so_32_characters_fit_g_typed) {
    // nx_launcher_brls.cpp's g_typed[33] holds 32 characters only while every key types one ASCII byte
    for (const auto &row : kb_layout())
        for (const auto &k : row) {
            for (const char *s : {k.plain, k.shifted})
                for (const char *c = s; *c; c++) CHECK(((unsigned char)*c) < 0x80);
            if (k.action == KbAction::Char) {
                CHECK_EQ(std::string(k.plain).size(), (size_t)1);
                CHECK_EQ(std::string(k.shifted).size(), (size_t)1);
            }
        }
}
