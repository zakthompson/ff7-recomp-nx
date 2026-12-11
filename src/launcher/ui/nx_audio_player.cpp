// nx_audio_player.cpp: see nx_audio_player.hpp. The audren calls mirror src/hle/ff7_audio_out_audren.c (the game's own
// backend): audrenInitialize, audrvCreate, one mempool, a sink, audrvUpdate, audrenStartAudioRenderer, then voices.
#include "ui/nx_audio_player.hpp"

#include <chrono>
#include <vector>

#include "log.hpp"

#ifdef __SWITCH__
#include <malloc.h>
#include <cstdlib>
#include <cstring>
#include <switch.h>
#include "nx_services.h"   // the lease watch (M4b fix round 6)
#endif

using brls::Sound;

namespace {
Sfx::UiSound ui_sound(Sound s) {
    switch (s) {
    case brls::SOUND_FOCUS_CHANGE:
    case brls::SOUND_FOCUS_SIDEBAR:
        return Sfx::UiSound::FocusChange;
    case brls::SOUND_CLICK:
    case brls::SOUND_CLICK_SIDEBAR:
    case brls::SOUND_TOUCH:
        return Sfx::UiSound::Click;
    case brls::SOUND_BACK:
        return Sfx::UiSound::Back;
    case brls::SOUND_CLICK_ERROR:
        return Sfx::UiSound::ClickError;
    case brls::SOUND_FOCUS_ERROR:
        return Sfx::UiSound::FocusError;
    default:
        return Sfx::UiSound::Other;
    }
}
long long steady_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
}  // namespace

#ifdef __SWITCH__
namespace {
const AudioRendererConfig kCfg = {
    .output_rate = AudioRendererOutputRate_48kHz, .num_voices = 4, .num_effects = 0,
    .num_sinks = 1, .num_mix_objs = 1, .num_mix_buffers = 2,
};
const u8 kSinkCh[2] = {0, 1};
constexpr int MAX_SOUNDS = 4;
constexpr float VOLUME = 0.8f;   // Sfx.java:83

struct SwitchOps : NxAudrenOps {
    AudioDriver *drv = nullptr;
    void voice_stop(int v) override { audrvVoiceStop(drv, v); }
    void voice_drop(int v) override { audrvVoiceDrop(drv, v); }
    bool update() override {
        const Result rc = audrvUpdate(drv);
        if (R_FAILED(rc)) ff7l::log("audio: audrvUpdate failed 0x%x", (unsigned)rc);
        return R_SUCCEEDED(rc);
    }
    bool pool_detach(int m) override { return audrvMemPoolDetach(drv, m); }
    bool pool_remove(int m) override { return audrvMemPoolRemove(drv, m); }
    void driver_close() override { audrvClose(drv); }
    void audren_exit() override { audrenExit(); }
    void free_mem(void *p) override { free(p); }
};
}  // namespace
#endif

struct NxAudioPlayer::Impl {
    NxAudrenOps *ops = nullptr;   // the Switch's, or a test's
    bool audren = false, drv_open = false, failed = false, renderer = false;
    void *pool = nullptr;         // lent to the service while mempool >= 0
    size_t pool_sz = 0;
    int mempool = -1;
    long long stamp = -2;         // the bank's profile stamp this pool was built from
    int nv = 0;
    std::vector<void *> retired;  // buffers a rebuild could not prove detached: freed after audrenExit, never before

