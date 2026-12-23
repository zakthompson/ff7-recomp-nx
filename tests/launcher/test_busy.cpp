// test_busy.cpp: Task 15 fix round 1: the rules the pages ask before a pool job that reads or rewrites mod files (busy.hpp).
#include "check.hpp"

#include <cstdio>

#include "busy.hpp"
#include "keep_awake.hpp"

using namespace ff7l;

extern "C" int ff7l_test_rename(const char *a, const char *b) { return rename(a, b); }

// Review Important 1: the options dialog's Trim… saves the profile first, and the save starts a conflict check
// (reading_mods 1 with two or more mods on); the trim's dry run must still start: it only reads, as the check does
TEST(trim_dry_run_overlaps_a_reader) {
    Busy b;
    b.reading_mods = 1;
    CHECK(b.trim_dry_run_may_start());
    CHECK(!b.trim_write_may_start());   // the run rewrites the file: it waits for every reader
    b.reading_mods = 0;
    CHECK(b.trim_write_may_start());
}

TEST(reader_during_a_dry_run) {   // a conflict check asked for while the dry run reads starts at once
    Busy b;
    b.trimming = "Big.iro";
    CHECK(b.reading_may_start());
    CHECK(!b.trim_dry_run_may_start());   // one trim at a time
    b.trim_writing = true;                 // the run: readers wait for it
    CHECK(!b.reading_may_start());
}

TEST(is_trimming_ignores_case) {
    Busy b;
    CHECK(!b.is_trimming("a.iro"));
    b.trimming = "Big.IRO";
    CHECK(b.is_trimming("big.iro"));
    CHECK(!b.is_trimming("other.iro"));
}

// Task 16: the menu sounds' bank load reads the mods (it counts as a reader) and unpacks their sounds into cache/modfiles,
// which the mod cache clear empties: it waits for a trim's run and for a clear, and a clear waits for it
TEST(sfx_load_rules) {
    Busy b;
    CHECK(b.sfx_load_may_start());
    b.trim_writing = true;
    CHECK(!b.sfx_load_may_start());
    b.trim_writing = false;
    b.trimming = "Big.iro";                // a dry run only reads: the load overlaps it
    CHECK(b.sfx_load_may_start());
    b.cache_clear = true;
    CHECK(!b.sfx_load_may_start());
    b.cache_clear = false;
    CHECK(b.cache_clear_may_start());
    b.sfx_loading = true;
    CHECK(!b.cache_clear_may_start());
}

// Play waits for every job its engine files (the cache refresh) or its relaunch would cut short
TEST(play_wait_reason) {
    Busy b;
    CHECK(b.play_wait_reason() == nullptr);
    b.reading_mods = 1;                    // the warm-up and the conflict check never hold Play
    CHECK(b.play_wait_reason() == nullptr);
    b.saves = true;
    CHECK_EQ(std::string(b.play_wait_reason()), std::string("Not now: the save files are being changed."));
    b.saves = false;
    b.sfx_loading = true;                  // fix round 1 (Minor 1): Play waits for the bank's load, it is not refused
    CHECK(b.play_wait_reason() == nullptr);
    b.trimming = "a.iro";
    CHECK_EQ(std::string(b.play_wait_reason()), std::string("Not now: a mod is being trimmed."));
    b.cache_clear = true;
    CHECK_EQ(std::string(b.play_wait_reason()), std::string("Not now: the mod cache is being cleared."));
}

// The final review's I3: the clear of "Clear it when the game closes" runs behind a dialog after the first picture; Quick
// Launch's Play comes a second into it and waits (refused, it would be lost), and the menu sounds' load too
TEST(quick_launch_waits_for_the_clear_at_the_start) {
    Busy b;
    CHECK(!b.quick_launch_waits());
    b.cache_clear = true;
    CHECK(b.quick_launch_waits());
    CHECK(b.play_now() == Busy::PlayNow::Refused);   // what it would get instead
    CHECK(!b.sfx_load_may_start());
    b.cache_clear = false;
    CHECK(!b.quick_launch_waits() && b.play_now() == Busy::PlayNow::Go);
}

// The final review's I5: the console is told not to sleep once when the first dialog with long work opens and told it may
// again when the last one closes, on every way out; the exit with a dialog still up tells it at once, and only once
TEST(keep_awake_is_given_back_once) {
    KeepAwake k;
    CHECK(!k.give());                      // nothing taken
    CHECK(k.take());                       // Play's dialog opens: on
    CHECK(k.give());                       // it closes: off
    CHECK(k.take() && !k.take());          // two up (a delete's behind another): one call
    CHECK(!k.give() && k.give());
    CHECK(!k.end());                       // the exit with nothing up: nothing to undo
    KeepAwake e;
    CHECK(e.take());
    CHECK(e.end());                        // HOME -> Close while it works: off now
    CHECK(!e.end() && !e.give());          // the job's own end comes later: nothing twice
    CHECK(!e.take());                      // and nothing is turned on any more
}

// Task 16 fix round 1 (review Important 1): Play's engine-file write deletes in cache/modfiles (its cache refresh), so the
// bank's load waits for it too, whichever way it was asked (a Library change at the write's start, a poll after a trim)
TEST(sfx_load_waits_for_play_write) {
    Busy b;
    b.play_writing = true;
    CHECK(!b.sfx_load_may_start());
    b.play_writing = false;
    CHECK(b.sfx_load_may_start());
}

