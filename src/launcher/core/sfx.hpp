// sfx.hpp: the launcher's menu sounds (Sfx.java, M4b Task 10): FF7's own, from data/sound/audio.fmt + audio.dat
// (MS-ADPCM, as FFNx's sfx.cpp reads them), or the enabled mods' (sfx/config.toml, sfx/<id>.ogg, through mod_files). This
// is decoding and bookkeeping only; the output (audren) is src/launcher/ui/nx_audio_player.cpp. Android wrote the
// decoded sounds to WAV files because its SoundPool loads by path; here four short sounds stay in memory.
#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "paths.hpp"

namespace Sfx {

constexpr int CURSOR = 1, ERROR = 3, CANCEL = 4, OK = 1;   // Sfx.java:30: the ids the game's menus play
constexpr int USED[] = {CURSOR, ERROR, CANCEL, OK};        // :31

struct Pcm {
    int channels = 0, rate = 0;
    std::vector<int16_t> samples;   // interleaved
};

// audio.fmt: length and offset in audio.dat, a WAVEFORMATEX and its cbSize extra bytes, one entry per id from 1.
// fmt and dat are file paths. False for an empty or missing entry, a codec other than PCM / MS-ADPCM, more than two
// channels, a rate of 0, over 8 MB, or data past the end of audio.dat.   (:132-162)
bool decode_stock(const std::string &fmt, const std::string &dat, int id, Pcm &out);

// Microsoft ADPCM, block by block; c1/c2 are the coefficient pairs. Empty when there are no coefficients.   (:165-197)
std::vector<int16_t> adpcm(const uint8_t *d, size_t n, int ch, int align, const std::vector<int> &c1,
                           const std::vector<int> &c2);

// The enabled mods' file for each used id (sfx/config.toml's first entry of the id's section, else sfx/<id>.ogg),
// through the mod overlay; the cache folder takes what is extracted from archives. An id no mod has is absent; a profile
// that is not there maps nothing.   (:92-125)
std::map<int, std::string> mod_sounds(const std::string &profile, const std::string &cache_dir);

// An .ogg file (libvorbisfile), mono or stereo, up to 8 MB of samples.
bool decode_ogg(const std::string &file, Pcm &out);

// What borealis asks for, as the game's ids (LM E.1)
// (FocusError: SOUND_FOCUS_ERROR, the highlight's wiggle at the end of a list; ClickError: SOUND_CLICK_ERROR, a button
// with no action or blocked input)
enum class UiSound { FocusChange, Click, Back, ClickError, Other, FocusError };
int id_for(UiSound s);   // 1, 1, 4, 3, 0, 3

// D-pad directions as bits (borealis' BUTTON_UP, BUTTON_RIGHT, BUTTON_DOWN, BUTTON_LEFT order)
constexpr unsigned DIR_UP = 1, DIR_RIGHT = 2, DIR_DOWN = 4, DIR_LEFT = 8;
// One D-pad press is two borealis buttons: the raw direction (BUTTON_DOWN) and its navigation twin (BUTTON_NAV_DOWN), both
// set by the input manager in the same frame. The raw one has no action, so Application::onControllerButtonPressed plays
// SOUND_CLICK_ERROR for it, just before the twin's navigate() plays the focus sound: the console heard the cursor chime AND
// the error for every D-pad step (touch, which has no raw button, only the chime). True for that error: a ClickError while
// a raw direction and its twin are both down (never a FocusError: the end of a list stays audible). raw and nav are the
// DIR_* bits held in the frame being handled.
bool dpad_echo(UiSound s, unsigned raw, unsigned nav);

// A touch tap is two of borealis' sounds: SOUND_FOCUS_CHANGE at the press (the tapped view takes the focus: the tap
// recognizer's UNSURE state) and the view's action sound (SOUND_CLICK) at the release, both the cursor id: the console
// played it twice per tap (Q-M4b-4 F1). The Java plays the cursor only when the D-pad moves the focus
// (LauncherActivity.cursorOnFocus) and OK for the click. True for that focus sound: a FocusChange while the input is touch
// (borealis sets the gamepad input type before a D-pad move plays its chime, Application::navigate).
bool touch_echo(UiSound s, bool touch);

// The loaded set.
class Bank {
public:
    // Decodes the mods' sounds, else the game's, for every used id. Blocking: on a worker thread. A second load replaces
    // the set (the mods changed). Stops at shutdown_requested (M4b-R25), leaving the set as it was.
    void load(const ff7l::Paths &p, const std::string &profile);
    bool ready() const { return ready_.load(); }
    // Single-threaded use (tests); the audio player takes snapshot().
    const Pcm *get(int id) const;
    std::vector<std::pair<int, Pcm>> snapshot(long long *stamp) const;   // a copy, taken under the lock
    // profile.xml's state when this set was made: a new set after the mods change (Sfx.java:50)
    long long profile_stamp() const;
    // LauncherActivity.loadSounds' keep test (:224): a set is loaded, made from profile.xml at this stamp (mtime_ms; -1
    // when it is missing)
    bool matches(long long profile_stamp) const { return ready() && this->profile_stamp() == profile_stamp; }
    // Menu sounds are not a click per D-pad step: the cursor id is let through at most every 45 ms (:78-82)
    bool allow(int id, long long now_ms);

private:
    mutable std::mutex mu_;
    std::map<int, Pcm> pcm_;
    long long stamp_ = -1;
    std::atomic<bool> ready_{false};
    bool has_last_ = false;
    long long last_cursor_ = 0;
};

}  // namespace Sfx
