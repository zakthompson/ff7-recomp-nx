// busy.hpp: the launcher's pool jobs that must not overlap, and the rules the pages ask before starting one (Task 15).
// Horizon cannot rename or delete a file another thread has open, so a job that rewrites mod files (the Mod Trimmer's run,
// a remove) waits for the jobs that read them (the mod-info warm-up, the conflict check), and those wait for it. Pure
// state: the UI keeps one (app.hpp's busy(), main thread only).
#pragma once
#include <string>

#include "fsutil.hpp"

namespace ff7l {

// What a save job asked for while another runs is told (app.hpp's save_job; play_wait_reason)
constexpr const char *SAVES_BUSY = "Not now: the save files are being changed.";
// U5: the Play row's mark while a Play waits for the menu sounds' load (Busy::play_row)
constexpr const char *PLAY_WAITS_ROW = "One moment\xE2\x80\xA6";

struct Busy {
    bool catalog = false;       // refresh_catalogs: Settings' catalog add and remove wait (subscriptions.json, subs)
    bool cache_clear = false;   // Settings' mod cache clear, the clear at the start, or a removed mod's files being deleted
                                // (app.cpp delete_behind_dialog): Play waits (its cache refresh deletes in the same folders)
    int reading_mods = 0;       // mod readers running: the mod-info warm-up and the Mods page's conflict check
    std::string trimming;       // the library file the Mod Trimmer has open ("" = none): its dry run or its run
    bool trim_writing = false;  // the Mod Trimmer's run (it rewrites `trimming`) waits to start or runs
    bool sfx_loading = false;   // the menu sounds' bank loads (app.cpp follow_menu_sounds): a mod reader, counted in
                                // reading_mods too, that also unpacks the mods' sounds into cache/modfiles
    bool play_writing = false;  // Play's engine files are being written (app.cpp write_and_commit): its cache refresh
                                // deletes in cache/modfiles
    bool play_waits = false;    // U5: a Play pressed during the bank's load waits for it to end (app.cpp play)
    bool saves = false;         // a save job on the pool (the Save states page: the list's swap recovery, a move, a delete,
                                // an import): one at a time, as they pick and rename files in game/save and savestates/

