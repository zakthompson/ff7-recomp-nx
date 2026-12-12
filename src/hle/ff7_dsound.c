/*
 * ff7_dsound.c - DirectSound for FF7's sound effects, mixed into one output stream
 * (ff7_audio_out.h: AAudio on Android, audren on Switch 2, a null output on the Mac).
 *
 * FF7 1.02 plays its SFX (data/sound/audio.dat, MS-ADPCM decoded through MSACM into PCM,
 * see ff7_msacm.c) with DirectSound secondary buffers: one per effect, duplicated per
 * channel, with volume, pan and frequency per buffer. Music and movies do not come here
 * (FFNx plays them through its own engine). FFNx's sfx.cpp patches the game's volume and
 * pan maths but keeps DirectSound as the output for FF7.
 *
 * Buffers keep their PCM in guest memory (Lock hands the game pointers into it). The mixer
 * runs on the audio output's thread and reads that memory through G2H; a mutex guards the
 * voice list and per-voice state.
 */
#include <math.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "guest_alloc.h"
#include "win32hle.h"
#include "ff7_com.h"
#include "ff7_hle.h"
#include "ff7_audio_out.h"

#define DS_OK              0u
#define DSERR_INVALIDPARAM 0x80070057u
#define DSERR_NODRIVER     0x88780078u
#define E_NOINTERFACE      0x80004002u
#define DSBCAPS_PRIMARYBUFFER 0x1u
#define DSBPLAY_LOOPING    0x1u
#define DSBSTATUS_PLAYING  0x1u
#define DSBSTATUS_LOOPING  0x4u
#define DSBLOCK_FROMWRITECURSOR 0x1u
#define DSBLOCK_ENTIREBUFFER    0x2u
#define W32(p) (*G2HT(uint32_t, p))
#define W16(p) (*G2HT(uint16_t, p))

#define MIX_RATE 48000
#define MAX_VOICES 256

typedef struct voice {
    uint32_t obj;            /* guest COM object (0 = free slot) */
    uint32_t data;           /* guest PCM; shared between a buffer and its duplicates */
    uint32_t bytes;
    uint16_t channels, bits, block;
    uint32_t freq;           /* current playback rate (Hz) */
    int32_t volume, pan;     /* hundredths of a dB, -10000..0 / -10000..10000 */
    float gain_l, gain_r;
    double pos;              /* play position in frames */
    int playing, looping, primary;
} voice;

static voice g_voices[MAX_VOICES];
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static int g_mixer_on;
static int g_trace;

/* The voice a buffer object names: its index lives in guest memory (a save state, or a damaged
 * object, can hold anything), so one out of range is said once and treated as no voice: a
 * zeroed scratch voice the mixer never plays (M3 Task 6 fix round 1). */
static voice g_no_voice;
static voice *voice_of(uint32_t obj) {
    const uint32_t i = *(uint32_t *)FF7_COM_STATE(obj);
    if (i < MAX_VOICES) return &g_voices[i];
    static int said;
    if (!said) { said = 1; fprintf(stderr, "[dsound] buffer 0x%08X names voice %u (of %d): treated as no voice\n", obj, i, MAX_VOICES); }
    memset(&g_no_voice, 0, sizeof g_no_voice);
    return &g_no_voice;
}

static float db100_to_gain(int32_t v) { return v <= -10000 ? 0.0f : powf(10.0f, (float)v / 2000.0f); }
static void voice_gains(voice *v) {
    float g = db100_to_gain(v->volume);
    /* DirectSound pan attenuates the opposite side only. */
    v->gain_l = g * (v->pan > 0 ? db100_to_gain(-v->pan) : 1.0f);
    v->gain_r = g * (v->pan < 0 ? db100_to_gain(v->pan) : 1.0f);
}

static inline float sample_at(const voice *v, uint32_t frame, int ch) {
    const uint8_t *p = G2HT(const uint8_t, v->data) + (size_t)frame * v->block;
    if (v->bits == 16) return (float)((const int16_t *)p)[ch < v->channels ? ch : 0] * (1.0f / 32768.0f);
    return ((float)p[ch < v->channels ? ch : 0] - 128.0f) * (1.0f / 128.0f);
}

