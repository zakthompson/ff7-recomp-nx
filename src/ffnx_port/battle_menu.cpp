// battle_menu.cpp - the touch battle menu on the bottom screen (CompanionView "bm").
//
// The game's battle menu, read from its own memory (1.02 US), so mods that change commands,
// spells, items or Limits show what they changed; the bottom screen draws it its own way.
// A tap is never a command of its own: the game thread presses the D-pad toward what was
// tapped, one step at a time, measuring the game's cursor after every step, then presses OK.
// The real pad keeps working throughout (the presses are added to it), and the bottom screen
// highlights wherever the game's cursor is, whoever moved it.
//
// The menu (found in sub_006DB0EE, the battle menu's frame function, and its handlers):
//   0x91EF9C  s16  the open window: -1 none (nobody choosing), 0 choosing a target, 1 the
//                  command menu, 2 Change, 3 Defend, 4 E.Skill, 5 Item, 6 Magic, 7 Summon,
//                  0x18 Limit (others: the slot reels, W-commands' second pick, ...)
//   0xDC3C7C  u8   the party slot choosing
//   0xDBA498 + 0x440 * slot  the slot's battle record: +0x4C 16 commands of 6 bytes (id first,
//                  0xFF empty; column c row r at (c * 4 + r)), +0x21 columns; +0xAC the Limits
//                  (attack - 0x80, 0x7F ends); +0x108 56 spells, +0x2C8 16 summons, +0x348
//                  24 enemy skills, 8 bytes each (attack index first, 0xFF empty; MP cost +1)
//   0xDC20A0 + 0x700 * slot  the slot's cursors, 0x38 bytes each: +0 commands, +0x38 Item,
//                  +0x70 Magic, +0xA8 Summon, +0xE0 E.Skill, +0x118 Limit; in each +0 column,
//                  +4 row (on screen), +8 columns, +0xC rows shown, +0x14 first row shown
//   0x9AC354  320 battle items of 6 bytes: id (u16), count, target flags, restrictions
//                  (bit 1: not usable in battle), -
//   targets:  0xDC3C9C u8 the actor the hand is on (0-2 party, 4-9 enemies), 0xDC3C90 u8 the
//             targeting mode (4: the whole side, else one; 1 only the party, 2 only the enemies: Cure with
//             All reads 5, Braver 2, Attack 0), 0xDC3C60 u16
//             the actors that can be chosen, 0xDC3C84 u16 the action's target flags (8: L1 / R1
//             switch between one and all, 0x6E6B0E; 4: starts on all, 0x40: everyone)
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>
#include "common.h"
#include "globals.h"
#include "ff7.h"
#include "log.h"
#include "ff7_text_utf8.h"
#include "ff7_savestate.h"
#include "ff7_pad_common.h"

extern char *kernel2_sections[20];
extern uint32_t kernel2_section_counter;
extern "C" void ff7_platform_pad_inject(unsigned short buttons);   // src/android
extern "C" int ff7_booster_auto;
extern "C" int ff7_bm_known();

