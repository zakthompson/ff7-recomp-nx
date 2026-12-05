// nx_audio_player.cpp: see nx_audio_player.hpp. The audren calls mirror src/hle/ff7_audio_out_audren.c (the game's own
// backend): audrenInitialize, audrvCreate, one mempool, a sink, audrvUpdate, audrenStartAudioRenderer, then voices.
#include "ui/nx_audio_player.hpp"

#include <chrono>

#include "log.hpp"

#ifdef __SWITCH__
#include <malloc.h>
#include <cstdlib>
#include <cstring>
#include <switch.h>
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
    case brls::SOUND_FOCUS_ERROR:
        return Sfx::UiSound::ClickError;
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
}  // namespace

struct NxAudioPlayer::Impl {
    struct Voice {
        int id = 0;                 // the game's sound id
        size_t offset = 0, bytes = 0;
        int channels = 0, frames = 0;
        AudioDriverWaveBuf wb;
    };
    bool audren = false, drv_open = false, failed = false, renderer = false;
    AudioDriver drv;
    void *pool = nullptr;
    size_t pool_sz = 0;
    int mempool = -1;
    long long stamp = -2;   // the bank's profile stamp this pool was built from
    Voice v[MAX_SOUNDS];
    int nv = 0;

    Voice *voice_for(int id) {
        for (int i = 0; i < nv; i++) if (v[i].id == id) return &v[i];
        return nullptr;
    }

    // Everything lent to the service, given back, and the memory freed last. audren stays up.
    void release_pool() {
        if (drv_open) {
            for (int i = 0; i < nv; i++) audrvVoiceStop(&drv, i);
            audrvUpdate(&drv);   // the stops reach the server before the memory is detached
            if (mempool >= 0) {
                audrvMemPoolDetach(&drv, mempool);
                audrvMemPoolRemove(&drv, mempool);
                mempool = -1;
            }
            const Result rc = audrvUpdate(&drv);   // the server lets go
            if (R_FAILED(rc)) ff7l::log("audio: audrvUpdate after the mempool detach failed 0x%x", (unsigned)rc);
            for (int i = 0; i < nv; i++) audrvVoiceDrop(&drv, i);
        }
        nv = 0;
        free(pool);   // only now
        pool = nullptr;
        pool_sz = 0;
    }

    void fail(const char *what, Result rc) {
        ff7l::log("audio: menu sounds off: %s (0x%x)", what, (unsigned)rc);
        failed = true;
        close_all();
    }

    void close_all() {
        release_pool();
        if (drv_open) { audrvClose(&drv); drv_open = false; }
        if (audren) { audrenExit(); audren = false; }
        renderer = false;
    }

    bool open_driver() {
        Result rc = audrenInitialize(&kCfg);
        if (R_FAILED(rc)) { fail("audrenInitialize", rc); return false; }
        audren = true;
        rc = audrvCreate(&drv, &kCfg, 2);
        if (R_FAILED(rc)) { fail("audrvCreate", rc); return false; }
        drv_open = true;
        return true;
    }