/* Frame fi of a voice for interpolation: before the start the first frame, past the end the
 * loop's start (looping) or silence. */
static inline float sample_near(const voice *v, int64_t fi, int ch, uint32_t n) {
    if (fi < 0) fi = v->looping ? fi + n : 0;
    if (fi >= (int64_t)n) { if (!v->looping) return 0.0f; fi -= n; }
    return sample_at(v, (uint32_t)fi, ch);
}

/* 4-point Hermite between frames fi and fi+1. The game's sounds are mostly 22050 Hz and
 * play at other rates too (frequency changes); repeating the nearest frame instead, up to
 * 48 kHz, gave the menu sounds a harsh, metallic edge (GitHub issue #7). */
static inline float sample_interp(const voice *v, uint32_t fi, float t, int ch, uint32_t n) {
    const float x0 = sample_near(v, (int64_t)fi - 1, ch, n), x1 = sample_at(v, fi, ch);
    const float x2 = sample_near(v, (int64_t)fi + 1, ch, n), x3 = sample_near(v, (int64_t)fi + 2, ch, n);
    const float c1 = 0.5f * (x2 - x0);
    const float c2 = x0 - 2.5f * x1 + 2.0f * x2 - 0.5f * x3;
    const float c3 = 0.5f * (x3 - x0) + 1.5f * (x1 - x2);
    return ((c3 * t + c2) * t + c1) * t + x1;
}

/* Settings > Sound > Sound effects above 100% (FFNx's cfg.cpp, GitHub #80). Weak, for builds
 * without FFNx linked. */
extern float ff7r_sfx_boost __attribute__((weak));

/* The boosted mix, brought down where it would pass full scale: at once for a peak, then back
 * up over about 100 ms. Quiet sounds get the whole boost, loud ones stop at full scale without
 * the crackle of plain clipping. */
static void boost_and_limit(float *out, int32_t frames, float boost) {
    static float env = 1.0f;
    const float release = 0.9998f;   /* per frame at 48 kHz */
    for (int32_t f = 0; f < frames; f++) {
        const float l = out[2 * f] * boost, r = out[2 * f + 1] * boost;
        const float peak = fabsf(l) > fabsf(r) ? fabsf(l) : fabsf(r);
        env *= release;
        if (env < 1.0f) env = 1.0f;
        if (env < peak) env = peak;
        out[2 * f] = l / env;
        out[2 * f + 1] = r / env;
    }
}

static void mix_cb(float *out, int frames) {
    memset(out, 0, sizeof(float) * 2 * (size_t)frames);
    pthread_mutex_lock(&g_lock);
    for (int i = 0; i < MAX_VOICES; i++) {
        voice *v = &g_voices[i];
        if (!v->obj || !v->playing || v->primary || !v->data || !v->block) continue;
        uint32_t nframes = v->bytes / v->block;
        if (!nframes) continue;
        double step = (double)v->freq / MIX_RATE;
        for (int32_t f = 0; f < frames; f++) {
            uint32_t fi = (uint32_t)v->pos;
            if (fi >= nframes) {
                if (!v->looping) { v->playing = 0; v->pos = 0; break; }
                v->pos -= nframes; fi = (uint32_t)v->pos;
            }
            const float t = (float)(v->pos - fi);
            out[2 * f]     += sample_interp(v, fi, t, 0, nframes) * v->gain_l;
            out[2 * f + 1] += sample_interp(v, fi, t, 1, nframes) * v->gain_r;
            v->pos += step;
        }
    }
    pthread_mutex_unlock(&g_lock);
    const float boost = &ff7r_sfx_boost ? ff7r_sfx_boost : 1.0f;
    static float tin, tout; static int tn;   /* FF7_TRACE_DSOUND: the peak before and after, each second */
    if (g_trace) for (int32_t i = 0; i < 2 * frames; i++) if (fabsf(out[i]) > tin) tin = fabsf(out[i]);
    if (boost > 1.0f) boost_and_limit(out, frames, boost);
    for (int32_t i = 0; i < 2 * frames; i++) out[i] = out[i] > 1.0f ? 1.0f : out[i] < -1.0f ? -1.0f : out[i];
    if (g_trace) {
        for (int32_t i = 0; i < 2 * frames; i++) if (fabsf(out[i]) > tout) tout = fabsf(out[i]);
        if ((tn += frames) >= MIX_RATE) {
            if (tin > 0.0f) fprintf(stderr, "[dsound] peak %.3f -> %.3f\n", tin, tout);
            tn = 0; tin = tout = 0.0f;
        }
    }
}

