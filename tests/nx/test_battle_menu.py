"""The battle menu's reading of the game (src/ffnx_port/battle_menu.cpp), compiled against a few of the game's variables.

Limits (upstream 2.0.65): the menu's record lists every Limit of the member's level; only the learned ones count.
"""
import os
import shutil
import subprocess

import pytest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SRC = [os.path.join(ROOT, "src", "ffnx_port", f) for f in ("battle_menu.cpp", "ff7_text_utf8.h")]

GUEST = r"""
#pragma once
#include <stdint.h>
extern
#ifdef __cplusplus
"C"
#endif
uint8_t g_mem[0x1000000];
#define G2H(va) ((void *)(g_mem + (uint32_t)(va)))
"""

COMMON = r"""
#pragma once
#include <cstdint>
#include <cstdio>
#include <cstring>
#include "guest_mem.h"
enum { MODE_FIELD, MODE_BATTLE };
template <class T> T *gva_ptr(uint32_t va) { return (T *)G2H(va); }
struct game_mode { uint32_t driver_mode; };
game_mode *getmode_cached();
#define ffnx_info(...) ((void)0)
struct character { uint8_t b[0x84]; };
struct savemap { character chars[9]; uint8_t party_members[4]; };
struct actor { int currentMP; };
struct battle_ai_context { actor actor_vars[10]; };
struct externals { savemap *savemap; battle_ai_context *battle_context; char *kernel_1to9_sections[9]; };
extern externals ff7_externals;
"""

LIMITS = r"""
#include "battle_menu.cpp"
extern "C" uint8_t g_mem[0x1000000];
uint8_t g_mem[0x1000000];
externals ff7_externals;
char *kernel2_sections[20];
uint32_t kernel2_section_counter;
static savemap g_save;
static game_mode g_mode = { MODE_BATTLE };
game_mode *getmode_cached() { return &g_mode; }
extern "C" void ff7_platform_pad_inject(unsigned short) {}
template <class T> void wr(uint32_t a, T v) { memcpy(g_mem + a, &v, sizeof v); }
static std::string list(int level, int known) {              // the names in the first member's Limit window: "A.C" with B left out
    uint8_t *c = g_save.chars[g_save.party_members[0]].b;
    c[0x0E] = level; c[0x22] = known & 255; c[0x23] = known >> 8;
    const std::string j = ff7_bm_json();
    std::string v;
    for (size_t p = j.find("\"items\":["); (p = j.find("\"n\":\"", p)) != std::string::npos; ) { p += 5; v += j[p] == '"' ? '.' : j[p]; }
    return v;
}
int main() {
    static char text[0x200];                                  // attack names: 0x80 "A", 0x81 "B", 0x82 "C"
    for (int i = 0; i < 0x83; i++) { const uint16_t off = i >= 0x80 ? 0x1F0 + 2 * (i - 0x80) : 0x1F1; memcpy(text + 2 * i, &off, 2); }
    const uint16_t n = 0x106; memcpy(text, &n, 2);
    memset(text + 0x1F0, 0xFF, 0x10);
    for (int i = 0; i < 3; i++) text[0x1F0 + 2 * i] = 'A' + i - 0x20;
    kernel2_sections[9] = text; kernel2_section_counter = 10;
    ff7_externals.savemap = &g_save;
    g_save.party_members[0] = 6;
    wr<int16_t>(k_state, 0x18); wr<uint8_t>(k_slot, 0);
    for (int i = 0; i < 8; i++) wr<uint8_t>(k_rec + 0xAC + i, i < 3 ? i : 0x7F);
    const struct { int level, known; const char *want; } k[] = {
        {1, 1, "A.."}, {1, 3, "AB."}, {1, 5, "A.C"}, {2, 1 | 1 << 3, "A.."}, {2, 7 | 3 << 3, "AB."}, {4, 1 | 1 << 9, "A.."},
        {1, 0, "ABC"}, {0, 1, "ABC"} };                       // nothing known of the character: the list as it is
    int bad = 0;
    for (auto &c : k) {
        const std::string got = list(c.level, c.known);
        if (got == c.want) continue;
        printf("FAIL level %d, learned 0x%03X: the window lists %s, not %s\n", c.level, c.known, got.c_str(), c.want);
        bad++;
    }
    if (!bad) printf("ok\n");
    return bad != 0;
}
"""


def run(tmp_path, main):
    cxx = os.environ.get("CXX") or shutil.which("clang++")
    if not cxx:
        pytest.skip("no clang++")
    for name, text in (("guest_mem.h", GUEST), ("common.h", COMMON), ("globals.h", ""), ("ff7.h", ""), ("log.h", ""), ("main.cpp", main)):
        (tmp_path / name).write_text(text)
    for f in SRC:
        shutil.copy(f, tmp_path)
    flags = ["-O1", "-g", "-w", "-fsanitize=address,undefined", "-I", str(tmp_path)]
    exe = tmp_path / "t"
    subprocess.run([cxx, "-std=c++20", *flags, str(tmp_path / "main.cpp"), "-o", str(exe)], check=True)
    r = subprocess.run([str(exe)], capture_output=True, text=True)
    assert r.returncode == 0, r.stdout + r.stderr[-2000:]
    return r


def test_only_learned_limits_are_listed(tmp_path):
    run(tmp_path, LIMITS)
