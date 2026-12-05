// log.hpp: the core's log hook. nx_logf on the Switch (nx.log), stderr on the Mac harness.
#pragma once
namespace ff7l {
void log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
// tests: every line also goes to this hook (null removes it)
void set_log_hook_for_tests(void (*hook)(const char *line));
}
