// cancel.hpp: the process-wide shutdown token (M4b-R25). Every launcher thread polls it; curl transfers in their
// XFERINFOFUNCTION. Set once at exit (M4b-R5: request_shutdown comes first).
#pragma once
namespace ff7l {
void request_shutdown();
bool shutdown_requested();
void reset_shutdown_for_tests();
}  // namespace ff7l
