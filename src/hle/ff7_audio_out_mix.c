/*
 * ff7_audio_out_mix.c - the sources the null and audren outputs pull (ff7_audio_out.h): open's
 * `mix` (the DirectSound mixer, ff7_dsound.c) and at most one added source (FFNx's SoLoud on its
 * null driver, patches/ffnx/nx-0005), summed per block; and the float to s16 conversion audren
 * plays. Sources are set from the game's threads and read on the output's thread: atomics.
 */
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include "ff7_audio_out_mix.h"

static _Atomic(ff7_audio_mix_fn) g_primary;
static _Atomic(ff7_audio_mix_fn) g_second;
static int g_second_heard;   /* output thread only */

void ff7_audio_mix_set_primary(ff7_audio_mix_fn mix) { atomic_store(&g_primary, mix); }

int ff7_audio_out_add_source(ff7_audio_mix_fn mix) {
    if (!mix) { fprintf(stderr, "[audio] add_source: NULL source refused\n"); return -1; }
    ff7_audio_mix_fn none = NULL;
    if (!atomic_compare_exchange_strong(&g_second, &none, mix)) {
        fprintf(stderr, "[audio] add_source: refused, the output already has 2 sources (at most 2)\n");
        return -1;
    }
    fprintf(stderr, "[audio] add_source: second mix source added (summed with the DirectSound mix)\n");
    return 0;
}

void ff7_audio_mix_all(float *out, float *scratch, int frames) {
    const size_t n = 2 * (size_t)frames;
    const ff7_audio_mix_fn a = atomic_load(&g_primary), b = atomic_load(&g_second);
    if (a) a(out, frames);
    else memset(out, 0, sizeof(float) * n);
    if (!b) return;
    b(scratch, frames);
    int heard = 0;
    for (size_t i = 0; i < n; i++) {
        out[i] += scratch[i];
        heard |= scratch[i] != 0.0f;
    }
    if (heard && !g_second_heard) {
        g_second_heard = 1;
        fprintf(stderr, "[audio] mix: second source audible (its first non-silent block)\n");
    }
}

void ff7_audio_f32_to_s16(const float *in, int16_t *out, size_t n) {
    for (size_t i = 0; i < n; i++) {
        float v = in[i];
        if (v != v) v = 0.0f;                 /* NaN */
        else if (v > 1.0f) v = 1.0f;
        else if (v < -1.0f) v = -1.0f;
        out[i] = (int16_t)(v * 32767.0f);     /* truncates toward zero (M2-R7) */
    }
}
