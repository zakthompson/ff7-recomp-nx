/* ff7_pad_common.h - what every platform layer does to a pad it has just read from its hardware:
 * the game's button mapping (Config > Controller > Customize), the save-state button combos,
 * confirm autofire, the launcher's injected presses, Customize's wait states and the quick
 * menu's hold on the pad. Android's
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

/* The in-game quick menu's hold on pad 0 (src/ffnx_port/quickmenu.cpp, M3 Task 11; the steps are
 * src/host/ff7_pad_capture.h). Any thread. Android never sets a combo, so nothing here changes it.
 * set_combo: hold `hold`, then press `press` opens the menu (press 0: no combo, the default).
 * capture(1): the game reads nothing from pad 0 (or any pad); capture(0): nothing until every
 * button and trigger is up, then the pad is the game's again.
 * captured: 1 while the game reads nothing (open, or waiting for the release).
 * take_combo: 1 once after the combo opened the capture (the menu then opens).
 * menu_buttons: pad 0's buttons at the last read, as the menu sees them: the player's and the
 * injected ones in the game's default meaning, never masked. */
void ff7_pad_set_combo(unsigned short hold, unsigned short press);
void ff7_pad_capture(int on);
int ff7_pad_captured(void);
int ff7_pad_take_combo(void);
unsigned short ff7_pad_menu_buttons(void);

/* Hotkeys (src/host/ff7_hotkeys.h; quickmenu.cpp sets them and acts on the clicks). Any thread. None set (the default): the pad's way
 * is what it was. Of what the hardware says on pad 0 `buttons` no longer reach the game; a click is kept until it is taken.
 * rest: clicks not taken are forgotten, and what is down at the next read is no click (a loaded state, back from sleep or HOME). */
void ff7_pad_set_hotkeys(unsigned short buttons);
unsigned short ff7_pad_take_hotkeys(void);
void ff7_pad_hotkeys_rest(void);

#ifdef __cplusplus
}
#endif
#endif
