#include "nx_pad_map.h"
#include <string.h>

#define HB(n) (1ull << (n))

const uint8_t nx_button_map_hid_bit[NX_BUTTON_MAP_N] = { 0, 1, 2, 3, 6, 7, 8, 9, 11, 10 };

int nx_button_map_parse(const char *text, uint8_t map[NX_BUTTON_MAP_N])
{
    for (int i = 0; i < NX_BUTTON_MAP_N; i++) map[i] = (uint8_t)i;
    if (!text || strncmp(text, "map=", 4) != 0) return 0;
    const char *p = text + 4;
    uint8_t m[NX_BUTTON_MAP_N];
    unsigned seen = 0;
    for (int i = 0; i < NX_BUTTON_MAP_N; i++) {
        if (*p < '0' || *p > '9') return 0;
        unsigned v = 0;
        while (*p >= '0' && *p <= '9') { v = v * 10 + (unsigned)(*p++ - '0'); if (v > 99) return 0; }
        if (v >= NX_BUTTON_MAP_N || (seen & (1u << v))) return 0;
        seen |= 1u << v;
        m[i] = (uint8_t)v;
        if (i < NX_BUTTON_MAP_N - 1) { if (*p++ != ',') return 0; }
    }
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (*p) return 0;   /* more values than ten */
    memcpy(map, m, sizeof m);
    return 1;
}

uint64_t nx_pad_remap(uint64_t hid, const uint8_t map[NX_BUTTON_MAP_N])
{
    uint64_t mapped = 0, out;
    for (int i = 0; i < NX_BUTTON_MAP_N; i++) mapped |= HB(nx_button_map_hid_bit[i]);
    out = hid & ~mapped;
    for (int i = 0; i < NX_BUTTON_MAP_N; i++)
        if (hid & HB(nx_button_map_hid_bit[i])) out |= HB(nx_button_map_hid_bit[map[i]]);
    return out;
}

uint16_t nx_pad_to_xinput(uint64_t hid, int layout)
{
    uint16_t a = 0x2000, b = 0x1000, x = 0x8000, y = 0x4000;   /* Nintendo */
    if (layout == 1) { a = 0x1000; b = 0x2000; x = 0x4000; y = 0x8000; }
    uint16_t o = 0;
    if (hid & HB(0)) o |= a;        /* HidNpadButton_A */
    if (hid & HB(1)) o |= b;        /* B */
    if (hid & HB(2)) o |= x;        /* X */
    if (hid & HB(3)) o |= y;        /* Y */
    if (hid & HB(4)) o |= 0x40;     /* StickL click */
    if (hid & HB(5)) o |= 0x80;     /* StickR click */
    if (hid & HB(6)) o |= 0x100;    /* L */
    if (hid & HB(7)) o |= 0x200;    /* R */
    if (hid & HB(10)) o |= 0x10;    /* Plus (Start) */
    if (hid & HB(11)) o |= 0x20;    /* Minus (Back) */
    if (hid & HB(13)) o |= 0x1;     /* Up */
    if (hid & HB(15)) o |= 0x2;     /* Down */
    if (hid & HB(12)) o |= 0x4;     /* Left */
    if (hid & HB(14)) o |= 0x8;     /* Right */
    return o;
}

uint8_t nx_trigger_to_xinput(uint64_t hid, int right)
{
    return (hid & HB(right ? 9 : 8)) ? 255 : 0;
}

static int16_t clamp16(int32_t v)
{
    return (int16_t)(v > 32767 ? 32767 : v < -32767 ? -32767 : v);
}

void nx_stick_to_xinput(int32_t x, int32_t y, int16_t *lx, int16_t *ly)
{
    *lx = clamp16(x);
    *ly = clamp16(y);
}

uint8_t nx_hid_key_to_dik(unsigned k)
{
    static const uint8_t letters[26] = {   /* HID a..z */
        0x1E, 0x30, 0x2E, 0x20, 0x12, 0x21, 0x22, 0x23, 0x17, 0x24, 0x25, 0x26, 0x32,
        0x31, 0x18, 0x19, 0x10, 0x13, 0x1F, 0x14, 0x16, 0x2F, 0x11, 0x2D, 0x15, 0x2C };
    if (k >= 4 && k <= 29) return letters[k - 4];
    if (k >= 30 && k <= 39) return (uint8_t)(0x02 + (k - 30));   /* 1..9, 0 */
    if (k >= 58 && k <= 67) return (uint8_t)(0x3B + (k - 58));   /* F1..F10 */
    switch (k) {
    case 40: return 0x1C;   /* Return */
    case 41: return 0x01;   /* Escape */
    case 42: return 0x0E;   /* Backspace */
    case 43: return 0x0F;   /* Tab */
    case 44: return 0x39;   /* Space */
    case 68: return 0x57;   /* F11 */
    case 69: return 0x58;   /* F12 */
    case 79: return 0xCD;   /* Right */
    case 80: return 0xCB;   /* Left */
    case 81: return 0xD0;   /* Down */
    case 82: return 0xC8;   /* Up */
    case 224: return 0x1D;  /* Left Ctrl */
    case 225: return 0x2A;  /* Left Shift */
    case 226: return 0x38;  /* Left Alt */
    case 228: return 0x9D;  /* Right Ctrl */
    case 229: return 0x36;  /* Right Shift */
    case 230: return 0xB8;  /* Right Alt */
    default: return 0;
    }
}
