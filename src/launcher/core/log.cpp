#include "log.hpp"

#include <cstdarg>
#include <cstdio>

#ifdef __SWITCH__
#include "nx_log.h"
#endif

namespace ff7l {
static void (*g_hook)(const char *) = nullptr;
void set_log_hook_for_tests(void (*hook)(const char *line)) { g_hook = hook; }
void log(const char *fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (g_hook) g_hook(buf);
#ifdef __SWITCH__
    nx_logf("%s", buf);
#else
    fprintf(stderr, "%s\n", buf);
#endif
}
}  // namespace ff7l
