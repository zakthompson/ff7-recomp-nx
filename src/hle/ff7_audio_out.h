/*
 * ff7_audio_out.h - the audio output the DirectSound mixer (ff7_dsound.c) plays through.
 *
 * One stereo float stream. The backend owns the thread: it calls `mix` whenever it needs
 * `frames` frames (interleaved L/R, 2 * frames floats) and plays what it gets.
 *   (upstream's ff7_audio_out_aaudio.c, Android's AAudio output, is not in this fork)
 *   ff7_audio_out_audren.c  Switch 2 (audren through aud:u: 48 kHz s16 stereo, 4 x 480-frame wave
 *                           buffers, a feeder thread at priority 0x2B on core 2)
 *   ff7_audio_out_null.c    no device: a thread mixes every 10 ms into a discarded buffer, so
 *                           playback positions and looping advance as on a real device
 * cmake/ff7core.cmake picks one (FF7_AUDIO_OUT).
 *
 * A second source (null and audren only; ff7_audio_out_mix.c): FFNx's SoLoud, built with its null
 * driver (cmake/ffnx_audio.cmake FF7_SOLOUD_BACKEND=null), has no device of its own, so FFNx adds
 * its mixer here (patches/ffnx/nx-0005) and the backend sums it with the DirectSound mix. (Upstream's
 * Android build plays SoLoud through miniaudio and adds no source.)
 */
#ifndef FF7_AUDIO_OUT_H
#define FF7_AUDIO_OUT_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

typedef void (*ff7_audio_mix_fn)(float *stereo_out, int frames);
int  ff7_audio_out_open(int rate, ff7_audio_mix_fn mix);   /* 0 ok */
void ff7_audio_out_pause(int on);                          /* 1: stop calling mix (every source), 0: resume */

/* Null and audren: stop the output's thread and join it (no source is called after this returns),
 * then release the device. open registers it with atexit, so a normal exit tears the output down
 * before the static destructors (FFNx's SoLoud) and the console's heap restore run. Idempotent;
 * a later pause only records its flag. */
void ff7_audio_out_close(void);

/* A second stereo float source, mixed at the output's rate and summed with open's `mix` before
 * output. May come before or after open. At most 2 sources in all (open's and one added): 0 ok,
 * -1 beyond that (or a NULL source). Null and audren backends only. */
int  ff7_audio_out_add_source(ff7_audio_mix_fn mix);
/* float to s16: clamp to [-1,1], scale by 32767, truncate toward zero (0.5 -> 16383). NaN -> 0. */
void ff7_audio_f32_to_s16(const float *in, int16_t *out, size_t n);
/* The null backend's last mixed block (for tests): copies up to n frames, returns the frames
 * copied (0 before the first block). Null backend only. */
int  ff7_audio_out_null_last(float *stereo_out, int n);

#ifdef __cplusplus
}
#endif
#endif
