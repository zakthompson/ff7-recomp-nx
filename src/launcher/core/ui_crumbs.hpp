// ui_crumbs.hpp: the text of the launcher's UI breadcrumb lines that need no borealis (R5-3). Pure, so the Mac harness
// tests it.
#pragma once
#include <cstdlib>
#include <cxxabi.h>
#include <string>

namespace ff7l::ui {

// borealis nx-0006's focus-freed hook (app.cpp): the focused view was freed. mangled: the std::type_info name borealis
// kept when the view got the focus (inside ~View the object's own type is already View, so it cannot be asked then);
// id: the view's id, "" if none. Demangled when it can be; kept as it is when it cannot.
inline std::string freed_focus_line(const char *mangled, const std::string &id) {
    std::string what = "(class unknown)";
    if (mangled && *mangled) {
        int status = 0;
        char *d = abi::__cxa_demangle(mangled, nullptr, nullptr, &status);
        what = status == 0 && d ? d : mangled;
        std::free(d);
    }
    std::string line = "launcher: ui: freed the focused view " + what;
    if (!id.empty()) line += " (id \"" + id + "\")";
    return line;
}

}  // namespace ff7l::ui
