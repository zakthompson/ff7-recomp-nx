// keep_awake.hpp: when the launcher asks the console not to fall asleep by itself (the final review's I5): while a dialog
// with minutes of work and nothing to press is up (Play's: preparing heavy mods can take an hour, handheld auto-sleep comes
// after 10 minutes; a long delete's). Pure counting; the UI makes the call (app.cpp keep_awake), on the main thread only.
#pragma once

namespace ff7l {

struct KeepAwake {
    int holders = 0;      // dialogs up now
    bool ended = false;   // the exit event has come: nothing is turned on any more
    // Each returns true when the console must be told now: take, on; give and end, off.
    bool take() { return !ended && ++holders == 1; }
    bool give() { return holders > 0 && --holders == 0; }
    // The exit, with the dialog still up: off now, and that dialog's own give, later, does nothing.
    bool end() {
        const bool on = holders > 0;
        holders = 0;
        ended = true;
        return on;
    }
};

}  // namespace ff7l