    // The pool back from the service. Order: stop the voices, update, detach, update, remove (it only succeeds once the
    // update has made the pool Detached: it is false while Attached or RequestDetach), then the voices dropped.
    // The memory is NOT freed on the final path (close_all frees it after audrenExit). On the rebuild path (audren stays
    // up) it is freed here only when Remove succeeded after the update, which proves the server let go; otherwise it is
    // retired until close_all.
    void release_pool(bool final) {
        bool lent = false;
        if (drv_open && ops) {
            for (int i = 0; i < nv; i++) ops->voice_stop(i);
            const bool stopped = ops->update();   // the stops reach the server before the memory is detached
            if (mempool >= 0) {
                lent = true;
                ops->pool_detach(mempool);
                const bool updated = ops->update();   // the server lets go
                // Remove proves the server let go only if both updates reached it: libounce's Detach moves a pool still in
                // RequestAttach straight to Detached locally, so a Remove after a lost first update proves local state only
                if (stopped && updated && ops->pool_remove(mempool)) lent = false;
                else ff7l::log("audio: mempool %d not removed (%s): its memory stays until audrenExit", mempool,
                               !stopped || !updated ? "an update failed" : "Remove refused");
                mempool = -1;
            }
            for (int i = 0; i < nv; i++) ops->voice_drop(i);
        }
        nv = 0;
        if (!pool) return;
        if (final) return;   // close_all
        if (lent) retired.push_back(pool);
        else if (ops) ops->free_mem(pool);
        pool = nullptr;
        pool_sz = 0;
    }

    // audrvClose, audrenExit, and only then every buffer the service had been lent
    void close_all() {
        release_pool(true);
        if (ops) {
            if (drv_open) ops->driver_close();
            drv_open = false;
            if (audren) ops->audren_exit();
            audren = false;
            if (pool) ops->free_mem(pool);
            for (void *r : retired) ops->free_mem(r);
        }
        pool = nullptr;
        pool_sz = 0;
        retired.clear();
        renderer = false;
    }

    void fail(const char *what, unsigned rc) {
        ff7l::log("audio: menu sounds off: %s (0x%x)", what, rc);
        failed = true;
        close_all();
    }
#ifdef __SWITCH__
    struct Voice {
        int id = 0;                 // the game's sound id
        size_t offset = 0, bytes = 0;
        int channels = 0, frames = 0;
        AudioDriverWaveBuf wb;
    };
    AudioDriver drv;
    SwitchOps real;
    Voice v[MAX_SOUNDS];

    Impl() { real.drv = &drv; ops = &real; }

    Voice *voice_for(int id) {
        for (int i = 0; i < nv; i++) if (v[i].id == id) return &v[i];
        return nullptr;
    }

    bool open_driver() {
        Result rc = audrenInitialize(&kCfg);
        if (R_FAILED(rc)) { fail("audrenInitialize", (unsigned)rc); return false; }
        audren = true;
        rc = audrvCreate(&drv, &kCfg, 2);
        if (R_FAILED(rc)) { fail("audrvCreate", (unsigned)rc); return false; }
        drv_open = true;
        return true;
    }

