// test_ui_crumbs.cpp: ui_crumbs.hpp's freed_focus_line (R5 fix round 1): the nx.log line borealis nx-0006's focus-freed
// hook writes, naming the freed view's class (from the std::type_info name borealis kept when it got the focus) and id
#include "check.hpp"
#include "ui_crumbs.hpp"

#include <cstdio>
#include <typeinfo>

extern "C" int ff7l_test_rename(const char *a, const char *b) { return rename(a, b); }

namespace brls { struct DetailCell { virtual ~DetailCell() = default; }; }   // a stand-in with borealis' name

using ff7l::ui::freed_focus_line;

TEST(names_the_class_demangled) {
    CHECK(freed_focus_line(typeid(brls::DetailCell).name(), "") == "launcher: ui: freed the focused view brls::DetailCell");
}
TEST(adds_the_id_when_there_is_one) {
    CHECK(freed_focus_line(typeid(brls::DetailCell).name(), "brls/dialog/button1") ==
          "launcher: ui: freed the focused view brls::DetailCell (id \"brls/dialog/button1\")");
}
TEST(an_unknown_class_still_gives_a_line) {
    CHECK(freed_focus_line("", "") == "launcher: ui: freed the focused view (class unknown)");
    CHECK(freed_focus_line(nullptr, "x") == "launcher: ui: freed the focused view (class unknown) (id \"x\")");
}
TEST(a_name_that_does_not_demangle_is_kept_as_it_is) {
    CHECK(freed_focus_line("not a mangled name", "") == "launcher: ui: freed the focused view not a mangled name");
}