static int mixer_start(void) {
    if (g_mixer_on) return 0;
    if (ff7_audio_out_open(MIX_RATE, mix_cb) != 0) return -1;
    g_mixer_on = 1;
    fprintf(stderr, "[dsound] mixer: %d Hz stereo float, effects x%.2f\n", MIX_RATE, &ff7r_sfx_boost ? ff7r_sfx_boost : 1.0f);
    return 0;
}

/* F.3a: the output opens at startup (ff7_boot.c, after the shims are registered and before FFNx attaches), not
 * at the guest's first DirectSoundCreate: audren's start, its feeder thread and the 40 ms pre-roll then
 * happen while nothing else is loading, and FFNx's SoLoud source finds the output already running. The mix
 * is silence until the game creates buffers. FF7_AUDIO_EARLY_OPEN=0 restores the old order (open at
 * DirectSoundCreate); Android's AAudio keeps it by default (its device is the app's, opened lazily: not
 * under this change), FF7_AUDIO_EARLY_OPEN=1 opens it early too. Logged either way. A failure here is
 * logged and DirectSoundCreate tries again. */
int ff7_dsound_open_output(void) {
    const char *e = getenv("FF7_AUDIO_EARLY_OPEN");
#ifdef __ANDROID__
    const int want = e && e[0] == '1';
#else
    const int want = !(e && e[0] == '0');
#endif
    if (!want) {
        fprintf(stderr, "[dsound] output opens at the game's DirectSoundCreate (FF7_AUDIO_EARLY_OPEN=%s)\n", e ? e : "unset, default off on Android");
        return 0;
    }
    const int rc = mixer_start();
    if (rc != 0) fprintf(stderr, "[dsound] output did not open at startup: the game's DirectSoundCreate tries again\n");
    else fprintf(stderr, "[dsound] output opened at startup (FF7_AUDIO_EARLY_OPEN=0 opens it at DirectSoundCreate instead)\n");
    return rc;
}

static int voice_alloc(void) {
    for (int i = 1; i < MAX_VOICES; i++) if (!g_voices[i].obj) return i;
    return -1;
}

/* ---- IDirectSoundBuffer */
static uint32_t g_buf_vtable;
static void buffer_vtable(void);

static uint32_t buffer_new(const voice *tmpl) {
    pthread_mutex_lock(&g_lock);
    int i = voice_alloc();
    if (i < 0) { pthread_mutex_unlock(&g_lock); return 0; }
    uint32_t obj = ff7_com_new(g_buf_vtable, 4);
    *(uint32_t *)FF7_COM_STATE(obj) = (uint32_t)i;
    g_voices[i] = *tmpl;
    g_voices[i].obj = obj;
    g_voices[i].playing = 0;
    g_voices[i].pos = 0;
    voice_gains(&g_voices[i]);
    pthread_mutex_unlock(&g_lock);
    return obj;
}

