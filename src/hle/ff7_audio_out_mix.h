/*
 * ff7_audio_out_mix.h - for the backends that pull their sources themselves (null, audren): the
 * source table behind ff7_audio_out_open's `mix` and ff7_audio_out_add_source (ff7_audio_out_mix.c).
 */
#ifndef FF7_AUDIO_OUT_MIX_H
#define FF7_AUDIO_OUT_MIX_H
#include "ff7_audio_out.h"

/* open's `mix`: the first source. */
void ff7_audio_mix_set_primary(ff7_audio_mix_fn mix);
/* Every source into `out` (2 * frames floats), summed; `scratch` (as large) holds the second
 * source's block. Silence when there is no source. The sum goes through the soft limiter
 * (limiter_soft; FF7_AUDIO_LIMITER=0 turns it off, then the sum is plain and the s16 conversion
 * clamps). Called on the backend's thread: no allocation, no lock. */
void ff7_audio_mix_all(float *out, float *scratch, int frames);

/* The limiter's curve: the identity up to +-0.8, then 0.8 + 0.2 * tanh((|x| - 0.8) / 0.2) with
 * the sign of x. Odd, monotonic, continuous with slope 1 at 0.8, and below 1.0 for any sane
 * input (two sources at 0.7 sum to 1.4 and come out at 0.999). */
float limiter_soft(float x);

/* The limiter's state: FF7_AUDIO_LIMITER (0 = off, default on) is read at ff7_audio_mix_set_primary
 * and logged once. ff7_audio_mix_limiter_enable overrides it (tests). When a block engages the
 * limiter a line becomes due and ff7_audio_mix_limiter_report logs it, at most once a second (the sum's peak and the blocks since the last
 * line); ff7_audio_mix_limiter_log_count is how many lines were said. ff7_audio_mix_set_clock
 * replaces the monotonic millisecond clock the rate limit reads (NULL restores it). */
/* ff7_audio_mix_all only records that the limiter engaged; the output thread calls this after it has released any
 * lock it holds around the mix (audren's g_lock) and prints the line if one is due (no-op otherwise). */
void ff7_audio_mix_limiter_report(void);
void ff7_audio_mix_limiter_enable(int on);
unsigned ff7_audio_mix_limiter_log_count(void);
void ff7_audio_mix_set_clock(uint64_t (*now_ms)(void));
/* Tests: no sources, limiter state and counters as at start. Not for the output thread's running. */
void ff7_audio_mix_reset_for_test(void);

#endif