    // one mempool holding every PCM buffer (0x1000-aligned), one voice per sound at the sound's own rate. A sound whose
    // voice cannot be made is skipped (the others still play); a pool that cannot be made fails the session.
    bool build(const std::vector<std::pair<int, Sfx::Pcm>> &set) {
        size_t total = 0;
        for (auto &s : set) total += (s.second.samples.size() * 2 + AUDREN_MEMPOOL_ALIGNMENT - 1) & ~(size_t)(AUDREN_MEMPOOL_ALIGNMENT - 1);
        if (set.empty() || set.size() > (size_t)MAX_SOUNDS || total == 0) return false;
        pool = memalign(AUDREN_MEMPOOL_ALIGNMENT, total);
        if (!pool) { ff7l::log("audio: no memory for the %zu-byte mempool", total); return false; }
        pool_sz = total;
        memset(pool, 0, pool_sz);
        size_t off = 0;
        std::vector<int> rates;   // per voice slot (a skipped sound has none)
        std::vector<const Sfx::Pcm *> src;
        for (auto &s : set) {
            Voice &vo = v[src.size()];
            vo = Voice();
            vo.id = s.first;
            vo.offset = off;
            vo.bytes = s.second.samples.size() * 2;
            vo.channels = s.second.channels;
            vo.frames = (int)(s.second.samples.size() / (size_t)s.second.channels);
            memcpy((char *)pool + off, s.second.samples.data(), vo.bytes);
            off += (vo.bytes + AUDREN_MEMPOOL_ALIGNMENT - 1) & ~(size_t)(AUDREN_MEMPOOL_ALIGNMENT - 1);
            src.push_back(&s.second);
        }
        armDCacheFlush(pool, pool_sz);
        mempool = audrvMemPoolAdd(&drv, pool, pool_sz);
        if (mempool < 0 || !audrvMemPoolAttach(&drv, mempool)) {
            ff7l::log("audio: mempool add/attach failed (id %d)", mempool);
            release_pool(false);   // nothing is lent if the add failed; if it was added, the order above
            return false;
        }
        if (!renderer) {
            const int sink = audrvDeviceSinkAdd(&drv, AUDREN_DEFAULT_DEVICE_NAME, 2, kSinkCh);
            if (sink < 0) { ff7l::log("audio: audrvDeviceSinkAdd failed (%d)", sink); release_pool(false); return false; }
        }
        int made = 0;
        for (size_t k = 0; k < src.size(); k++) {
            Voice vo = v[k];
            const int i = made;
            if (!audrvVoiceInit(&drv, i, vo.channels, PcmFormat_Int16, src[k]->rate)) {
                ff7l::log("audio: sound %d skipped: audrvVoiceInit(%d ch, %d Hz) failed", vo.id, vo.channels, src[k]->rate);
                continue;
            }
            audrvVoiceSetDestinationMix(&drv, i, AUDREN_FINAL_MIX_ID);
            if (vo.channels == 1) {
                audrvVoiceSetMixFactor(&drv, i, VOLUME, 0, 0);
                audrvVoiceSetMixFactor(&drv, i, VOLUME, 0, 1);
            } else {
                audrvVoiceSetMixFactor(&drv, i, VOLUME, 0, 0);
                audrvVoiceSetMixFactor(&drv, i, 0.0f, 0, 1);
                audrvVoiceSetMixFactor(&drv, i, 0.0f, 1, 0);
                audrvVoiceSetMixFactor(&drv, i, VOLUME, 1, 1);
            }
            memset(&vo.wb, 0, sizeof vo.wb);
            vo.wb.data_raw = (char *)pool + vo.offset;
            vo.wb.size = vo.bytes;
            vo.wb.start_sample_offset = 0;
            vo.wb.end_sample_offset = vo.frames;
            v[made++] = vo;
        }
        nv = made;
        Result rc = audrvUpdate(&drv);   // the mempool and sink reach the renderer before it starts
        if (R_FAILED(rc)) ff7l::log("audio: audrvUpdate before start failed 0x%x", (unsigned)rc);
        if (!renderer) {
            rc = audrenStartAudioRenderer();
            if (R_FAILED(rc)) { ff7l::log("audio: audrenStartAudioRenderer failed 0x%x", (unsigned)rc); release_pool(false); return false; }
            renderer = true;
        }
        return nv > 0;
    }
#endif
};

#ifdef __SWITCH__
// Opens audren on first use, and rebuilds the pool when the bank is a new set (the mods changed)
static bool ensure_open(NxAudioPlayer::Impl &im, const Sfx::Bank &bank) {
    if (im.failed) return false;
    if (im.nv > 0 && im.stamp == bank.profile_stamp()) return true;   // no copy of the PCM unless a rebuild is due
    long long stamp = 0;
    auto set = bank.snapshot(&stamp);
    if (set.empty()) return false;
    if (im.nv > 0 && im.stamp == stamp) return true;
    // audren's work buffer (transfer memory) and the mempool are heap lent to the audio service: the watch records
    // them, so the launcher's Play check can wait for the service to let go after close() (M4b fix round 6)
    bool opened = false, built = false;
    {
        NxLeaseWatch watch("audren");   // ends with the scope, a throw included
        opened = im.drv_open || im.open_driver();
        if (opened && im.nv > 0) im.release_pool(false);   // a new set: the old pool back first (freed only if proven detached)
        built = opened && im.build(set);
    }
    if (!opened) return false;
    if (!built) { im.failed = true; im.close_all(); return false; }
    im.stamp = stamp;
    ff7l::log("audio: menu sounds ready (%d of %zu sounds, mempool %zu bytes)", im.nv, set.size(), im.pool_sz);
    return true;
}

