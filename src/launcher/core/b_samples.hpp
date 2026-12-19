// b_samples.hpp: #118 Quick Launch's B readings (a header of its own: the host and the UI include it without the mod headers).
#pragma once

namespace ff7l::Play {

// #118: B is read many times from process start to the decision (the player holds it through a black screen of several
// seconds and may let go as the launcher appears): B held in ANY sample means held. The counts go to the log, so a
// console run can tell a timing miss (held in none of many samples) from a reading problem (no samples).
struct BSamples {
    unsigned samples = 0;
    unsigned held = 0;
    void add(bool b_down) { ++samples; if (b_down) ++held; }
    bool b_held() const { return held > 0; }
};

}  // namespace ff7l::Play
