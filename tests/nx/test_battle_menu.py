"""The battle menu's reading and steering (src/ffnx_port/battle_menu.cpp), compiled against a few of the game's variables.

Limits (upstream 2.0.65): the menu's record lists every Limit of the member's level; only the learned ones count.
Auto battle (upstream 2.0.72, #161), with the pad's read (src/host/ff7_pad_common.c): the small battle menu below keeps its state where
the game does and takes the pad as the game does. The player's hand and an injected press (the launcher's) are told apart.
"""
import os
import shutil
import subprocess

import pytest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SRC = [os.path.join(ROOT, "src", *p) for p in (("ffnx_port", "battle_menu.cpp"), ("ffnx_port", "ff7_text_utf8.h"),
       ("host", "ff7_pad_common.c"), ("host", "ff7_pad_common.h"), ("host", "ff7_pad_remap.h"), ("host", "ff7_pad_capture.h"), ("host", "ff7_hotkeys.h"),
       ("host", "ff7_boot.h"), ("host", "ff7_savestate.h"))]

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
extern "C" unsigned ff7_savestate_loads_applied(void) { return 0; }
extern "C" int ff7_pad_captured(void) { return 0; }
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

AUTO = r"""
#include <chrono>
static long long g_ms = 100000;
namespace std { namespace chrono { struct test_clock {
    using duration = milliseconds; using rep = duration::rep; using period = duration::period; using time_point = chrono::time_point<test_clock>;
    static constexpr bool is_steady = true;
    static time_point now() { return time_point(milliseconds(g_ms)); } }; } }
#define steady_clock test_clock
#include "battle_menu.cpp"
#include <functional>
extern "C" uint8_t g_mem[0x1000000];
uint8_t g_mem[0x1000000];
externals ff7_externals;
char *kernel2_sections[20];
uint32_t kernel2_section_counter;
static savemap g_save;
static game_mode g_mode = { MODE_BATTLE };
static unsigned g_loads;
static int bad;
game_mode *getmode_cached() { return &g_mode; }
extern "C" unsigned ff7_savestate_loads_applied(void) { return g_loads; }
extern "C" void ff7_platform_pad_inject(unsigned short b) { ff7_pad_set_inject(b); }
#define CHECK(x) do { if (!(x)) { printf("FAIL line %d: %s\n", __LINE__, #x); bad++; } } while (0)
template <class T> void wr(uint32_t a, T v) { memcpy(g_mem + a, &v, sizeof v); }

// ---- the menu ----
enum { NOBODY = -1, TARGET = 0, COMMANDS = 1, MAGIC = 6, LIMITS = 0x18, REELS = 0x0A };
static ff7_pad_state g_hand;                    // what the player holds
static unsigned short g_seen, g_prev;           // what the game reads: now, at the last read
static int g_reads = 1, g_held;                 // reads of the pad a frame ("Original": 4); for how many the same buttons are down
static int g_aims = 0x37, g_clock, g_comes = -1;   // who can be aimed at; the battle's time ("Wait": it stands in the lists and at a target); when enemies come
static int g_command = -1, g_limit = -1, g_target = -1, g_reels, g_actions, g_deaf;
static std::vector<int> g_who, g_targets;
static int state() { return rd<int16_t>(k_state); }
static uint32_t rec(int s) { return k_rec + k_rec_stride * s; }
static uint32_t cur(int s, uint32_t block) { return k_cur + k_cur_stride * s + block; }
static void open(int st) { wr<int16_t>(k_state, st); }
static void turn(int slot) { wr<uint8_t>(k_slot, slot); wr<uint32_t>(cur(slot, 0), 0); wr<uint32_t>(cur(slot, 0) + 4, 0); open(COMMANDS); }
static int g_first_target = 4, g_mode_of = 0, g_flags = 2;
// Who can be aimed at, as the game sees to it every frame: a hand on nobody goes to an enemy, or to the party if there is none.
static void see() {
    wr<uint16_t>(0x9A889A, g_aims); wr<uint16_t>(k_tgt_mask, g_aims);
    const int at = rd<uint8_t>(k_tgt_actor);
    if (g_mode_of & 3 || (g_aims >> at) & 1) return;
    for (int a : {4, 5, 6, 7, 8, 9, 0, 1, 2}) if ((g_aims >> a) & 1) { wr<uint8_t>(k_tgt_actor, a); return; }
}
static void aim() { wr<uint8_t>(k_tgt_actor, g_first_target); wr<uint8_t>(k_tgt_mode, g_mode_of); wr<uint16_t>(k_tgt_flags, g_flags); open(TARGET); see(); }
static void act() { g_who.push_back(rd<uint8_t>(k_slot)); g_targets.push_back(rd<uint8_t>(k_tgt_actor)); g_actions++; open(NOBODY); }
static void read_pad() { ff7_pad_state st = g_hand; ff7_pad_finish(&st, 0); g_seen = st.buttons; }
static void game() {
    read_pad();
    g_held = g_seen && g_seen == g_prev ? g_held + 1 : 0;
    const unsigned short in = g_held >= 12 && g_held % 3 == 0 ? g_seen : g_seen & ~g_prev;   // held for 200 ms: it repeats
    g_prev = g_seen;
    if (state() == COMMANDS || state() == NOBODY) g_clock++;
    if (g_comes >= 0 && g_clock >= g_comes) { g_aims |= 0x30; g_comes = -1; }
    see();
    if (g_deaf > 0) { g_deaf--; return; }       // an attack plays: presses are ignored
    const int s = rd<uint8_t>(k_slot), dx = (in & PAD_RIGHT ? 1 : 0) - (in & PAD_LEFT ? 1 : 0), dy = (in & PAD_DOWN ? 1 : 0) - (in & PAD_UP ? 1 : 0);
    switch (state()) {
    case COMMANDS: {
        const uint32_t c = cur(s, 0);
        const int col = rd<uint32_t>(c) + dx, row = rd<uint32_t>(c + 4) + dy;
        if (col >= 0 && col < 4 && row >= 0 && row < 4) { wr<uint32_t>(c, col); wr<uint32_t>(c + 4, row); }
        if (!(in & PAD_OK)) break;
        g_command = rd<uint8_t>(rec(s) + 0x4C + 6 * (rd<uint32_t>(c) * 4 + rd<uint32_t>(c + 4)));
        if (g_command == 0x02) open(MAGIC);
        else if (g_command == 0x14) { wr<uint32_t>(cur(s, 0x118), 0); wr<uint32_t>(cur(s, 0x118) + 4, 0); wr<uint32_t>(cur(s, 0x118) + 8, 1); open(LIMITS); }
        else if (g_command != 0xFF) aim();
        break; }
    case MAGIC: if (in & PAD_OK) aim(); else if (in & PAD_CANCEL) open(COMMANDS); break;
    case LIMITS: {
        const uint32_t c = cur(s, 0x118);
        const int row = rd<uint32_t>(c + 4) + dy;
        if (row >= 0 && row < 3) wr<uint32_t>(c + 4, row);
        if (in & PAD_OK) { g_limit = rd<uint32_t>(c + 4); if (g_reels) open(REELS); else aim(); } else if (in & PAD_CANCEL) open(COMMANDS);
        break; }
    case TARGET: {
        int a = rd<uint8_t>(k_tgt_actor);
        if (in & (PAD_RIGHT | PAD_LEFT)) { const int was = a; for (a = was < 4 ? 4 : 0; a < 10 && !((g_aims >> a) & 1); a++) ; if (a == 10) a = was; }
        else if (dy && ((rd<uint16_t>(k_tgt_mask) >> (a + dy)) & 1) && a + dy >= 0) a += dy;
        wr<uint8_t>(k_tgt_actor, a);
        if ((in & PAD_OK) && (g_mode_of & 4 || (g_aims >> a) & 1)) act(); else if (in & PAD_CANCEL) open(g_command == 0x14 ? LIMITS : COMMANDS);
        break; }
    case REELS: if ((in & PAD_OK) && !--g_reels) act(); break;
    }
}
static void frame() { for (int i = 0; i < g_reads; i++) game(); ff7_bm_tick(); g_ms += 16 * g_reads; }
static bool frames(int n, const std::function<bool()> &until = [] { return false; }) {
    for (int i = 0; i < n; i++) { frame(); if (until()) return true; }
    return false;
}
static bool pressing() { return frames(400, [] { return g_seen != 0; }); }
static void commands(int slot, std::vector<int> ids) { for (int i = 0; i < 16; i++) wr<uint8_t>(rec(slot) + 0x4C + 6 * i, i < (int)ids.size() ? ids[i] : 0xFF); }
static void limits(int slot, int level, int known, std::vector<int> ids) {
    for (int i = 0; i < 8; i++) wr<uint8_t>(rec(slot) + 0xAC + i, i < (int)ids.size() ? ids[i] : 0x7F);
    uint8_t *c = g_save.chars[g_save.party_members[slot]].b;
    c[0x0E] = level; c[0x22] = known & 255; c[0x23] = known >> 8;
}
static void code() {
    static const struct { uint32_t at, v; } k[] = { {0x6D8DE9, 0xDC3C7C}, {0x6D8DF0, 0x91EF9C}, {0x6D912F, 0xDC20A0}, {0x6D9254, 0xDBA4E4},
        {0x6DA52E, 0xDBA544}, {0x6DA545, 0xDC21B8}, {0x6E5BF5, 0xDC3C9C}, {0x6E5D52, 0xDC3C90}, {0x6E59A4, 0xDC3C60}, {0x6D95B6, 0xDC3C84}, {0x6E59AD, 0x9A889A} };
    for (auto &c : k) wr<uint32_t>(c.at, c.v);
}
static void fresh() {   // a new battle, nobody's turn, the pad untouched for a while
    ff7_booster_auto = 0; g_hand = {}; open(NOBODY); wr<uint8_t>(k_slot, 0); frames(400);
    g_mode.driver_mode = MODE_BATTLE;
    for (int i = 0; i < 3; i++) { g_save.party_members[i] = i; commands(i, {1, 2, 4}); limits(i, 1, 1, {0, 1}); }
    g_command = g_limit = -1; g_reels = g_actions = g_deaf = g_mode_of = 0; g_first_target = 4; g_flags = 2; g_reads = 1; g_aims = 0x37; g_comes = -1; g_clock = 0; g_who.clear(); g_targets.clear();
    code();
}
static bool attacked(int n = 1) { const int was = g_actions; return frames(900, [=] { return g_actions >= was + n; }); }
static bool quiet(int n) { return !frames(n, [] { return g_seen != 0; }); }

int main() {
    ff7_externals.savemap = &g_save;
    fresh();
    // off: at the start, and nothing is pressed
    CHECK(ff7_booster_auto == 0);
    turn(0); CHECK(quiet(1000) && state() == COMMANDS);

    // on: each member attacks an enemy, whoever's turn it is; no button is down afterwards
    ff7_booster_auto = 1;
    CHECK(attacked() && g_command == 1);
    turn(2); CHECK(attacked()); turn(1); CHECK(attacked());
    CHECK((g_who == std::vector<int>{0, 2, 1}) && (g_targets == std::vector<int>{4, 4, 4}));
    CHECK(quiet(300));
    // the hand starts on the party: it goes over to an enemy
    g_first_target = 1; turn(0); CHECK(attacked() && g_targets.back() >= 4);
    // an attack plays and the game takes no press: it presses again
    g_deaf = 60; turn(0); CHECK(attacked());

    // Attack replaced by a command on all enemies; Attack taken away: the first command there is
    fresh(); ff7_booster_auto = 1;
    commands(0, {0x19, 2}); g_mode_of = 6; turn(0); CHECK(attacked() && g_command == 0x19);
    g_mode_of = 0; commands(1, {0xFF, 0x05}); turn(1); CHECK(attacked() && g_command == 0x05);
    // ... which opens a list: that is left to the player
    commands(2, {2}); turn(2); CHECK(!attacked() && state() == MAGIC && quiet(300));
    // no command at all
    fresh(); ff7_booster_auto = 1; commands(0, {}); turn(0); CHECK(quiet(600));

    // Limit: the last one learned, where the game aims it, and the reels
    fresh(); ff7_booster_auto = 1; commands(0, {0x14}); limits(0, 1, 1, {0, 1}); g_mode_of = 2; turn(0); CHECK(attacked() && g_limit == 0);
    limits(0, 1, 3, {0, 1}); g_mode_of = 1; g_flags = 0; g_first_target = 1; turn(0); CHECK(attacked() && g_limit == 1 && g_targets.back() == 1);
    g_reels = 3; turn(0); CHECK(attacked() && g_reels == 0 && quiet(300));

    // the player's button or stick in the middle of a press: the game sees only the player's, for 3 s auto battle does nothing
    for (int way = 0; way < 3; way++) {
        fresh(); ff7_booster_auto = 1; turn(0); CHECK(pressing() && g_seen == PAD_OK);
        if (way == 0) g_hand.buttons = PAD_UP; else if (way == 1) g_hand.lx = -20000; else g_hand.right_trigger = 255;
        CHECK(!frames(300, [&] { return g_seen != g_hand.buttons; }));
        g_hand = {}; CHECK(quiet(3000 / 16 - 2)); CHECK(attacked());
    }
    // ... a stick at rest is not a hand on the pad, nor is an injected press
    fresh(); ff7_booster_auto = 1; g_hand.lx = 3000; turn(0); CHECK(attacked());
    fresh(); ff7_booster_auto = 1; ff7_pad_set_inject(PAD_UP); frame(); ff7_pad_set_inject(0); g_ms += 16; turn(0); CHECK(frames(60, [] { return g_seen == PAD_OK; }));
    // a list the player opened stays the player's, with the target chosen from it: also when auto battle had opened Attack
    fresh(); ff7_booster_auto = 1; turn(0); CHECK(frames(400, [] { return state() == TARGET; }));
    auto tap = [](unsigned short b) { g_hand.buttons = b; frames(4); g_hand.buttons = 0; frames(4); };
    tap(PAD_CANCEL); CHECK(state() == COMMANDS); tap(PAD_DOWN); g_first_target = 1; tap(PAD_OK); CHECK(state() == MAGIC);
    tap(PAD_OK); CHECK(state() == TARGET && quiet(1200) && state() == TARGET && !g_actions);
    tap(PAD_OK); CHECK(g_actions == 1 && g_targets.back() == 1);
    turn(1); CHECK(attacked());                                   // the next turn is auto battle's again

    // ... chosen while auto battle moves the cursor to Attack: the player's OK opens the list in the very read that ends its move
    for (int cmd : {2, 5}) {
        fresh(); ff7_booster_auto = 1; commands(0, {1, cmd, 4}); turn(0); wr<uint32_t>(cur(0, 0) + 4, 2); g_first_target = 1;
        CHECK(pressing() && g_seen == PAD_UP && rd<uint32_t>(cur(0, 0) + 4) == 1);
        tap(PAD_OK); CHECK(g_command == cmd); if (cmd == 2) { CHECK(state() == MAGIC); tap(PAD_OK); }
        CHECK(state() == TARGET && quiet(1200) && state() == TARGET && rd<uint8_t>(k_tgt_actor) == 1);
    }
    // ... and its own Attack, opened as the player presses something, goes on
    fresh(); ff7_booster_auto = 1; turn(0); CHECK(frames(400, [] { return state() == TARGET; })); tap(PAD_UP); CHECK(attacked());

    // a press belongs to the window and the member it was made for: the next member's menu reads nothing of the last one's OK
    for (int reads : {1, 4}) for (int gap = 0; gap < 4; gap++) {
        fresh(); g_reads = reads; ff7_booster_auto = 1; turn(0); CHECK(attacked()); frames(gap);
        turn(1); CHECK(quiet(5) && state() == COMMANDS); CHECK(attacked() && g_who.back() == 1);
    }
    // ... nor does the next window: at "Original" the button is down long enough to repeat (the first Limit, not the last learned one),
    // and the cursor goes one step for each press
    fresh(); g_reads = 4; ff7_booster_auto = 1; commands(0, {0x14}); limits(0, 1, 3, {0, 1}); turn(0); CHECK(attacked() && g_limit == 1);
    fresh(); g_reads = 4; ff7_booster_auto = 1; turn(0); wr<uint32_t>(cur(0, 0) + 4, 2); CHECK(attacked() && g_command == 1);

    // no enemy can be aimed at (a boss between two forms): nobody is attacked; where the battle's time goes on, until one can
    for (int cmd : {1, 0x14}) {
        fresh(); ff7_booster_auto = 1; commands(0, {cmd, 2}); g_aims = 0x07; g_comes = 600; turn(0);
        CHECK(attacked() && g_clock >= 600 && g_targets == std::vector<int>{4});
        // ... also when they leave with the target window, or the Limit list, open
        fresh(); ff7_booster_auto = 1; commands(0, {cmd, 2}); turn(0); CHECK(frames(400, [] { return state() != COMMANDS; }));
        g_aims = 0x07; g_comes = 600; CHECK(frames(200, [] { return state() == COMMANDS; }));
        CHECK(attacked() && g_clock >= 600 && g_targets == std::vector<int>{4});
    }
    // ... the player can act all the while
    fresh(); ff7_booster_auto = 1; g_aims = 0x07; turn(0); CHECK(quiet(600) && state() == COMMANDS); g_first_target = 1; tap(PAD_OK); tap(PAD_OK); CHECK(g_targets == std::vector<int>{1});
    // ... also at once after it went back to the menu for want of one: Attack on a friend, and the target window stays his. His OK opens
    // it in the very read, so that no frame of auto battle sees him at the menu
    for (int cmd : {1, 0x14}) {
        fresh(); ff7_booster_auto = 1; commands(0, {cmd, 2}); turn(0); CHECK(frames(400, [] { return state() != COMMANDS; }));
        g_aims = 0x07; CHECK(frames(200, [] { return state() == COMMANDS; })); CHECK(quiet(60) && state() == COMMANDS);
        g_command = -1; g_first_target = 1; tap(PAD_OK); const int opened = state(); CHECK(g_command == cmd && opened != COMMANDS);
        CHECK(quiet(1200) && state() == opened && !g_actions);
        if (cmd == 1) { tap(PAD_OK); CHECK(g_targets == std::vector<int>{1}); }
    }
    // the enemy it steers to is gone: another one, at once
    fresh(); ff7_booster_auto = 1; g_first_target = 1; turn(0); CHECK(frames(400, [] { return state() == TARGET; })); CHECK(frames(60, [] { return g_seen == PAD_RIGHT; })); g_aims = 0x27;
    CHECK(frames(150, [] { return g_actions == 1; }) && g_targets.back() == 5);

    // the quick menu opens in the middle of a press: the game and the menu read nothing of it
    ff7_pad_set_combo(0x20, 0x10);
    fresh(); ff7_booster_auto = 1; turn(0); CHECK(pressing());
    g_hand.buttons = 0x30; read_pad(); CHECK(g_seen == 0 && ff7_pad_take_combo() && ff7_pad_menu_buttons() == 0x30);
    g_hand.buttons = 0; CHECK(quiet(600) && ff7_pad_menu_buttons() == 0 && ff7_bm_pressed() == 0);   // the menu open, the game running behind it
    ff7_pad_capture(0); read_pad(); CHECK(!ff7_pad_captured()); CHECK(attacked());
    // opened without the pad, and no frame of the game follows (the pause)
    fresh(); ff7_booster_auto = 1; turn(0); CHECK(pressing()); ff7_pad_capture(1);
    for (int i = 0; i < 50; i++) { read_pad(); CHECK(g_seen == 0 && ff7_pad_menu_buttons() == 0); }
    ff7_pad_capture(0); read_pad(); CHECK(g_seen == 0 || g_seen == PAD_OK); CHECK(attacked());

    // switched off in the middle of a press; the battle left (won, lost: no frame of ours follows); a state loaded
    fresh(); ff7_booster_auto = 1; turn(0); CHECK(pressing()); ff7_booster_auto = 0; read_pad(); CHECK(g_seen == 0); CHECK(quiet(600));
    fresh(); ff7_booster_auto = 1; turn(0); CHECK(pressing()); g_mode.driver_mode = MODE_FIELD; read_pad(); CHECK(g_seen == 0); CHECK(quiet(600));
    fresh(); ff7_booster_auto = 1; turn(0); CHECK(pressing()); open(NOBODY); read_pad(); CHECK(g_seen == 0);
    fresh(); ff7_booster_auto = 1; turn(0); CHECK(pressing()); g_loads++; open(COMMANDS); read_pad(); CHECK(g_seen == 0); CHECK(attacked());
    // a loaded state in which a target is being chosen: for Attack it goes on, for a spell it is the player's choice
    fresh(); ff7_booster_auto = 1; turn(1); aim(); g_loads++; CHECK(attacked() && g_who.back() == 1);
    fresh(); ff7_booster_auto = 1; turn(1); wr<uint32_t>(cur(1, 0) + 4, 1); aim(); g_loads++; CHECK(quiet(1200) && state() == TARGET);

    // switched off while its target window is open, and on again: it goes on; not when the player chose something else in between
    auto off_and_on = [&] { fresh(); ff7_booster_auto = 1; turn(0); CHECK(frames(400, [] { return state() == TARGET; })); ff7_booster_auto = 0; CHECK(quiet(300)); };
    off_and_on(); ff7_booster_auto = 1; CHECK(attacked());
    off_and_on(); tap(PAD_CANCEL); tap(PAD_DOWN); tap(PAD_OK); CHECK(state() == MAGIC); tap(PAD_OK); ff7_booster_auto = 1; CHECK(quiet(1200) && state() == TARGET);

    // a mod moved the menu's cursor: said once, and auto battle goes off with nothing pressed
    fresh(); CHECK(ff7_bm_known()); wr<uint32_t>(0x6D912F, 0x9A0000); CHECK(!ff7_bm_known());
    ff7_booster_auto = 1; turn(0); CHECK(quiet(600) && ff7_booster_auto == 0);
    if (!bad) printf("ok\n");
    return bad != 0;
}
"""


