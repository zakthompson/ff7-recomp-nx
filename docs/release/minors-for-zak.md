# Minors for Zak to decide (release 0.1.0)

**Decided 2026-12-15:** the four "fix before release" entries are fixed, the ten "drop" entries are dropped (each marked
below). The entries still awaiting the maintainer, with the final review's new ones, are in
[minors-to-track.md](minors-to-track.md).

**None of these is filed anywhere.** Zak decides each one: fix it before the release (a fix task before the release
candidate), track it (how he says), or drop it. No GitHub issue is opened for any of them without his explicit
approval of that issue (2026-12-14).

The list is complete. It holds:

- every **Issue** row of the release plan's minors triage
  (`docs/superpowers/plans/2026-12-14-nx-release-mvp.md`, "Minors triage"; its source is the M4b rulings doc's
  deferred minors);
- every minor the release plan's own tasks deferred (the SDD ledger's "minor (deferred" lines, Tasks 1-14).

Each entry gives what it is, who would notice it and how, Claude's suggestion and the effort. Ledger items are as the
reviews recorded them; an item found fixed since is marked so. Effort: **XS** minutes, **S** under an hour, **M** a few
hours, **L** a day or more; **+ console** when it needs a console check.

Already fixed, listed for completeness (no decision needed):

- **Task 2 (5), the launcher romfs carries borealis' demo assets:** fixed by ruling R30 (`31de09e`): the kit's
  launcher romfs is trimmed to an allow-list, and the kit gate refuses borealis' fonts and demo pictures. The console
  check of the trimmed romfs is part of Q-REL-2.
