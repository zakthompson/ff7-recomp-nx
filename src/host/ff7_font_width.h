/*
 * ff7_font_width.h - the built-in letter-width fix (pure decisions; the writes are in ff7_hext.cpp).
 *
 * FF7 fills its glyph width table (guest 0x99DDA8, one byte per character code) from
 * lang-en/kernel/window.bin. The widths for m, w, M and W are 8, but those glyphs ink wider,
 * so the next letter is overdrawn ("newcom3r", "Tim3"). Advance is width*2 in the field (_l fonts)
 * and trunc(width*5/3) in the menu (_h fonts): width 10 fits both. The four values are ours, not
 * game data. FF7_FONT_WIDTH_FIX=0 turns it off; a mod whose hext writes into the table (the UI
 * mods do) keeps it: the fix steps aside.
 */
#ifndef FF7_FONT_WIDTH_H
#define FF7_FONT_WIDTH_H
#include <stdint.h>

#define FF7_FW_TABLE 0x99DDA8u
#define FF7_FW_TABLE_LEN 256u
#define FF7_FW_OLD 8
#define FF7_FW_NEW 0x0A

static const unsigned char ff7_fw_chars[4] = { 0x4D, 0x57, 0x2D, 0x37 };   /* m w M W */

/* does a write of n bytes at va touch the width table? */
static inline int ff7_fw_overlaps(uint32_t va, uint32_t n) {
    return n && (uint64_t)va < (uint64_t)FF7_FW_TABLE + FF7_FW_TABLE_LEN && (uint64_t)va + n > FF7_FW_TABLE;
}

enum { FF7_FW_APPLY = 0, FF7_FW_OFF_ENV = 1, FF7_FW_STEP_ASIDE = 2 };
/* env: the FF7_FONT_WIDTH_FIX value (NULL when unset); mod_writes: how many hext writes of enabled mods touch the table */
static inline int ff7_fw_decide(const char *env, int mod_writes) {
    if (env && env[0] == '0') return FF7_FW_OFF_ENV;
    return mod_writes > 0 ? FF7_FW_STEP_ASIDE : FF7_FW_APPLY;
}

enum { FF7_FW_NOT_LOADED = 0, FF7_FW_READY = 1, FF7_FW_DONE = 2, FF7_FW_UNEXPECTED = 3 };
/* the four entries as they are now (m w M W): not filled yet (any 0), the stock 8s (ready to patch),
 * already ours, or something else (another font table: left alone) */
static inline int ff7_fw_state(const uint8_t cur[4]) {
    int zero = 0, old = 0, nw = 0;
    for (int i = 0; i < 4; i++) { zero += cur[i] == 0; old += cur[i] == FF7_FW_OLD; nw += cur[i] == FF7_FW_NEW; }
    if (zero) return FF7_FW_NOT_LOADED;
    if (old == 4) return FF7_FW_READY;
    if (nw == 4) return FF7_FW_DONE;
    return FF7_FW_UNEXPECTED;
}
#endif
