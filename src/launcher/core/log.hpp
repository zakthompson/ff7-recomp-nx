// log.hpp: the core's log hook. nx_logf on the Switch (nx.log), stderr on the Mac harness.
#pragma once
namespace ff7l {
void log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
}