- **Task 2 (3), `test_sdl_names.sh` not in `nx_check --fast`, and no check of plain `SDL_*` references:** fixed
  before this release (the M4b final review's M3): `--fast` runs the `sdl_names` step, which checks both the
  definitions and the references (`nm -u`). Suggestion: drop.

## Summary

| Area | Entries | Decided: fixed | Decided: dropped | Open: track |
|---|---|---|---|---|
| Builder | 10 | 4 | 3 | 3 |
| Launcher | 21 | 0 | 3 | 18 |
| Engine | 3 | 0 | 0 | 3 |
| Release, kit and CI | 5 | 0 | 1 | 4 |
| Tests | 12 | 0 | 3 | 9 |
| **All** | **51** | **4** | **10** | **37** |

The four fixed are all builder messages a first-time player sees (`e88c527`). The 37 open entries, with 7 new ones
from the final review, are in [minors-to-track.md](minors-to-track.md).

## Builder

### B1. "another volume" is said for every link failure

*Ledger, Task 7.*
- **What:** when staging can't hard-link the game files and copies them, the log says `stage: copying (the install is
  on another volume)`, also when the reason is a permission error or a FAT/exFAT card (EACCES, EINVAL).
- **Who notices:** a player reading the log, on Windows above all; the copy itself works.
- **Decision (2026-12-15): fixed in `e88c527`.** Suggested: fix before release. The note is now `stage: copying
  (the files can't be linked there)`, whatever the reason.
- **Effort:** XS.

### B2. Developer wording in the frozen builder's output

*Ledger, Task 13.*
- **What:** the frozen app still prints "without -g; --guest-debug keeps it" after the compile, and the lift's script
  names (`run_lift.py` and the others) in its lines and errors.
- **Who notices:** every player, in the first build's output; it reads as noise, not as an error.
- **Decision (2026-12-15): fixed in `e88c527`.** Suggested: fix before release. Frozen, the compile line has no
  `--guest-debug` hint, and the lift's lines and errors say "step N of 3" and what it does, not the script's name. A
  source run keeps the developer wording.
- **Effort:** XS to S.

### B3. About 2000 "put" lines in the guided start's first FTP push

*Ledger, Task 13.*
- **What:** the first push logs one line per uploaded file, about 2000, in the player's window.
- **Who notices:** a first-time player over FTP: the window scrolls for minutes and buries the earlier lines (the
  closing "All done" still shows). `builder.log` keeps them all either way.
- **Decision (2026-12-15): fixed in `e88c527`.** Suggested: fix before release. In the guided start, the push
  (`--ftp`) and the copy (`--sd`) show a progress line every 5 seconds (files and MB so far, seed files kept); each
  file's line goes to `builder.log` only. The command line still shows every file.
- **Effort:** S.

### B4. Ctrl-C on the command line prints a traceback

*Ledger, Task 13.*
- **What:** the guided start catches Ctrl-C ("Stopped.", exit 130); a build started with options doesn't, and
  Python's traceback shows.
- **Who notices:** a player or script user who stops a command-line build.
- **Decision (2026-12-15): fixed in `e88c527`.** Suggested: fix before release. A command-line build stopped
  with Ctrl-C prints "Stopped." and exits 130 with no traceback (`builder.log` says which step was stopped). The
  compile pool starts nothing new and kills the compilers still running instead of waiting for them.
- **Effort:** XS.

### B5. The push record is keyed by the mount path

*Ledger, Task 13 (#7).*
- **What:** `.pushed.json` remembers what was copied to an SD folder by its path. Two cards used in turn at the same
  drive letter or mount point share one record, so a file of the same size that changed may be skipped on the other
  card.
- **Who notices:** a player who keeps two cards and swaps them in the same reader; rare, and only for same-size files.
- **Suggestion:** track (key the record by something on the card, such as a marker file).
- **Effort:** S to M.
- **Outcome:** fixed (4c05499, 2713b9c, 537530e): the card carries a random name (`ff7-recomp-nx/card-id.txt`), and
  the push record is kept by it, not by the path or the address.

### B6. Small leftovers in the copy and push code

*Ledger, Task 7.*
- **What:** `record()` leaves `.pushed.json.tmp` behind when the disk is full; `lift.py`'s `copied` is unused; a few
  `ftp.py` prints bypass the log's cp1252-safe output (theoretical: the push runs them through the log today). In
  the tests, a comment says "same-size replacement" where the test only deletes, and no test covers the push
  record's host key.
- **Who notices:** nobody in normal use; a stray `.tmp` file after a full disk.
- **Suggestion:** track (fold into the next change there).
- **Effort:** XS.

### B7. A case-sensitive comparison of the package folder

*Ledger, Task 5.*
- **What:** `package_dir` compares paths case-sensitively, so on Windows and macOS a path to the package that differs
  only in letter case is taken for another folder.
- **Who notices:** nobody seen; a player who types the package's path by hand in another case could get a confusing
  "not found" for the bundled LLVM or kit.
- **Suggestion:** track. (The same ledger line's other two items, the fetch_llvm.py wording and the POSIX-only
  fixtures, were fixed by Tasks 12 and 14.)
- **Effort:** XS.

### B8. The exe is hashed twice on the same-settings path

*Ledger, Task 13.*
- **What:** "Use the same settings as last time?" checks the FF7 folder, and the build checks it again: `ff7_en.exe`
  is hashed twice.
- **Who notices:** nobody: about a second.
- **Decision (2026-12-15): dropped.** Suggested: drop.
- **Effort:** XS.

### B9. Tests call private helpers

*Ledger, Task 13 (#10).*
- **What:** some tests and modules call `_private` helpers of other modules.
- **Who notices:** a contributor refactoring those modules.
- **Decision (2026-12-15): dropped.** Suggested: drop.
- **Effort:** XS.

### B10. The ELF reader's leftovers

*Ledger, Task 1.*
- **What:** `elf.py`'s `put()` buffer is unbounded for a huge virtual address, and the symbol table's link type is not
  checked. The ELFs it reads are the builder's own ld.lld output.
- **Who notices:** nobody: a malformed ELF would have to come from our own link.
- **Decision (2026-12-15): dropped.** Suggested: drop. (The same line's `e_shstrndx` 0 and the fixtures' `-text`
  were fixed in Task 1's fix round and Task 14.)
- **Effort:** XS.

## Launcher

### L1. A throw in `ui::start` skips the thread join on the way out

*Triage table: Task 14 (4).*
- **What:** `ui::start` makes the download queue and restores it before it subscribes to the exit; a throw in between
  skips the join, and the exit takes the `svcExitProcess` branch.
- **Who notices:** only if the launcher fails while starting (out of memory, say): the app then ends through the HOME
  menu path instead of a clean return to hbmenu. Not seen.
- **Suggestion:** track (start-up ordering next to the exit path: it needs its own console check).
- **Effort:** M + console.

### L2. Modcache stamps have whole-second times

*Triage table: Task 3 (2).*
- **What:** `mtime_ms` keeps whole seconds, so a mod file replaced within the same second as its stamp looks
  unchanged.
- **Who notices:** almost nobody: a mod updated twice within a second could keep a stale cached file until the cache
  is cleared.
- **Suggestion:** track.
- **Effort:** S.

### L3. The scale cap reads only the first `internal_resolution_scale` line

*Triage table: Task 4 (6).*
- **What:** with the key twice in `FFNx.toml`, the launcher's cap applies to the first one.
- **Who notices:** only someone who edits `FFNx.toml` by hand and repeats the key.
- **Decision (2026-12-15): dropped.** Suggested: drop.
- **Effort:** XS.

### L4. A failed preview-cache write isn't logged

*Triage table: Task 6.*
- **What:** `PreviewCache::fetch` doesn't log a failed `write_atomic`.
- **Who notices:** whoever reads launcher.log for a missing mod preview: there is no line saying why.
- **Suggestion:** track (one log line, with the next launcher change).
- **Effort:** XS.

### L5. A download's "installed" and "up to date" are read when it is added

*Triage table: Task 7.*
- **What:** the Downloads row takes the mod's installed and up-to-date state when it is queued, not when it runs.
- **Who notices:** a player who installs the same mod another way while it waits in the queue: the row's status is
  stale.
- **Suggestion:** track.
- **Effort:** S.

### L6. The DNS lookup can't be cancelled

*Triage table: Task 7.*
- **What:** curl 7.69.1 (the portlib) resolves names synchronously; a lookup stuck on a bad network can't be
  cancelled.
- **Who notices:** a player on a bad network who cancels a download or quits: it waits for the resolver's timeout.
- **Suggestion:** track (needs a threaded resolver, which the portlib's curl doesn't have).
- **Effort:** M to L.

### L7. The `.7z` and `.zip` limits

*Triage table: Task 8 (M3-M7).*
- **What:** a filter or BCJ2 block can't be cancelled mid-decode; a stored `.7z` over 256 MB is refused; the streaming
  dictionary isn't bounded by the memory cap (an out-of-memory is reported, not a crash); solid blocks undercount the
  free space needed; the zip unpack has no size and free-space check first.
- **Who notices:** players with very large mods: a slow cancel, a refusal, or a card that fills mid-unpack. The first
  two are in the README's known issues.
- **Suggestion:** track (one item).
- **Effort:** L.

### L8. The thread pool can come back after its shutdown

*Triage table: Task 2.*
- **What:** `global()` recreates borealis' pool after `shutdownGlobal`, so an async call after the launcher's
  shutdown would start 8 threads nobody stops.
- **Who notices:** nobody today (no such call); a future change that posts work late could hang or break the exit.
- **Suggestion:** track (a shut-down flag; launcher-side, before `exit()`).
- **Effort:** S + console.

### L9. The error buzz at a list's end isn't debounced

*Triage table: Task 10.*
- **What:** holding the D-pad at the end of a list plays the error sound (`SOUND_FOCUS_ERROR`) at the key-repeat
  rate.
- **Who notices:** a player holding the D-pad at a list's end.
- **Suggestion:** track.
- **Effort:** S.

### L10. Loading the mod list on a pool thread is unverified for races

*Triage table: Task 10.*
- **What:** `mod_files` and `ff7_mods_load` run on a pool thread; their concurrency with the UI was not verified.
- **Who notices:** nobody seen; a race would show as a rare wrong list or crash on the Mods pages.
- **Suggestion:** track.
- **Effort:** M.

### L11. A crash between a trim's swap and its mark

*Triage table: Task 11.*
- **What:** a crash or power cut after the Mod Trimmer swaps the file and before `ModTrimmer::mark` leaves the mod
  trimmed but not recorded as trimmed (a window that predates the launcher port).
- **Who notices:** a player whose console loses power mid-trim; the mod then shows as untrimmed.
- **Suggestion:** track.
- **Effort:** S.

### L12. The trim's `g_rewriting` race

*Triage table: Task 11.*
- **What:** `g_rewriting` is checked but not held under `g_swap`, so a load racing a trim's start on a stale
  `.trimming` fails the trim ("cannot replace"); the original is kept.
- **Who notices:** rarely, a trim that fails with a message; no data is lost.
- **Suggestion:** track.
- **Effort:** S.

### L13. Language on two pages

*Triage table: Task 14 (11).*
- **What:** the game's language is set on both Game files and Settings, and its choices have no details.
- **Who notices:** a player looking for it: it is in two places.
- **Suggestion:** track.
- **Effort:** S.

### L14. No per-mod conflict notes on an installed mod's page

*Triage table: Task 15 (5).*
- **What:** Android's installed-mod page lists that mod's conflicts; the Switch page doesn't.
- **Who notices:** a player with conflicting mods (the Mods page still shows conflicts).
- **Suggestion:** track.
- **Effort:** M.

### L15. Get mods recomputes its choices on every progress tick

*Triage table: Task 15 (7).*
- **What:** `choices()` runs again for every download progress update.
- **Who notices:** nobody seen; CPU on the launcher's thread while downloading.
- **Suggestion:** track.
- **Effort:** S.

### L16. `record_installed` loads everything on the main thread

*Triage table: Task 15 (8).*
- **What:** recording an install does a full `load()` on the main thread, when an install ends and at exit.
- **Who notices:** perhaps a frame hitch when an install finishes, with many mods.
- **Suggestion:** track.
- **Effort:** S.

### L17. The "Checking…" toast shows only when a reader is already running

*Triage table: Task 15.*
- **What:** the conflict check's "Checking…" toast appears only if a reader was already running.
- **Who notices:** hardly: a short check shows no toast.
- **Decision (2026-12-15): dropped.** Suggested: drop.
- **Effort:** XS.

### L18. Play refusals and the download queue

*Ledger, Task 8.*
- **What:** the wait for a swap claim can't be cancelled; after a refused Play, each later Play press still stops and
  restores the queue (the host could say "refused this start"); jobs that bailed in the 3-second window aren't
  retried.
- **Who notices:** only after a fail-safe Play refusal, which is rare: a download may need a manual Retry.
- **Suggestion:** track.
- **Effort:** S to M.

### L19. Mod placement's journal edge cases

*Ledger, Task 8 (after the L2 fix).*
- **What:**
  - on Horizon, the "in" marker's write deletes the journal first, and a power cut in that window orphans
    `<name>.old` (a later install says it is "in the way", or an `F.old` mod appears); the fix is a separate
    `.placed` marker;
  - uninstall doesn't check its "in" write, and its log line says more than it did;
  - uninstall takes no swap claim;
  - the marker assumes the rename's directory update is durable.
- **Who notices:** a player whose console loses power during an install or uninstall, rarely.
- **Suggestion:** track (one item).
- **Effort:** M + console.

### L20. Small Home and Settings leftovers

*Ledger, Task 9.*
- **What:** U1: Play's fallback to the old speed and turbo keys differs from Android's (unreachable on the Switch:
  nothing writes those keys); U2: no toast when an install adds no mods (by design: nothing was added); U5: a
  Continue press marks the Play row with "One moment…"; `settings_rows.hpp:24` is over 120 columns.
- **Who notices:** the "One moment…" on Play after pressing Continue, briefly.
- **Decision (2026-12-15): dropped.** Suggested: drop (U5's mark can ride along with any later Home change).
- **Effort:** XS.

### L21. Leaving Home while Play waits

*Ledger, Task 9.*
- **What:** `home_shown()` is still true in the frame Home is left (sync tasks run before borealis' deletion pool),
  so Play can start in that one frame; `~HomePage`'s log line says "Home was left" during the exit; a fading dialog
  drops Play's wait without a log line.
- **Who notices:** nobody seen: a one-frame window, and log wording.
- **Suggestion:** track.
- **Effort:** S.

## Engine

### E1. A rejected 120 Hz request isn't retried

*Triage table: Task 12.*
- **What:** if the system refuses the 120 Hz request once, the game doesn't ask again until the wanted rate changes.
- **Who notices:** a player in 120 FPS mode, if the refusal happens (a dock change, say): 60 Hz for the rest of the
  session.
- **Suggestion:** track.
- **Effort:** S + console.

### E2. Releasing a higher shortcut fires a held lower one

*Triage table: F3 M1.*
- **What:** in FFNx's shortcut mode (L3), releasing a higher-priority combo while a lower one is held fires the lower
  one (pinned by `test_combo_changes`; not a regression).
- **Who notices:** a player holding two shortcut combos at once.
- **Suggestion:** track.
- **Effort:** S.

### E3. "Waiting for shortcut input.." fades early

*Triage table: F3.*
- **What:** at high frame rates the popup fades before the shortcut mode ends, so there is no cue while the pad is
  held from the game.
- **Who notices:** a player at 120 FPS or at speed: the pad seems to ignore input for a moment with nothing on screen.
- **Suggestion:** track.
- **Effort:** S.

## Release, kit and CI

### R1. The launcher romfs glob lacks `CONFIGURE_DEPENDS`

*Triage table: Task 2 (2).*
- **What:** `cmake/borealis.cmake`'s `GLOB_RECURSE` of the romfs has no `CONFIGURE_DEPENDS`, so a new resource file
  needs a re-configure to reach the build.
- **Who notices:** a contributor adding a launcher resource.
- **Suggestion:** track (or a one-word fix with the next launcher build change).
- **Effort:** XS.

### R2. The link comparison tool's gaps

*Ledger, Task 3 (two lines).*
- **What:** `tools/nx/compare_links.py` (the go/no-go comparison of the GCC and lld links):
  - check 3 can compare nothing (require at least one instruction and size/4);
  - check 7 silently drops mismatched copies and scans `runtime.o` only;
  - check 5 allows strong/weak pairs without a ruling;
  - label collisions (section and offset without the file, `.got`, a pointer by section only);
  - an adrp page is lost if unconsumed;
  - check 9 doesn't compare the LSDA action and type tables;
  - a stale `report.md` after a crash; the `_veneer` suffix exempts any symbol;
  - the GNU gap bound uses address alignment, not `sh_addralign`; `_stub_extent` applies beyond R15, and the report
    misstates its scope; check 6(b) doesn't check a size tag without an address tag;
  - the allocated sections' order is not compared (it was identical in this run);
  - tests missing for a wrong TLS offset, a missing or mid terminator, check 1's accounting, a GOT FAIL, check 4's
    caller outside a wrap, `_stub_extent`, 6(b)-(e) and the MOD0 words.
- **Who notices:** nobody now (the comparison passed and is done); it matters if the tool is reused for a new kit,
  linker or `switch.ld`.
- **Suggestion:** track (before the tool is reused).
- **Effort:** M.

### R3. Kit tooling leftovers

*Ledger, Task 4.*
- **What:** `parse_nm` misses GNU's `u` and `i` symbol types; `build_kit.sh`'s comment still says the launcher goes
  into `rt/` and `romfs/` (kit format 1); `romfs.bin` isn't checked to be non-empty; a newlib placement docstring
  about joined `-I`; the gate doesn't look for the packer's `$DEVKITPRO` path; `TOOLCHAIN` has no manifest of the
  block's libraries.
- **Who notices:** a contributor reading the kit scripts; an empty romfs would show as a launcher with no resources.
- **Suggestion:** track.
- **Effort:** S.

### R4. Release-check leftovers

*Ledger, Task 14.*
- **What:** `kit_gate`'s `romfs_paths` crashes (and so refuses: fail-closed) on a malformed romfs image instead of
  saying why; release.yml's Windows native-library listing doesn't strip its folder prefix; ~~the minos check skips a
  library whose minos it can't read~~ **fixed** (the final review's fix wave): the step now fails on a file whose
  minos it can't read, and checks `llvm/bin` too, against 14.0 (README.md's floor is now macOS 14: LLVM 23.1.5's
  clang and lld are built for 14.0).
- **Who notices:** the release manager reading the rc's logs (RELEASING.md step 6): a longer Windows listing.
- **Suggestion:** track.
- **Effort:** XS to S.

### R5. `--version-names=VALUE` isn't detected

*Ledger, Task 6.*
- **What:** `make_kit.py`'s `--version-names` is detected only in its space form; CMake uses that form.
- **Who notices:** nobody.
- **Decision (2026-12-15): dropped.** Suggested: drop.
- **Effort:** XS.

## Tests

### T1. `--full` passes with skipped movie steps

*Triage table: Task 1 (1).*
- **What:** without `build/ffmpeg-mac`, `nx_check --full` ends green with the FFmpeg movie steps SKIPPED.
- **Who notices:** a contributor who never built FFmpeg for the Mac believes the movie scripts passed.
- **Suggestion:** track (a loud summary line, or build it on demand).
- **Effort:** S.

### T2. `test_settings` doesn't check that no `.part` is left

*Triage table: Task 3 (4).*
- **What:** `test_settings.cpp:949` doesn't assert that a failed write leaves no `.part` file.
- **Who notices:** nobody, unless that cleanup regresses.
- **Suggestion:** track.
- **Effort:** XS.

### T3. `test_profile_xml` doesn't read an option back

*Triage table: Task 4 (5).*
- **What:** the test reads through `ff7_mods_conflicts_json`, not `ff7_mods_load`, so it doesn't check that an option
  (`x=2`) is read back.
- **Who notices:** nobody, unless that path regresses.
- **Suggestion:** track.
- **Effort:** XS.

### T4. The downloader's test gaps

*Triage table: Task 7.*
- **What:** `fetch_200_restarts` doesn't check the request sequence; no test that a pause during Installing keeps
  unpacking.
- **Who notices:** nobody, unless those regress.
- **Suggestion:** track.
- **Effort:** S.

### T5. The save files' test gaps

*Triage table: Task 9 (M6).*
- **What:** no tests for a header whose size isn't 216, a hostile `saved_at`, the remove fallback, a swap rollback, a
  truncated zip central directory, a zero-length unzip input.
- **Who notices:** nobody, unless those paths regress.
- **Suggestion:** track.
- **Effort:** S to M.

### T6. Other launcher and engine test gaps

*Triage table: Task 14 (9), Task 15 (4), Task 16 (5), F3 M3, R5; ledger, Task 10's review.*
- **What:** no test pins `kind_of`'s coverage of the `t` and `c` rows; `requirements_cycle` should assert exactly
  `[a,b]`; `bank_matches_profile_stamp` doesn't cover a mid-loop cut on a held set; the shortcut test model
  reimplements the caller's wiring, has no hold-once test for Square and Triangle, and never runs the soft-reset or
  failed-skip unclaim path; R5's tests pin the helper and constants, not the borealis wiring.
- **Who notices:** nobody, unless those regress (the console checks cover the wiring).
- **Suggestion:** track (one item).
- **Effort:** M.

### T7. The exit-path guard's reach

*Triage table: Task 2.*
- **What:** `tests/nx/test_exit_path_guard.py` scans tracked files only, and doesn't catch a new destructor or atexit
  registration (one way code gets after the atexit handlers).
- **Who notices:** a contributor whose change adds an atexit registration passes the guard; the console would show it.
- **Suggestion:** track (the rule is in CONTRIBUTING and DEVELOPMENT; review catches it meanwhile).
- **Effort:** M.

### T8. The headless title-cursor flake

*Ledger, Task 10 (R26).*
- **What:** `run_headless_mac.sh --ffnx`'s title-cursor step saw a "double move" once in three bases under background
  QoS; it passed 3 of 3 alone.
- **Who notices:** a contributor whose `--full` fails once at random.
- **Suggestion:** track.
- **Effort:** S.

### T9. The `-g` check's multiset comparison

*Ledger, R25 follow-up.*
- **What:** `builder_e2e.sh` step 3 compares instruction words and relocations as separate multisets, so a relocation
  re-paired with another word (a `bl A`/`bl B` swap) would pass; its failure message doesn't say whether the size, the
  words or the relocations differed.
- **Who notices:** a contributor debugging a step 3 failure; a swap is very unlikely from a scheduler.
- **Suggestion:** track.
- **Effort:** S.

### T10. The frozen builder's test leftovers

*Ledger, Task 12.*
- **What:** a test leaves a helper in `sys.modules`; the UTF-8 mode and `freeze_support` tests read the source (ast)
  only (a manual frozen run checked the behaviour); spawn with a function a kit defines is untested (no lifter uses
  multiprocessing).
- **Who notices:** nobody.
- **Decision (2026-12-15): dropped.** Suggested: drop.
- **Effort:** XS to S.

### T11. The ELF reader's test gaps

*Ledger, Task 1 and its fix round's review.*
- **What:** no build-id test; no tests of the bss and data shapes; a misnamed test; no tests for XINDEX without its
  table, `SHN_ABS` or a non-STRTAB link.
- **Who notices:** nobody.
- **Decision (2026-12-15): dropped.** Suggested: drop.
- **Effort:** XS to S.

### T12. Launcher fixes checked only by compiling

*Ledger, Task 8.*
- **What:** the L5 and L6 fixes' UI wiring is compile-checked only (the logic is tested in the core); and the console
  queue's history quotes the old un7z line.
- **Who notices:** nobody; the Q-REL-2 console session exercises the Mods pages.
- **Decision (2026-12-15): dropped.** Suggested: drop.
- **Effort:** XS.