static void b_QueryInterface(void) { uint32_t ppv = A32(2); if (ppv) W32(ppv) = 0; RET(E_NOINTERFACE, 3); }
static void b_AddRef(void) { uint32_t s = A32(0); RET(++FF7_COM_REFS(s), 1); }
static void b_Release(void) {
    uint32_t s = A32(0);
    uint32_t r = FF7_COM_REFS(s) ? --FF7_COM_REFS(s) : 0;
    if (!r) {
        pthread_mutex_lock(&g_lock);
        voice *v = voice_of(s);
        /* PCM is freed with the last buffer that shares it. */
        int shared = 0;
        for (int i = 1; i < MAX_VOICES; i++) if (&g_voices[i] != v && g_voices[i].obj && g_voices[i].data == v->data) shared = 1;
        if (!shared && v->data) guest_free(G2H(v->data));
        memset(v, 0, sizeof *v);
        pthread_mutex_unlock(&g_lock);
    }
    RET(r, 1);
}
static void b_GetCaps(void) {              /* (this, DSBCAPS*) */
    uint32_t c = A32(1); voice *v = voice_of(A32(0));
    if (!c) RET(DSERR_INVALIDPARAM, 2);
    W32(c + 4) = v->primary ? DSBCAPS_PRIMARYBUFFER : 0; W32(c + 8) = v->bytes; W32(c + 12) = 0; W32(c + 16) = 0;
    RET(DS_OK, 2);
}
static void b_GetCurrentPosition(void) {   /* (this, pPlay, pWrite) */
    uint32_t pp = A32(1), pw = A32(2); voice *v = voice_of(A32(0));
    pthread_mutex_lock(&g_lock);
    uint32_t play = v->block ? ((uint32_t)v->pos * v->block) % (v->bytes ? v->bytes : 1) : 0;
    uint32_t write = v->bytes ? (play + v->block * (v->freq / 100)) % v->bytes : 0;   /* ~10 ms ahead */
    pthread_mutex_unlock(&g_lock);
    if (pp) W32(pp) = play;
    if (pw) W32(pw) = write;
    RET(DS_OK, 3);
}
static void b_GetFormat(void) {            /* (this, wfx, size, pWritten) */
    uint32_t w = A32(1), sz = A32(2), pn = A32(3); voice *v = voice_of(A32(0));
    if (w && sz >= 16) {
        W16(w) = 1; W16(w + 2) = v->channels; W32(w + 4) = v->freq;
        W32(w + 8) = v->freq * v->block; W16(w + 12) = v->block; W16(w + 14) = v->bits;
        if (sz >= 18) W16(w + 16) = 0;
    }
    if (pn) W32(pn) = 18;
    RET(DS_OK, 4);
}
static void b_GetVolume(void)    { uint32_t p = A32(1); if (p) W32(p) = (uint32_t)voice_of(A32(0))->volume; RET(DS_OK, 2); }
static void b_GetPan(void)       { uint32_t p = A32(1); if (p) W32(p) = (uint32_t)voice_of(A32(0))->pan; RET(DS_OK, 2); }
static void b_GetFrequency(void) { uint32_t p = A32(1); if (p) W32(p) = voice_of(A32(0))->freq; RET(DS_OK, 2); }
static void b_GetStatus(void) {
    uint32_t p = A32(1); voice *v = voice_of(A32(0));
    pthread_mutex_lock(&g_lock);
    uint32_t st = (v->playing ? DSBSTATUS_PLAYING : 0) | (v->playing && v->looping ? DSBSTATUS_LOOPING : 0);
    pthread_mutex_unlock(&g_lock);
    if (p) W32(p) = st;
    RET(DS_OK, 2);
}
static void b_Lock(void) {   /* (this, off, bytes, pp1, pn1, pp2, pn2, flags) */
    uint32_t s = A32(0), off = A32(1), n = A32(2), pp1 = A32(3), pn1 = A32(4), pp2 = A32(5), pn2 = A32(6), fl = A32(7);
    voice *v = voice_of(s);
    if (!v->bytes) RET(DSERR_INVALIDPARAM, 8);
    if (fl & DSBLOCK_ENTIREBUFFER) { off = 0; n = v->bytes; }
    if (fl & DSBLOCK_FROMWRITECURSOR) off = v->block ? ((uint32_t)v->pos * v->block) % v->bytes : 0;
    off %= v->bytes;
    if (n > v->bytes) n = v->bytes;
    uint32_t first = n <= v->bytes - off ? n : v->bytes - off;
    if (pp1) W32(pp1) = v->data + off;
    if (pn1) W32(pn1) = first;
    if (pp2) W32(pp2) = n > first ? v->data : 0;
    if (pn2) W32(pn2) = n - first;
    RET(DS_OK, 8);
}
static void b_Play(void) {   /* (this, r1, r2, flags) */
    voice *v = voice_of(A32(0)); uint32_t fl = A32(3);
    pthread_mutex_lock(&g_lock);
    v->looping = (fl & DSBPLAY_LOOPING) != 0;
    v->playing = 1;
    pthread_mutex_unlock(&g_lock);
    if (g_trace) fprintf(stderr, "[dsound] Play obj 0x%08X %u bytes %u Hz vol %d pan %d%s\n", A32(0), v->bytes, v->freq, v->volume, v->pan, v->looping ? " loop" : "");
    RET(DS_OK, 4);
}
static void b_SetCurrentPosition(void) {
    voice *v = voice_of(A32(0)); uint32_t p = A32(1);
    pthread_mutex_lock(&g_lock);
    v->pos = v->block ? (double)(p / v->block) : 0;
    pthread_mutex_unlock(&g_lock);
    RET(DS_OK, 2);
}
static void b_SetFormat(void) { RET(DS_OK, 2); }           /* primary buffer only; the mixer is fixed */
static void b_SetVolume(void) {
    voice *v = voice_of(A32(0)); int32_t vol = (int32_t)A32(1);
    if (vol > 0) vol = 0;
    if (vol < -10000) vol = -10000;
    pthread_mutex_lock(&g_lock); v->volume = vol; voice_gains(v); pthread_mutex_unlock(&g_lock);
    RET(DS_OK, 2);
}
static void b_SetPan(void) {
    voice *v = voice_of(A32(0)); int32_t pan = (int32_t)A32(1);
    if (pan > 10000) pan = 10000;
    if (pan < -10000) pan = -10000;
    pthread_mutex_lock(&g_lock); v->pan = pan; voice_gains(v); pthread_mutex_unlock(&g_lock);
    RET(DS_OK, 2);
}
static void b_SetFrequency(void) {
    voice *v = voice_of(A32(0)); uint32_t f = A32(1);
    pthread_mutex_lock(&g_lock);
    if (f) v->freq = f; /* 0 = DSBFREQUENCY_ORIGINAL: keep */
    pthread_mutex_unlock(&g_lock);
    RET(DS_OK, 2);
}
static void b_Stop(void) {
    voice *v = voice_of(A32(0));
    pthread_mutex_lock(&g_lock); v->playing = 0; pthread_mutex_unlock(&g_lock);
    RET(DS_OK, 1);
}
static void b_Unlock(void) { RET(DS_OK, 5); }
static void b_Restore(void) { RET(DS_OK, 1); }

