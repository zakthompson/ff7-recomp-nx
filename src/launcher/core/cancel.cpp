#include "cancel.hpp"

#include <atomic>

namespace ff7l {
static std::atomic<bool> g_shutdown{false};
void request_shutdown() { g_shutdown.store(true); }
bool shutdown_requested() { return g_shutdown.load(); }
void withdraw_shutdown() { g_shutdown.store(false); }
void reset_shutdown_for_tests() { g_shutdown.store(false); }
}  // namespace ff7l
