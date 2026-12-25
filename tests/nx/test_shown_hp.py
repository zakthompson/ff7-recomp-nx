"""rumble.cpp and the HP a battle shows (upstream 2.0.53, #142): the record keeps 16 bits, an enemy can have more.

The whole of src/ffnx_port/rumble.cpp, compiled against a battle of a few variables: hits on an enemy of 88000 HP rumble once each,
when their number comes up, also where the 16 bits wrap; and shown_hp itself, for a hit and for a heal that waits to be shown.
"""
import os
import shutil
import subprocess

import pytest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
RUMBLE = os.path.join(ROOT, "src", "ffnx_port", "rumble.cpp")

COMMON = r"""
#pragma once
#include <cstdint>
#include <cstring>
enum { MODE_FIELD, MODE_BATTLE };
extern uint8_t g_mem[0x2000];
template <class T> T *gva_ptr(uint32_t va) { return reinterpret_cast<T *>(g_mem + (va - 0x9A8B14)); }
template <class T> struct gptr { T *p; T *get() const { return p; } explicit operator bool() const { return p; } T *operator->() const { return p; } };
struct shake { int do_shake, shake_amplitude; };
struct ff7_modules_global_object { shake shake_bg_x, shake_bg_y; };
struct actor { int currentHP, maxHP; };
struct battle_ai_context { actor actor_vars[10]; };
struct effect60_data { short field_E, field_10; };
struct externals {
    gptr<ff7_modules_global_object> *field_global_object_ptr;
    battle_ai_context *battle_context;
    uint32_t effect60_array_fn[60], display_battle_damage_5BB410;
    effect60_data effect60_array_data[60];
};
extern externals ff7_externals;
"""

MAIN = r"""
#include "rumble.cpp"
#include <cstdlib>
#include <thread>
uint8_t g_mem[0x2000];
externals ff7_externals;
static battle_ai_context g_bc;
static int g_pulses;
extern "C" void ff7_platform_rumble(int amp, int) { if (amp) g_pulses++; }
static void show(int i, int hp) { uint16_t v = (uint16_t)hp; memcpy(g_mem + 0x38 + 0x44 * i, &v, 2); }
static int frame() { const int was = g_pulses; g_until = clk::time_point(); ff7_rumble_frame(MODE_BATTLE); return g_pulses - was; }
#define CHECK(x) do { if (!(x)) { printf("FAIL line %d: %s\n", __LINE__, #x); bad++; } } while (0)
int main() {
    int bad = 0;
#ifdef VALUES
    const int hp = 88000 - 4546, max = 88000;
    show(4, 88000); CHECK(shown_hp(4, hp, max) == 88000);              // a hit waits for its number
    show(4, hp); CHECK(shown_hp(4, hp, max) == hp);
    show(4, hp - 3000); CHECK(shown_hp(4, hp, max) == hp - 3000);      // a heal waits for its number
    show(4, 65536 + 200); CHECK(shown_hp(4, 65536 - 300, max) == 65536 + 200);   // over the 16 bits' edge, both ways
    show(4, 65536 - 300); CHECK(shown_hp(4, 65536 + 200, max) == 65536 - 300);
    show(4, 9999); CHECK(shown_hp(4, 0, max) == 9999);
    show(4, 0); CHECK(shown_hp(4, 0, max) == 0);
    show(4, 1234); CHECK(shown_hp(4, 1000, 65535) == 1234);            // 16 bits hold it: as the record says
    show(4, 88000 & 0xFFFF); CHECK(shown_hp(4, 88000, 88000) == 88000);
    show(4, 100); CHECK(shown_hp(4, 88000, 88000) == 88000);           // more than it can have: its own HP
#else
    ff7_externals.battle_context = &g_bc;
    ff7_externals.display_battle_damage_5BB410 = 0x5BB410;
    int hp = 88000;
    g_bc.actor_vars[4] = {hp, 88000};
    show(4, hp);
    ff7_rumble_set_level(2);
    frame();
    std::this_thread::sleep_for(std::chrono::milliseconds(1050));      // a battle's first second is only watched
    CHECK(frame() == 0);
    for (int k = 0; k < 9; k++) {                                      // down to nothing, once over the edge of the 16 bits
        const int lost = k == 8 ? hp : 9900;
        hp -= lost;
        g_bc.actor_vars[4].currentHP = hp;
        CHECK(frame() == 0);                                           // the action took it, nothing to see yet
        ff7_externals.effect60_array_fn[k] = 0x5BB410;
        ff7_externals.effect60_array_data[k] = {(short)lost, 4};
        CHECK(frame() == 1);                                           // its number comes up
        CHECK(frame() == 0);
        show(4, hp);
        CHECK(frame() == 0);                                           // the shown HP follows: the same hit
    }
#endif
    if (!bad) printf("ok\n");
    return bad != 0;
}
"""


def run(tmp_path, *flags):
    cc = os.environ.get("CXX") or shutil.which("clang++")
    if not cc:
        pytest.skip("no clang++")
    (tmp_path / "common.h").write_text(COMMON)
    (tmp_path / "globals.h").write_text("")
    (tmp_path / "ff7.h").write_text("")
    (tmp_path / "main.cpp").write_text(MAIN)
    shutil.copy(RUMBLE, tmp_path / "rumble.cpp")
    exe = tmp_path / "t"
    subprocess.run([cc, "-std=c++20", "-O1", "-g", "-w", *flags, "-fsanitize=address,undefined", "-I", str(tmp_path),
                    str(tmp_path / "main.cpp"), "-o", str(exe)], check=True)
    r = subprocess.run([str(exe)], capture_output=True, text=True)
    assert r.returncode == 0, r.stdout + r.stderr[-2000:]


def test_hits_on_88000_hp(tmp_path):
    run(tmp_path)


def test_shown_hp(tmp_path):
    run(tmp_path, "-DVALUES")
