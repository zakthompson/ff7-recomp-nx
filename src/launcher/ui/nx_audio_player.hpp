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

// The calls of the teardown, the only part of audren the Mac harness drives (a recording stand-in in tests/launcher/
// test_sfx.cpp pins their order). The Switch's implementation is in nx_audio_player.cpp.
struct NxAudrenOps {
    virtual ~NxAudrenOps() = default;
    virtual void voice_stop(int voice) = 0;
    virtual void voice_drop(int voice) = 0;
    virtual bool update() = 0;                     // audrvUpdate succeeded
    virtual bool pool_detach(int mempool) = 0;
    virtual bool pool_remove(int mempool) = 0;     // false while the pool is still Attached or RequestDetach
    virtual void driver_close() = 0;
    virtual void audren_exit() = 0;
    virtual void free_mem(void *pool) = 0;
};

class NxAudioPlayer : public brls::AudioPlayer {
public:
    explicit NxAudioPlayer(Sfx::Bank &bank);
    ~NxAudioPlayer() override;   // frees memory only: it does not close audren (close() has done that)
    NxAudioPlayer(const NxAudioPlayer &) = delete;
    NxAudioPlayer &operator=(const NxAudioPlayer &) = delete;

    bool load(brls::Sound s) override;
    bool play(brls::Sound s, float pitch = 1) override;
    void set_enabled(bool on);   // the menu_sounds setting; off: nothing plays (audren may stay open)
    // The D-pad's held directions now (Sfx::DIR_* bits, raw and navigation), for the D-pad's error echo (Sfx::dpad_echo):
    // the launcher passes borealis' controller state; none (the default, and the tests' unless set) plays every error.
    using DpadProbe = std::function<void(unsigned *raw, unsigned *nav)>;
    void set_dpad_probe(DpadProbe probe);
    // Whether the input is touch now (Sfx::touch_echo): the launcher passes borealis' input type; none (the default, and the
    // tests' unless set) plays every focus sound.
    using TouchProbe = std::function<bool()>;
    void set_touch_probe(TouchProbe probe);
    // Stops every voice, audrvUpdate; detaches the mempool, audrvUpdate; removes it (only if both updates succeeded, and
    // Remove said true); drops the voices; audrvClose, audrenExit; only then frees the pool's memory. Safe twice, and safe if audren never opened. After it, play returns false.
    void close();
    void set_clock_for_tests(std::function<long long()> now);
    // tests: a player as if audren were open with `voices` voices and one mempool; close() / retire_pool_for_tests() then
    // run the real teardown logic through `ops`
    void seed_for_tests(NxAudrenOps *ops, int voices, int mempool, void *pool);
    void retire_pool_for_tests();   // the rebuild path's release of the current pool (audren stays open)

    struct Impl;   // the audren state (the Switch's half of the .cpp)

private:
    Sfx::Bank &bank_;
    bool enabled_ = true, closed_ = false;
    std::function<long long()> clock_;
    DpadProbe dpad_;
    TouchProbe touch_;
    std::unique_ptr<Impl> impl_;
    bool known(int id) const;
};
