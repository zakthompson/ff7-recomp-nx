/* nx pad and keyboard mapping (pure: no Horizon includes; tools/test_nx_pure.sh builds it on the Mac).
 * HID bits are libnx's HidNpadButton_* values, XInput bits are XINPUT_GAMEPAD_*. */
#ifndef NX_PAD_MAP_H
#define NX_PAD_MAP_H
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The face and system buttons of HID button bits (ZL/ZR are not here: nx_trigger_to_xinput). layout 0: Nintendo
 * (A is the right-hand button and confirms, the default); layout 1: Xbox positions (A and B, X and Y swapped). */
uint16_t nx_pad_to_xinput(uint64_t hid, int layout);

/* ZL/ZR as XInput's 0..255 triggers: 0 or 255. *lt is ZL's, *rt is ZR's. */
uint8_t nx_trigger_to_xinput(uint64_t hid, int right);

/* HID's +-32767 stick to XInput's: y stays up-positive (HID's already is), values clamp to +-32767. */
void nx_stick_to_xinput(int32_t x, int32_t y, int16_t *lx, int16_t *ly);

/* A HID keyboard usage id (HidKeyboardKey_*, 0..255) to the DirectInput scan code (DIK_*), 0 if none. */
uint8_t nx_hid_key_to_dik(unsigned hid_key);

#ifdef __cplusplus
}
#endif
#endif