static bool backend_play(NxAudioPlayer::Impl &im, int id) {
    NxAudioPlayer::Impl::Voice *vo = im.voice_for(id);
    if (!vo) return false;
    const int idx = (int)(vo - im.v);
    audrvUpdate(&im.drv);   // refreshes the wave buffer's state
    if (vo->wb.state == AudioDriverWaveBufState_Waiting || vo->wb.state == AudioDriverWaveBufState_Queued ||
        vo->wb.state == AudioDriverWaveBufState_Playing) {
        audrvVoiceStop(&im.drv, idx);   // the same sound again: from the start
        audrvUpdate(&im.drv);
    }
    audrvVoiceSetPitch(&im.drv, idx, 1.0f);   // Sfx.java:83 plays at rate 1: borealis' random pitch is ignored
    if (!audrvVoiceAddWaveBuf(&im.drv, idx, &vo->wb)) return false;
    audrvVoiceStart(&im.drv, idx);
    return R_SUCCEEDED(audrvUpdate(&im.drv));
}
#else  // not the Switch: no audio behind it; the gating above it is what the Mac tests
static bool ensure_open(NxAudioPlayer::Impl &, const Sfx::Bank &) { return true; }
static bool backend_play(NxAudioPlayer::Impl &, int) { return true; }
#endif

NxAudioPlayer::NxAudioPlayer(Sfx::Bank &bank) : bank_(bank), clock_(steady_ms), impl_(new Impl) {}

NxAudioPlayer::~NxAudioPlayer() = default;   // Impl has no destructor logic: close() is explicit and never here

void NxAudioPlayer::set_clock_for_tests(std::function<long long()> now) { clock_ = now ? std::move(now) : steady_ms; }
void NxAudioPlayer::set_enabled(bool on) { enabled_ = on; }
void NxAudioPlayer::set_dpad_probe(DpadProbe probe) { dpad_ = std::move(probe); }
void NxAudioPlayer::set_touch_probe(TouchProbe probe) { touch_ = std::move(probe); }

bool NxAudioPlayer::known(int id) const { return id > 0 && bank_.ready() && bank_.get(id) != nullptr; }

bool NxAudioPlayer::load(Sound s) {
    const int id = Sfx::id_for(ui_sound(s));
    if (closed_ || !known(id)) return false;
    return ensure_open(*impl_, bank_);
}

bool NxAudioPlayer::play(Sound s, float pitch) {
    const int id = Sfx::id_for(ui_sound(s));
    if (closed_ || !enabled_ || !known(id)) return false;
    // A D-pad step's raw-button error is not an error (Sfx::dpad_echo). No toggle: a fix; the focus sound still plays,
    // and a real error (the end of a list, a blocked or unused button) is not a D-pad echo.
    if (dpad_ && ui_sound(s) == Sfx::UiSound::ClickError) {
        unsigned raw = 0, nav = 0;
        dpad_(&raw, &nav);
        if (Sfx::dpad_echo(ui_sound(s), raw, nav)) return false;
    }
    // A touch tap's focus sound is not a move (Sfx::touch_echo): the tap's one sound is its click at the release. No
    // toggle: a fix (Q-M4b-4 F1).
    if (touch_ && Sfx::touch_echo(ui_sound(s), touch_())) return false;
    if (!bank_.allow(id, clock_())) return false;
    if (!ensure_open(*impl_, bank_)) return false;
    (void)pitch;   // M2: always 1.0
    return backend_play(*impl_, id);
}

void NxAudioPlayer::close() {
    if (closed_) return;
    closed_ = true;
    impl_->close_all();
#ifdef __SWITCH__
    ff7l::log("audio: closed: voices stopped, update, mempool detached, update, removed, voices dropped, audrvClose, audrenExit, memory freed");
#endif
}

void NxAudioPlayer::seed_for_tests(NxAudrenOps *ops, int voices, int mempool, void *pool) {
    impl_->ops = ops;
    impl_->audren = impl_->drv_open = true;
    impl_->nv = voices;
    impl_->mempool = mempool;
    impl_->pool = pool;
}

void NxAudioPlayer::retire_pool_for_tests() { impl_->release_pool(false); }
