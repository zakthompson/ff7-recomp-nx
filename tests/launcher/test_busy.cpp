// test_busy.cpp: Task 15 fix round 1: the rules the pages ask before a pool job that reads or rewrites mod files (busy.hpp).
#include "check.hpp"

#include <cstdio>

#include "busy.hpp"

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
