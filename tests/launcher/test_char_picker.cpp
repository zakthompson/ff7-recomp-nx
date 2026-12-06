// test_char_picker.cpp: M4b Task 2 round 7 (Q-M4b-3 Fix A): the D-pad character picker's text (core/char_picker_text),
// the launcher's way to type without the system keyboard (a library applet).
#include "check.hpp"

#include "char_picker_text.hpp"

using namespace ff7l;

extern "C" int ff7l_test_rename(const char *a, const char *b) { return rename(a, b); }

static int choice_of(const std::string &label) {
    const auto &c = picker_choices();
    for (size_t i = 0; i < c.size(); i++)
        if (c[i] == label) return (int)i;
    return -1;
}

TEST(picker_choices_offer_none_space_letters_digits) {
    const auto &c = picker_choices();
    CHECK_EQ(c.front(), std::string("(none)"));
    CHECK_EQ(choice_of("(none)"), 0);
    CHECK(choice_of("space") > 0);
    for (const char *s : {"a", "z", "A", "Z", "0", "9", "-", "_", ".", "!", "?", "'"}) CHECK(choice_of(s) > 0);
    // every label but (none) and space is one character, and none repeats
    for (size_t i = 0; i < c.size(); i++) {
        if (i > 0 && c[i] != "space") CHECK_EQ(c[i].size(), (size_t)1);
        for (size_t j = i + 1; j < c.size(); j++) CHECK(c[i] != c[j]);
    }
}

TEST(picker_text_skips_empty_positions_and_trims_trailing_spaces) {
    CHECK_EQ(picker_text({}), std::string(""));
    CHECK_EQ(picker_text({0, 0, 0}), std::string(""));
    CHECK_EQ(picker_text({choice_of("a"), choice_of("b"), choice_of("c")}), std::string("abc"));
    CHECK_EQ(picker_text({choice_of("a"), 0, choice_of("c")}), std::string("ac"));
    CHECK_EQ(picker_text({choice_of("A"), choice_of("space"), choice_of("7"), choice_of("space"), 0}), std::string("A 7"));
    CHECK_EQ(picker_text({choice_of("space"), choice_of("x")}), std::string(" x"));   // a leading space is kept
    // an out-of-range choice counts as empty
    CHECK_EQ(picker_text({-1, choice_of("q"), 100000}), std::string("q"));
}

TEST(picker_choices_for_text_round_trips) {
    auto sel = picker_choices_for("Cloud 7!", 32);
    CHECK_EQ(sel.size(), (size_t)32);
    CHECK_EQ(picker_text(sel), std::string("Cloud 7!"));
    CHECK_EQ(sel[8], 0);
    // cut to the positions there are
    CHECK_EQ(picker_text(picker_choices_for("abcdef", 3)), std::string("abc"));
    // a character the picker does not offer is left empty
    CHECK_EQ(picker_text(picker_choices_for("a\tb", 5)), std::string("ab"));
    CHECK(picker_choices_for("", 4) == std::vector<int>(4, 0));
    CHECK_EQ(picker_choices_for("abc", 0).size(), (size_t)0);
}