static const ff7_com_method buf_methods[] = {
    { "IDirectSoundBuffer::QueryInterface", b_QueryInterface },
    { "IDirectSoundBuffer::AddRef", b_AddRef },
    { "IDirectSoundBuffer::Release", b_Release },
    { "IDirectSoundBuffer::GetCaps", b_GetCaps },
    { "IDirectSoundBuffer::GetCurrentPosition", b_GetCurrentPosition },
    { "IDirectSoundBuffer::GetFormat", b_GetFormat },
    { "IDirectSoundBuffer::GetVolume", b_GetVolume },
    { "IDirectSoundBuffer::GetPan", b_GetPan },
    { "IDirectSoundBuffer::GetFrequency", b_GetFrequency },
    { "IDirectSoundBuffer::GetStatus", b_GetStatus },
    { "IDirectSoundBuffer::Initialize", NULL },
    { "IDirectSoundBuffer::Lock", b_Lock },
    { "IDirectSoundBuffer::Play", b_Play },
    { "IDirectSoundBuffer::SetCurrentPosition", b_SetCurrentPosition },
    { "IDirectSoundBuffer::SetFormat", b_SetFormat },
    { "IDirectSoundBuffer::SetVolume", b_SetVolume },
    { "IDirectSoundBuffer::SetPan", b_SetPan },
    { "IDirectSoundBuffer::SetFrequency", b_SetFrequency },
    { "IDirectSoundBuffer::Stop", b_Stop },
    { "IDirectSoundBuffer::Unlock", b_Unlock },
    { "IDirectSoundBuffer::Restore", b_Restore },
};
static void buffer_vtable(void) {
    if (!g_buf_vtable) g_buf_vtable = ff7_com_vtable(buf_methods, (int)(sizeof buf_methods / sizeof buf_methods[0]));
}

