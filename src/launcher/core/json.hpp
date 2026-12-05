// json.hpp: the launcher's one JSON include (M4b-R6): the single nlohmann/json header borealis bundles (MIT).
// No other file names the path, so the core, the UI and the Mac tests share one copy.
#pragma once
#if defined(__clang__)   // the bundled header's `operator "" _json` is deprecated spelling in newer clang (-Werror builds)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-literal-operator"
#endif
#include <borealis/extern/nlohmann/json.hpp>
#if defined(__clang__)
#pragma clang diagnostic pop
#endif