namespace {

constexpr uint32_t k_state = 0x91EF9C, k_slot = 0xDC3C7C;
constexpr uint32_t k_rec = 0xDBA498, k_rec_stride = 0x440;
constexpr uint32_t k_cur = 0xDC20A0, k_cur_stride = 0x700;
constexpr uint32_t k_items = 0x9AC354;
constexpr uint32_t k_tgt_actor = 0xDC3C9C, k_tgt_mode = 0xDC3C90, k_tgt_mask = 0xDC3C60, k_tgt_flags = 0xDC3C84;
constexpr uint32_t k_tgt_index = 0xDC3C98;   // the targeting code's moving index, copied to k_tgt_actor
constexpr uint32_t k_can_aim = 0x9A889A;     // the actors that can be chosen now, whatever window is open. 0x6E5980 copies it to
                                             // k_tgt_mask; for a command of cursor action 7 (0xDC3C8C = 0, set at 0x6D95C4) it copies 0x9A8898
                                             // instead: the same actors without the enemies a nearer row covers. The nearest one is never
                                             // covered, so both hold an enemy or neither does.
constexpr uint16_t k_enemies = 0x3F0;        // ... the enemies among them
constexpr uint32_t k_tgt_start = 0xDC3C94;   // where the set-up starts it (copied to k_tgt_index)

template <class T> T rd(uint32_t a) { T v; std::memcpy(&v, gva_ptr<const void>(a), sizeof v); return v; }

// FF7 text to JSON-safe UTF-8 (accented letters kept, #111; control bytes dropped)
std::string ff7_text(const char *s, size_t n) { return ff7text::to_utf8(s, n); }

// kernel2 text: 8 command names, 9 attack names (spells, summons 0x38+, E.Skill 0x48+,
// Limits 0x80+), 10.. item, weapon, armor, accessory names
std::string ktext(int sec, unsigned i) {
    if ((uint32_t)sec >= kernel2_section_counter || !kernel2_sections[sec]) return "";
    const char *s = kernel2_sections[sec];
    const uint16_t *off = (const uint16_t *)s;
    if (i >= off[0] / 2u) return "";
    return ff7_text(s + off[i], 40);
}

std::string item_name(unsigned id) {
    if (id < 128) return ktext(10, id);
    if (id < 256) return ktext(11, id - 128);
    if (id < 288) return ktext(12, id - 256);
    if (id < 320) return ktext(13, id - 288);
    return "";
}

// an attack's elements (kernel.bin section 2, 28 bytes each, element mask at +0x18), or 0
unsigned attack_elements(unsigned attack) {
    if (attack >= 128 || !ff7_externals.kernel_1to9_sections) return 0;
    const char *sec = ff7_externals.kernel_1to9_sections[1];
    if (!sec) return 0;
    uint16_t mask;   // sec is a host pointer (a gptr member), not a guest address
    std::memcpy(&mask, sec + 28 * attack + 0x18, sizeof mask);
    return mask;
}

void esc_append(std::string &j, const std::string &s) { j += '"'; j += s; j += '"'; }

struct Cursor { uint32_t col, row, cols, shown, top; };
Cursor cursor(int slot, uint32_t block) {
    const uint32_t b = k_cur + k_cur_stride * (uint32_t)slot + block;
    return { rd<uint32_t>(b), rd<uint32_t>(b + 4), rd<uint32_t>(b + 8), rd<uint32_t>(b + 0xC), rd<uint32_t>(b + 0x14) };
}

// the open list's cursor block and columns
bool list_block(int st, uint32_t *block) {
    switch (st) {
    case 4: *block = 0xE0; return true;    // E.Skill
    case 5: *block = 0x38; return true;    // Item
    case 6: *block = 0x70; return true;    // Magic
    case 7: *block = 0xA8; return true;    // Summon
    case 0x18: *block = 0x118; return true; // Limit
    default: return false;
    }
}

// The Limit window's record lists every Limit of the member's level, learned or not (Barret at the
// start: Big Shot and Mindblow). Learned is the savemap's: character +0x22, three bits a level.
// (The byte after the list, +0xB2, is not their number: 1 for a Tifa who knows two.)
bool limit_learned(int slot, int i) {
    savemap *sm = ff7_externals.savemap;
    if (!sm || slot < 0 || slot > 2) return true;
    const unsigned id = (unsigned char)sm->party_members[slot];
    if (id >= 9) return true;
    const uint8_t *c = (const uint8_t *)&sm->chars[id];
    const int level = c[0x0E], known = c[0x22] | c[0x23] << 8;
    if (level < 1 || level > 4 || !known) return true;
    return known >> (3 * (level - 1) + i) & 1;
}

// ---- steering ---------------------------------------------------------------------------
constexpr unsigned short PAD_UP = 0x0001, PAD_DOWN = 0x0002, PAD_LEFT = 0x0004, PAD_RIGHT = 0x0008;
constexpr unsigned short PAD_OK = 0x2000, PAD_CANCEL = 0x1000, PAD_R1 = 0x0200;
constexpr int k_hold = 4, k_gap = 7, k_max_steps = 90;   // 90 steps of 11 frames: ~16 s at most
// The game ignores presses while an attack plays, so the last press (OK or Cancel) is checked:
// if the window hasn't changed k_settle frames later it is pressed again, for about 4 seconds.
constexpr int k_settle = 20, k_final_tries = 12;

// What a press is for: the open window, the member choosing, and where the hand is.
struct Place {
    int st = -1, slot = -1;
    uint32_t hand = 0;
    bool operator==(const Place &o) const { return st == o.st && slot == o.slot && hand == o.hand; }
};
Place place_now() {
    Place p;
    p.st = rd<int16_t>(k_state);
    p.slot = rd<uint8_t>(k_slot);
    uint32_t block = 0;
    if (p.st == 0) p.hand = rd<uint8_t>(k_tgt_actor) | rd<uint8_t>(k_tgt_mode) << 8;
    else if (p.slot < 3 && ((p.st >= 1 && p.st <= 3) || list_block(p.st, &block))) {
        const Cursor c = cursor(p.slot, block);
        p.hand = c.col | c.row << 8 | c.top << 16;
    }
    return p;
}

enum Goal { G_NONE, G_CMD, G_CHANGE, G_DEFEND, G_LIST, G_TARGET, G_BACK, G_ALL, G_OK };
struct Steer {
    Goal goal = G_NONE;
    int a = 0, b = 0;          // G_CMD: column, row; G_LIST: index; G_TARGET: actor
    int state = 0;             // the window the goal is in (G_LIST)
    int phase = 0, timer = 0, steps = 0;
    bool final_press = false;
    int slot0 = -1;            // whose turn the tap was for; another's turn ends it
    int fin_st = 0, fin_slot = 0, fin_tries = 0;
    int target_last = -1, target_prev = -1, target_loop = 0, same = 0, turns = 0, toggles = 0;
    unsigned short dir = 0;
    bool self = false;          // auto battle's goal, not a tap's
    unsigned short down = 0;    // ... and its button that is down now (ff7_bm_pressed)
    Place at;                   // where it was pressed
} g;

// A tap's buttons go the way of every injected press. Auto battle's only reach the game (ff7_bm_pressed): never the quick
// menu, and never beside a button of the player's.
void send(unsigned short b) {
    if (g.self) g.down = b;
    else ff7_platform_pad_inject(b);
}
void press(unsigned short b, bool fin) {
    send(b); g.phase = 1; g.timer = k_hold; g.final_press = fin; g.at = place_now();
    if (fin) { g.fin_st = rd<int16_t>(k_state); g.fin_slot = rd<uint8_t>(k_slot); }
}

// ---- Auto battle (GitHub #161) -----------------------------------------------------------
// While it is on, whoever's command menu opens attacks by itself: the menu's first command (Attack, or
// what a materia put in its place: Slash-All, Flash, 4x-Cut...) on an enemy; with the Limit gauge full
// the game has Limit there, and the last learned one of the list is used. Everything goes through the
// steering above, so it is the game's own menu that is used. The player's own buttons and taps
// come first: it lets go at once, waits k_auto_wait_ms after the last one, and never touches a list the player opened.
constexpr long long k_auto_wait_ms = 3000;
constexpr int k_auto_delay = 6;                // frames between two of its moves: the windows open and close
std::atomic<long long> g_player_ms{ -1000000 };
int g_auto_own = -1;                           // the party slot whose command it chose, until the turn is over
bool g_auto_limit;                             // ... and that command was Limit
bool g_auto_battle;                            // this battle's menu code was looked at (ff7_bm_known)
int g_auto_timer, g_auto_closed;
int g_auto_st = -1;                            // the last window that was open
unsigned g_auto_loads;                         // the save states loaded so far, as it last saw them

long long now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// The player's turn at the pad: something pressed lately, or the quick menu open.
bool auto_waits() { return now_ms() - g_player_ms.load() < k_auto_wait_ms || ff7_pad_captured(); }

int last_learned_limit(int slot) {
    int last = -1;
    for (int i = 0; i < 8; i++) {
        const uint8_t l = rd<uint8_t>(k_rec + k_rec_stride * (uint32_t)slot + 0xAC + i);
        if (l == 0x7F || l == 0xFF) break;
        if (limit_learned(slot, i)) last = i;
    }
    return last;
}

// The game's own instructions that hold the addresses auto battle reads. A mod may draw the menu as it likes; one that
// moved the menu's state or cursors would have auto battle steer by something else.
struct MenuCode { uint32_t at, value; };
constexpr MenuCode k_menu_code[] = {
    { 0x6D8DE9, k_slot }, { 0x6D8DF0, k_state },               // a member's turn: who, and the command menu
    { 0x6D912F, k_cur }, { 0x6D9254, k_rec + 0x4C },           // the command menu's cursor and its commands
    { 0x6DA52E, k_rec + 0xAC }, { 0x6DA545, k_cur + 0x118 },   // the Limit window's list and its cursor
    { 0x6E5BF5, k_tgt_actor }, { 0x6E5D52, k_tgt_mode }, { 0x6E59A4, k_tgt_mask }, { 0x6D95B6, k_tgt_flags },
    { 0x6E59AD, k_can_aim } };

int first_command(int slot) {
    for (int i = 0; i < 16; i++) if (rd<uint8_t>(k_rec + k_rec_stride * (uint32_t)slot + 0x4C + 6 * i) != 0xFF) return i;
    return -1;
}

// A state was loaded: whose choice its open window is, the game's own cursor tells. On Attack or Limit it is one that auto
// battle would have made (and goes on with); on anything else it is the player's.
void auto_loaded() {
    g_auto_own = -1;
    g_auto_battle = false;
    const int slot = rd<uint8_t>(k_slot);
    if (slot >= 3) return;
    const Cursor c = cursor(slot, 0);
    if (c.col >= 4 || c.row >= 4) return;
    const uint8_t id = rd<uint8_t>(k_rec + k_rec_stride * (uint32_t)slot + 0x4C + 6 * (c.col * 4 + c.row));
    if (id != 0x01 && id != 0x14) return;
    g_auto_own = slot;
    g_auto_limit = id == 0x14;
}

void auto_tick() {
    struct game_mode *m = getmode_cached();
    if (!m || m->driver_mode != MODE_BATTLE) { g_auto_own = -1; g_auto_battle = false; return; }
    if (!ff7_booster_auto) g_auto_battle = false;
    else if (!g_auto_battle) {
        g_auto_battle = true;
        if (!ff7_bm_known()) { ff7_booster_auto = 0; return; }
    }
    const int st = rd<int16_t>(k_state), slot = rd<uint8_t>(k_slot);
    // nobody choosing; not at once, a window may close for a few frames before the next opens (the reels)
    if (st < 0 || slot >= 3) { if (++g_auto_closed > 10) g_auto_own = -1; return; }
    g_auto_closed = 0;
    const bool from_menu = g_auto_st >= 1 && g_auto_st <= 3;
    g_auto_st = st;
    if (st >= 4 && st <= 7) g_auto_own = -1;       // a list with a choice to make: the player's, and what is chosen there too
    if (g.goal != G_NONE) return;
    if (!ff7_booster_auto || auto_waits()) {
        g_auto_timer = k_auto_delay;
        // the player at the command menu: what opens next is the player's choice. It may have opened in the very read that
        // ended auto battle's move there: then the game's cursor tells whose choice it was
        const Cursor c = cursor(slot, 0);
        if ((st >= 1 && st <= 3) || (from_menu && (int)(c.col * 4 + c.row) != first_command(slot))) g_auto_own = -1;
        return;
    }
    if (--g_auto_timer > 0) return;
    g_auto_timer = k_auto_delay;
    Steer s;
    s.self = true;
    if (st >= 1 && st <= 3) {                  // the command menu (2, 3: the hand on Change, Defend)
        const int i = first_command(slot);
        // Nobody to attack (a boss between two forms): it waits here. The battle's time goes on at the command menu, but with
        // ATB on "Wait" not at a target or in the Limit list (0x4324B6), so it goes back here from those (below).
        // What the player opens from here is the player's, also when it opens in the very read of his OK.
        if (i < 0 || !(rd<uint16_t>(k_can_aim) & k_enemies)) { g_auto_own = -1; return; }
        g_auto_own = slot;
        g_auto_limit = rd<uint8_t>(k_rec + k_rec_stride * (uint32_t)slot + 0x4C + 6 * i) == 0x14;
        s.goal = G_CMD; s.a = i / 4; s.b = i % 4;
        g = s;
        return;
    }
    if (g_auto_own != slot) { g_auto_own = -1; return; }   // the player's own choice
    if (st == 0x18) {
        const int limit = last_learned_limit(slot);
        if (limit < 0) return;
        s.goal = G_LIST; s.a = limit; s.state = st;
        if (!(rd<uint16_t>(k_can_aim) & k_enemies)) s.goal = G_BACK;
    } else if (st == 0) {
        const int cur = rd<uint8_t>(k_tgt_actor);
        const uint16_t mask = rd<uint16_t>(k_tgt_mask);
        s.goal = G_TARGET; s.a = cur;
        // An attack, and a Limit that starts at the enemies (target flag 2), never on the party's own side: the game puts the hand
        // there when no enemy can be chosen. Another Limit where the game aims it (Healing Wind).
        const bool at_enemies = !g_auto_limit || (rd<uint16_t>(k_tgt_flags) & 2);
        if (at_enemies && !(mask & k_enemies)) s.goal = G_BACK;
        else {
            if (at_enemies && (cur < 4 || !(mask >> cur & 1)))
                for (int a = 4; a < 10; a++) if (mask & (1u << a)) { s.a = a; break; }
            if (rd<uint8_t>(k_tgt_mode) & 4) s.goal = G_OK;                              // all of them: just OK
        }
    } else {                                   // Tifa's and Cait Sith's reels: OK stops each
        g_auto_timer = 20;
        s.goal = G_OK;
    }
    g = s;
}

}  // namespace