/* ---- IDirectSound */
static void s_QueryInterface(void) { uint32_t ppv = A32(2); if (ppv) W32(ppv) = 0; RET(E_NOINTERFACE, 3); }
static void s_AddRef(void) { uint32_t s = A32(0); RET(++FF7_COM_REFS(s), 1); }
static void s_Release(void) { uint32_t s = A32(0); uint32_t r = FF7_COM_REFS(s) ? --FF7_COM_REFS(s) : 0; RET(r, 1); }
static void s_CreateSoundBuffer(void) {   /* (this, DSBUFFERDESC*, ppBuf, outer) */
    uint32_t d = A32(1), out = A32(2);
    if (!d || !out) RET(DSERR_INVALIDPARAM, 4);
    buffer_vtable();
    voice t; memset(&t, 0, sizeof t);
    uint32_t flags = W32(d + 4), bytes = W32(d + 8), wfx = W32(d + 16);
    t.primary = (flags & DSBCAPS_PRIMARYBUFFER) != 0;
    if (wfx) {
        t.channels = W16(wfx + 2); t.freq = W32(wfx + 4); t.block = W16(wfx + 12); t.bits = W16(wfx + 14);
    } else {
        t.channels = 2; t.freq = 22050; t.bits = 16; t.block = 4;
    }
    if (!t.primary) {
        t.bytes = bytes;
        void *pcm = guest_calloc(1, bytes ? bytes : 1);
        if (!pcm) RET(DSERR_INVALIDPARAM, 4);
        t.data = H2G(pcm);
    }
    uint32_t obj = buffer_new(&t);
    if (!obj) RET(DSERR_INVALIDPARAM, 4);
    W32(out) = obj;
    if (g_trace) fprintf(stderr, "[dsound] CreateSoundBuffer flags 0x%X %u bytes %u ch %u Hz %u bit -> 0x%08X\n",
                         flags, bytes, t.channels, t.freq, t.bits, obj);
    RET(DS_OK, 4);
}
static void s_GetCaps(void) {             /* (this, DSCAPS*) */
    uint32_t c = A32(1);
    if (!c) RET(DSERR_INVALIDPARAM, 2);
    uint32_t size = W32(c);
    memset(G2H(c + 4), 0, size > 4 ? size - 4 : 0);
    /* PRIMARYMONO|STEREO|8BIT|16BIT, CONTINUOUSRATE, SECONDARYMONO|STEREO|8BIT|16BIT */
    W32(c + 4) = 0x1u | 0x2u | 0x4u | 0x8u | 0x10u | 0x100u | 0x200u | 0x400u | 0x800u;
    W32(c + 8) = 100; W32(c + 12) = 200000;
    RET(DS_OK, 2);
}
static void s_DuplicateSoundBuffer(void) {   /* (this, orig, ppDup) */
    uint32_t orig = A32(1), out = A32(2);
    if (!orig || !out) RET(DSERR_INVALIDPARAM, 3);
    voice t = *voice_of(orig);
    uint32_t obj = buffer_new(&t);
    if (!obj) RET(DSERR_INVALIDPARAM, 3);
    W32(out) = obj;
    RET(DS_OK, 3);
}
static void s_SetCooperativeLevel(void) { RET(DS_OK, 3); }
static void s_Compact(void) { RET(DS_OK, 1); }
static void s_GetSpeakerConfig(void) { uint32_t p = A32(1); if (p) W32(p) = 4; /* DSSPEAKER_STEREO */ RET(DS_OK, 2); }
static void s_SetSpeakerConfig(void) { RET(DS_OK, 2); }

