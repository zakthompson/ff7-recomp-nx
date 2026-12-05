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

/* The button map (M4b-R12), in ButtonMap.java's NAMES order A B X Y L R ZL ZR Minus Plus. nx_button_map_hid_bit[i] is
 * the HID bit of button i: {0,1,2,3,6,7,8,9,11,10}. */
#define NX_BUTTON_MAP_N 10
extern const uint8_t nx_button_map_hid_bit[NX_BUTTON_MAP_N];

/* "map=a,b,...,j" (ten distinct values 0-9; the rule is ButtonMap.read, :14-29): 1 and map filled. Anything else
 * (NULL, nine values, a 10, a repeat): 0 and map is the identity. */
int nx_button_map_parse(const char *text, uint8_t map[NX_BUTTON_MAP_N]);

/* The HID word with the mapped buttons moved: physical button i acts as button map[i]. Every other bit (the stick
 * clicks, the D-pad) passes through. */
uint64_t nx_pad_remap(uint64_t hid, const uint8_t map[NX_BUTTON_MAP_N]);

#ifdef __cplusplus
}
#endif
#endif
