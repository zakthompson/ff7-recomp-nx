// save_states.hpp: the game's save-state slots (savestates/slotNN.ff7s, written by src/host/ff7_savestate.c) as the
// launcher lists them (SaveStates.java): the header says where in the game each was saved, the play time and when.
// current.txt is the slot the in-game buttons use.
#pragma once
#include <string>

#include "paths.hpp"

namespace ff7l {

struct SaveSlot {
    int number = 0;
    bool exists = false, readable = false;
    std::string location, when;
    long long play_seconds = 0, size_bytes = 0;
    std::string play_time() const;   // "%d:%02d:%02d" (SaveStates.java:31)
};

class SaveStates {
public:
    static constexpr int SLOTS = 10;   // SaveStates.java:19
    // The Save states page's line on the in-game buttons (LauncherActivity.java:3304-3305), with the Switch's (final review
    // M5, U6, a stated departure): the Java names Android's Select+L1, Select+R1 and Select+Left / Right; on the Switch
    // they are Minus (−, the glyph the Mods page shows for it) with L, R and the D-pad (nx_platform.c's
    // save-state shortcuts; quickmenu.cpp's "Minus+L / Minus+R")
    static constexpr const char *IN_GAME_HELP =
        "In game: \xE2\x88\x92+L saves to the current slot, \xE2\x88\x92+R loads it, \xE2\x88\x92+Left / Right picks another "
        "slot. \"Play from here\" starts the game at that moment.";
    explicit SaveStates(const Paths &p);
    std::string file(int n) const;     // slot%02d.ff7s
    SaveSlot read(int n) const;        // ss_header v3, 216 bytes (SaveStates.java:37-60)
    int current() const;               // 1..10, else 1
    bool set_current(int n, std::string *err);   // writes "N", no newline
    bool remove(int n);                // the slot and its .bak; slot 1 also quick.ff7s (SaveStates.java:84-90)

private:
    std::string dir_;
};

}  // namespace ff7l
