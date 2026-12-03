/* nx_rumble.c - the pure HD rumble mapping and deadline logic (no Horizon calls; see nx_rumble.h). */
#include "nx_rumble.h"

static float clamp01(float v) { return v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v; }

static void fill(HidVibrationValue *out, float low, float high)
{
    out->amp_low = clamp01(low);
    out->freq_low = NX_RUMBLE_FREQ_LOW;
    out->amp_high = clamp01(high);
    out->freq_high = NX_RUMBLE_FREQ_HIGH;
}

void nx_rumble_map(int amplitude, HidVibrationValue *out)
{
    const int a = amplitude < 0 ? 0 : amplitude > 255 ? 255 : amplitude;
    fill(out, (float)a / 255.0f, (float)a / 255.0f);
}

void nx_rumble_map_pad(unsigned short left, unsigned short right, HidVibrationValue *out)
{
    fill(out, (float)left / 65535.0f, (float)right / 65535.0f);
}

uint64_t nx_rumble_deadline(uint64_t now_us, int ms)
{
    return ms > 0 ? now_us + (uint64_t)ms * 1000u : 0;
}

int nx_rumble_due(uint64_t now_us, uint64_t deadline_us)
{
    return deadline_us != 0 && now_us >= deadline_us;
}

void nx_rumble_state_neutral(nx_rumble_state *st)
{
    nx_rumble_map(0, &st->cur);
    st->active = 0;
    st->deadline_us = 0;
}

int nx_rumble_state_carry(nx_rumble_state *st, const nx_rumble_state *saved)
{
    if (!saved->active) return 0;
    *st = *saved;
    return 1;
}
