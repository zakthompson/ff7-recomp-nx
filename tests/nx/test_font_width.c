/* test_font_width.c: the pure decisions of src/host/ff7_font_width.h (the built-in m/w/M/W width fix). */
#include <stdio.h>
#include "ff7_font_width.h"

static int fails;
#define CHECK(c) do { if (!(c)) { fails++; printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

int main(void) {
    /* the table is [0x99DDA8, +256): the four entries are at +0x4D 0x57 0x2D 0x37 */
    CHECK(FF7_FW_TABLE + ff7_fw_chars[0] == 0x99DDF5 && FF7_FW_TABLE + ff7_fw_chars[1] == 0x99DDFF);
    CHECK(FF7_FW_TABLE + ff7_fw_chars[2] == 0x99DDD5 && FF7_FW_TABLE + ff7_fw_chars[3] == 0x99DDDF);

    /* a mod write list: any write touching the table makes the fix step aside */
    struct { uint32_t va, n; int hit; } w[] = {
        { 0x99DDA8, 1, 1 }, { 0x99DDF5, 1, 1 }, { 0x99DEA7, 1, 1 },        /* first, middle, last byte */
        { 0x99DEA8, 1, 0 }, { 0x99DDA7, 1, 0 },                            /* just past, just before */
        { 0x99DDA0, 9, 1 }, { 0x99DDA0, 8, 0 },                            /* a write running into the table, one ending at it */
        { 0x99DE00, 4, 1 }, { 0x6CA3F9, 1, 0 }, { 0x401000, 4, 0 }, { 0x99DDA8, 0, 0 },
    };
    for (unsigned i = 0; i < sizeof w / sizeof w[0]; i++) {
        if (ff7_fw_overlaps(w[i].va, w[i].n) != w[i].hit) { fails++; printf("FAIL overlaps %u\n", i); }
    }
    int mod_writes = 0;
    for (unsigned i = 0; i < sizeof w / sizeof w[0]; i++) if (w[i].hit) mod_writes++;
    CHECK(ff7_fw_decide(NULL, 0) == FF7_FW_APPLY);
    CHECK(ff7_fw_decide("1", 0) == FF7_FW_APPLY);
    CHECK(ff7_fw_decide(NULL, 1) == FF7_FW_STEP_ASIDE);
    CHECK(ff7_fw_decide("", mod_writes) == FF7_FW_STEP_ASIDE);
    CHECK(ff7_fw_decide("0", 0) == FF7_FW_OFF_ENV);
    CHECK(ff7_fw_decide("0", 5) == FF7_FW_OFF_ENV);       /* the toggle wins and is the reason reported */

    const uint8_t zero[4] = {0, 0, 0, 0}, part[4] = {8, 0, 8, 8}, stock[4] = {8, 8, 8, 8}, ours[4] = {10, 10, 10, 10};
    const uint8_t other[4] = {9, 9, 9, 9}, mixed[4] = {10, 8, 10, 8};
    CHECK(ff7_fw_state(zero) == FF7_FW_NOT_LOADED && ff7_fw_state(part) == FF7_FW_NOT_LOADED);
    CHECK(ff7_fw_state(stock) == FF7_FW_READY);
    CHECK(ff7_fw_state(ours) == FF7_FW_DONE);
    CHECK(ff7_fw_state(other) == FF7_FW_UNEXPECTED && ff7_fw_state(mixed) == FF7_FW_UNEXPECTED);

    printf(fails ? "test_font_width: %d FAILED\n" : "test_font_width: all passed\n", fails);
    return fails ? 1 : 0;
}
