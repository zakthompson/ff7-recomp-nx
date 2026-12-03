/*
 * ff7_audio_out_mix.c - the sources the null and audren outputs pull (ff7_audio_out.h): open's
 * `mix` (the DirectSound mixer, ff7_dsound.c) and at most one added source (FFNx's SoLoud on its
 * null driver, patches/ffnx/nx-0005), summed per block; and the float to s16 conversion audren
 * plays. Sources are set from the game's threads and read on the output's thread: atomics.
 */
#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "ff7_audio_out_mix.h"

static _Atomic(ff7_audio_mix_fn) g_primary;
static _Atomic(ff7_audio_mix_fn) g_second;
static int g_second_heard;   /* output thread only */

/* the soft limiter: g_limiter is -1 until resolved (FF7_AUDIO_LIMITER at the first set_primary), then 0/1 */
static atomic_int g_limiter = -1;
static _Atomic(uint64_t (*)(void)) g_clock;
static unsigned g_lim_blocks;          /* engaged blocks since the last line (output thread only) */
static float g_lim_peak;               /* the peak of those blocks' sums (output thread only) */
static uint64_t g_lim_last_ms;         /* when a line was last marked due; 0 = none yet (output thread only) */
static int g_lim_due;                  /* a line is due: ff7_audio_mix_limiter_report says it (output thread only) */
static atomic_uint g_lim_lines;

#define LIM_KNEE 0.8f

float limiter_soft(float x) {
    const float a = fabsf(x);
    if (a <= LIM_KNEE) return x;
    const float y = LIM_KNEE + (1.0f - LIM_KNEE) * tanhf((a - LIM_KNEE) / (1.0f - LIM_KNEE));
    return x < 0 ? -y : y;
}

static uint64_t mono_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000u + (uint64_t)t.tv_nsec / 1000000u;
}

void ff7_audio_mix_limiter_enable(int on) { atomic_store(&g_limiter, on ? 1 : 0); }
unsigned ff7_audio_mix_limiter_log_count(void) { return atomic_load(&g_lim_lines); }
void ff7_audio_mix_set_clock(uint64_t (*now_ms)(void)) { atomic_store(&g_clock, now_ms); }

void ff7_audio_mix_reset_for_test(void) {
    atomic_store(&g_primary, NULL);
    atomic_store(&g_second, NULL);
    atomic_store(&g_limiter, -1);
    atomic_store(&g_clock, NULL);
    atomic_store(&g_lim_lines, 0);
    g_second_heard = 0; g_lim_blocks = 0; g_lim_peak = 0; g_lim_last_ms = 0; g_lim_due = 0;
}

void ff7_audio_mix_set_primary(ff7_audio_mix_fn mix) {
    atomic_store(&g_primary, mix);
    if (atomic_load(&g_limiter) < 0) {
        const char *e = getenv("FF7_AUDIO_LIMITER");
        const int on = !(e && e[0] == '0');
        atomic_store(&g_limiter, on);
        fprintf(stderr, "[audio] limiter: %s (soft limiter on the mixed sum: identity to +-%.1f, tanh above; FF7_AUDIO_LIMITER=0 disables)\n",
                on ? "on" : "OFF", (double)LIM_KNEE);
    }
}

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
    if (b) {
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
    if (atomic_load(&g_limiter) != 1) return;
    float peak = 0.0f;
    for (size_t i = 0; i < n; i++) {
        const float v = out[i], av = fabsf(v);
        if (av > LIM_KNEE) {
            if (av > peak) peak = av;
            out[i] = limiter_soft(v);
        }
    }
    if (peak == 0.0f) return;
    g_lim_blocks++;
    if (peak > g_lim_peak) g_lim_peak = peak;
    /* No logging here: the caller's lock may be held (audren's g_lock) and stderr is an fsynced SD write on the
     * console. Only mark a line due (at most one a second); ff7_audio_mix_limiter_report says it, lock released. */
    uint64_t (*clk)(void) = atomic_load(&g_clock);
    const uint64_t now = clk ? clk() : mono_ms();
    if (!g_lim_due && (g_lim_last_ms == 0 || now - g_lim_last_ms >= 1000)) {
        g_lim_last_ms = now ? now : 1;
        g_lim_due = 1;
    }
}

void ff7_audio_mix_limiter_report(void) {
    if (!g_lim_due) return;
    g_lim_due = 0;
    atomic_fetch_add(&g_lim_lines, 1);
    fprintf(stderr, "[audio] limiter engaged: sum peak %.2f over %u block(s) since the last line (at most one line a second)\n",
            (double)g_lim_peak, g_lim_blocks);
    g_lim_blocks = 0; g_lim_peak = 0.0f;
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
