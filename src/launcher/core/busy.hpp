// busy.hpp: the launcher's pool jobs that must not overlap, and the rules the pages ask before starting one (Task 15).
// Horizon cannot rename or delete a file another thread has open, so a job that rewrites mod files (the Mod Trimmer's run,
// a remove) waits for the jobs that read them (the mod-info warm-up, the conflict check), and those wait for it. Pure
// state: the UI keeps one (app.hpp's busy(), main thread only).
#pragma once
#include <string>

#include "fsutil.hpp"

namespace ff7l {

struct Busy {
    bool catalog = false;       // refresh_catalogs: Settings' catalog add and remove wait (subscriptions.json, subs)
    bool cache_clear = false;   // Settings' mod cache clear: Play waits (its cache refresh deletes in the same folders)
    int reading_mods = 0;       // mod readers running: the mod-info warm-up and the Mods page's conflict check
    std::string trimming;       // the library file the Mod Trimmer has open ("" = none): its dry run or its run
    bool trim_writing = false;  // the Mod Trimmer's run (it rewrites `trimming`) waits to start or runs

    // The Mod Trimmer's dry run (run_trim with run = false) only reads the mod, as the readers do: it overlaps them (the
    // options dialog's own save starts a conflict check just before it) and waits only for another trim.
    bool trim_dry_run_may_start() const { return trimming.empty(); }
    // Its run renames and deletes the mod's files: it starts once no reader has them open (it waits: it is not refused).
    bool trim_write_may_start() const { return reading_mods == 0; }
    // A reader (the warm-up, the conflict check) waits while the trim writes; a dry run does not hold it up.
    bool reading_may_start() const { return !trim_writing; }
    // file's remove or update waits while it is trimmed (its dry run too: the file is open)
    bool is_trimming(const std::string &file) const { return !trimming.empty() && lower_ascii(trimming) == lower_ascii(file); }
};

}  // namespace ff7l
