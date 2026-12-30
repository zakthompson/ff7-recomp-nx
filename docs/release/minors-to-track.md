# Minors to track (release 0.1.0)

The list awaiting the maintainer: every entry of [minors-for-zak.md](minors-for-zak.md) still suggested "track" after
the 2026-12-15 decisions (B1-B4 fixed, the ten "drop" entries dropped), and seven new ones from the release's final
review, plus four from the reviews of the B1-B4 fixes and the music fix (Q-REL-3), and one the maintainer noticed on the console. Entries keep their numbers from
minors-for-zak.md; the new ones continue each area's numbering (B11 to B15, E4, E5, R6 to R9, T13).

## Outcome (the maintainer, 2026-12-15)

- **Fixed for 0.1.0:** B11, B12, B13, E3 and L14 (each entry below says where).
- **GitHub issues:** L7 is [#1](https://github.com/zakthompson/ff7-recomp-nx/issues/1) and E5 is
  [#2](https://github.com/zakthompson/ff7-recomp-nx/issues/2).
- **Every other entry is dropped.** It comes back only if someone else reports it. The entries stay below as the
  record of what was known.

No GitHub issue is opened for any entry without the maintainer's explicit approval of that issue.

Each entry gives what it is, who would notice it and how, the suggestion and the effort. Effort: **XS** minutes, **S**
under an hour, **M** a few hours, **L** a day or more; **+ console** when it needs a console check.

## Summary

| Area | From minors-for-zak.md | New | Entries |
|---|---|---|---|
| Builder | 3 | 5 | 8 |
| Launcher | 18 | 0 | 18 |
| Engine | 3 | 2 | 5 |
| Release, kit and CI | 4 | 4 | 8 |
| Tests | 9 | 1 | 10 |
| **All** | **37** | **12** | **49** |

## Builder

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

### B11. The work folder grows with each kit update

*Final review (2026-12-15), new.*
- **What:** a zip kit is unpacked to `<work>/kit/<VERSION>/` (about 130 MB) and the objects go to
  `<work>/obj/<lift key>-<COMPILEVERSION>-clang<version>-<g|nog>/`; neither is ever pruned, so each kit update adds an
  unpacked kit, and each new COMPILEVERSION (or LLVM) a full set of objects, beside the old ones.
- **Who notices:** a player who keeps updating with the guided start (its work folder is in the app's data folder):
  disk use grows by a few hundred MB per update, with nothing saying so.
- **Suggestion:** track (after a build succeeds, remove the kit folders and object folders it did not use, and say so
  in the log).
- **Effort:** S.
- **Outcome:** fixed (f3d8c7a, 09f391c): after a successful build the builder removes the kit and object folders it did
  not use, by name and content, and logs each one.

### B12. Self-test check 6 counts a warning as a failure

*Final review (2026-12-15), new.*
- **What:** `--self-test`'s sixth check (the lift's Python running a script in a non-ASCII folder) runs it with stderr
  merged into stdout and compares the output with the line the script prints, so a warning printed while importing
  (a `DeprecationWarning` from a newer Python or a bundled module, say) fails the check though the script ran.
- **Who notices:** a player whose self-test shows FAIL for check 6 while the build itself would work.
- **Suggestion:** track (read stdout alone for the line; keep stderr for the failure message).
- **Effort:** XS.
- **Outcome:** fixed (e678419): check 6 reads stdout alone; stderr is shown only in a FAIL.

### B13. Ctrl-C leftovers

*Review of the B1-B4 fixes (2026-12-15), new.*
- **What:** (1) Ctrl-C kills the running clang processes but not any children they started (on Windows, the t64
  launcher in front of clang is the likely case); (2) a Ctrl-C in the guided start writes no "stopped" line to
  builder.log, so the log just ends; (3) once stop is set, the macOS Gatekeeper hint is skipped even when it was the
  cause.
- **Who notices:** (1) a Windows player who stops a build and finds a clang still running; (2) someone reading a
  builder.log that was sent to them; (3) a Mac player who stops a build that Gatekeeper had already blocked.
- **Suggestion:** track.
- **Effort:** S.
- **Outcome:** fixed (80c8ae5, 7dc2354, ad1f6cc): on Windows, Ctrl-C ends each compile's process tree with
  taskkill; the guided start logs "stopped (Ctrl-C)"; the Gatekeeper hint is kept for a kill the stop didn't send. On
  macOS and Linux it still kills the compiler process alone.

### B14. The frozen comma-path error names `--work`

*Review of the B1-B4 fixes (2026-12-15), new.*
- **What:** in the packaged builder, the error for a work folder whose path holds a comma names the `--work` option,
  which a guided-start player never typed.
- **Who notices:** a player whose user folder name has a comma in it.
- **Suggestion:** track (word it as "the folder <path>" in the guided start).
- **Effort:** XS.

### B15. The push progress is silent on one slow file

*Review of the B1-B4 fixes (2026-12-15), new.*
- **What:** the guided start's push progress prints every 5 s between files, so a single large file (the NRO over a slow
  link) shows nothing until it is done, and a push under 5 s prints no progress line at all.
- **Who notices:** a player pushing over FTP on slow Wi-Fi: the window seems stuck for a minute.
- **Suggestion:** track (report bytes within a file too).
- **Effort:** S.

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
- **Outcome:** GitHub issue [#1](https://github.com/zakthompson/ff7-recomp-nx/issues/1), fixed for 0.3.1.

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
- **Outcome:** fixed (63f6746, 43c104b): an installed mod's page lists its own conflict notes from the Mods page's
  latest check.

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
- **Outcome:** fixed (f418446, e08d93b, nx-0018): the popup stays up while the shortcut mode is on, at any frame
  rate and speed.

### E4. Music fallback leftovers (nx-0017)

*Review of the music fix (2026-12-15), new.*
- **What:** (1) the once-per-track table (`NoteOnce`, `ff7r_music.h`) has no lock and no comment saying it is used from
  the game thread only (true today: every caller is a play_music or midi hook); (2) a track already noted as missing is
  still looked up in both folders on each try, and each name variant FFNx tries costs one more check in
  `data/music_ogg`; (3) `tests/ffnx_port/test_music.cpp`'s comment calls its function-local static "a namespace-scope
  object"; (4) the glue in the patch (where the log calls sit) has no host test, only the console check.
- **Who notices:** a contributor who later calls the music lookup from another thread (1), or reads the test (3);
  (2) is a few extra file checks per field change, unnoticeable.
- **Suggestion:** track (one patch revision covers 1-3).
- **Effort:** S.

### E5. The speed booster makes the movies choppier

*The maintainer, on the console (2026-12-15), new; present since the boosters came in.*
- **What:** with the speed booster on, the pre-rendered movies (FMVs) play more choppily than at 1x. Not checked yet
  whether upstream (Android, PC) does the same. README's known issues already say "movies stutter at 2x and 3x
  speed".
- **Who notices:** a player who keeps the speed booster on through a story scene.
- **Suggestion:** track (first check upstream; if it is the port, hold the speed at 1x while a movie plays).
- **Effort:** S to M + console.
- **Outcome:** GitHub issue [#2](https://github.com/zakthompson/ff7-recomp-nx/issues/2).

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

### R6. `pe_imports` accepts `ext-ms-win-*` API sets as static imports

*Final review (2026-12-15), new.*
- **What:** `tools/release/pe_imports.py` counts both `api-ms-win-*` and `ext-ms-win-*` as names Windows resolves
  itself. The `ext-ms-win-*` sets are optional: present or not depending on the Windows edition (SKU), so a static
  import of one can fail to load where the set is missing, and the check would not say so.
- **Who notices:** nobody today; a player on a Windows edition without that set, if a future LLVM or Python build
  imports one statically.
- **Suggestion:** track (accept `api-ms-win-*` only, or `ext-ms-win-*` only as a delay-load import).
- **Effort:** XS.

### R7. release.yml's `*.exe` and `*.dll` globs miss uppercase extensions

*Final review (2026-12-15), new.*
- **What:** the Windows step lists LLVM's PE files with `"$RUNNER_TEMP"/llvm/bin/*.exe` and `*.dll`, which are
  case-sensitive in bash, so a `.DLL` or `.EXE` there escapes the import check (the `_internal` listing uses
  `-iname` already).
- **Who notices:** nobody today (LLVM's files are lowercase); a future LLVM that ships an uppercase name.
- **Suggestion:** track (`shopt -s nocaseglob` for that step, or `find -iname`).
- **Effort:** XS.

### R8. An rc tagged on an already-released commit gets the old version

*Final review (2026-12-15), new.*
- **What:** `cmake/ff7nx_version.cmake`'s first try takes a release tag on the commit itself
  (`--exact-match --exclude "nx-v*-rc*"`). If the next candidate (say `nx-v0.1.1-rc1`) is tagged on the commit that
  `nx-v0.1.0` already names, try 1 returns `nx-v0.1.0`, the kit says 0.1.0, and release.yml fails closed (the kit's
  VERSION is not the tag's).
- **Who notices:** the release manager re-spinning a release without a code change: the workflow refuses, safely, with
  a message that doesn't say why the version is the old one.
- **Suggestion:** track (RELEASING.md: a new candidate needs a new commit; or let try 1 prefer the tag being built).
- **Effort:** S.

### R9. The README's Windows "tested" label and the rc's Windows run

*Final review (2026-12-15), new (a release-process item).*
- **What:** the README's platform table labels Windows "tested". For each release, that label is only true once the
  release candidate's Windows package has been run end to end (RELEASING.md's manual checks); nothing ties the label
  to that run.
- **Who notices:** a Windows player, if a release goes out whose Windows package was not run.
- **Suggestion:** track (a RELEASING.md step: set or keep the label only after the rc's Windows run, and say which rc
  in the release notes).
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

### T13. The headless build keeps its own git describe

*Final review (2026-12-15), new.*
- **What:** `tests/headless/CMakeLists.txt:15` runs its own `git describe --tags --always --dirty` for the save
  states' build id, not `cmake/ff7nx_version.cmake`'s `ff7nx_git_describe`, so it can take upstream's `v*` tags and
  differ from the version the NRO carries.
- **Who notices:** a contributor comparing save states or logs between the headless runner and a Switch build: the
  version strings differ.
- **Suggestion:** track (include `cmake/ff7nx_version.cmake` and call `ff7nx_git_describe`, keeping the "unversioned"
  fallback).
- **Effort:** XS.
