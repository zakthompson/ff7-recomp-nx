/* ff7_pad_common.h - what every platform layer does to a pad it has just read from its hardware:
 * the game's button mapping (Config > Controller > Customize), the save-state button combos,
 * confirm autofire, the launcher's injected presses and Customize's wait states. Android's
 * ff7_platform_pad_state and the Switch's call ff7_pad_finish; both read the game's memory
 * (FF7_PAD_MAP, 0xDC16B4) through G2H. */
#ifndef FF7_PAD_COMMON_H
#define FF7_PAD_COMMON_H
#include "ff7_boot.h"

#ifdef __cplusplus
extern "C" {
#endif

/* st: filled from the hardware. index: the pad (0..FF7_PAD_MAX-1; others are left alone).
 * Callers serialise calls for one index (Android holds its pad lock). */
#define FF7_PAD_MAX 4
void ff7_pad_finish(ff7_pad_state *st, int index);

/* Confirm autofire on/off (src/ffnx_port/boosters.cpp; any thread). */
void ff7_pad_set_autofire(int on);
/* Buttons the launcher / quick boot press for the player, in the game's default mapping
 * (0 = none; any thread). */
void ff7_pad_set_inject(unsigned short buttons);

#ifdef __cplusplus
}
#endif
#endif
