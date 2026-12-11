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