def run(tmp_path, main, pad=False):
    cxx = os.environ.get("CXX") or shutil.which("clang++")
    if not cxx:
        pytest.skip("no clang++")
    for name, text in (("guest_mem.h", GUEST), ("common.h", COMMON), ("globals.h", ""), ("ff7.h", ""), ("log.h", ""), ("main.cpp", main)):
        (tmp_path / name).write_text(text)
    for f in SRC:
        shutil.copy(f, tmp_path)
    flags = ["-O1", "-g", "-w", "-fsanitize=address,undefined", "-I", str(tmp_path)]
    objs, exe = [], tmp_path / "t"
    if pad:
        objs = [str(tmp_path / "pad.o")]
        subprocess.run([cxx, "-x", "c", "-std=gnu11", *flags, "-c", str(tmp_path / "ff7_pad_common.c"), "-o", objs[0]], check=True)
    subprocess.run([cxx, "-std=c++20", *flags, str(tmp_path / "main.cpp"), *objs, "-o", str(exe)], check=True)
    r = subprocess.run([str(exe)], capture_output=True, text=True)
    assert r.returncode == 0, r.stdout + r.stderr[-2000:]
    return r


def test_only_learned_limits_are_listed(tmp_path):
    run(tmp_path, LIMITS)


def test_auto_battle(tmp_path):
    r = run(tmp_path, AUTO, pad=True)
    assert r.stderr.count("[battle] auto battle stays off") == 2   # one line each time it was asked
