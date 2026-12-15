// cancel.hpp: the process-wide shutdown token (M4b-R25). Every launcher thread polls it; curl transfers in their
// XFERINFOFUNCTION. Set at exit (M4b-R5: request_shutdown comes first), and at Play before the fail-safe, which withdraws
// it when it refuses (L7).
#pragma once
namespace ff7l {
void request_shutdown();
bool shutdown_requested();
// L7: Play's request_shutdown withdrawn when the fail-safe refused that Play (Play::resume_after_refusal). Never after
// the exit's request (ui/app.cpp on_exit): nothing withdraws that one.
void withdraw_shutdown();
void reset_shutdown_for_tests();
}  // namespace ff7l
