"""Hotkeys (upstream 2.0.57, #149): one click of a stick, one action.

The real pad code (src/host/ff7_pad_common.c), the real quick menu (quickmenu.h), FFNx's real shortcut mode (ff7r_shortcuts.h) and what
the hotkeys do with a press (hotkeys.h), run together as the game runs them: several reads of the pad in a frame, then the frame's work.
"""
import os
import shutil
import subprocess

import pytest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
INC = [os.path.join(ROOT, "src", *p) for p in (("host",), ("ffnx_port",), ("ffnx_port", "include"))]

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

MAIN = r"""
#include <cstdio>
#include <cstring>
#include <ctime>
#include <string>
#include <vector>
#include "guest_mem.h"
#include "ff7_pad_common.h"
#include "ff7_pad_capture.h"
#include "ff7_hotkeys.h"
#include "ff7r_shortcuts.h"
#include "quickmenu.h"
#include "hotkeys.h"
uint8_t g_mem[0x1000000];
static long long g_ms = 100000;
extern "C" int test_clock_gettime(clockid_t, struct timespec *ts) { ts->tv_sec = g_ms / 1000; ts->tv_nsec = g_ms % 1000 * 1000000; return 0; }
static int bad, g_inputs;
extern "C" { void ff7_bm_player_input(void) { g_inputs++; } unsigned short ff7_bm_pressed(void) { return 0; } }   // auto battle
#define CHECK(x) do { if (!(x)) { printf("FAIL line %d: %s\n", __LINE__, #x); bad++; } } while (0)

enum : unsigned short { L3 = 0x40, R3 = 0x80, MINUS = 0x20, PLUS = 0x10, BACK = 0x1000, R1 = 0x200 };
static const char *const k_name[FF7_HK_N] = { "speed", "slow", "battles", "enhance", "auto", "save", "load" };

static std::string g_did;                       // what was done, in order: "speed;save 3;"
static bool g_asks, g_filled = true;            // the question stands on the screen; the slot holds a state
static int g_slot = 3, g_asked;
static unsigned g_loads;                        // states applied
static void t_run(int a, int slot) { g_did += k_name[a]; if (slot) g_did += " " + std::to_string(slot); g_did += ";"; }
static int t_slot() { return g_slot; }
static bool t_filled(int) { return g_filled; }
static void t_ask(int) { g_asks = true; g_asked++; }
static void t_ask_end() { g_asks = false; }
static const ff7hk::Targets k_t = { t_run, t_slot, t_filled, t_ask, t_ask_end };
static ff7hk::Hotkeys g_hk(k_t);

static void none(int) {} static void no() {} static bool nob() { return false; }
static void cap(int on) { ff7_pad_capture(on); }
static const ff7qm::Targets k_m = { none, none, no, no, no, no, nob, none, cap, t_slot, no, nullptr };
static ff7qm::Menu g_menu(k_m);

static ff7r_shortcuts::Shortcuts g_ffnx;
static bool g_mode;                             // FFNx's shortcut mode
static ff7_pad_state g_hand;                    // what the player holds
static unsigned short g_seen, g_ever;           // what the game reads now; everything it has read
static int g_reads = 4, g_dt = 16;               // reads of the pad in a frame; its length in ms (5: sped up; 66: battles at "Original")

static void read() { ff7_pad_state st = g_hand; ff7_pad_finish(&st, 0); g_seen = st.buttons; g_ever |= g_seen; }
static void frame(int n = 1) {
    while (n--) {
        for (int i = 0; i < g_reads; i++) read();
        const auto s = g_ffnx.frame(g_seen, false, false, g_mode, g_ms);
        if (s.end_mode) g_mode = false;
        if (s.toggle_mode) g_mode = !g_mode;
        g_menu.frame(ff7_pad_menu_buttons(), ff7_pad_take_combo() != 0);
        g_hk.frame(ff7_pad_take_hotkeys(), g_menu.is_open(), g_loads, g_ms);
        g_ms += g_dt;
    }
}
static void click(unsigned short b, int n = 5) { g_hand.buttons = b; frame(n); g_hand.buttons = 0; frame(6); }
static std::string did() { std::string s = g_did; g_did.clear(); return s; }
// a player's setting: action = button, the rest off
static void set(int a, unsigned short l3, int b = -1) {
    unsigned short all = 0;
    for (int i = 0; i < FF7_HK_N; i++) { g_hk.button[i] = i == a ? l3 : i == b ? R3 : 0; all |= g_hk.button[i]; }
    ff7_pad_set_hotkeys(all);
}
static void fresh() { g_hand = {}; if (g_menu.is_open()) g_menu.close("test"); g_ms += 5000; frame(5); g_did.clear(); g_mode = false; g_ever = 0; g_asked = 0; g_asks = false; g_reads = 4; g_dt = 16; }

static void texts() {   // what a settings file says, and who gets a button
    int b = -1;
    CHECK(ff7_hk_parse("off", &b) && b == 0); CHECK(ff7_hk_parse("l3", &b) && b == L3); CHECK(ff7_hk_parse("r3", &b) && b == R3);
    for (const char *t : { "", "l", "l33", "zl", "3l", "r3 ", "\xFF\xFE", "64" }) { b = 7; CHECK(!ff7_hk_parse(t, &b) && b == 0); }
    const char *v[FF7_HK_N] = { nullptr, "r3", "banana", "off", "r3", "l3", "l3" };
    unsigned short btn[FF7_HK_N]; unsigned char why[FF7_HK_N];
    ff7_hk_resolve(v, btn, why);
    CHECK(btn[0] == 0 && btn[1] == R3 && btn[2] == 0 && btn[3] == 0 && btn[4] == 0 && btn[5] == L3 && btn[6] == 0);
    CHECK(why[0] == 0 && why[1] == 0 && why[2] == FF7_HK_UNKNOWN && why[3] == 0 && why[4] == FF7_HK_TAKEN && why[5] == 0 && why[6] == FF7_HK_TAKEN);
    for (int i = 0; i < FF7_HK_N; i++) for (int j = 0; j < i; j++) CHECK(strcmp(ff7_hk_key(i), ff7_hk_key(j)));
    CHECK(ff7_hk_action("hotkey_load") == FF7_HK_LOAD && ff7_hk_action("hotkey_notes") == -1 && ff7_hk_action("speed") == -1);
}

static long long g_t0;
static void until(int ms) { while (g_ms - g_t0 < ms) frame(); }   // so long after the click that began it
static void down(unsigned short b) { g_hand.buttons = b; }
static void begin(int reads, int dt) { fresh(); g_reads = reads; g_dt = dt; frame(20); did(); g_asked = 0; g_ever = 0; g_t0 = g_ms; }

// A stick that bounces, a double click and the time a player needs to read, at every length of a frame. The button is hidden all the while.
static void quick(int reads, int dt) {
    #define AT "(%d reads, %d ms a frame)", reads, dt
    const int was = bad;
    set(FF7_HK_SPEED, L3);
    // bounces on the press: from read to read, and from frame to frame
    begin(reads, dt); for (int i = 0; i < 6; i++) { down(i & 1 ? 0 : L3); read(); } down(L3); frame(20); CHECK(did() == "speed;");
    begin(reads, dt); down(L3); frame(); down(0); frame(); down(L3); frame(20); CHECK(did() == "speed;");
    // ... and on the release
    down(0); frame(); down(L3); frame(); down(0); frame(20); CHECK(did().empty());
    begin(reads, dt); down(L3); frame(20); CHECK(did() == "speed;");
    for (int i = 0; i < 6; i++) { down(i & 1 ? L3 : 0); read(); } down(0); frame(20); CHECK(did().empty() && g_ever == 0 && !g_mode);
    // two clicks 33 ms apart are one, two that begin 200 ms apart are two
    if (dt <= 16) { begin(reads, dt); down(L3); until(16); down(0); until(33); down(L3); frame(5); down(0); frame(20); CHECK(did() == "speed;"); }
    begin(reads, dt); down(L3); until(60); down(0); until(200); down(L3); frame(3); down(0); frame(20); CHECK(did() == "speed;speed;");

    // the question before a load: neither of them answers it
    set(FF7_HK_LOAD, L3);
    begin(reads, dt); down(L3); frame(); down(0); frame(); down(L3); frame(); down(0); until(1000); CHECK(did().empty() && g_asks && g_asked == 1);
    begin(reads, dt); down(L3); until(16); down(0); until(33); down(L3); frame(); down(0); until(1000); CHECK(did().empty() && g_asks && g_asked == 1);
    begin(reads, dt); down(L3); until(60); down(0); until(200); down(L3); until(260); down(0); until(500); CHECK(did().empty() && g_asks && g_asked == 1);
    // ... it stands, and the next click is the answer
    down(L3); frame(2); CHECK(did() == "load 3;" && !g_asks); down(0); frame(20);
    // ... and it does not live longer for the early click
    begin(reads, dt); down(L3); until(60); down(0); until(200); down(L3); until(260); down(0); until(2900); CHECK(g_asks); until(3000 + 3 * dt); CHECK(!g_asks);
    down(L3); frame(2); CHECK(did().empty() && g_asked == 2); down(0); frame(20);
    // the answer at 500 ms (at 66 ms a frame the frame after), just before 3 s, and after it
    begin(reads, dt); down(L3); until(60); down(0); until(500); down(L3); frame(2); CHECK(did() == "load 3;"); down(0); frame(20);
    begin(reads, dt); down(L3); until(60); down(0); until(2990 - 2 * dt); down(L3); frame(2); CHECK(did() == "load 3;"); down(0); frame(20);
    begin(reads, dt); down(L3); until(60); down(0); until(3010 + 2 * dt); down(L3); frame(2); CHECK(did().empty() && g_asked == 2); down(0); frame(20);
    // a frame that takes long right after the click: the time runs from when the question is there to be read
    begin(reads, dt); down(L3); frame(); down(0); g_ms += 900; frame(6); down(L3); frame(2);
    if (6 * dt < 390) CHECK(did().empty() && g_asks && g_asked == 1);
    CHECK(g_ever == 0 && !g_mode);
    if (bad != was) printf("  " AT), printf("\n");
}

// The picture goes on, the pad is read, but nobody takes the clicks (frames that do not pass the game's limiter)
static void old_clicks() {
    set(FF7_HK_SAVE, L3);
    for (int wait : { 300, 700 }) {
        begin(1, 16); down(L3); read(); down(0);
        for (int t = 0; t < wait; t += 16) { g_ms += 16; read(); }
        frame(5); CHECK(did() == (wait == 300 ? "save 3;" : ""));
        click(L3); CHECK(did() == "save 3;");   // the next one is as good as any
    }
}

int main() {
    texts();
    ff7_pad_set_combo(MINUS, PLUS);
    // nothing set: both sticks are the game's and FFNx's, and no press is kept
    fresh();
    click(R3); CHECK(g_ever == R3);
    click(L3, 1); CHECK(g_mode && (g_ever & L3) && did().empty() && ff7_pad_take_hotkeys() == 0);

    // already held when the game starts: no press until it was let go
    fresh();
    g_hand.buttons = L3; set(FF7_HK_SPEED, L3); frame(20); CHECK(did().empty() && !(g_seen & L3));
    g_hand.buttons = 0; frame(6); click(L3); CHECK(did() == "speed;");

    // each action, once per press: on the press, however long it is held and however often the pad is read
    for (int a = 0; a < FF7_HK_N; a++) for (int reads : { 1, 4 }) {
        g_filled = false;   // (the question before a load: below)
        set(a, L3); fresh(); g_reads = reads;
        const std::string want = std::string(k_name[a]) + (a >= FF7_HK_SAVE ? " 3;" : ";");
        g_hand.buttons = L3; frame(1); CHECK(did() == want);
        frame(200); g_hand.buttons = 0; frame(5); CHECK(did().empty());
        click(L3); click(L3); CHECK(did() == want + want);
    }
    // a press shorter than a frame, and two buttons in one frame
    g_filled = true;
    set(FF7_HK_SPEED, L3, FF7_HK_AUTO); fresh();
    g_hand.buttons = L3 | R3; read(); g_hand.buttons = 0; frame(3); CHECK(did() == "speed;auto;");

    // the button is hidden from the game and from FFNx's shortcut mode; the other one is as it was, and so is the rest of the pad
    set(FF7_HK_SPEED, L3); fresh();
    click(L3); CHECK(!g_mode && g_ever == 0); did();
    g_hand.buttons = L3 | R3 | R1; g_hand.lx = 5000; frame(2); CHECK(g_seen == (R3 | R1)); CHECK(did() == "speed;");
    set(-1, 0, FF7_HK_SPEED); fresh();
    click(R3); CHECK(g_ever == 0 && did() == "speed;");
    click(L3, 1); CHECK(g_mode && g_ever == L3 && did().empty());
    // it counts as the player's hand (auto battle waits)
    set(FF7_HK_AUTO, L3); fresh(); g_inputs = 0; click(L3); CHECK(g_inputs > 0 && did() == "auto;");

    // the quick menu: nothing while it is open, nor for a click held over its closing; also a click held since before it opened
    set(FF7_HK_SPEED, L3); fresh();
    click(MINUS); g_hand.buttons = MINUS; frame(2); g_hand.buttons = MINUS | PLUS; frame(2); g_hand.buttons = 0; frame(2);
    CHECK(g_menu.is_open()); click(L3); click(L3); CHECK(did().empty() && g_menu.is_open());
    g_hand.buttons = L3; frame(3); g_hand.buttons = L3 | BACK; frame(3); CHECK(!g_menu.is_open());
    g_hand.buttons = L3; frame(100); CHECK(did().empty()); g_hand.buttons = 0; frame(6); CHECK(did().empty());
    click(L3); CHECK(did() == "speed;");
    // ... clicked while the button that closed it is still down
    click(MINUS); g_hand.buttons = MINUS; frame(2); g_hand.buttons = MINUS | PLUS; frame(2); g_hand.buttons = 0; frame(2); g_hand.buttons = BACK; frame(2);
    CHECK(!g_menu.is_open()); g_hand.buttons = BACK | L3; frame(3); g_hand.buttons = L3; frame(3); g_hand.buttons = 0; frame(3); CHECK(did().empty());
    // ... pressed in the very frame in which the menu opens: the menu's
    g_hand.buttons = MINUS; frame(2); g_hand.buttons = MINUS | L3; read(); g_hand.buttons = MINUS | L3 | PLUS; frame(3); CHECK(g_menu.is_open() && did().empty());
    fresh();

    // a state was loaded: a click that is still down, or came in the same frame, is over
    g_hand.buttons = L3; frame(2); CHECK(did() == "speed;"); g_loads++; frame(50); CHECK(did().empty());
    g_hand.buttons = 0; frame(6); g_hand.buttons = L3; read(); g_loads++; frame(50); CHECK(did().empty());
    g_hand.buttons = 0; frame(6); click(L3); CHECK(did() == "speed;");

    // sleep or HOME: the pad is not read for a while, then a click is down. With the clock running on, and with one that stood still
    g_ms += 60000; g_hand.buttons = L3; frame(50); CHECK(did().empty()); g_hand.buttons = 0; frame(6); click(L3); CHECK(did() == "speed;");
    ff7_pad_hotkeys_rest(); g_hand.buttons = L3; frame(50); CHECK(did().empty()); g_hand.buttons = 0; frame(6); click(L3); CHECK(did() == "speed;");

    // loading: the first click asks, the second one within 3 s loads the slot asked about
    set(FF7_HK_LOAD, L3, FF7_HK_SAVE); fresh();
    click(L3); CHECK(did().empty() && g_asks && g_asked == 1); frame(25);
    g_hand.buttons = L3; frame(100); CHECK(did() == "load 3;" && !g_asks); g_hand.buttons = 0; frame(3);
    // ... too late; held is not a second click
    fresh(); g_hand.buttons = L3; frame(400); CHECK(did().empty() && !g_asks && g_asked == 1); g_hand.buttons = 0; frame(6);
    click(L3); CHECK(did().empty() && g_asks && g_asked == 2);
    // ... another slot was chosen meanwhile: asked again
    g_slot = 4; click(L3); CHECK(did().empty() && g_asked == 3); frame(25); click(L3); CHECK(did() == "load 4;"); g_slot = 3;
    // ... another hotkey, the quick menu or a load in between: it is over
    fresh(); click(L3); click(R3); CHECK(did() == "save 3;" && !g_asks); click(L3); CHECK(did().empty() && g_asked == 2);
    fresh(); click(L3); g_hand.buttons = MINUS; frame(2); g_hand.buttons = MINUS | PLUS; frame(2); CHECK(!g_asks); g_hand.buttons = 0; frame(6); click(BACK);
    CHECK(!g_menu.is_open()); click(L3); CHECK(did().empty() && g_asked == 2);
    fresh(); click(L3); g_loads++; frame(2); CHECK(!g_asks); click(L3); CHECK(did().empty() && g_asked == 2);
    // ... another note took the question's place on the screen: a click asks again
    fresh(); click(L3); g_hk.drop(); CHECK(!g_asks && !g_hk.asking()); click(L3); CHECK(did().empty() && g_asked == 2);
    // ... an empty slot: nothing to lose, the load says so itself
    fresh(); g_filled = false; click(L3); CHECK(did() == "load 3;" && g_asked == 0); g_filled = true;

    for (int reads : { 1, 4 }) for (int dt : { 5, 16, 33, 66 }) quick(reads, dt);
    old_clicks();

    if (!bad) printf("ok\n");
    return bad != 0;
}
"""


def test_hotkeys(tmp_path):
    cxx = os.environ.get("CXX") or shutil.which("clang++")
    if not cxx:
        pytest.skip("no clang++")
    (tmp_path / "guest_mem.h").write_text(GUEST)
    (tmp_path / "main.cpp").write_text(MAIN)
    flags = ["-O1", "-g", "-Wall", "-fsanitize=address,undefined", "-I", str(tmp_path)]
    for d in INC:
        flags += ["-I", d]
    pad, exe = str(tmp_path / "pad.o"), str(tmp_path / "t")
    subprocess.run([cxx, "-x", "c", "-std=gnu11", *flags, "-Dclock_gettime=test_clock_gettime", "-c",
                    os.path.join(ROOT, "src", "host", "ff7_pad_common.c"), "-o", pad], check=True)
    subprocess.run([cxx, "-std=c++20", *flags, str(tmp_path / "main.cpp"), pad, "-o", exe], check=True)
    r = subprocess.run([exe], capture_output=True, text=True)
    assert r.returncode == 0, r.stdout + r.stderr[-2000:]