extern "C" { int ff7_booster_auto = 0; }       // boosters.cpp switches it
// The player pressed something: a tap on the bottom screen's battle menu, or the real pad (src/host/ff7_pad_common.c, from
// what the hardware says, before any injected press is added).
extern "C" void ff7_bm_player_input() { g_player_ms.store(now_ms()); }

// 1 when auto battle can read the menu: the game's code still names the addresses above. A line in the log if not.
extern "C" int ff7_bm_known() {
    for (const MenuCode &c : k_menu_code) {
        const uint32_t v = rd<uint32_t>(c.at);
        if (v == c.value) continue;
        std::fprintf(stderr, "[battle] auto battle stays off: the battle menu's code is changed (a mod?): 0x%08X holds 0x%08X, not 0x%08X\n",
                     c.at, v, c.value);
        return 0;
    }
    return 1;
}

// The button auto battle holds down for the game now, or 0. ff7_pad_finish asks at every read of the pad, and nothing else
// carries the press: it ends, for good, when it has done its work (another window, another member's turn, the hand moved), with
// the battle, auto battle itself, a loaded state, the quick menu and the player's hand, also where no ff7_bm_tick follows (the
// game over picture). On the game thread, as the pad's reads are.
extern "C" unsigned short ff7_bm_pressed() {
    if (!g.down) return 0;
    struct game_mode *m = getmode_cached();
    if (!ff7_booster_auto || g_auto_loads != ff7_savestate_loads_applied() || auto_waits() || !m || m->driver_mode != MODE_BATTLE
        || !(place_now() == g.at)) g.down = 0;
    return g.down;
}