// L4 (Task 14 Minor 7): Play's engine-file write runs its cache refresh (deletes in cache/modfiles and modcache/), so
// Settings' mod cache clear does not start while it runs, and the reason is what its row shows
TEST(test_clear_cache_waits_for_cache_refresh) {
    Busy b;
    CHECK(b.cache_clear_may_start());
    CHECK(b.cache_clear_wait_reason() == nullptr);
    b.play_writing = true;
    CHECK(!b.cache_clear_may_start());
    CHECK_EQ(std::string(b.cache_clear_wait_reason()), std::string("Not now: Play is writing the game's files."));
    b.play_writing = false;
    b.sfx_loading = true;
    CHECK(!b.cache_clear_may_start());
    CHECK_EQ(std::string(b.cache_clear_wait_reason()), std::string("Not now: the menu sounds are loading."));
    b.sfx_loading = false;
    CHECK(b.cache_clear_may_start());
}

// U5 (Task 16 Minor 1 and its later item): a Play pressed during the menu sounds' first bank load is never refused for it.
// It waits, its row says "One moment…", and it goes on once the load ends; no other load starts while it waits (one
// straight after would make it wait again). A real refusal still comes first.
TEST(test_play_waits_for_menu_sounds_with_row) {
    Busy b;
    b.sfx_loading = true;   // the first load (start()'s follow_menu_sounds), a mod reader
    b.reading_mods = 1;
    CHECK(b.play_now() == Busy::PlayNow::WaitForSounds);
    CHECK(b.play_wait_reason() == nullptr);   // never a refusal
    CHECK_EQ(std::string(PLAY_WAITS_ROW), std::string("One moment\xE2\x80\xA6"));
    CHECK_EQ(std::string(b.play_row(false)), std::string());   // nothing waits yet
    b.play_waits = true;   // app.cpp play: the wait starts
    CHECK_EQ(std::string(b.play_row(false)), std::string("One moment\xE2\x80\xA6"));
    // the load ends; a profile change meanwhile asked for another: it waits for Play (Play's write then holds it)
    b.sfx_loading = false;
    b.reading_mods = 0;
    CHECK(!b.sfx_load_may_start());
    CHECK(b.play_now() == Busy::PlayNow::Go);   // the poll sees the load ended: Play goes on
    b.play_waits = false;
    CHECK_EQ(std::string(b.play_row(false)), std::string());
    CHECK(b.sfx_load_may_start());
    // a refusal wins over the wait
    b.sfx_loading = true;
    b.cache_clear = true;
    CHECK(b.play_now() == Busy::PlayNow::Refused);
    b.cache_clear = false;
    b.saves = true;
    CHECK(b.play_now() == Busy::PlayNow::Refused);
}

// Task 9 review Minors 1-3: the sounds' wait never outlives what the player did meanwhile. Each poll (app.cpp
// play_after_sounds) asks sounds_wait_step: an exit chosen or requested (Quit, +, HOME -> Close) or Home left drops it
// at once, even mid-load; when the load ends, Play goes on only with nothing on top of Home (a dialog, a keyboard, a
// pushed page or a Dropdown), else it is dropped quietly. The row's one mark ("One moment…") shows while either the
// sounds' wait or the host's focus-settle gate waits, so neither clears it while the other still waits.
TEST(test_play_sound_wait_yields_to_quit_and_leaving_home) {
    using Step = Busy::SoundsWaitStep;
    Busy b;
    CHECK(b.sounds_wait_step(false, true, true) == Step::Drop);   // nothing waits (dropped by an earlier step)
    b.play_waits = true;
    b.sfx_loading = true;
    CHECK(b.sounds_wait_step(false, true, true) == Step::KeepWaiting);
    CHECK(b.sounds_wait_step(false, true, false) == Step::KeepWaiting);   // a dialog during the load: judged at its end
    CHECK(b.sounds_wait_step(true, true, true) == Step::Drop);           // Quit chosen in the same frame
    CHECK(b.sounds_wait_step(false, false, true) == Step::Drop);         // Mods or Settings shown instead of Home
    b.sfx_loading = false;
    CHECK(b.sounds_wait_step(false, true, true) == Step::Play);
    CHECK(b.sounds_wait_step(false, true, false) == Step::Drop);         // a dialog or keyboard open at the load's end
    CHECK(b.sounds_wait_step(true, true, true) == Step::Drop);
    CHECK(b.sounds_wait_step(false, false, true) == Step::Drop);
    // the mark: either wait shows it, the same text; it goes only when neither waits
    b.play_waits = false;
    CHECK_EQ(std::string(b.play_row(true)), std::string(PLAY_WAITS_ROW));   // the gate alone
    b.play_waits = true;
    CHECK_EQ(std::string(b.play_row(false)), std::string(PLAY_WAITS_ROW));  // the gate settled: the sounds still wait
    CHECK_EQ(std::string(b.play_row(true)), std::string(PLAY_WAITS_ROW));
    b.play_waits = false;
    CHECK_EQ(std::string(b.play_row(false)), std::string());
}
