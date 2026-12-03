/* nx HD rumble: the pure mapping and deadline logic (tested on the Mac by tools/test_nx_pure.sh; the HID calls are in
 * nx_platform.c). Under libnx HidVibrationValue is libnx's; on the Mac a local struct with the same field names. */
#ifndef NX_RUMBLE_H
#define NX_RUMBLE_H
#include <stdint.h>
#ifdef __SWITCH__
#include <switch.h>
#else
typedef struct HidVibrationValue {
    float amp_low;    /* low band amplitude, 1.0 is the maximum */
    float freq_low;   /* Hz */
    float amp_high;
    float freq_high;
} HidVibrationValue;
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define NX_RUMBLE_FREQ_LOW  160.0f   /* libnx's neutral frequencies */
#define NX_RUMBLE_FREQ_HIGH 320.0f

/* ff7_platform_rumble's amplitude (0..255, clamped; 0 is neutral) to equal low and high band amplitudes at 160 and 320 Hz. */
void nx_rumble_map(int amplitude, HidVibrationValue *out);

/* ff7_platform_pad_rumble's XInput motors (0..65535): left is the low band, right the high band. */
void nx_rumble_map_pad(unsigned short left, unsigned short right, HidVibrationValue *out);

/* The deadline in microseconds for a rumble of `ms` started at now_us; 0 (none: held until the next call) when ms <= 0. */
uint64_t nx_rumble_deadline(uint64_t now_us, int ms);

/* 1 when a deadline is set (non-zero) and now_us has reached it. */
int nx_rumble_due(uint64_t now_us, uint64_t deadline_us);

/* What is out on the pad: the value, whether it is non-neutral, and its deadline (0: none). */
typedef struct nx_rumble_state {
    HidVibrationValue cur;
    int active;
    uint64_t deadline_us;
} nx_rumble_state;

/* Neutral: value 0 at 160/320 Hz, inactive, no deadline. */
void nx_rumble_state_neutral(nx_rumble_state *st);

/* After the handles were re-initialised (pad style or id changed): `st` (already neutral) takes `saved` back when it
 * was active, deadline included, so a timed rumble still ends. Returns 1 when one carried over. */
int nx_rumble_state_carry(nx_rumble_state *st, const nx_rumble_state *saved);

/* The Horizon side (nx_platform.c; PROVISIONAL until console check Q-M3-8):
 * nx_rumble_tick: once a frame (ff7_platform_frame_window) and from nx_main's pump (the fallback while the game thread
 * is parked): re-initialises the handles when the pad's style changed and stops a rumble whose deadline passed.
 * nx_rumble_neutral: neutral output at once (focus park, teardown); `why` is for the log. */
void nx_rumble_tick(void);
void nx_rumble_neutral(const char *why);

#ifdef __cplusplus
}
#endif
#endif
