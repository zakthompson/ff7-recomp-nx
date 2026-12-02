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
 * source's block. Silence when there is no source. The sum is not clamped (the s16 conversion
 * clamps). Called on the backend's thread. */
void ff7_audio_mix_all(float *out, float *scratch, int frames);

#endif