static const ff7_com_method ds_methods[] = {
    { "IDirectSound::QueryInterface", s_QueryInterface },
    { "IDirectSound::AddRef", s_AddRef },
    { "IDirectSound::Release", s_Release },
    { "IDirectSound::CreateSoundBuffer", s_CreateSoundBuffer },
    { "IDirectSound::GetCaps", s_GetCaps },
    { "IDirectSound::DuplicateSoundBuffer", s_DuplicateSoundBuffer },
    { "IDirectSound::SetCooperativeLevel", s_SetCooperativeLevel },
    { "IDirectSound::Compact", s_Compact },
    { "IDirectSound::GetSpeakerConfig", s_GetSpeakerConfig },
    { "IDirectSound::SetSpeakerConfig", s_SetSpeakerConfig },
    { "IDirectSound::Initialize", NULL },
};

/* ---- exports */
/* DirectSoundEnumerateA(cb, ctx): cb(GUID*, desc, module, ctx) once, for the default device. */
static void d_DirectSoundEnumerateA(void) {
    uint32_t cb = A32(0), ctx = A32(1);
    static uint32_t desc, mod;
    if (!desc) { desc = ff7_guest_strdup("Primary Sound Driver"); mod = ff7_guest_strdup(""); }
    if (cb) { uint32_t args[4] = { 0, desc, mod, ctx }; hle_call_guest(cb, 4, args); }
    RET(DS_OK, 2);
}

/* DirectSoundCreate(guid, ppDS, outer) */
static void d_DirectSoundCreate(void) {
    uint32_t out = A32(1);
    static uint32_t vtable;
    if (!out) RET(DSERR_INVALIDPARAM, 3);
    g_trace = getenv("FF7_TRACE_DSOUND") != NULL;
    if (mixer_start() != 0) { W32(out) = 0; RET(DSERR_NODRIVER, 3); }
    if (!vtable) vtable = ff7_com_vtable(ds_methods, (int)(sizeof ds_methods / sizeof ds_methods[0]));
    W32(out) = ff7_com_new(vtable, 4);
    fprintf(stderr, "[dsound] DirectSoundCreate -> 0x%08X\n", W32(out));
    RET(DS_OK, 3);
}

const win32hle_shim ff7_dsound[] = {
    { "DirectSoundEnumerateA", d_DirectSoundEnumerateA },
    { "DirectSoundCreate", d_DirectSoundCreate },
    { NULL, NULL }
};

/* The game is paused while the app has no surface (src/android/ff7_android_main.cpp) or no
 * focus (src/nx/nx_platform.c): stop the stream, or its looping buffers would keep sounding
 * while the device sleeps. On null/audren this stops every source, FFNx's SoLoud too. */
void ff7_dsound_suspend(int on) {
    if (!g_mixer_on) return;
    ff7_audio_out_pause(on);
}

/* ---- save states: the voice table is plain data (guest object and buffer addresses,
 * positions, flags), restored with the guest memory it refers to. ---- */
unsigned ff7_dsound_state_size(void) { return (unsigned)sizeof g_voices; }
void ff7_dsound_state_save(void *out) {
    pthread_mutex_lock(&g_lock);
    memcpy(out, g_voices, sizeof g_voices);
    pthread_mutex_unlock(&g_lock);
}
void ff7_dsound_state_restore(const void *in) {
    pthread_mutex_lock(&g_lock);
    memcpy(g_voices, in, sizeof g_voices);
    /* The vtable new buffers get is the state's, not the one this run made: the state's heap has
     * other data there when the two runs' heaps differ (GitHub #133). None: made on demand. */
    g_buf_vtable = 0;
    for (int i = 1; i < MAX_VOICES && !g_buf_vtable; i++)
        if (g_voices[i].obj) g_buf_vtable = W32(g_voices[i].obj);
    pthread_mutex_unlock(&g_lock);
}

void ff7_dsound_register(void) {
    ff7_com_register(buf_methods, (int)(sizeof buf_methods / sizeof buf_methods[0]));
}