// From CompanionView (any thread): kind 1 command (a column, b row), 2 Change, 3 Defend,
// 4 list entry (a index, b the window it was tapped in), 5 target (a actor), 6 Back,
// 7 all targets at once (when the action can switch to all: R1, then OK).
extern "C" void ff7_bm_tap(int kind, int a, int b) {
    Steer s;
    s.goal = (Goal)kind; s.a = a; s.b = b; s.state = b;
    ff7_bm_player_input();
    g = s;
}

// The menu for the panels' snapshot (companion.cpp): "bm":{...}, or nothing outside a menu.
std::string ff7_bm_json() {
    struct game_mode *m = getmode_cached();
    if (!m || m->driver_mode != MODE_BATTLE) return "";
    const int st = rd<int16_t>(k_state);
    const int slot = rd<uint8_t>(k_slot);
    std::string j = "\"bm\":{";
    char b[256];
    snprintf(b, sizeof b, "\"st\":%d,\"who\":%d", st, slot < 3 ? slot : -1);
    j += b;
    // the battle's Limit gauges as drawn (the record's +0x1B; the savemap's is the last battle's)
    // and the party's "Limit ready" bits (0x9A889E, set by 0x4375CE: 1 << slot)
    snprintf(b, sizeof b, ",\"lim\":[%u,%u,%u],\"ready\":%u", rd<uint8_t>(k_rec + 0x1B), rd<uint8_t>(k_rec + k_rec_stride + 0x1B),
             rd<uint8_t>(k_rec + 2 * k_rec_stride + 0x1B), rd<uint16_t>(0x9A889E) & 7u);
    j += b;
    if (st < 0 || slot >= 3) return j + "},";
    const uint32_t rec = k_rec + k_rec_stride * (uint32_t)slot;
    // the commands, column by column (4 rows each)
    const Cursor cc = cursor(slot, 0);
    snprintf(b, sizeof b, ",\"cc\":[%u,%u],\"cmds\":[", cc.col, cc.row);
    j += b;
    bool first = true;
    for (int i = 0; i < 16; i++) {
        const uint8_t id = rd<uint8_t>(rec + 0x4C + 6 * i);
        if (id == 0xFF) continue;
        snprintf(b, sizeof b, "%s{\"id\":%u,\"c\":%d,\"r\":%d,\"n\":", first ? "" : ",", id, i / 4, i % 4);
        j += b;
        esc_append(j, ktext(8, id));
        j += "}";
        first = false;
    }
    j += "]";
    // the most commands past the first column any party member has, so the bottom screen can
    // keep every character's buttons in the same places (Barret without Magic, Cloud with Steal)
    int xmax = 0;
    for (int s = 0; s < 3; s++) {
        const uint32_t r2 = k_rec + k_rec_stride * (uint32_t)s;
        int x = 0;
        for (int i = 4; i < 16; i++) if (rd<uint8_t>(r2 + 0x4C + 6 * i) != 0xFF) x++;
        xmax = std::max(xmax, std::min(x, 8));
    }
    snprintf(b, sizeof b, ",\"xmax\":%d", xmax);
    j += b;
    uint32_t block;
    if (list_block(st, &block)) {
        const Cursor lc = cursor(slot, block);
        snprintf(b, sizeof b, ",\"list\":{\"cols\":%u,\"col\":%u,\"row\":%u,\"top\":%u,\"shown\":%u,\"items\":[",
                 lc.cols ? lc.cols : 1, lc.col, lc.row, lc.top, lc.shown);
        j += b;
        const int mp = ff7_externals.battle_context ? ff7_externals.battle_context->actor_vars[slot].currentMP : 0;
        auto entry = [&](bool sep, const std::string &name, const char *cost, bool grey, unsigned elem) {
            snprintf(b, sizeof b, "%s{\"n\":", sep ? "," : "");
            j += b;
            esc_append(j, name);
            snprintf(b, sizeof b, ",\"c\":\"%s\",\"g\":%d,\"e\":%u}", cost, grey ? 1 : 0, elem);
            j += b;
        };
        if (st == 5) {                        // Item: the battle inventory, in order
            int last = -1;
            for (int i = 0; i < 320; i++) if (rd<uint16_t>(k_items + 6 * i) != 0xFFFF) last = i;
            for (int i = 0; i <= last; i++) {
                const uint32_t e = k_items + 6 * i;
                const uint16_t id = rd<uint16_t>(e);
                char cnt[16] = "";
                if (id != 0xFFFF) snprintf(cnt, sizeof cnt, "%u", (unsigned)rd<uint8_t>(e + 2));
                entry(i > 0, id == 0xFFFF ? "" : item_name(id), cnt, id == 0xFFFF || (rd<uint8_t>(e + 4) & 2), 0);
            }
        } else if (st == 0x18) {              // Limit
            for (int i = 0; i < 8; i++) {
                const uint8_t l = rd<uint8_t>(rec + 0xAC + i);
                if (l == 0x7F || l == 0xFF) break;
                if (limit_learned(slot, i)) entry(i > 0, ktext(9, 0x80u + l), "", false, 0);
                else entry(i > 0, "", "", true, 0);
            }
        } else {                              // Magic, Summon, E.Skill: fixed places
            const uint32_t base = st == 6 ? 0x108 : st == 7 ? 0x2C8 : 0x348;
            const int n = st == 6 ? 56 : st == 7 ? 16 : 24;
            const unsigned first_attack = st == 6 ? 0 : st == 7 ? 0x38 : 0x48;
            for (int i = 0; i < n; i++) {
                const uint32_t e = rec + base + 8 * i;
                const uint8_t idx = rd<uint8_t>(e);
                if (idx == 0xFF) { entry(i > 0, "", "", true, 0); continue; }
                const unsigned cost = rd<uint8_t>(e + 1);
                char c[16];
                snprintf(c, sizeof c, "%u", cost);
                entry(i > 0, ktext(9, first_attack + idx), c, (int)cost > mp, attack_elements(first_attack + idx));
            }
        }
        j += "]}";
    }
    if (st == 0) {
        snprintf(b, sizeof b, ",\"tgt\":{\"cur\":%u,\"mode\":%u,\"mask\":%u,\"flags\":%u}", rd<uint8_t>(k_tgt_actor), rd<uint8_t>(k_tgt_mode),
                 rd<uint16_t>(k_tgt_mask), rd<uint16_t>(k_tgt_flags));
        j += b;
    }
    if (g.goal != G_NONE) j += ",\"busy\":1";
    return j + "},";
}

