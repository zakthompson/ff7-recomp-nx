// char_picker_text.cpp: see char_picker_text.hpp.
#include "char_picker_text.hpp"

namespace ff7l {

namespace {
constexpr const char *SPACE = "space";
}

// Made once and never destroyed: a static object's destructor would be registered with atexit and run inside the
// process exit, where the NRO adds no code of its own (Q-M4b-3, test_exit_path_guard.py).
const std::vector<std::string> &picker_choices()
{
    static const std::vector<std::string> *const choices = [] {
        auto *c = new std::vector<std::string>{"(none)", SPACE};
        for (char ch = 'a'; ch <= 'z'; ch++) c->emplace_back(1, ch);
        for (char ch = 'A'; ch <= 'Z'; ch++) c->emplace_back(1, ch);
        for (char ch = '0'; ch <= '9'; ch++) c->emplace_back(1, ch);
        for (const char *p = "-_.,'!?&()+:/#"; *p; p++) c->emplace_back(1, *p);
        return c;
    }();
    return *choices;
}

std::string picker_text(const std::vector<int> &choice)
{
    const auto &c = picker_choices();
    std::string out;
    for (int i : choice) {
        if (i <= 0 || (size_t)i >= c.size()) continue;
        out += c[(size_t)i] == SPACE ? std::string(" ") : c[(size_t)i];
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

std::vector<int> picker_choices_for(const std::string &text, size_t positions)
{
    const auto &c = picker_choices();
    std::vector<int> out(positions, 0);
    for (size_t k = 0; k < positions && k < text.size(); k++) {
        const std::string want = text[k] == ' ' ? std::string(SPACE) : std::string(1, text[k]);
        for (size_t i = 1; i < c.size(); i++)
            if (c[i] == want) {
                out[k] = (int)i;
                break;
            }
    }
    return out;
}

}  // namespace ff7l