    // The bank's load reads the mods (it waits while a trim writes) and writes in cache/modfiles (it waits for the mod
    // cache clear, which empties that folder, and the clear waits for it; and for Play's write, whose cache refresh
    // deletes there: Task 16 fix round 1). U5: nor while a Play waits for a load to end (one straight after would make it
    // wait again); Play's write then holds it, and it starts once Play has gone back.
    bool sfx_load_may_start() const { return reading_may_start() && !cache_clear && !play_writing && !play_waits; }
    bool cache_clear_may_start() const { return cache_clear_wait_reason() == nullptr; }
    // Why Settings' mod cache clear must not start now (nullptr: it may): the bank's load unpacks into cache/modfiles,
    // and Play's engine-file write runs its cache refresh in the same folders (L4). Its row shows the reason.
    const char *cache_clear_wait_reason() const {
        if (sfx_loading) return "Not now: the menu sounds are loading.";
        if (play_writing) return "Not now: Play is writing the game's files.";
        return nullptr;
    }
    // Why Play must not start now (nullptr: it may): its engine files' cache refresh deletes in the folder a mod cache
    // clear is emptying, a trim rewrites a mod the profile names, and the relaunch would cut a save job short (the Java's
    // busy flag disabled Play through background(), :4240-4241). The mod readers never hold Play, and the bank's load
    // (sfx_loading, which also unpacks into cache/modfiles) is waited for, not refused (app.cpp play; fix round 1).
    const char *play_wait_reason() const {
        if (cache_clear) return "Not now: the mod cache is being cleared.";
        if (!trimming.empty()) return "Not now: a mod is being trimmed.";
        if (saves) return SAVES_BUSY;
        return nullptr;
    }
    // U5 (Task 16 Minor 1): what Play's click does now. Refused: play_wait_reason() says why. WaitForSounds: the bank's
    // load runs (a start's first, short): Play waits for it, its row shows PLAY_WAITS_ROW, and it goes on once the load
    // ends; it is never refused for it. Go: on to the missing-file check, the gate and the write.
    enum class PlayNow { Go, WaitForSounds, Refused };
    PlayNow play_now() const {
        if (play_wait_reason()) return PlayNow::Refused;
        if (sfx_loading) return PlayNow::WaitForSounds;
        return PlayNow::Go;
    }
    // Quick Launch's Play, about a second after the start, waits for the clear of "Clear it when the game closes" (it would
    // be refused, and lost): asked again until it has ended.
    bool quick_launch_waits() const { return cache_clear; }
    // The Play row's one mark (review Minor 3): PLAY_WAITS_ROW while a Play waits for the sounds or the host's
    // focus-settle gate waits (gate_waiting), else "". Both set and clear it through this, so neither clears it
    // while the other still waits.
    const char *play_row(bool gate_waiting) const { return play_waits || gate_waiting ? PLAY_WAITS_ROW : ""; }
    // Review Minors 1-2: each poll of the sounds' wait (app.cpp play_after_sounds). Drop (the wait ends quietly, its
    // mark cleared): nothing waits any more, an exit is chosen or requested (exit_chosen: Quit, +, HOME -> Close; the
    // poll may run in the very frame Quit was pressed), or Home is no longer shown (home_shown: another tab is). While
    // the load runs: KeepWaiting. Once it has ended: Play only with nothing on top of Home (nothing_on_top: no dialog,
    // keyboard, Dropdown or pushed page), else Drop.
    enum class SoundsWaitStep { KeepWaiting, Play, Drop };
    SoundsWaitStep sounds_wait_step(bool exit_chosen, bool home_shown, bool nothing_on_top) const {
        if (!play_waits || exit_chosen || !home_shown) return SoundsWaitStep::Drop;
        if (sfx_loading) return SoundsWaitStep::KeepWaiting;
        return nothing_on_top ? SoundsWaitStep::Play : SoundsWaitStep::Drop;
    }

    // The Mod Trimmer's dry run (run_trim with run = false) only reads the mod, as the readers do: it overlaps them (the
    // options dialog's own save starts a conflict check just before it) and waits only for another trim.
    bool trim_dry_run_may_start() const { return trimming.empty(); }
    // Its run renames and deletes the mod's files: it starts once no reader has them open (it waits: it is not refused).
    bool trim_write_may_start() const { return reading_mods == 0; }
    // A reader (the warm-up, the conflict check) waits while the trim writes; a dry run does not hold it up.
    bool reading_may_start() const { return !trim_writing; }
    // file's remove or update waits while it is trimmed (its dry run too: the file is open)
    bool is_trimming(const std::string &file) const { return !trimming.empty() && lower_ascii(trimming) == lower_ascii(file); }
    // L5: Downloads' Retry of a mod (name) whose installed file ("" = not installed) is trimmed waits, as Get mods' Update
    // does: the worker would replace the file the trim reads or rewrites. "" = it may go back in the queue.
    std::string retry_refusal(const std::string &name, const std::string &installed_file) const {
        if (installed_file.empty() || !is_trimming(installed_file)) return std::string();
        return "Not now: " + name + " is being trimmed. Wait for the trim to finish.";
    }
    // L5: the trim's run, asked for from its confirm, asks again what the dry run asked: no other trim, and the mod
    // (title) not in Downloads (in_downloads: DownloadQueue::pending, an update queued while the confirm was open).
    // "" = it may start.
    std::string trim_run_refusal(const std::string &title, bool in_downloads) const {
        if (!trim_dry_run_may_start()) return "Not now: another mod is being trimmed.";
        if (in_downloads) return title + " is in Downloads; wait for it to finish first.";
        return std::string();
    }
};

}  // namespace ff7l