// Once per frame on the game thread (companion.cpp; companion_off.cpp): one step toward the tapped goal, or auto battle's.
extern "C" void ff7_bm_tick() {
    Steer &s = g;
    const unsigned loads = ff7_savestate_loads_applied();
    if (s.self && (!ff7_booster_auto || loads != g_auto_loads || auto_waits())) g = Steer();   // given up, its button up
    if (loads != g_auto_loads) auto_loaded();
    g_auto_loads = loads;
    auto_tick();                              // its next move becomes the goal (#161); off, it only keeps g_auto_own right
    if (s.goal == G_NONE) return;
    if (s.phase == 1) {                       // holding a button
        if (--s.timer > 0 && !(s.self && !(place_now() == s.at))) return;   // auto battle's: done as soon as the game took it
        send(0);
        if (s.final_press) { s.phase = 3; s.timer = k_settle; return; }
        s.phase = 2; s.timer = k_gap;
        return;
    }
    if (s.phase == 2 && --s.timer > 0) return;
    if (s.phase == 3) {                       // after the last press: did the game take it?
        if (--s.timer > 0) return;
        if (rd<int16_t>(k_state) != s.fin_st || rd<uint8_t>(k_slot) != s.fin_slot || ++s.fin_tries > k_final_tries) {
            s.goal = G_NONE;
            return;
        }
        ffnx_info("battle menu: the game ignored the press (an attack playing?), pressing again (%d)\n", s.fin_tries);
    }
    s.phase = 0;
    struct game_mode *m = getmode_cached();
    if (!m || m->driver_mode != MODE_BATTLE || ++s.steps > k_max_steps) { s.goal = G_NONE; return; }
    const int st = rd<int16_t>(k_state);
    const int slot = rd<uint8_t>(k_slot);
    if (s.goal == G_BACK && !s.self) { press(PAD_CANCEL, true); return; }
    if (st < 0 || slot >= 3) { s.goal = G_NONE; return; }
    if (s.slot0 < 0) s.slot0 = slot;
    else if (slot != s.slot0) { s.goal = G_NONE; return; }   // someone else's turn now
    switch (s.goal) {
    case G_CMD: {
        // the cursor on Change row (left of the commands) or Defend (right of them): back in first
        if (st == 2) { press(PAD_RIGHT, false); return; }
        if (st == 3) { press(PAD_LEFT, false); return; }
        if (st != 1) { s.goal = G_NONE; return; }
        const Cursor c = cursor(slot, 0);
        if ((int)c.col < s.a) { press(PAD_RIGHT, false); return; }
        if ((int)c.col > s.a) { press(PAD_LEFT, false); return; }
        if ((int)c.row < s.b) { press(PAD_DOWN, false); return; }
        if ((int)c.row > s.b) { press(PAD_UP, false); return; }
        press(PAD_OK, true);
        return;
    }
    case G_CHANGE: case G_DEFEND: {
        const int want = s.goal == G_CHANGE ? 2 : 3;
        if (st == want) { press(PAD_OK, true); return; }
        if (st != 1 && st != 2 && st != 3) { s.goal = G_NONE; return; }
        // Change is past the first column's left, Defend past the last column's right
        press(s.goal == G_CHANGE ? PAD_LEFT : PAD_RIGHT, false);
        return;
    }
    case G_LIST: {
        uint32_t block;
        if (st != s.state || !list_block(st, &block)) { s.goal = G_NONE; return; }
        const Cursor c = cursor(slot, block);
        const int cols = c.cols ? (int)c.cols : 1;
        const int want_row = s.a / cols, want_col = s.a % cols;
        const int row = (int)(c.top + c.row);
        if (row < want_row) { press(PAD_DOWN, false); return; }
        if (row > want_row) { press(PAD_UP, false); return; }
        if ((int)c.col < want_col) { press(PAD_RIGHT, false); return; }
        if ((int)c.col > want_col) { press(PAD_LEFT, false); return; }
        press(PAD_OK, true);
        return;
    }
    case G_BACK:                              // auto battle: out of its target window or Limit list, nowhere else
        if (st != 0 && st != 0x18) { s.goal = G_NONE; return; }
        press(PAD_CANCEL, true);
        return;
    case G_OK:                                // OK once, held and let go as any press (auto battle)
        if (s.steps > 1) { s.goal = G_NONE; return; }
        press(PAD_OK, false);
        return;
    case G_ALL: {
        // the action's L1 / R1 switch (target flag 8) to all, then OK
        if (st != 0 || !(rd<uint16_t>(k_tgt_flags) & 8)) { s.goal = G_NONE; return; }
        if (!(rd<uint8_t>(k_tgt_mode) & 4)) { if (++s.toggles > 6) { s.goal = G_NONE; return; } press(PAD_R1, false); return; }
        press(PAD_OK, true);
        return;
    }
    case G_TARGET: {
        // Which way the hand goes depends on where everyone stands: normally Up/Down within a side
        // (stopping at the ends) and Right to the other side, but a back attack mirrors that (Right
        // then moves between the party). The game also ignores presses while an attack plays. So
        // nothing is assumed: a direction is kept while it moves the hand; when it does nothing
        // twice, or only sends the hand back where it was, the next direction is tried
        // (Down, Up, Right, Left), for up to ~60 presses (about 11 s).
        if (st != 0) { s.goal = G_NONE; return; }
        // aimed at all (an All-linked spell starts that way): back to one first
        if ((rd<uint8_t>(k_tgt_mode) & 4) && (rd<uint16_t>(k_tgt_flags) & 8)) {
            if (++s.toggles > 6) { s.goal = G_NONE; return; }
            press(PAD_R1, false);
            return;
        }
        if (!(rd<uint16_t>(k_tgt_mask) >> s.a & 1)) { s.goal = G_NONE; return; }   // no longer there to be chosen
        const int cur = rd<uint8_t>(k_tgt_actor);
        if (cur == s.a) { press(PAD_OK, true); return; }
        if (s.dir == 0) {
            const bool want_party = s.a < 4, on_party = cur < 4;
            s.dir = want_party != on_party ? PAD_RIGHT : s.a > cur ? PAD_DOWN : PAD_UP;
        }
        bool turn = false;
        const bool arrived = s.target_last >= 0 && (s.target_last < 4) != (s.a < 4) && (cur < 4) == (s.a < 4);
        if (arrived) {                                 // just reached the wanted side: along it
            s.dir = s.a > cur ? PAD_DOWN : PAD_UP;
            s.same = 0;
        } else if (cur == s.target_last) {                    // the last press did nothing
            if (++s.same > 1) turn = true;             // twice: the end of the line (or blocked)
        } else {
            s.same = 0;
            if (cur == s.target_prev) turn = true;     // back where it was: this way only bounces
        }
        if (turn) {
            static const unsigned short order[4] = { PAD_DOWN, PAD_UP, PAD_RIGHT, PAD_LEFT };
            int k = 0;
            while (k < 4 && order[k] != s.dir) k++;
            s.dir = order[(k + 1) % 4];
            s.same = 0;
            if (++s.turns > 16) { s.goal = G_NONE; return; }
        }
        if (cur != s.target_last) { s.target_prev = s.target_last; s.target_last = cur; }
        if (++s.target_loop > 60) { s.goal = G_NONE; return; }
        press(s.dir, false);
        return;
    }
    default:
        s.goal = G_NONE;
    }
}