    // one mempool holding every PCM buffer (0x1000-aligned), one voice per sound at the sound's own rate
    bool build(const std::vector<std::pair<int, Sfx::Pcm>> &set) {
        size_t total = 0;
        for (auto &s : set) total += (s.second.samples.size() * 2 + AUDREN_MEMPOOL_ALIGNMENT - 1) & ~(size_t)(AUDREN_MEMPOOL_ALIGNMENT - 1);
        if (set.empty() || set.size() > (size_t)MAX_SOUNDS || total == 0) return false;
        pool = memalign(AUDREN_MEMPOOL_ALIGNMENT, total);
        if (!pool) { ff7l::log("audio: no memory for the %zu-byte mempool", total); failed = true; return false; }
        pool_sz = total;
        memset(pool, 0, pool_sz);
        size_t off = 0;
        for (auto &s : set) {
            Voice &vo = v[nv];
            vo = Voice();
            vo.id = s.first;
            vo.offset = off;
            vo.bytes = s.second.samples.size() * 2;
            vo.channels = s.second.channels;
            vo.frames = (int)(s.second.samples.size() / (size_t)s.second.channels);
            memcpy((char *)pool + off, s.second.samples.data(), vo.bytes);
            off += (vo.bytes + AUDREN_MEMPOOL_ALIGNMENT - 1) & ~(size_t)(AUDREN_MEMPOOL_ALIGNMENT - 1);
            nv++;
        }
        armDCacheFlush(pool, pool_sz);
        mempool = audrvMemPoolAdd(&drv, pool, pool_sz);
        if (mempool < 0 || !audrvMemPoolAttach(&drv, mempool)) {
            ff7l::log("audio: mempool add/attach failed (id %d)", mempool);
            release_pool();   // a mempool that was added is removed again; the memory is freed after the update
            return false;
        }
        if (!renderer) {
            const int sink = audrvDeviceSinkAdd(&drv, AUDREN_DEFAULT_DEVICE_NAME, 2, kSinkCh);
            if (sink < 0) { ff7l::log("audio: audrvDeviceSinkAdd failed (%d)", sink); release_pool(); return false; }
        }
        for (int i = 0; i < nv; i++) {
            Voice &vo = v[i];
            if (!audrvVoiceInit(&drv, i, vo.channels, PcmFormat_Int16, set[(size_t)i].second.rate)) {
                ff7l::log("audio: audrvVoiceInit(%d ch, %d Hz) failed", vo.channels, set[(size_t)i].second.rate);
                release_pool();
                return false;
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
        }
        Result rc = audrvUpdate(&drv);   // the mempool and sink reach the renderer before it starts
        if (R_FAILED(rc)) ff7l::log("audio: audrvUpdate before start failed 0x%x", (unsigned)rc);
        if (!renderer) {
            rc = audrenStartAudioRenderer();
            if (R_FAILED(rc)) { ff7l::log("audio: audrenStartAudioRenderer failed 0x%x", (unsigned)rc); release_pool(); return false; }
            renderer = true;
        }
        return true;
    }
};

// Opens audren on first use, and rebuilds the pool when the bank is a new set (the mods changed)
static bool ensure_open(NxAudioPlayer::Impl &im, const Sfx::Bank &bank) {
    if (im.failed) return false;
    long long stamp = 0;
    auto set = bank.snapshot(&stamp);
    if (set.empty()) return false;
    if (im.nv > 0 && im.stamp == stamp) return true;
    if (!im.drv_open && !im.open_driver()) return false;
    if (im.nv > 0) im.release_pool();   // a new set: the old pool back first
    if (!im.build(set)) { if (!im.failed) im.failed = true; im.close_all(); return false; }
    im.stamp = stamp;
    ff7l::log("audio: menu sounds ready (%zu sounds, mempool %zu bytes)", set.size(), im.pool_sz);
    return true;
}

static bool backend_play(NxAudioPlayer::Impl &im, int id, float pitch) {
    NxAudioPlayer::Impl::Voice *vo = im.voice_for(id);
    if (!vo) return false;
    const int idx = (int)(vo - im.v);
    audrvUpdate(&im.drv);   // refreshes the wave buffer's state
    if (vo->wb.state == AudioDriverWaveBufState_Waiting || vo->wb.state == AudioDriverWaveBufState_Queued ||
        vo->wb.state == AudioDriverWaveBufState_Playing) {
        audrvVoiceStop(&im.drv, idx);   // the same sound again: from the start
        audrvUpdate(&im.drv);
    }
    audrvVoiceSetPitch(&im.drv, idx, pitch);
    if (!audrvVoiceAddWaveBuf(&im.drv, idx, &vo->wb)) return false;
    audrvVoiceStart(&im.drv, idx);
    return R_SUCCEEDED(audrvUpdate(&im.drv));
}

#else  // not the Switch: no audio behind it; the gating above it is what the Mac tests

struct NxAudioPlayer::Impl {};
static bool ensure_open(NxAudioPlayer::Impl &, const Sfx::Bank &) { return true; }
static bool backend_play(NxAudioPlayer::Impl &, int, float) { return true; }

#endif

NxAudioPlayer::NxAudioPlayer(Sfx::Bank &bank) : bank_(bank), clock_(steady_ms), impl_(new Impl) {}

NxAudioPlayer::~NxAudioPlayer() = default;   // Impl has no destructor logic: close() is explicit and never here

void NxAudioPlayer::set_clock_for_tests(std::function<long long()> now) { clock_ = now ? std::move(now) : steady_ms; }
void NxAudioPlayer::set_enabled(bool on) { enabled_ = on; }

bool NxAudioPlayer::known(int id) const { return id > 0 && bank_.ready() && bank_.get(id) != nullptr; }

bool NxAudioPlayer::load(Sound s) {
    const int id = Sfx::id_for(ui_sound(s));
    if (closed_ || !known(id)) return false;
    return ensure_open(*impl_, bank_);
}

bool NxAudioPlayer::play(Sound s, float pitch) {
    const int id = Sfx::id_for(ui_sound(s));
    if (closed_ || !enabled_ || !known(id)) return false;
    if (!bank_.allow(id, clock_())) return false;
    if (!ensure_open(*impl_, bank_)) return false;
    return backend_play(*impl_, id, pitch);
}

void NxAudioPlayer::close() {
    if (closed_) return;
    closed_ = true;
#ifdef __SWITCH__
    impl_->close_all();
    ff7l::log("audio: closed: voices stopped, mempool detached, audrvClose, audrenExit, memory freed");
#endif
}
