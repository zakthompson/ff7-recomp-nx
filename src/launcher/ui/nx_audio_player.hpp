// nx_audio_player.hpp: the launcher's menu sounds on borealis' AudioPlayer seam (M4b Task 10), over audren on the Switch
// (a silent stand-in elsewhere, so the Mac harness can test the rest). borealis' stock SwitchAudioPlayer plays nothing
// (its libpulsar code is commented out); SwitchPlatform::setAudioPlayer (patches/borealis/nx-0002) installs this one.
//
// audren is opened on the first sound played or loaded, on the main thread, and only if the bank has a sound; if that
// fails the launcher runs silent, which is not an error. close() is the one way out and the launcher's shutdown calls it,
// on the main thread, before the heap-lease wait (nx_launcher_brls.cpp finish()). Never from a destructor, an atexit
// handler or a static object: a mempool is memory lent to a service, and it must be given back before the process exits
// and the next NRO reuses the heap.
#pragma once
#include <functional>
#include <memory>

#include <borealis/core/audio.hpp>

#include "sfx.hpp"

class NxAudioPlayer : public brls::AudioPlayer {
public:
    explicit NxAudioPlayer(Sfx::Bank &bank);
    ~NxAudioPlayer() override;   // frees memory only: it does not close audren (close() has done that)
    NxAudioPlayer(const NxAudioPlayer &) = delete;
    NxAudioPlayer &operator=(const NxAudioPlayer &) = delete;

    bool load(brls::Sound s) override;
    bool play(brls::Sound s, float pitch = 1) override;
    void set_enabled(bool on);   // the menu_sounds setting; off: nothing plays (audren may stay open)
    // Stops every voice; detaches and removes the mempool, then audrvUpdate; audrvClose, audrenExit; only then frees the
    // pool's memory. Safe twice, and safe if audren never opened. After it, play returns false.
    void close();
    void set_clock_for_tests(std::function<long long()> now);

    struct Impl;   // the audren state (the Switch's half of the .cpp)

private:
    Sfx::Bank &bank_;
    bool enabled_ = true, closed_ = false;
    std::function<long long()> clock_;
    std::unique_ptr<Impl> impl_;
    bool known(int id) const;
};
