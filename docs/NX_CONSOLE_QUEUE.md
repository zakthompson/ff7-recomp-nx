# Console verification queue

Where an entry names a working note (`analysis-...`, a ledger, `logs/...`), that file is the maintainers' own and not in this
repository; what it found is in the entry or in `docs/NX_NOTES.md`. Hashes and kit names of Switch 1 builds up to
2026-12-23 are from before the branch was rebased (`docs/NX_NOTES.md`, "Switch 1 (S1a)").

Checks that need the real Switch 2 (or Switch 1), queued so that work never waits on the console.
Each entry lists the build to run, the steps, what to look for, and the log lines Claude reads
afterwards over FTP. Run them in order; one launch can often cover several entries.

Claude stages every build into `build/nx-stage` and uploads it once FTP is up. To set up a
check, Claude also sets `sdmc:/ff7-recomp-nx/config/env.txt`.

**The builder command for console runs (Zak, 2026-12-14):** reuse one `--out` folder across runs (one `build/q-...` folder:
its lift and objects are cached, and their keys are unchanged when only the runtime changes, so a run costs the link and
the stage). Build the card at queue time, without `--ftp`:
`"$PY" builder/ff7nx_build.py --console switch2 --kit build/kit/kit-switch2-<VERSION>.zip --ff7 "$FF7_INSTALL" --out build/<out>`.
For Switch 1 (S1b), the console and its kit change, and the `--out` is always `build/q-switch1` (one folder: its lift and
objects stay cached across Switch 1 runs):
`"$PY" builder/ff7nx_build.py --console switch1 --kit build/kit/kit-switch1-<VERSION>.zip --ff7 "$FF7_INSTALL" --out build/q-switch1`.
A kit of the other console is refused (exit 3) before anything is built.
When FTP is up, only the push remains, with `--push-only` (no `--kit` or `--ff7` needed, and build options are ignored with a log line; it refuses an `--out` that was never
fully staged, and sends nothing then):
`"$PY" builder/ff7nx_build.py --push-only --out build/<out> --ftp "$FF7NX_CONSOLE"`. The `--kit ... --ftp` command lines in
the entries below are the older one-step form; the two-step form above does the same work.

Status: **open** (not run yet), **passed**, **failed** (with a note), **superseded** (a later
build covers it).

**Freezes, in every run with `FF7_PERF=1` on a card with S1c Task 27 or later.** No session of its own. The program watches itself: when
the game, the renderer or the sound stands still for 300 ms, nx.log gets a picture of what every thread was doing. The tester does nothing
for it; a word on when the game froze, and whether the sound stopped too, helps to find the place. What Claude reads, in each such log:
- Once at the start `nx: perf: freeze watcher: on (FF7_FREEZE_WATCH unset: the default): ...`, and on the way out `nx: perf: freeze watcher: ended (teardown): <n> picture(s) taken, ...`.
  Both must be there: without the second the watcher's thread was not joined, which is a fault to report before anything else.
  Not expected: `freeze watcher: off ...` (a call was refused: the line says which; `(resume)` is the worst, a thread stood until it was asked
  again), `did not end within`, `another way out has waited`.
- If a run stops or crashes at its first load or freeze, suspect the watcher: `FF7_FREEZE_WATCH=0` in `config/env.txt` and the same card goes on without it.
- `grep -c 'nx: perf: freeze play' nx.log`: 0 in a calm run. A `freeze load` is a load that took long: no fault by itself.
- For each picture `python3 tools/nx/freeze_names.py nx.log build/q-switch1/.work/ff7-recomp-nx.elf` (the ELF of that very card), then the table in
  `docs/NX_NOTES.md` "The freeze watcher". Next to it the same window's `nx: perf: card: ...` line (each thread's longest call to the card) and
  `underruns` in its sys line (gaps in the sound, now counted by time: more of them than on older cards is no change for the worse).
- `nx: perf: freeze: the whole program stood still ...` after HOME or sleep is right. In play it means that the system held everything.

## Open

Q-M4b-3 is closed as worked around, not passed (2026-12-10, M4b-R32), and Q-M4b-5 is folded into Q-M4b-4 (M4b-R38):
their entries are under "Closed and superseded" below. The crash after a focus loss (system keyboard or HOME, then the next NRO
load) lives in the borealis/SDL3 stack (LunaNX reproduces it). The in-app keyboard replaced swkbd; HOME then the next load is a
known issue left for later. Q-M4b-4 passed on run 6 (2026-12-14): runs 1-6 ran on 2026-12-11, 2026-12-13, 2026-12-14, 2026-12-14, 2026-12-14 and 2026-12-14
(their entries and results are under "Closed and superseded"). What stays open is Q-M4b-1 (deferred indefinitely, 2026-12-14) and Q-M4b-2, which wait for a repeat,
and M4b-R21's known issue (HOME, then the next NRO load).

**Release 0.1.0 was published on 2026-12-16** (`nx-v0.1.0` on dc2d06e, rc2's commit), after Q-REL-2 to Q-REL-5 passed.

**Release 0.2.0 was published on 2026-12-25** (`nx-v0.2.0` on 99e74aa, rc1's commit), the first with Switch 1, after Q-REL-6 passed. 0.1.1 was tagged but never published.
The candidate got no console session of its own: its program is the tested 0.1.1-233 build's (every function the same size and in the same order, but the one that holds the version text). The macOS
package was run through the guided start for Switch 1, pushing to an FTP server on the Mac. The maintainer waived the docked checks, the 30 minutes in one run on Switch 1, and a run of the Windows package by hand.

**Release 0.2.1 was published on 2026-12-26** (`nx-v0.2.1` on 9d54698), with no candidate. Tested on Switch 1 only (2026-12-26, the build cf8a43f; after it only a test and a line of the notes changed):
Play, a state saved and loaded with the stick hotkeys, auto battle on and off, Neo Bahamut's ground, clean exits. The maintainer waived the Switch 2 session, so **Neo Bahamut's ground has not been seen on
Switch 2 (Vulkan)**. The Windows package was not run by hand.

**Release 0.2.2 was published on 2026-12-29** (`nx-v0.2.2` on 9193b07), with no candidate. Tested with the tester's own mods:
- Switch 1, test builds before the release: faster loads and the one-time clean-up (2026-12-27), the player's saves (2026-12-27, 0.2.1-34-gb09fee8), handheld battles at
  1280x720 (2026-12-28, 0.2.1-39-ge725747; no difference seen).
- Switch 2: the first draft (416ade1) failed the last test: `.iro` mods that were on could not be updated. The fixed build (9193b07) passed on 2026-12-28: both updates, the clean-up, field and battle,
  clean exits.

**Not seen on a console:** the `.iro` fix on Switch 1 (the same launcher code), 1280x720 battles with the picture stretched, and that size with `FF7_BATTLE_RES` unset (the test had it set to `alt`).
The PC packages were not run by hand.

**Release 0.3.0 was published on 2026-12-30** (`nx-v0.3.0` on 6f06308, rc1's commit): the builder's window. Tested:
- Switch 1 (2026-12-29): the copying over Wi-Fi, Q-GUI-1 below, on builds from before the candidate.
- The candidate, by the tester (2026-12-29 and 30): the Windows and the macOS package by hand, a build to an SD card from Windows, and the game on Switch 2.

**Not seen on a console:** the two fixes made after the Switch 1 transfer (the kept `ff7input.cfg`, the time left over Wi-Fi). The Linux package was not run by hand. The logs of the tester's Switch 2 run were not read.

**Release 0.3.1 was published on 2026-12-30** (`nx-v0.3.1` on 000b696): movies with the speed booster on, very large mods.

**Not seen on a console:** both fixes. For the large mods this is the maintainer's choice, and the release notes ask players to report problems. If one does, ask for `nx.log` and the message on the screen.

### Q-GUI-1: 0.3.0's copying to a console: cancelled, tried again, another address (Switch 1 first; Switch 2 when it is free)

Status: **Switch 1 passed** (2026-12-29, sys-ftpd, the window's code from source at c19c998, kit 0.2.2-2-g13f9eea). **Switch 2 passed in short** (2026-12-29, its own FTP app, the builder's code): a new file, one replaced, the rename, a cut transfer sent again, 120 listings and 60 downloads without a stall. No whole game was sent to it by these steps.
- **Before the first file: the FTP app stalled** after 7 listings in a row, for 6 to 10 s, and a push would have ended with "timed out" (0.2.2 has it too). Fixed in c19c998 (NX_NOTES, the `ftp:` lines); after it no stall, 57 folders listed in 10 to 12 s.
- **Cancel** at a third (16 min): stopped in 0.1 s, one `.part` on the card. **Try again:** 1,505 files sent in 31 min, 518 passed over, none sent twice, no `.part` left, all sizes right, 41 files compared by content (the program among them).
- **The console's other address:** 0 files sent, 2,023 unchanged, 3 kept.
- **Time:** 47.7 min for 3.6 GB; big files 1.47 MB/s, each small one about 0.2 s on top of its bytes. Not compared with 0.2.2 file by file; the rename costs some 55 ms a file that replaces one, under 2 min in all.
- **Settings and saves:** 52 of 53 files the same. `ff7input.cfg`, the game's own button settings, was replaced by the PC's (so since 0.1.0); it goes only where the card has none now (f66093d). The time left was far off in the first minutes; fixed with these figures (8fc3ad5). Both fixes were
  tested on the Mac only, the second with this transfer's record.
- **The tester's start:** launcher, save, door, battle, clean exit; settings, buttons and mods as before; no crash report.

Needs: the console on, awake and charging, its FTP app open, the game and launcher closed (no `/ff7-recomp-nx/logs/running` on the card). Time: one full transfer (3.6 GB, 2,026 files), and about
5 minutes of the tester's at the end.
**Why:** from 0.3.0 on each file goes to the card under another name first and gets its own when it is whole, and the card itself says which build it holds (`/ff7-recomp-nx/card-id.txt`). Seen with the tests' server, on
FAT32 and exFAT images, and in single commands to sys-ftpd; a whole transfer to a real console was never made with it.

**Claude, over FTP, before the tester does anything:**
1. Pull the logs, and copy the player's settings off the card (`config/`, `ff7input.cfg`, `FFNx.toml` and the rest that the push keeps): their hashes are compared at the end. No save is touched by a push; the save files' sizes and
   dates are noted all the same.
2. A build of this branch for the console, into an `--out` folder that was never pushed. The window's own code sends it (offscreen), with the console's address.
3. **First transfer, to a card without `card-id.txt`.** At about a third: Cancel, Yes. Expected: "Stopped" within 8 s, no more than one `.part` on the card. The FTP app still answers.
4. **Try again.** Expected: the files that are there are passed over, the rest is sent, none twice but the one that was cut. No `.part` left. Note: seconds, files, MB/s for the films and files a second for the small ones, and
   the time left shown against the real one at each minute (the bar counted 2 MiB for each file then, 512 KiB now).
5. **The same card at another address** (the console's other address, or its name). Expected: 0 files sent.
6. **One file replaced:** a changed text file in `out/sd`, sent alone. Expected: 1 file sent, the new contents on the card.
7. Settings compared: all as before.

**The tester:**
1. The FTP app may be closed now. Start ff7-recomp-nx, press Play, load the usual save. Expected: the launcher with the settings and mods as they were, the game as always.
2. Walk through a door, one battle, then quit from the menu. HOME and docking are safe at any time in this test.

**Passed when** nothing is sent twice, the settings are the same, the game starts, and a full transfer takes at most 10% longer than 0.2.2's. For 0.2.2's time: 100 of the small files and one film are sent both ways to a folder of
their own on the card (`/ff7-recomp-nx-test`, deleted afterwards), since a second full transfer would tell nothing more.
**Read afterwards:** `nx.log` and `ff7.log` of that start.

### Q-S1c-1: the S1c measurement session on Switch 1 (FF7_PERF=1, the battle GPU clock experiment, the Quick Launch failsafe)

Status: **done** (run 2026-12-19; result: the working note `analysis-q-s1c-1`, logs `logs/q-s1c-1/`). One batched session, handheld. It measures where a frame's time goes
(survey §3's perf lines), runs the battle GPU clock experiment (every second battle at a raised handheld GPU clock), and
checks the Quick Launch failsafe after a crash (it covers Q-S1-6 Part C step 3).
- **Build (Claude, at queue time; heavy, run it alone):** a fresh Switch 1 kit made at or after the S1c commits (the
  kit carries the FFNx `nx-0021`, bgfx `nx-0005` and pcrecomp `nx-0010` patches), then
  `"$PY" builder/ff7nx_build.py --console switch1 --kit build/kit/kit-switch1-<V>.zip --ff7 "$FF7_INSTALL" --out build/q-switch1`.
  Expected: exit 0 and `stage: ... for switch1`.
- **Card (Claude, at push time):** push as Q-S1-6 does (`--push-only --out build/q-switch1`). Then, on the card:
  - `config/env.txt` gains `FF7_PERF=1` and `FF7_PERF_APM_ALT=0x92220008` (1020/460.8/1331.2 MHz, switchbrew's apm
    table; `0x00020004`, 1020/384/1331.2, is the milder choice). Nothing else in it changes.
  - `config/test_crash_once.txt` holds `20` (seconds after the first drawn frame). The game removes it when it starts,
    so it fires once.
  - Quick Launch is on (Settings -> Start -> Quick Launch); Q-S1-6 Part C turns it off at its end, so check.
  - Echo-S and Day Night are installed (Mods lists both), both switched OFF for step 2.
  - Move `logs/nx.log`, `logs/ff7.log`, `logs/FFNx.log` and `logs/launcher.log` aside (a new folder under `logs/`), and
    list `atmosphere/crash_reports/` so the new report can be told apart.
  - Before the run, check that sys-clk (or any overclock tool) is not raising the donor title's clocks.
- **Zak's steps.** Do each step only once the previous one shows on screen. Stay in handheld (out of the dock) for
  the whole session unless a step says otherwise.
  1. **Quick Launch failsafe.**
     1. Hold R on the donor title and start "FF7 Recomp NX". The launcher may flash for a moment, then the game starts
        by itself: the screen is black until the title shows (up to 15 s for the launcher, then the game's usual
        black). Press nothing.
     2. About 20 s after the game's first picture, the game crashes on purpose. The screen goes black, and then either
        an error message ("The software was closed because an error occurred.") shows, or the HOME menu comes back. On
        the error message, press OK. Pressing HOME is safe once the HOME menu shows.
     3. Hold R on the donor title and start "FF7 Recomp NX" again. This time the launcher stays (it does not start the
        game) and shows the toast `Quick Launch was skipped because the game didn't close properly last time.` Docking
        and HOME are safe once the launcher shows; stay in handheld anyway.
     4. Press Play. The screen is black until the title shows: press nothing, and don't dock or press HOME until the
        title shows.
  2. **No mods, handheld (about 8 minutes).** Load a save or start a new game.
     1. Walk a field for 2 minutes without opening menus.
     2. Go through 3 or 4 field transitions (doors or screen edges).
     3. Fight **at least 4 battles** (random encounters are fine; let each end on the victory screen). In at least one
        of them, cast spells or use a limit break. Battles 2 and 4 run at the raised GPU clock; there is nothing to
        see on screen, it only shows in the log.
     4. Optional control: dock the console (the picture goes to the TV and may pause for a moment; wait until it moves
        again; docking is safe in the field, not during a black screen), fight one battle docked, then undock and wait
        until the picture moves again.
     5. If a save on the world map is on the card, load it and walk the world map for 2 minutes. If there is none, say
        so.
     6. Quick menu (hold Minus, press Plus) -> Quit to launcher: black for up to 15 s, press nothing, then the
        launcher shows. Docking and HOME are safe once the launcher shows.
  3. **Echo-S + Day Night, handheld (about 8 minutes).**
     1. In Mods, turn Echo-S and Day Night on (press A on each row; the right side reads On). Press Play. The first
        start with a new mod set takes longer, up to 3 minutes of black screen: press nothing, and don't dock or press
        HOME until the title shows.
     2. Load a save in a field with a voiced scene (or play to one) and let the scene play.
     3. Open the menu (X) and leave it open for 30 s, then close it.
     4. Fight 2 or more battles.
     5. Repeat one field transition from step 2 at the end.
     6. Quick menu -> Quit to launcher: black for up to 15 s, press nothing, then the launcher shows.
  4. **Quick Launch again.**
     1. In the launcher, choose Exit: hbmenu shows.
     2. Start "FF7 Recomp NX" from hbmenu. Quick Launch fires again: the game starts by itself, as in step 1.1 (the
        failsafe was for one start only). Press nothing, and don't dock or press HOME until the title shows.
     3. Quick menu -> Quit to hbmenu, then start ftpd. Tell Claude the session is done.
- **What Claude reads (exact strings, checked against `src/` on 2026-12-19):**
  - step 1, nx.log: `nx: test crash: armed, 20 s after the first drawn frame (test_crash_once.txt removed)`, then
    `nx: test crash: now (config/test_crash_once.txt, a data abort on the game thread)` and
    `nx: EXCEPTION desc 0x... pc 0x... lr 0x... far 0x8 esr 0x...`; the next boot's
    `==== nx boot ==== (clock N; previous run did NOT exit cleanly ...)`; a new `atmosphere/crash_reports/` entry;
  - step 1, launcher.log (or nx.log's launcher lines): `nx: launcher: Quick Launch: skipped: the last game run did not
    end cleanly (<what showed it>)`; step 4: `nx: launcher: Quick Launch: Play (a start from the homebrew menu)`, and
    no `nx: test crash:` line in that start (the file is gone);
  - the perf lines (steps 2 and 3), once per start: `nx: perf: on (FF7_PERF=1): ...` and
    `nx: perf: gpu timer: available (...)` or `nx: perf: gpu timer: NOT available (...)`; every 5 s and game mode:
    `nx: perf: mode M n N undrawn U | work A/X limit A bgfx.frame A/X | rt submit A/X flip A/X cmds A/X waitSubmit A | gpu A/X | draws D`
    (ending `| apm 0x........` with the experiment on), `nx: perf: mode M res: tex+ ... | io open ...`,
    `nx: perf: mode M interp: ...`, and once per window `nx: perf: sys C/G/E MHz apm conf 0x........ handheld | cpu% game ... | idle% c0 ... | audio mix A/X ms per 10 ms block, underruns U`;
    a failed thread or idle read shows once as `nx: perf: svcGetInfo failed: ...`;
  - the clocks line (now read on the main thread): `nx: clocks cpu N MHz gpu N MHz emc N MHz (clkrst rc 0x..)`;
  - the experiment: `nx: perf: apm: FF7_PERF_APM_ALT=0x92220008 (1020/460.8/1331.2 MHz): handheld, battles 2, 4, 6, ... run at it, ...`;
    per battle `nx: perf: apm battle K: config 0x........ (C/G/E MHz) rc 0x0; apm reads back 0x........, clkrst clocks now C/G/E MHz; apm session ...`
    (an alt battle says `held until stock is back`: the apm session stays open from the raise until stock is set on
    it again), and, after an alt battle, `nx: perf: apm battle K over (left): config 0x00020003 ...; apm session released`.
    The clkrst clocks in the alt battle's line are what shows whether the GPU clock really moved. Docked, once:
    `nx: perf: apm battle K: docked: the battle clock experiment only runs handheld (...)`. A refusal shows as
    `nx: perf: apm: apmSetPerformanceConfiguration failed (rc 0x...): the battle clock experiment is off for this run`;
  - the summary: `"$PY" tools/nx/perf_report.py <nx.log> [--from RE --to RE]`, once per start (cut at the
    `==== nx boot ====` markers): per mode the work / bgfx.frame / submit / flip / gpu averages and p95 of the window
    maxima, the resource and io totals, the interpreter's top functions, the sys averages, and "battle clock split
    (mode 1)": stock against raised battles side by side. Expect a `mixed` row too: each raised battle's first battle
    window (the raise lands up to about 100 ms after the battle starts) and the field window after it (stock comes
    back 30 frames after the battle ends) are tagged `apm mixed`; the row `-` is battles fought docked. Also
    `tools/nx/frame_report.py` as in Q-S1-4;
  - no other new `atmosphere/crash_reports/` entry and no `logs/crash.txt` beyond step 1's.
- **Pull (Claude):** `logs/nx.log`, `logs/ff7.log`, `logs/FFNx.log` (FFNx.log keeps only the latest start),
  `logs/launcher.log`, the new `atmosphere/crash_reports/` entry; then set `config/env.txt` back (remove `FF7_PERF` and
  `FF7_PERF_APM_ALT`).
- **Pass:** the failsafe skips Quick Launch once after the crash with the toast, and Quick Launch fires again in step 4;
  the perf lines are there for every window of steps 2 and 3 and parse with `perf_report.py`; at least 2 stock and 2
  raised battles are tagged. The numbers themselves are data for the S1c optimisation choice, not a pass bar.

### Q-S1c-2: loading stops and the glFinish A/B on Switch 1 (hitch lines, FF7_GL_NOFINISH=alt, the flip split, the GPU timer's rate)

Status: **done** (2026-12-19 afternoon; result in the working note `analysis-q-s1c-2`). Queued 2026-12-19, S1c measurement build 2. One daytime session, handheld, stock clocks: first with
no mods, then with Echo-S. Q-S1c-1 (the working note `analysis-q-s1c-1`) found two things. The big one-off stops
are at loading boundaries (field transitions, battle entry, the first use of a spell), and they are game-thread file
work, most of it untimed (§8). Battles are limited by bgfx's render thread: its OpenGL `flip()` calls `glFinish()`
after every swap (§3). This session logs one detailed line set for every frame over 50 ms (the hitch lines: the file
calls with their failures and the slowest paths, the mod overlay, reads, the field file's decompression, game and mod
textures, the untimed rest, and the render thread over that frame and the next 10), and alternates battles with and
without that glFinish. The world map walk is Q-S1c-3 (a small entry for the evening, same card).
- **Build (Claude, at queue time; heavy, run it alone):** a fresh Switch 1 kit made at or after the Q-S1c-2 commits,
  including perf2's fix round 1 (the hitch ring and the `prev` render frames; the kit carries bgfx `nx-0005` and `nx-0006`, FFNx `nx-0021` and `nx-0022`, and pcrecomp `nx-0010` and `nx-0011`),
  then `"$PY" builder/ff7nx_build.py --console switch1 --kit build/kit/kit-switch1-<V>.zip --ff7 "$FF7_INSTALL" --out build/q-switch1`.
  Expected: exit 0 and `stage: ... for switch1`. No lift or compile cache key changes (bgfx, FFNx and the runtime are
  relinked only).
- **Card (Claude, at push time):** push as Q-S1c-1 did (`--push-only --out build/q-switch1`). Then, on the card:
  - `config/env.txt`: `FF7_PERF=1` and `FF7_GL_NOFINISH=alt`; remove `FF7_PERF_APM_ALT` (with it set, the glFinish A/B
    does not run). Nothing else in it changes.
  - No `config/test_crash_once.txt` (Q-S1c-1's fired and was removed; check).
  - Mods: Echo-S and Day Night (installed for Q-S1c-1) both switched OFF; step 3 turns Echo-S on.
  - Quick Launch may stay as it is (on or off); the steps below work either way.
  - Move `logs/nx.log`, `logs/ff7.log`, `logs/FFNx.log` and `logs/launcher.log` aside (a new folder under `logs/`), and
    list `atmosphere/crash_reports/` so a new report can be told apart.
  - Check that sys-clk (or any overclock tool) is not raising the donor title's clocks: the A/B is at stock clocks.
- **Zak's steps.** Stay in handheld (out of the dock) for the whole session. Do each step only once the previous one
  shows on screen. Steps 2 and 3 are the same walk, once without mods and once with Echo-S; a short note of what you
  did is enough (for example "Sector 7 slums: 7 doors; battles: Fire, Bolt, Cure, Braver").
  1. **Start the game.** Start "FF7 Recomp NX" from the donor title. If the launcher shows, press Play. The screen is
     black until the title shows: press nothing, and don't press HOME until the title shows.
  2. **No mods (about 10 minutes).** Load a save in a town or dungeon with random encounters nearby.
     1. Go through **6 or more field transitions** (doors or screen edges). Note roughly where.
     2. Fight **3 battles** (random encounters are fine). Let each one end normally, on the victory screen; don't flee.
        Across them, use **2 or 3 different spells and a limit break, each for the first time since the game started**
        (the first cast of each is the one measured). Spread them over the battles: at least one first cast in battle 2
        and at least one in battle 1 or 3 (battle 2 runs without the glFinish, battles 1 and 3 with it). Note roughly
        which spell or attack, in which battle.
     3. Don't pause during a battle; if you do, say roughly when. (Q-S1c-1's battle 2 "heavy scene" was the game paused
        mid-battle.) Battle 2 runs without bgfx's glFinish; nothing is meant to look different. If a battle looks or
        feels different (stutter, tearing, a picture behind the input), say which one.
     4. **Warm repeat:** go through one of the transitions from 2.1 again, and in one more battle cast one of the spells
        from 2.2 again.
     5. Quick menu (hold Minus, press Plus) -> Quit to launcher: black for up to 15 s, press nothing, then the launcher
        shows. HOME is safe once the launcher shows.
  3. **Echo-S (about 10 minutes).**
     1. In Mods, turn Echo-S on (press A on its row; the right side reads On); Day Night stays off. Press Play. The first
        start with a new mod set can take up to 3 minutes of black screen: press nothing, and don't press HOME until the
        title shows.
     2. Do step 2 again from the same save: 6 or more field transitions, 3 battles that end normally with the first
        casts of 2 or 3 spells and a limit break (the same ones as in step 2 are fine: this start has not cast them
        yet), no pause in battle, then the warm repeat of one transition and one spell. Note roughly where and which.
     3. Quick menu -> Quit to launcher. In Mods, turn Echo-S off again (Q-S1c-3 runs with no mods).
  4. **Finish.** In the launcher choose Exit (hbmenu shows), then start ftpd. Tell Claude the session is done.
- **What Claude reads (exact strings, checked against `src/`, `patches/bgfx/nx-0006`, `patches/ffnx/nx-0022` and
  `patches/pcrecomp/nx-0011` on 2026-12-19):**
  - per frame over 50 ms (a game frame, or the render frame bgfx made of it), decided about 12 frames after it and
    written in a batch just before the next window's lines (up to 5 s later; no SD write of their own while a load is
    measured; a 64 KB ring, about 40 hitches, so a loading cluster loses none):
    `nx: perf: hitch mode M field F battle B frame I ms | work W limit L bgfx.frame B | timed T unattributed U`, then
    `nx: perf: hitch files: fopen n/ms (fail n) stat n/ms (fail n) access n/ms (fail n) find n/ms (fail n) scan n/ms
    (fail n) | map n/ms (rel n/ms, missing n) | mod stat n/ms extract n/MB/ms | reads n/MB/ms | lzss n/ms | tex game
    n/ms mod n/MB/ms (png n/ms) | interp ms`, then `nx: perf: hitch rt: submit S cmds C flip F | prev K max submit S
    cmds C flip F | next K max submit S cmds C flip F | cmds by type (+k): tex+ n/ms upd n/ms prog n/ms buf n/ms tex-
    n/ms fb n/ms read n/ms other n/ms` (or `nx: perf: hitch rt: - (its render frame was not found)`), then up to 5 lines
    `nx: perf: hitch file <ms> <kind> <ok|fail> <path>`, slowest first (kind fopen, stat, access, find, scan, modstat
    or extract; paths relative to the game folder, or from `mods/` or `modcache/`). `field` is the game's field id,
    `battle` its battle formation (both as the game holds them; the formation stays after a battle ends).
    `unattributed` is the work no probe timed (the union of the timed spans taken off). Each field transition, battle
    entry and first cast should show at least one; `nx: perf: N hitch(es) not logged (no room)` means some were
    dropped (not expected). Reading the rt line: the first group is the hitch's own render frame; `prev` the maxima of
    the 2 render frames before it, `next` those of its own and the K after it; `(k)` says which frame's commands are
    split by type, -2..+10 (0: its own). A hitch whose time is in `bgfx.frame` waited on the render frame 2 before its
    own (bgfx::frame waits for the render frame before the one it submits): its `prev` group and `(-2)` show that
    stall, and that render frame's own hitch (render-only: a short game frame with a long `cmds` or `submit`) is
    logged just before it. `upd` holds the UpdateTexture commands and the texture update batch bgfx runs after the
    last command, so the groups add up to about `cmds`. A pause shows as a hitch too: HOME, the quick menu (hold Minus,
    press Plus) and each step's final Quit log one long hitch that is almost all `unattributed`, with no file calls;
    it is not a loading stop;
  - every 5 s and game mode, on the res line: `| io open N Tms (failed F) stat ...` (F: guest paths with a part not on
    the card);
  - once per start, before the game runs: `nx: perf: glfinish: FF7_GL_NOFINISH=alt: battles 2, 4, 6, ... skip bgfx's
    glFinish after the swap; battles 1, 3, 5, ... and everything outside battles keep it`. Not expected:
    `nx: perf: glfinish: FF7_GL_NOFINISH=alt: not run: FF7_PERF_APM_ALT's battle clock experiment runs ...` (the
    card still sets FF7_PERF_APM_ALT) or `... not understood (0, 1 or alt) ...`;
  - per battle, at its entry: `nx: perf: glfinish battle K: keep (stock: glFinish after every swap)` (K odd) or
    `nx: perf: glfinish battle K: skip (no glFinish after the swap until this battle ends)` (K even); the count starts
    again at each start (step 2's and step 3's battle 2 and its warm-repeat battle 4 are skip battles);
  - every 5 s and game mode: `nx: perf: mode M n N undrawn U | work A/X limit A bgfx.frame A/X | rt submit A/X flip A/X
    swap A/X finish A/X cmds A/X waitSubmit A | gpu A/X | draws D | present P1/P2/P3/P4/P5 | finish keep|skip|mixed`.
    `flip` is the whole flip; `swap` is eglSwapBuffers, `finish` the glFinish (about 0 in skip windows); `present`
    counts the render thread's swap-to-swap intervals in <=17.5 / <=25 / <=34 / <=50 / >50 ms. A battle's windows are
    all `finish keep` or all `finish skip` (the switch comes on the battle's first frame, before that frame is
    counted); the field window after a battle can be `finish mixed` (it holds frames from both sides of the switch
    back). In skip battles, expect flip to drop to about the swap, `waitSubmit` above 0 and `cpu% render` down. Judge
    the glFinish on the windows' averages and present buckets, not on their maxima: battle entries and first casts put
    their hitches in whichever battle they fall in (the steps spread the first casts over keep and skip battles, and
    the warm-repeat battle 4 is a skip battle with none);
  - once per window: `nx: perf: sys C/G/E MHz apm conf 0x00020003 handheld | cpu% game G render R (core K, by core
    R0/R1/R2) main M feeder F | idle% ...`: the core the render thread was last on and its time on cores 0, 1 and 2
    (they add up to R);
  - once per start, within about 15 s of the first frame: `nx: perf: gpu timer rate: G / C = R (glGetInteger64v
    GL_TIMESTAMP against the CPU counter, two flips 5.0 s apart; ...)` and `nx: perf: gpu timer rate: G / C = R
    (glQueryCounter GL_TIMESTAMP results, the gpu column's clock, ...)`. R about 0.614 confirms that the gpu column reads
    1.63x short; about 1.0 means it is real ns; 0 in the first line means the driver gave no timestamp there;
  - the clocks line: `nx: clocks cpu 1020 MHz gpu 307 MHz emc 1331 MHz (clkrst rc 0x0)` (stock handheld);
  - the summary: `"$PY" tools/nx/perf_report.py <nx.log> [--from RE --to RE]`, once per start (cut at the
    `==== nx boot ====` markers): its "hitches" section (a count per mode, the slowest ten by the game frame or its
    own render frame when that is longer, with the `prev` maxima beside each, the failed file calls by path prefix, the bgfx command types of slow render frames) and its "battle finish split (mode 1)" table (keep and
    skip battles side by side); the sys block adds `render thread: last seen on (windows) ...`. Also
    `tools/nx/frame_report.py` as in Q-S1-4 (the game thread's >25 ms share per battle);
  - no new `atmosphere/crash_reports/` entry and no `logs/crash.txt`.
- **Pull (Claude):** `logs/nx.log`, `logs/ff7.log`, `logs/FFNx.log` (FFNx.log keeps only the latest start),
  `logs/launcher.log`. Leave `config/env.txt` as it is when Q-S1c-3 runs next; otherwise set it back (remove
  `FF7_PERF` and `FF7_GL_NOFINISH`).
- **Pass:** the perf lines are there for every window and parse with `perf_report.py`; hitch lines are logged for the
  field transitions, battle entries and first casts (with file lines and render figures); at least 2 keep and 2 skip
  battles are tagged; the swap/finish split, the present buckets, the render core and both gpu timer rate lines are
  logged; no crash. The numbers are data for the S1c choices (which loading-stop lever comes first; whether to ship
  FF7_GL_NOFINISH), not a pass bar.

### Q-S1c-3: the world map walk on Switch 1 (FF7_PERF=1, evening, small)

Status: **superseded** by Q-S1c-13 (2026-12-21: it brings a world map save, and covers the stock map and a mod's external
world mesh). Do not run. Was: queued 2026-12-19, S1c measurement build 2. Q-S1c-1 had no world map save; this fills that gap with
the same build and card as Q-S1c-2 (run it after Q-S1c-2; no rebuild, no push). Handheld, stock clocks, no mods.
- **Card (Claude):** as Q-S1c-2 left it: `config/env.txt` with `FF7_PERF=1` and `FF7_GL_NOFINISH=alt`, Echo-S and Day
  Night off. Move the `logs/` files aside again (a new folder), unless Q-S1c-2's were already pulled and moved.
- **Zak's steps.** Handheld for the whole session.
  1. Start "FF7 Recomp NX" (press Play if the launcher shows). The screen is black until the title shows: press
     nothing, and don't press HOME or dock until the title shows.
  2. Load a save on the world map (or the nearest save before it and walk out). Walk the world map for 2 minutes, then
     enter a town. Random encounters on the way are fine; let them end normally and don't pause in battle. If there is
     no world map save, say so.
  3. Quick menu (hold Minus, press Plus) -> Quit to launcher, choose Exit (hbmenu shows), start ftpd. Tell Claude the
     session is done.
- **What Claude reads:** the world map's `nx: perf: mode 2 ...` lines (driver mode 2, FFNx's `MODE_WORLDMAP`: frame
  split, present buckets), the hitch lines at the world map's entry and the town's (Q-S1c-2's strings and notes: the
  Quit's pause logs one long, mostly unattributed hitch), the sys lines; `perf_report.py` per start.
- **Pull (Claude):** the four logs; then set `config/env.txt` back (remove `FF7_PERF` and `FF7_GL_NOFINISH`).
- **Pass:** world map windows logged and parsed; no crash. Data, not a bar.

### Q-S1c-4: read buffers and the probe skip on Switch 1 (four short boots: FF7_READ_BUF_KB 0 / 0 / 16 / 64, FF7_PROBE_SKIP 0 / 1 / 1 / 1, about 20 minutes)

Status: **done** (2026-12-20; result in the working note `analysis-q-s1c-4`: probe skip cuts gameplay hitch time 9.5 s to 6.3 s and halves field stops; a 64 KB read buffer brings it to 4.9 s; no crash, nothing missing). Queued 2026-12-19, S1c loading stops Task 1, lever 3; extended for Task 0, the probe skip. Any time
of day: no world map. Handheld, stock clocks, no mods. Two changes are measured, one boot each, on the same short walk:
- **Read buffers (Task 1).** Every read-only game file (the game's own opens, FFNx's LGPs, field chunks, textures and
  disk files) gets a stdio buffer of `FF7_READ_BUF_KB` (default 16 KB; `0` = stdio's own, as before), and `.iro`
  archives get 64 KB.
- **The probe skip (Task 0).** FFNx looks for loose files in `direct/`, `mods/Textures/`, `override/`, `hext/ff7/en`,
  `sfx/`, `voice/` and `ambient/` before it reads the game's own. Q-S1c-2 found that these failed opens are 98% of the
  fopens in a loading stop. A folder that is neither on the card nor supplied by a mod is now skipped
  (`FF7_PROBE_SKIP`, default 1; `0` = every probe goes to the card, as before).

Boot 1 is the control (both off). Boot 2 adds only the probe skip. Boots 3 and 4 add the buffer sizes on top.
- **Build (Claude, at queue time; heavy, run it alone):** a fresh Switch 1 kit made at or after the Task 0 commit. The
  kit carries pcrecomp `nx-0012`; Task 0 changes only the runtime and the FFNx port, not FFNx's patches. Then run
  `"$PY" builder/ff7nx_build.py --console switch1 --kit build/kit/kit-switch1-<V>.zip --ff7 "$FF7_INSTALL" --out build/q-switch1`.
  Expected: exit 0 and `stage: ... for switch1`. No lift or compile cache key changes (the runtime is relinked only).
- **Card (Claude, at push time):** push with `--push-only --out build/q-switch1`. Then, on the card:
  - `config/env.txt`: `FF7_PERF=1`, `FF7_READ_BUF_KB=0` and `FF7_PROBE_SKIP=0` for the first boot. Remove
    `FF7_GL_NOFINISH` and `FF7_PERF_APM_ALT` if Q-S1c-2/3 left them. Nothing else in it changes.
  - Mods: all switched off (Echo-S and Day Night off). With a mod on, the probe skip keeps every folder the mod could
    supply, so the comparison would measure less.
  - No `direct/`, `mods/Textures/`, `override/`, `hext/` folder under `game/` (list `game/`). One left over from
    staging would keep its family probed.
  - Move `logs/nx.log`, `logs/ff7.log`, `logs/FFNx.log` and `logs/launcher.log` aside (a new folder under `logs/`), and
    list `atmosphere/crash_reports/`.
- **Zak's steps.** Four boots, the same walk each time (Q-S1c-2's route). Handheld for the walks. Screen during loads:
  black fades as usual. Docking and HOME are safe outside loads (not during a fade or a battle swirl).
  1. **The walk** (the same in every boot): load the save at the opening reactor (before the Guard Scorpion). Go
     through the field transitions to the Guard Scorpion and fight it, casting Bolt at least once. After it, go on into
     the escape sequence until **one random encounter** has started and ended (win or flee), going through a few field
     transitions on the way. In every boot: a few field transitions and at least one battle entry. Note anything that
     differed between boots (a different encounter, a fight not reached).
  2. **Boot 1 (`FF7_READ_BUF_KB=0`, `FF7_PROBE_SKIP=0`: the control).**
     1. Start "FF7 Recomp NX" from the donor title. If the launcher shows, press Play. The screen is black until the
        title shows: press nothing.
     2. Do the walk (step 1).
     3. Quick menu (hold Minus, press Plus) -> Quit to launcher. The screen is black for up to 15 s: press nothing.
        Then the launcher shows. Choose Exit: hbmenu shows.
     4. **Between boots (FTP must be up now, and stay up until Claude says go).** In hbmenu start ftpd; its screen
        shows the address. Tell Claude "boot 1 done" and leave ftpd's screen up. Claude does two things (about 2
        minutes) and says go:
        - pulls `logs/ff7.log`, `logs/nx.log`, `logs/FFNx.log` and `logs/launcher.log` into its boot-1 folder. ff7.log
          keeps only the previous start (as ff7.prev.log), so boot 1's `[ff7] files:` and `[paths]` lines are gone by
          the end of boot 4 unless they are pulled now;
        - sets `FF7_PROBE_SKIP=1` in `config/env.txt` (one line; `FF7_READ_BUF_KB` stays 0).
     5. When Claude says go, close ftpd (press Plus): hbmenu shows.
  3. **Boot 2 (`=0`, probe skip `1`):** steps 2.1 to 2.5 again, from the same save. At 2.4 say "boot 2 done": Claude
     pulls the four logs into its boot-2 folder and sets `FF7_READ_BUF_KB=16`.
  4. **Boot 3 (`=16`, probe skip `1`):** steps 2.1 to 2.5 again. At 2.4 say "boot 3 done": Claude pulls the four logs
     into its boot-3 folder and sets `FF7_READ_BUF_KB=64`.
  5. **Boot 4 (`=64`, probe skip `1`):** steps 2.1 to 2.3 again. Then in hbmenu start ftpd and tell Claude "session
     done"; leave ftpd up until Claude has pulled the logs (about 2 minutes).
- **What Claude reads** (per boot, from that boot's pulled logs: the `[ff7] files:` and `[paths]` lines are in ff7.log,
  the perf lines are in nx.log, cut at the `==== nx boot ====` markers; strings checked against `src/` on 2026-12-19):
  - once per boot, at the start: `[ff7] files: read buffer N KB (FF7_READ_BUF_KB); stdio's own B B, st_blksize S`
    (N = 0, 0, 16, 64 in order). Record B and S: the inference is B = 1024 and S = 0, which explains why a seek drops
    the buffer (newlib's seek optimisation is off when the buffer is not st_blksize). Not expected:
    `[ff7] files: FF7_READ_BUF_KB=<v> ignored ...` or `[ff7] files: setvbuf(...) refused ...`;
  - once per boot: boot 1 `[paths] probe skip off (FF7_PROBE_SKIP=0): every probe goes to the card, as before`; boots
    2-4 `[paths] probe skip on (FF7_PROBE_SKIP=1): ...`, then one `[paths] probe skipped: <family> (<dir> not present)`
    per family (expected at least `direct_mode_path (direct ...)`, `mod_path (mods/Textures ...)` and
    `hext_patching_path (hext/ff7/en ...)`) and `[paths] probe skip: N of M families skipped; ...`. Not expected:
    `[paths] probe skip off for <family>: ... is being written` (a writer in a skipped folder) or
    `[paths] probe family ... probed as before`;
  - the boot window's mode-3 reads, on its res line: `| io open ... reads N X.XMB Yms max Zms ...` (before: 155,859
    reads, 371 ms);
  - each hitch line's `fopen n/ms (fail f)`, `stat n/ms (fail f)`, `scan n/ms (fail f)` and `reads n/MB/ms`
    (`nx: perf: hitch files: fopen ... | reads n/MB/ms | ...`, Q-S1c-2's strings) at the field transitions and the
    battle entries (all three frames of each) and the first Bolt;
  - the `nx: perf: hitch file <ms> <op> fail <path>` lines: in boots 2-4 none should name `direct/`, `mods/Textures/`,
    `hext/` (stat or the `./hext` scan) or `override/`;
  - `perf_report.py` per boot; no new `atmosphere/crash_reports/` entry and no `logs/crash.txt`.
- **Expected:**
  - boot 2 against boot 1: fopen fails per stop fall to 50 or fewer (from about 320-940 per field load and 570-740
    per battle entry); field transitions about 170-870 ms shorter, battle entry about 500 ms shorter;
  - the read count n the same in all four boots (the buffer changes card reads, not the game's reads);
  - at 16 KB, `reads` ms about <= 40 at battle entry (81-188 before) and <= 20 for the first Bolt (44-78); the boot
    window's reads <= 60 ms. If 64 KB beats 16, Task 8 makes 64 the default.
- **Pull (Claude):** the four logs after **each** boot, at the between-boot step (ff7.log rotates at every game start
  and keeps one previous start). After boot 4, set `config/env.txt` back (remove `FF7_PERF`, `FF7_READ_BUF_KB` and
  `FF7_PROBE_SKIP`).
- **Pass:** the four `[ff7] files:` lines with N = 0, 0, 16, 64; the `[paths] probe skip` lines off, on, on, on; the
  walk finished in each boot; nothing that loaded in boot 1 missing in boots 2-4 (the same fields, battle scenes,
  spell effects, menus and sounds); no crash. The numbers decide the defaults (Task 8).

### Q-S1c-5: Play prepares the mods on Switch 1 (Echo-S + Day Night, FF7_PERF=1, the walk with voices and music, then a second Play; about 25 minutes)

Status: **done** (2026-12-20: Prepare at 2 GB and with everything that fits; numbers in NX_NOTES). (Queued 2026-12-20, S1c loading stops Task 7). Handheld, stock clocks, Echo-S and Day Night on. Any
time of day: no world map.

Why: with mods on, the game used to unpack each `.iro` entry the first time it was used, inside a frame. In Q-S1c-1
(the working note `analysis-q-s1c-1`) that was a single 646 ms frame mid-battle (RE:418, 2 entries, 1.5 MB),
the 135-174 ms "interpreter" spikes on the field (RE:106, RE:200: music extractions), and `mod stat` 63 for 110 ms in
one window (RE:513). Play now unpacks, before the game starts, what the game would unpack at first use (Settings > Mod
cache > "Prepare mods before playing", default 2 GB on Switch 1 when it was queued (now Everything that fits: see Q-S1c-8), Off on Switch 2), with a dialog that counts up. B
skips it: the game then unpacks the rest at first use, as before. Folders the mod cache made before stamps are emptied
and filled again once (the first Play takes longer); a later Play with the same mods finds every file there and takes
about a second (a few seconds when a size limit is set).
- **Build (Claude, at queue time; heavy, run it alone):** a fresh Switch 1 kit made at or after the Task 7 commit
  (the launcher is in the NRO), then
  `"$PY" builder/ff7nx_build.py --console switch1 --kit build/kit/kit-switch1-<V>.zip --ff7 "$FF7_INSTALL" --out build/q-switch1`.
  Expected: exit 0 and `stage: ... for switch1`. No lift or compile cache key changes (the runtime and the launcher are
  relinked only).
- **Card (Claude, at push time):** push with `--push-only --out build/q-switch1`. Then, on the card:
  - `config/env.txt`: `FF7_PERF=1`. Take out any `FF7_PATH_INDEX`, `FF7_GL_BUFRING`, `FF7_GL_NOFINISH`,
    `FF7_READ_BUF_KB` or `FF7_PROBE_SKIP` line an earlier entry left (all at their defaults).
  - `config/launcher.json`: Claude reads it and does not edit it. It should have no `modcache_prepare_mb` key (the
    console's default, 2 GB) and `modcache_clear_on_close` absent or false (with it on, Play does not prepare). If
    either is not so, Claude tells Zak, who changes it in the launcher's Settings > Mod cache in step 1. Claude notes
    `modcache_limit_mb`: a size limit caps the budget at 0.8 of it (the `[mods] prepare: budget ...` line then says
    so), and makes a second Play take a few seconds rather than about one.
  - Mods: Echo-S and Day Night installed; Zak switches them on in step 1 (they may already be on).
  - **Space, before:** list `modcache/` recursively and sum its sizes; also record the SD card's free space if ftpd
    reports it (its status line, or a `STAT` / `AVBL` reply). Claude does the same at each pull.
  - Move `logs/nx.log`, `logs/ff7.log`, `logs/FFNx.log` and `logs/launcher.log` aside (a new folder under `logs/`), and
    list `atmosphere/crash_reports/`.
  - Do not touch `prod.keys`, `title.keys` or other key files on the card. Claude changes only `config/env.txt` and
    moves `logs/` files; saves, `atmosphere/`, the mod cache and the game files stay as they are.
- **Zak's steps.** Handheld for the whole session.
  - Screen during loads: the new "Preparing mods" dialog at Play, then black until the title, then black fades, the
    battle swirl and the spoils screen as usual.
  - While the dialog shows, HOME is safe and docking is safe (the unpacking goes on). In the game, dock or press HOME
    only at the title, never during a fade, the swirl, a fight or a menu: it would land in the numbers.
  - **Why the stops for FTP.** Each launcher start makes a new `launcher.log` and keeps one previous copy, and each
    game start does the same to `ff7.log`. The `[mods] prepare:` lines of a Play are in that launcher's `launcher.log`,
    so after two more launcher starts they are gone. Claude pulls the logs between the Plays.
  1. **Mods on.** Start "FF7 Recomp NX" from the donor title. If the title shows (Quick Launch), use Quick menu (hold
     Minus, press Plus) -> Quit to launcher. In the launcher's Mods, turn Echo-S on (press A on its row; the right side
     reads On), and Day Night on the same way. In Settings, under Mod cache, "Prepare mods before playing" should read
     2 GB, and "Clear it when the game closes" should be off: say if either is not so (Claude may ask you
     to change it). Note the mod cache's Size there (it is the cache's own size, not the free space), and if you can,
     the SD card's free space (HOME -> System Settings -> Data Management).
  2. **First Play.** Press Play and start a stopwatch. A dialog shows "Preparing mods: n of N files (x of y GB)" and
     counts up, possibly for several minutes. Press nothing (B would skip it). When the title shows, stop the
     stopwatch and note the time.
  3. **The walk (about 10 minutes).** Do Q-S1c-4's walk (its step 1): load the save at the opening reactor, go through
     the field transitions to the Guard Scorpion and fight it, casting Bolt at least once, then go on into the escape
     until one random encounter has started and ended (win or flee). On the way, include **a scene with voiced lines**
     (Echo-S speaks) and **the field where the opening music plays**; say which. Note anything that looked, sounded or
     felt different from earlier runs with these mods (a voice or a sound missing, a long stop).
     1. Quick menu -> Quit to launcher. The screen is black for up to 15 s: press nothing. Then the launcher shows.
        Choose Exit: hbmenu shows.
     2. **Pull 1 (FTP must be up now, and stay up until Claude says go).** In hbmenu start ftpd; its screen shows the
        address. Tell Claude "step 3 done" and leave ftpd's screen up. Claude pulls the logs (about 2 minutes) and says
        go. Then close ftpd (press Plus): hbmenu shows.
  4. **Second Play.** Start "FF7 Recomp NX" from the donor title (if the title shows, Quick menu -> Quit to launcher).
     Press Play. The dialog should go within about 1 s, or a few seconds if Claude said a size limit is set (nothing
     left to unpack): say roughly how long it showed. At the title, Quick menu -> Quit to launcher (black for up to
     15 s; press nothing). Then:
     - **doing step 5:** choose Exit, start ftpd and tell Claude "step 4 done" (**pull 2**); leave ftpd's screen up.
       Claude pulls the logs (about 2 minutes) and says go. Close ftpd, start "FF7 Recomp NX" again (if the title
       shows, Quick menu -> Quit to launcher) and go on with step 5;
     - **not doing step 5:** go straight on to step 6 in this launcher.
  5. **Optional: Skip (B).** In Settings > Mod cache, set "Prepare mods before playing" to Everything. Press Play;
     after the dialog has counted for about 10 s, press B. It should say "Skipping…" and the title should show within
     a few seconds. Then Quick menu -> Quit to launcher and set it back to **2 GB**.
  6. **Finish.** In Mods, turn Echo-S and Day Night off again (press A on each row; the right side reads Off). Note the
     mod cache's Size and the free space again (as in step 1). Choose Exit (hbmenu shows), start ftpd and tell Claude
     "session done" (**the last pull**); leave ftpd's screen up until Claude has pulled the logs (about 2 minutes).
- **What Claude reads** (strings checked against `src/` on 2026-12-20). Where each line is: the launcher's
  `launcher: Play:` lines in nx.log (opened for append: every Play of the session is there); the launcher's `[mods]`
  lines in launcher.log, which each launcher start makes new (the one before kept as launcher.prev.log); the game's in
  ff7.log, which each game start makes new (one kept as ff7.prev.log); the perf lines in nx.log, cut at the
  `==== nx boot ====` markers. By pull:
  - **Pull 1 (step 3 done):** step 2's Play in `launcher.prev.log` (the launcher that ran it; launcher.log is the
    launcher shown after the walk); the walk in `ff7.log` and `FFNx.log`; `nx.log` for step 2's `launcher: Play:`
    lines and the walk's perf lines.
  - **Pull 2 (step 4 done):** step 4's Play in `launcher.prev.log`; `nx.log` for its `launcher: Play:` lines.
  - **The last pull (session done):** step 5's Play in `launcher.prev.log` (or step 4's, when step 5 was not done and
    there was no pull 2); `nx.log` again (it holds every Play's `launcher: Play:` line: the cross-check for each pull).
  - At each Play, nx.log: `launcher: Play: preparing the mods' files (2 mod(s) on, budget 2048 MB, FFNx's post shaders
    kept|from the mods)`, then one of `launcher: Play: mods prepared: X of Y files there (E extracted now, M MB), O over
    the budget, T left to first use, MS ms`, `launcher: Play: mods prepare cancelled (Skip|exit requested): ...` or
    `launcher: Play: mods prepare stopped: the SD card is nearly full ...`; in step 5, before it, `nx: launcher: Play:
    Skip (B): the mods' preparing stops at its next file`. Not expected: `launcher: Play: mods not prepared (...)`
    (setting off, no mod is on, cleared when the game closes, the profile unreadable, or refused).
  - At each Play, that Play's launcher.prev.log: `[mods] prepare: 2 mod(s), N files planned, P present, E extracted
    (M MB), O over the budget, T left to first use, MS ms` (the total time; `, cancelled` in step 5), the
    `[mods] mod cache stamps: ...` line, `[mods] prepare: <mod>: mod cache folder <f> emptied (...)` once per folder
    made before stamps (first Play only), `[mods] prepare: budget ...` only with a size limit, and no `(detached)` line
    from that load (the launcher runs the cache's prune and scan before Play returns). Its numbers match the nx.log
    `launcher: Play: mods prepared:` line of the same Play. Not expected: `[mods] prepare: the free space on ... cannot
    be read`, `[mods] cannot write ...`.
  - Step 2's time: the stopwatch against the `[mods] prepare:` line's ms.
  - The game's load, pull 1's ff7.log: `[mods] mod cache stamps: 2 of 2 archive folder(s) trusted (0 new)` at the
    walk's start.
  - Each hitch line's `mod stat n/ms extract n/MB/ms` (`nx: perf: hitch files: ...`, Q-S1c-2's strings) and the
    `nx: perf: hitch file <ms> extract|modstat ...` lines; `perf_report.py` per start.
  - No new `atmosphere/crash_reports/` entry and no `logs/crash.txt`.
- **Expected:**
  - `mod stat` 0/0 in every hitch line of the walk (before: 63 for 110 ms in one window, RE:513).
  - `extract` 0 in the play windows, except entries over the budget or too big to prepare (over 64 MB unpacked); those
    are the `O over the budget` and `T left to first use` counts of the `[mods] prepare:` line. With Echo-S's 4.3 GB
    against a 2 GB budget, some are over the budget: Claude names which `extract` lines are theirs.
  - No single frame like Q-S1c-1's RE:418 (646 ms, one extraction mid-battle). The 135-174 ms "interpreter" spikes at
    RE:106 and RE:200 are gone.
  - Step 4: the dialog gone within about 1 s (a few seconds with a size limit: the limit's scan of the cache runs
    first); its `[mods] prepare:` line with 0 extracted and a small ms.
  - The mod cache: up by about the `M MB` of the first Play (less what an emptied folder held, which it frees first);
    the free space down by the same.
- **Pull (Claude):** at each of the three pulls, `logs/nx.log`, `logs/ff7.log`, `logs/ff7.prev.log`, `logs/FFNx.log`,
  `logs/launcher.log` and `logs/launcher.prev.log` into that pull's folder, and the mod cache's size (and the free
  space, if ftpd reports it). After the last pull, set `config/env.txt` back (remove `FF7_PERF`), and check (without
  editing) that `mods/profile.xml` has both mods switched off and `config/launcher.json` has `modcache_prepare_mb`
  back at 2048 or absent.
- **Pass:** both Plays started the game; the walk finished with the voices and music as before; `mod stat` 0 and no
  extraction stop in play beyond the over-budget entries; the second Play's dialog about 1 s (a few seconds with a size
  limit); no crash. The numbers (step 2's time, the space used, what is left over the budget) decide whether 2 GB
  stays Switch 1's default.

### Q-S1c-6: the dynamic buffer ring A/B on Switch 1 (Guard Scorpion; FF7_GL_BUFRING 1 / 0 with glFinish skipped, then optional stock; about 20 minutes)

Status: **done** (2026-12-20: battle frames on time 90.0% with the ring and without glFinish, 42.0% without the ring, 37.4% stock; both are the defaults). (Queued 2026-12-20, S1c loading stops Task 9). Any time of day: no world map. Handheld, stock clocks,
no mods. Why: in Q-S1c-2, skipping bgfx's glFinish (`FF7_GL_NOFINISH=1`) gained no frames. The wait moved into FFNx's
two per-frame buffer updates (`buf` commands, 14-30 ms): switch-mesa makes a write wait until the GPU has finished
drawing from that buffer. Q-S1c-4 then showed 63-66% of battle presents missing vblank in every boot. Task 9
(`patches/bgfx/nx-0007`) writes each dynamic vertex/index buffer update through a ring of 3 GL buffers, so the write
never lands in one the GPU may still read. It also makes Switch 1 default to `FF7_GL_BUFRING=1` and `FF7_GL_NOFINISH=1`.
Boot 1 runs the new defaults. Boot 2 turns only the ring off (`FF7_GL_BUFRING=0`; glFinish still skipped: Q-S1c-2's
skip state). Boot 3 (optional) is stock (both 0). Q-S1c-4's boots, on the same fight, are a stock baseline too.
- **Build (Claude, at queue time; heavy, run it alone):** a fresh Switch 1 kit made at or after the Task 9 commit. The
  kit carries bgfx `nx-0006` and `nx-0007`, FFNx `nx-0021` and `nx-0022`, and pcrecomp `nx-0012`. Then run
  `"$PY" builder/ff7nx_build.py --console switch1 --kit build/kit/kit-switch1-<V>.zip --ff7 "$FF7_INSTALL" --out build/q-switch1`.
  Expected: exit 0 and `stage: ... for switch1`. No lift or compile cache key changes (bgfx and the runtime are
  relinked only).
- **Card (Claude, at push time):** push with `--push-only --out build/q-switch1`. Then, on the card:
  - `config/env.txt`: `FF7_PERF=1` only, for boot 1. Remove `FF7_GL_BUFRING`, `FF7_GL_NOFINISH`, `FF7_PERF_APM_ALT`,
    `FF7_READ_BUF_KB` and `FF7_PROBE_SKIP` if earlier entries left them (boot 1 must run the defaults; the loading
    knobs stay at their defaults in every boot).
  - Mods: all switched off (Echo-S and Day Night off).
  - Move `logs/nx.log`, `logs/ff7.log`, `logs/FFNx.log` and `logs/launcher.log` aside (a new folder under `logs/`), and
    list `atmosphere/crash_reports/`.
  - Check that sys-clk (or any overclock tool) is not raising the donor title's clocks: the A/B is at stock clocks.
- **Zak's steps.** Two boots, a third if there is time; the same fight each time. Stay handheld (out of the dock) for
  the whole session. Screen during loads: black fades and the battle swirl, as usual. Don't dock at any point. HOME is
  safe only while the launcher or hbmenu shows (never during a fade, the swirl or the fight: it would land in the
  numbers).
  1. **The fight** (the same in every boot): load the save at the opening reactor (before the Guard Scorpion). Walk to
     the Guard Scorpion and fight it. Cloud casts **Bolt 3 times**; otherwise both attack. Use a limit break whenever
     one is ready. Attack or wait while its tail is up, as you like, but do the same in every boot. Don't pause. Let
     the fight end on the victory screen.
     While fighting, watch the picture for anything wrong: models that flicker or vanish for a frame, triangles
     stretched across the screen, garbled menus, numbers or text. Note what and roughly when. Also say if the fight
     felt smoother or rougher than the other boots.
  2. **Boot 1 (the defaults: the ring on, glFinish skipped).**
     1. Start "FF7 Recomp NX" from the donor title. If the launcher shows, press Play. The screen is black until the
        title shows: press nothing.
     2. Do the fight (step 1).
     3. Quick menu (hold Minus, press Plus) -> Quit to launcher. The screen is black for up to 15 s: press nothing.
        Then the launcher shows. Choose Exit: hbmenu shows.
     4. **Between boots (FTP must be up now, and stay up until Claude says go).** In hbmenu start ftpd; its screen
        shows the address. Tell Claude "boot 1 done" and leave ftpd's screen up. Claude does two things (about 2
        minutes) and says go:
        - pulls `logs/ff7.log`, `logs/nx.log`, `logs/FFNx.log` and `logs/launcher.log` into its boot-1 folder;
        - adds `FF7_GL_BUFRING=0` to `config/env.txt` (one line).
     5. When Claude says go, close ftpd (press Plus): hbmenu shows.
  3. **Boot 2 (the ring off, glFinish skipped):** steps 2.1 to 2.5 again, from the same save. At 2.4 say "boot 2
     done": Claude pulls the four logs into its boot-2 folder and adds `FF7_GL_NOFINISH=0`. If there is no time for
     boot 3, say "session done" instead and stop here.
  4. **Boot 3 (optional, stock: both off):** steps 2.1 to 2.3 again. Then in hbmenu start ftpd and tell Claude
     "session done"; leave ftpd up until Claude has pulled the logs (about 2 minutes).
- **What Claude reads** (per boot, from that boot's pulled logs; nx.log cut at the `==== nx boot ====` markers; strings
  checked against `src/nx/nx_perf_sys.c` and `patches/bgfx/nx-0006`/`nx-0007` on 2026-12-20):
  - once per boot, before the game runs:
    - boot 1: `nx: perf: bufring: FF7_GL_BUFRING=1 (unset: Switch 1's default): bgfx writes each dynamic vertex/index
      buffer update through a ring of 3 GL buffers (no wait for the GPU)`;
    - boots 2 and 3: `nx: perf: bufring: FF7_GL_BUFRING=0: stock: bgfx writes each dynamic buffer update into its one
      GL buffer (it waits while the GPU draws from it)`;
    - boots 1 and 2: `nx: perf: glfinish: FF7_GL_NOFINISH=1 (unset: Switch 1's default): bgfx's flip skips its
      glFinish after the swap on every frame`;
    - boot 3: `nx: perf: glfinish: FF7_GL_NOFINISH=0: stock: bgfx's flip calls glFinish after every swap ...`.
    Not expected: `... not understood (0 or 1)` or `... not understood (0, 1 or alt)`;
  - the Guard Scorpion's mode 1 windows (every 5 s): `nx: perf: mode 1 n N undrawn U | work ... | rt submit A/X flip
    A/X swap A/X finish A/X cmds A/X waitSubmit A | gpu A/X | draws D | present P1/P2/P3/P4/P5 | finish skip|keep`,
    and the `nx: frames: mode 1 ... p50 ... >25ms ...` lines. `cmds` holds the two buffer updates; `present` counts
    swap-to-swap intervals in <=17.5 / <=25 / <=34 / <=50 / >50 ms;
  - the sys line's `cpu% render R`;
  - for any frame over 50 ms, the hitch rt line's `cmds by type (+k): ... buf n/ms ...` (the buffer updates alone);
  - `"$PY" tools/nx/perf_report.py <nx.log>` per boot (its battle finish split table) and `tools/nx/frame_report.py`;
  - ff7.log and FFNx.log: no renderer or GL error line; no new `atmosphere/crash_reports/` entry and no `logs/crash.txt`.
- **Expected** (analysis-q-s1c-2 §2.3-§2.4, a model fitted on Q-S1c-2's windows):
  - boot 2 as Q-S1c-2's skip battles: `cmds` about 9-11 ms average (`buf` 14-30 ms in hitch lines), `finish` 0,
    boss windows' mean period about 18.7 ms, 25 of 26 windows over 16.7 ms;
  - boot 1: `cmds` under 1 ms average in the boss windows (the buffer updates back to keep mode's 0.2-0.7 ms), the mean
    period from about 18.7 ms toward 15 ms (about 4 of 26 windows over 16.7 ms), `swap` under 1 ms, `cpu% render`
    about 20% (keep mode: 88-96%);
  - boot 3 as Q-S1c-4: `finish` about 12-15 ms, `cmds` 0.2-0.3, `cpu% render` 88-96%, 63-66% of presents in 17.5-25.
- **Pull (Claude):** the four logs after **each** boot, at the between-boot step (ff7.log keeps one previous start).
  After the last boot, set `config/env.txt` back: remove `FF7_PERF`, `FF7_GL_BUFRING` and `FF7_GL_NOFINISH`.
- **Pass:** boot 1 against boot 2, on the boss windows: the >25 ms share halves or better; `cmds` under 1 ms average;
  `swap` under 1 ms; presents <=17.5 ms at 80% or more; `cpu% render` below keep mode's. No picture fault Zak saw in
  boot 1, and no crash. If boot 1's `cmds` stay near boot 2's, the ring did not remove the wait: the driver waits on
  something other than the buffer's own GPU use. Record that; the next lever would be unsynchronized writes with fences.
  The defaults stay or go on this result (Task 9's switch: `FF7_GL_BUFRING=0` and `FF7_GL_NOFINISH=0` give the old
  behaviour without a new build).

### Q-S1c-7: the path index on Switch 1 (FF7_PATH_INDEX 0 / on, the Q-S1c-4 walk plus a save to a new file; same card as Q-S1c-6; about 25 minutes)

Status: **closed** (2026-12-20: Part E is done, the heavy mod set ran without a glitch or a crash. The A/B of the path index was not run and is not needed any more: it has been on in every session since). (Queued 2026-12-20, S1c loading stops Task 4; Tasks 2-4 are the path index). Run it right after
Q-S1c-6, on the same card: no rebuild and no push between them. Any time of day: no world map. Handheld, stock clocks,
no mods (Part A).

Why: path mapping used to stat each part of a path on the card, and FFNx's fopen/stat/access and the game's own
CreateFileA went to the card even for files that are not there. The path index lists each game folder once, then
answers "is it there?" and "how is it really spelled?" from memory. Present files are still opened for real. Every
write the game, FFNx or the mod cache makes tells the index. Task 4 adds the game's own saves (pcrecomp `nx-0013`), so a
save file made during the run is never answered "missing". `FF7_PATH_INDEX=0` turns the index off (everything as
before).

The baseline is Q-S1c-4's boot 4 (the working note `analysis-q-s1c-4`): probe skip on, 64 KB read buffer.
- Gameplay hitch total 4.9 s.
- Field stops: median 110 ms, max 198 ms.
- Battle entry: worst about 610 ms. The Guard Scorpion's entry frame was 606 ms, with `fopen 40/184.6 (fail 0)`,
  `stat 42/119.9 (fail 2)` and `map 102/132.6`: about 150 file calls and 600 ms, and some stats still inside the stop.

Part A's boot 1 (index off) is this session's own control, and boot 2 turns the index on. Both boots keep the probe
skip and the read buffer at their defaults. The buffer's default is 16 KB unless Task 8 has made it 64 by build time.
The `[ff7] files:` line says which; at 16 KB, Q-S1c-4's boot 3 (5.8 s) is the closer baseline.
- **Build (Claude, at queue time; heavy, run it alone):** the one card for Q-S1c-6 and Q-S1c-7.
  - Make a fresh Switch 1 kit at or after the Task 4 commit. It carries pcrecomp `nx-0012` and `nx-0013`, bgfx
    `nx-0006`/`nx-0007`, and FFNx `nx-0021`/`nx-0022`.
  - Then run `"$PY" builder/ff7nx_build.py --console switch1 --kit build/kit/kit-switch1-<V>.zip --ff7 "$FF7_INSTALL"
    --out build/q-switch1`. Expected: exit 0 and `stage: ... for switch1`. No lift or compile cache key changes: only
    the runtime is relinked.
  - If Q-S1c-6's card was built before Task 4, build it again this way before the push.
- **Card (Claude):** Q-S1c-6's push covers this entry. Claude does the rest over FTP at Q-S1c-6's "session done", while
  ftpd is still up:
  - Pull Q-S1c-6's logs first. Then move `logs/nx.log`, `logs/ff7.log`, `logs/FFNx.log` and `logs/launcher.log` aside
    (a new folder under `logs/`), and list `atmosphere/crash_reports/`.
  - `config/env.txt`: `FF7_PERF=1` and `FF7_PATH_INDEX=0`. Take out Q-S1c-6's `FF7_GL_BUFRING` and
    `FF7_GL_NOFINISH`, so the ring and glFinish are at their defaults. There must be no `FF7_READ_BUF_KB`,
    `FF7_PROBE_SKIP` or `FF7_PATH_INDEX_MAX_KB` (all at their defaults).
  - Mods: all switched off (Echo-S and Day Night off).
  - List `game/save/` (names and sizes only). From the list, Claude tells Zak two save file numbers that are not used
    yet: **file X** for boot 1 and **file Y** for boot 2. FF7 shows ten files, and file N is `saveNN.ff7` counting
    from 00. If every file is used, Claude says so, and the save steps are skipped.
  - Claude changes only `config/env.txt` and moves `logs/` files. It never writes, renames or deletes anything else on
    the card: saves, keys, `atmosphere/` and the game files stay as they are. The two new save files stay too; Zak can
    overwrite them later.
- **Zak's steps.** Two boots (Part A), then Parts B, C, D and E if there is time.
  - Stay handheld for the walks. Screen during loads: black fades, the battle swirl and the save screen, as usual.
  - Docking and HOME are safe only while the launcher, hbmenu or the title shows. Never use them during a fade, the
    swirl, a fight or the save screen: it would land in the numbers.
  1. **The walk** (the same in both boots; Q-S1c-4's route):
     1. Load the save at the opening reactor (before the Guard Scorpion).
     2. **At the reactor's save point** (the first one the walk passes), open the menu and choose Save. Save to the
        **new file** Claude named for this boot (file X in boot 1, file Y in boot 2), slot 1. Close the menu.
     3. Open the menu and choose Save again. The new file must now show the save you just made (its place and time).
        Don't save again: press B until the menu closes.
        - If the new file shows as empty, **stop and say so**: that is the bug this checks.
        - If the walk passes no save point before the fight, do steps 2 and 3 at the first one after it. If none comes
          up, say so.
     4. Go through the field transitions to the Guard Scorpion and fight it, casting Bolt at least once.
     5. After the fight, go on into the escape until **one random encounter** has started and ended (win or flee). Go
        through a few field transitions on the way.
     6. Note anything that differed from the other boot: a different encounter, a fight not reached.
  2. **Boot 1 (`FF7_PATH_INDEX=0`: the index off).**
     1. Start "FF7 Recomp NX" from the donor title. If the launcher shows, press Play. The screen is black until the
        title shows: press nothing.
     2. Do the walk (step 1).
     3. Quick menu (hold Minus, press Plus) -> Quit to launcher. The screen is black for up to 15 s: press nothing.
        Then the launcher shows.
     4. **Load the new file.** Press Play. At the title choose Continue and pick **file X**: its slot 1 shows the save
        from step 1.2. Load it. When the field shows, open the menu once, then close it.
     5. Quick menu -> Quit to launcher (black for up to 15 s; press nothing), then choose Exit: hbmenu shows.
     6. **Between boots (FTP must be up now, and stay up until Claude says go).** In hbmenu start ftpd; its screen
        shows the address. Tell Claude "boot 1 done" and leave ftpd's screen up. Claude does two things (about 2
        minutes) and says go:
        - pulls `logs/ff7.log`, `logs/nx.log`, `logs/FFNx.log` and `logs/launcher.log` into its boot-1 folder. ff7.log
          keeps only the previous start (as ff7.prev.log), and steps 2.3-2.4 started the game twice, so Claude pulls
          `logs/ff7.prev.log` too;
        - removes the `FF7_PATH_INDEX=0` line from `config/env.txt` (the index on, its default).
     7. When Claude says go, close ftpd (press Plus): hbmenu shows.
  3. **Boot 2 (the index on):** steps 2.1 to 2.5 again, from the same reactor save, saving to **file Y** and loading
     file Y at 2.4. Then in hbmenu start ftpd and tell Claude "boot 2 done". Leave ftpd up until Claude has pulled the
     logs (about 2 minutes). Stop here if there is no time for Parts B and C: say "session done".
  4. **Part B (optional; the index on, Echo-S and Day Night on).**
     1. Close ftpd and start the game. If the title shows (Quick Launch), use Quick menu -> Quit to launcher.
     2. In the launcher's Mods, turn Echo-S and Day Night on, then press Play. The first start with mods on can take
        longer on a black screen: press nothing.
     3. Do the walk once (step 1, without the save steps 1.2-1.3).
     4. Quick menu -> Quit to launcher. In Mods, turn both mods off again. Choose Exit, start ftpd and say "part B
        done". Claude pulls the logs.
  5. **Part C (optional; Switch 2; needs the Switch 2 card built from this branch).** Claude builds it at push time
     and pushes it to the Switch 2 when its ftpd is up. `FF7_PERF=1` and no other knob: the index on, the swirl's
     textures kept (the default), no mods. Handheld or docked as you like, but don't change it during the part; HOME
     only at the launcher or the title.
     1. Start the game; at the title, load the save at the opening reactor (the same save as on Switch 1 works).
     2. Go through **one** field transition.
     3. Walk on until **two battles** have started and ended (random encounters, or the Guard Scorpion and one more;
        win or flee). Watch each swirl (add-on below): say if one looks wrong, and which battle.
     4. Quit to launcher -> Exit, start ftpd, and say "part C done".
  6. **Part D (optional; Switch 1; a dock change between battles; the swirl add-on below).** Same Switch 1 card;
     `config/env.txt` as in boot 2 (`FF7_PERF=1` only), no mods. This part docks **on the field**: only while you stand
     still on a field with no text box, never during a fade, the swirl, a fight or a menu. HOME only at the launcher or
     the title.
     1. Start the game handheld; at the title, load the opening reactor save.
     2. Walk until one battle has started and ended (a random encounter; win or flee).
     3. Stand still on the field and put the Switch in the dock. Wait until the TV shows the field (a few seconds).
     4. Walk until one more battle has started and ended, on the TV.
     5. Stand still on the field and take the Switch out of the dock. Wait until the screen shows the field.
     6. Walk until one more battle has started and ended, handheld. A fourth, handheld again, if one comes quickly.
     7. Quick menu -> Quit to launcher -> Exit, start ftpd, and say "part D done". Say if any swirl looked wrong, and
        which battle (1-4).
  7. **Part E (optional; Switch 1; Echo-S on; the kept mod textures add-on below; about 10 minutes).** Same card;
     `config/env.txt` as in boot 2 (`FF7_PERF=1` only). Handheld for the whole part; HOME only at the launcher or the
     title.
     1. Start the game. If the title shows (Quick Launch), use Quick menu -> Quit to launcher.
     2. In the launcher's Mods, turn Echo-S on (press A on its row; the right side reads On). Day Night may be on too,
        as in Part B. Press Play. The first start with mods on can take longer on a black screen: press nothing.
     3. At the title, load the save at the opening reactor.
     4. Walk until **three battles** have started and ended (the Guard Scorpion and random encounters; win or flee).
        After each battle, when the field shows again, open the menu once, look at it for a second, and close it.
        Screen during loads: black fades, the swirl and the spoils screen, as usual.
     5. Watch the menus, the battle menus and the text: say if a letter, a window or an icon looks wrong (a wrong
        picture, garbled, missing, or the plain game look where Echo-S's look was before), and after which battle.
     6. Quick menu -> Quit to launcher. In Mods, turn Echo-S (and Day Night) off again. Choose Exit, start ftpd and say
        "part E done". Claude pulls the logs.
- **What Claude reads** (per boot, from that boot's pulled logs; the `[ff7]` and `[paths]` lines are in ff7.log /
  ff7.prev.log, the perf lines in nx.log, cut at the `==== nx boot ====` markers; strings checked against `src/` on
  2026-12-20):
  - Once per game start, the index line:
    - boot 1: `[paths] index off (FF7_PATH_INDEX=0)`;
    - boot 2: `[paths] index on: <game folder> (case-insensitive), cap 8192 KB`. The card's FAT is expected to be
      case-insensitive; record it if the line says case-sensitive.
    - Not expected: `[paths] FF7_PATH_INDEX=<v> not understood ...`, `[paths] index off: the game folder "..." is not
      an absolute path`, `[paths] index off: no memory`, `[paths] index cap reached ...`, `[paths] index: a write it
      cannot place (...)`, `[paths] index: a listing given up ...` or `[paths] index: no memory (...)`.
  - Once per game start, the other knobs at their defaults: `[ff7] files: read buffer N KB (FF7_READ_BUF_KB); ...`
    (N = 16, or 64 after Task 8) and `[paths] probe skip on (FF7_PROBE_SKIP=1): ...`.
  - Each hitch line's files line at the field transitions, the battle entries (all three frames of each), the first
    Bolt and the save screen: `nx: perf: hitch files: fopen n/ms (fail f) stat n/ms (fail f) ... scan n/ms (fail f)
    absent n list n/ms (untyped n) | map n/ms (rel n/ms, missing n) | ...`.
    - Claude reads `absent`, `list n/ms` and `(untyped n)` (boot 1: all 0).
    - `(untyped n)` answers whether newlib fills `d_type` on sdmc. 0 means it does. n equal to the entries listed
      means every entry costs a stat, and that cost is inside `list`'s ms.
  - The boot window's mode-3 hitch (the boot to the title): `map` and `stat` there (Q-S1c-4 boot 4: `map 99/177.1`,
    `stat 45/144.9`).
  - `"$PY" tools/nx/perf_report.py <nx.log>` per boot (its per-mode `absent N list n/ms (untyped n)` averages).
  - FFNx.log: every `could not open` line in boot 2 must also be in boot 1. One that appears only with the index on is
    a **stale negative: stop and report it**. Expected in both: the `ff7input.cfg` line the Mac runs show too.
  - ff7.log and FFNx.log: no error line about the save files; no new `atmosphere/crash_reports/` entry and no
    `logs/crash.txt`.
- **Expected** (boot 2 against boot 1, and against Q-S1c-4 boot 4):
  - At the Guard Scorpion's entry frame:
    - `map` ms from about 130 to 20 or less; `scan` 0;
    - `fopen (fail n)` and `stat (fail n)` 0-2, with the misses now counted under `absent`;
    - `list` 15 listings or fewer and 30 ms or less in the first battle, and 0 in later ones;
    - the frame shorter by about the `map` time it no longer spends: 606 ms down to about 470-520.
  - Present files are still opened and stat'ed for real, so `fopen n` and `stat n` (the successful ones) and `reads`
    stay as in boot 1.
  - Field transitions: fail counts about 0. The median stays near 110 ms, or a little lower where `stat` had fails.
  - The boot to the title: `map` from about 177 ms to 30 or less, and the 974 ms frame about 150 ms shorter.
  - Gameplay hitch total below boot 1's, by roughly the `map` and failed-`stat` time.
  - Both new save files load (steps 2.4 and 3), and the save screen showed each one right after it was made (step
    1.3).
- **Pull (Claude):** after each boot, at the between-boot step: the four logs and `ff7.prev.log` (ff7.log keeps one
  previous start). After the last part, set `config/env.txt` back (remove `FF7_PERF` and any `FF7_PATH_INDEX` line),
  and check from launcher.log that the Part B and Part E mods ended switched off.
- **Pass:**
  - The index lines are off (boot 1) and on (boot 2).
  - The walk finished in both boots.
  - Each new save showed on the save screen right after it was made, and loaded from the title.
  - Nothing that loaded in boot 1 was missing in boot 2: the same fields, battle scenes, spell effects, menus and
    sounds, and no `could not open` line that only boot 2 has.
  - No crash.
  - The numbers decide whether the index stays on by default. `FF7_PATH_INDEX=0` is the switch back, without a new
    build.
  - Part C passes when the title and one transition work with the index on, and the boot window's `reads` and `map`
    times are no worse than on that console's last `FF7_PERF` boot.
- **Q-S1c-7 add-on: the battle swirl's textures kept (S1c Task 10, FFNx `nx-0023`; same cards; Parts C and D carry its
  two extra checks).**
  - Why: every swirl made 4 screen-sized textures (a capture of the field) and freed them at its end. In Q-S1c-2 that
    was `tex+ 4` for 65-86 ms on the render thread, then 80-122 ms in `bgfx.frame` on the first swirl frame (mode 12),
    in every battle. Now the first swirl of a game start makes them and later swirls reuse them (`FF7_SWIRL_KEEP`,
    default on; `FF7_SWIRL_KEEP=0` is the old way, no new build). They are made again only if the size changes (dock).
  - Build: the kit must be made at or after the Task 10 commit (FFNx `nx-0023` with `nx-0021`/`nx-0022`). No other
    change; leave `FF7_SWIRL_KEEP` out of `config/env.txt` in every boot.
  - **Zak:** nothing extra in Parts A and B; Parts C and D (above) add a Switch 2 run and a Switch 1 dock change. Every
    battle starts with a swirl. Say if any swirl looks wrong: a black or
    garbled strip or block, a picture from an earlier place or battle, or flicker. Note which battle (first, second,
    ...) and the boot.
  - **What Claude reads** (strings checked against `patches/ffnx/nx-0023` on 2026-12-20):
    - once per game start: FFNx.log `FF7_SWIRL_KEEP=1 (unset: the default): framebuffer capture textures (the battle
      swirl's 4) kept between captures, up to 4 (made again when the size or format changes)`, and the same line in
      nx.log after `ffnx: `. Not expected: `... (not understood, 0 or 1: the default, 1)`, `Cannot allocate ... to clear
      a kept framebuffer texture's ...`;
    - at each swirl, the hitch pair: the field frame (`hitch mode 0 ...`, its rt line's `cmds by type (+k): tex+ n/ms
      ... upd n/ms`) and the first swirl frame (`hitch mode 12 ... bgfx.frame B`);
    - the first battle of each game start: `tex+ 4` as before (made). From the second battle on: no `tex+ 4` in the
      swirl's frames, `upd` small (0 when the capture covers the whole texture), and the mode 12 frame's `bgfx.frame`
      down from 80-122 ms to a normal frame's 10-20 ms; the swirl stop about 80 ms shorter than Q-S1c-2's 141-209 ms
      (or no hitch line at all);
    - at the swirl's end (battle entry): `tex-` 4 fewer than before (the kept ones are not destroyed).
    - once per size made: `FF7_SWIRL_KEEP: capture textures kept at WxH RGBA16, N bytes each (up to 4; R of another
      size replaced so far)` (FFNx.log, and nx.log after `ffnx: `): the resident cost is 4 x N bytes (Switch 1
      handheld: 854x960, 6558720 bytes). Not expected in these runs: `FF7_SWIRL_KEEP: all 4 kept capture textures are
      held: ... (said once)`;
    - Part C (Switch 2, Vulkan): the knob line and one `capture textures kept at ...` line; `tex+ 4` in battle 1's swirl
      only, none in battle 2's;
    - Part D (Switch 1, a dock change): at each dock and undock, FFNx.log `FF7Recomp: surface WxH (was WxH): picture
      recalculated` (the resize frees the kept textures that are not in use); then a new `capture textures kept at ...`
      line and `tex+ 4` at the **first swirl after each change** (battles 1, 2 and 3), and no `tex+ 4` in battle 4.
  - **Pass:** from the second battle on, no swirl `tex+ 4` and the stop about 80 ms shorter; no swirl glitch Zak saw.
    Part C: no glitch in either battle on Switch 2. Part D: `tex+ 4` again after each dock change, then reused, and no
    glitch on the TV or after undocking. A glitch only in a battle that reused the textures (battle 2 or later with no
    `tex+ 4` before it) points at a reused texture: record it, and the switch is `FF7_SWIRL_KEEP=0`.
- **Q-S1c-7 add-on 2: mod textures kept between mode changes (S1c Task 11, FFNx `nx-0024`; same Switch 1 card; Part E
  carries it).**
  - Why: the game frees its textures at every mode change and loads them again right after. With Echo-S each load
    opened the mod's DDS file again: in Q-S1c-2 the battle ends spent 80-117 ms on it (`tex game 10/... mod
    16/6.0/115.7` at L4003, 117 ms at L4342; the post-battle menu 86 ms) and the field returns 69-87 ms. Now a mod
    texture the game frees stays on the GPU, and the next load of the very same file of the same mod takes it again.
    At most 64 MB of freed textures are kept (`FF7_TEXKEEP_MB`, default 64; `FF7_TEXKEEP_MB=0` is the old way, no new
    build). Any mod's textures, not only Echo-S's.
  - Build: the kit must be made at or after the Task 11 commit (FFNx `nx-0024`, with `nx-0021` to `nx-0023`). Leave
    `FF7_TEXKEEP_MB` out of `config/env.txt`.
  - **Zak:** Part E above. Say if any menu, battle menu or text looked wrong, and after which battle.
  - **What Claude reads** (strings checked against `patches/ffnx/nx-0024` (fix round 1) and `src/nx/nx_perf.c` on
    2026-12-20):
    - once per game start: FFNx.log `FF7_TEXKEEP_MB=64 (unset: the default): mod textures the game frees stay on the
      GPU, up to 64 MB of them (the least recently freed go first), and are used again when the same file of the same
      mod is loaded`, and the same line in nx.log after `ffnx: `. Not expected: `... (not understood, 0 to 2048: the
      default)`, `FF7_TEXKEEP_MB: ... cannot be named exactly ... (said once)`, `FF7_TEXKEEP_MB: all 1024 kept textures
      are in use or freed this frame: ... (said once)`, `FF7_TEXKEEP_MB: <file> was not opened from <source> (...): not
      kept, loaded and destroyed as stock (said once)` (a mod's file that could not be served, e.g. the card full: the
      game's own file opened in its place; record it with the `[mods] cannot ...` line before it in ff7.log) and
      `FF7_TEXKEEP_MB: a kept texture's handle came back from bgfx for <file>: ... (said once)` (a kept texture destroyed
      outside the renderer's deleteTexture: **record it and look for a wrong texture**; the switch is
      `FF7_TEXKEEP_MB=0`). Allowed, said once: `FF7_TEXKEEP_MB: the 64 MB budget is
      reached: ...` and `FF7_TEXKEEP_MB: <file> (N bytes) is bigger than the 64 MB budget: not kept`;
    - at each battle end, the post-battle menu and each field return: the hitch files line's `tex game n/ms mod
      n/MB/ms (png n/ms) kept n/MB`. Expected: `kept` about 16/6.0 where `mod` was 16/6.0/115.7, and `mod` down to
      the probes for files no mod has (a few ms); the battle-end stop about 80-110 ms shorter than Q-S1c-2's 215-280
      ms, or no hitch line at all;
    - the windows' `nx: perf: mode M res: ... | kept N B.BMB, aside B.BMB`: what was taken from the kept textures, and
      the freed ones held (the memory cost beyond stock; at most 64 MB);
    - the rt line's `tex+` and `tex-` at those stops: fewer than before (the kept ones are neither destroyed nor made);
    - `"$PY" tools/nx/perf_report.py <nx.log>` (it reads `kept`).
  - **Pass:** the battle-end and field-return stops shorter by about the `mod` time they no longer spend, `kept` at each
    one, and no texture Zak saw wrong or missing. A wrong texture only after a battle points at a kept one: record it
    (which picture, after which battle), and the switch is `FF7_TEXKEEP_MB=0`.

### Q-S1c-8: Prepare yields to the console on Switch 1 (threads 1 and 3, pace on and off, rename on and off, with the background file priority; the console's clock and ping watched; the heavy six-mod set, FF7_PERF=1; about 45 minutes)

Status: **passed** (2026-12-21, card v8, 0.1.0-132-g2baa93a, logs `logs/q-s1c-8c/`; numbers in NX_NOTES "Prepare yields to the console": the console stayed responsive in all five boots, the defaults stay, the last Play took the fast path). Rewritten 2026-12-21 for S1c loading stops Task 16. Handheld, stock clocks, the heavy six-mod set.
No gameplay: each boot stops at the title. Q-S1c-10 (battles) follows on the same card and build.

What has run (card v7, Task 15's build):
- **Boot 0** (the defaults then: 3 threads; Echo-S's stamp changed). The paced delete of Echo-S's folder (23,209
  entries in 288.6 s, 42.8 s of it paused, slowest entry 437 ms) kept the clock ticking. Then, as "Unpacking mods: 0 of
  4.2 GB" came up, the clock stopped, and HOME, ping and FTP with it; the tester powered off after 15 minutes. The
  card's file times show the 3 workers kept writing until about a minute before the power-off: not a hang, but the
  console's file system service starved by three streams of requests with no gap. The dialog's lines were still cut off.
- **Boot 0b** (`FF7_PREPARE_THREADS=1`; Echo-S's folder finished). One thread ran to the title: plan 31,975 ms (16,474
  compressed sizes in 10,314 reads, 1,752 folders listed), the clock hitched several times during "Checking mods".

Task 16 since: one thread is the default on both consoles; each thread that extracts sends its file requests at the
background priority (`fsSetPriority`, per thread); the run's file work (the fast path's, the plan's and the extraction's)
is paced, 20 ms of file work then 5 ms with none in flight, all threads together (`FF7_PREPARE_PACE`, 1 the default, 0
for a measurement); the dialog's lines wrap (they were one-line marquees). Multi-thread becomes a default again only if
3 threads with the priority and the pace keep the console responsive and beat 1 thread by over 10%.

The boots: the same small set each time, unpacked again by moving its files aside (Claude moves them rather than
deleting them, so a mistake costs nothing): the Avalanche Arisen and SYW Battle folders whole (302 MB in 578 files, and
7 files), and one Echo-S voice folder (many small files: the file operations' case) with Echo-S's `.ff7r-prepared`.
Boot 1 (the defaults) is the baseline of three pairs: boot 2 (3 threads) for the threads, boot 3 (pace 0) for the pace,
boot 4 (rename 0) for the rename; boot 5 repeats boot 1, so a drift between boots shows.
- **Build (Claude, at queue time; heavy, run it alone):** a fresh Switch 1 kit made at or after the Task 16 commit (the
  launcher is in the NRO), then
  `"$PY" builder/ff7nx_build.py --console switch1 --kit build/kit/kit-switch1-<V>.zip --ff7 "$FF7_INSTALL" --llvm "$FF7_NX_STORE/llvm/23.1.5" --out build/q-switch1`.
  Expected: exit 0 and `stage: ... for switch1`. Push with `--push-only --out build/q-switch1` when FTP is up (after
  boot 0b's logs are pulled).
- **Card (Claude, over FTP):**
  - `config/launcher.json`: Claude reads it and does not edit it. Everything that fits (no `modcache_prepare_mb` key,
    or 2147483647), `modcache_clear_on_close` absent or false, the six mods on. If not so, Claude asks the tester to
    change them in Settings > Mod cache.
  - Claude lists `modcache/` (each folder's file count and size) and records it: every mod should have its
    `.ff7r-prepared` after boot 0b. A mod without one is unpacked by boot 1 too: Claude says so before going on.
  - Move `logs/nx.log`, `logs/ff7.log`, `logs/FFNx.log` and `logs/launcher.log` aside (a new folder under `logs/`), and
    list `atmosphere/crash_reports/`. `config/env.txt`: `FF7_PERF=1` plus the boot's knobs (below); no other
    `FF7_PREPARE_*` line (boot 0b's `FF7_PREPARE_THREADS=1` comes out). Claude records the file before and after.
  - **Before each boot, Claude:** moves the Avalanche Arisen and SYW Battle folders from `modcache/` into a new folder
    `modcache-aside/` next to it, as `<name>.boot<N>` (a rename on the same card is instant), with their `.ff7r-stamp`
    and `.ff7r-prepared`, so Prepare redoes both mods whole; moves one voice folder inside Echo-S's cache folder (the
    same one every boot) to `modcache-aside/echo-s-vo.boot<N>` and Echo-S's `.ff7r-prepared` to
    `modcache-aside/echo-s.ff7r-prepared.boot<N>` (its `.ff7r-stamp` stays, so the rest of Echo-S is kept); records each
    moved folder's file count and size; sets the boot's knobs in `config/env.txt`.
  - Do not touch `prod.keys`, `title.keys` or other key files. Claude changes only `config/env.txt`, `logs/` and the
    folders above.
- **The ping (Claude's step, every boot):** from the moment Claude says go until the title shows, Claude pings the
  console from the PC once a second and keeps the log with the boot's logs, each line with the PC's time:
  `ping -i 1 <the console's address: the host part of its FTP address> | while read l; do echo "$(date +%T) $l"; done
  > logs/q-s1c-8c/boot-<N>/ping.txt` (stopped with Ctrl-C at "boot N done"). A gap of more than 5 s without a reply is
  a stall; Claude notes when it began and ended against the tester's notes.
- **The tester's steps.** Handheld. Five boots and a short last Play. Claude says "go" once the card is ready for each.
  - Screen during each boot's wait, in order: "Preparing mods…" for a few seconds, then "Checking mods: n of m" (up to
    about a minute), then "Unpacking mods: x of y GB (n files)" with ", about N min left" (or "less than a minute
    left") after 10 s, and the hint about B under it. Every line stays inside the dialog: a long one goes on a second
    line, none is cut at the dialog's edge or scrolls sideways. Then black until the title.
  - **Watch the clock** at the bottom right through the whole wait: note any hitch (it stops, then catches up) and
    about how long. **If it stays frozen for 2 minutes, power the console off** (hold the power button), note the time
    and tell Claude: that is a result, not a mistake.
  - HOME is safe while the dialog shows; come back with the game's icon. **Do not close the software from HOME during
    boot 4** (rename off: a forced close mid-write can leave a truncated file). Neither HOME nor docking is safe from
    the black screen on to the title. Stay handheld.
  - **Each boot:** start "FF7 Recomp NX" from the donor title (if the title shows, Quick menu (hold Minus, press Plus)
    -> Quit to launcher). Press Play and start a stopwatch. Press nothing (B would skip the unpacking). When the title
    shows, stop the stopwatch and note the time, the first "min left" figure and the clock's hitches. Then Quick menu
    -> Quit to launcher (black for up to 15 s; press nothing), then Exit: hbmenu shows. Start ftpd and tell Claude
    "boot N done"; leave ftpd's screen up.
    - **Boot 1:** the defaults (no knob).
    - **Boot 2:** `FF7_PREPARE_THREADS=3`.
    - **Boot 3:** `FF7_PREPARE_PACE=0`.
    - **Boot 4:** `FF7_PREPARE_RENAME=0`. Do not close the software during it.
    - **Boot 5:** the defaults again.
  - **Between boots (FTP up until Claude says go, about 3 minutes).** Claude pulls `logs/launcher.prev.log` (or
    `launcher.log`: whichever holds this Play) and `logs/nx.log` into `logs/q-s1c-8c/boot-<N>/`, moves the folders the
    boot made aside again, does the "before each boot" steps for the next boot and says go. Close ftpd (press Plus).
  - **The last Play, nothing changed.** After boot 5 Claude takes the knobs out of `config/env.txt` (`FF7_PERF=1`
    only) and says go. Start "FF7 Recomp NX" and press Play: the dialog should go within about 1 s. At the title, Quick
    menu -> Quit to launcher -> Exit, start ftpd and tell Claude "session done". Claude pulls the logs, compares each
    folder boot 5 made with its aside copies (the same file names and sizes), then deletes `modcache-aside/` and says so.
- **What Claude reads** (strings checked against `src/mods/mods.cpp` on 2026-12-21). In each Play's `launcher.log`:
  - **The run's knobs and priority:** `[mods] prepare: file priority: background` once per boot (anything else names
    why the priority is not set); `[mods] prepare: FF7_PREPARE_PACE=1: file work paced, 20 ms on, 5 ms off, all
    threads together (the default)` (boot 3: `[mods] prepare: FF7_PREPARE_PACE=0: file work not paced (...)`); boot 2
    `[mods] prepare: FF7_PREPARE_THREADS=3: 3 thread(s)` and the cores line `[mods] prepare: cores: the caller's <c>,
    the workers' <c>, <c> (process core mask 0x...)`; boot 4 `[mods] prepare: FF7_PREPARE_RENAME=0: each file written
    straight to its name, no rename (...)`.
  - **The plan:** `[mods] prepare: plan <ms> ms (<n> compressed size(s) read in <n> read(s), <n> folder(s) listed),
    paused <P> ms`. Boot 3's plan has paused 0 ms; the others' P is the plan's pace (boot 0b's plan, unpaced, took
    31,975 ms).
  - **The per-mod lines:** `[mods] prepare: <mod>: N extracted, M MB, T ms` for Avalanche Arisen, SYW Battle and
    Echo-S only, with the same N and M in all five boots.
  - **The summary:** `[mods] prepare: ... T thread(s), extraction E ms, read R ms, unpack U ms, write W ms, create C
    ms, close L ms, rename N ms, mkdir K ms, paused P ms, X MB/s written`. P is the time the pace held file work back
    (0 in boot 3). The step timers are the threads' summed time (with 3 threads more than the wall time); the pace's
    waits are in none of them.
  - **The ping logs:** every boot's `ping.txt` with a reply each second from go to the title (a gap of up to a few
    seconds at most).
  - Not expected: `[mods] prepare: worker thread ... not started`, `, cancelled`, `, stopped: card nearly full`, `, N
    failed`, `launcher: Play: mods not prepared (...)`, a new `atmosphere/crash_reports/` entry.
- **How to read the pairs** (each against boot 1, with boot 5 for the drift):
  - **Threads:** boot 2's `extraction` ms against boot 1's. 3 threads earn a default only if the clock and ping stayed
    alive through boot 2 and its extraction is over 10% shorter than boot 1's (and boot 5's).
  - **The pace's cost:** boot 1's extraction against boot 3's (the same priority, no pace), and boot 1's `paused`
    (each 20 ms of file work buys 5 ms off, so up to a quarter more wall time where the run is all file work; less
    where unpacking already leaves gaps). Boot 3 also shows whether the priority alone keeps the clock and ping alive.
  - **The priority's cost:** it has no knob of its own; boot 3 (priority on, no pace, 1 thread) is set against the
    first try's boot 1 (`logs/q-s1c-8/boot-1`, Task 13's build: 1 thread, no priority, no pace) by rate: MB/s written,
    and create + close + rename per file extracted. Only an estimate (another set of files); if it looks large, a knob
    for an exact A/B is the follow-up.
  - **The rename's cost:** boot 1 against boot 4, in `extraction` ms and in create + close + rename.
- **Pass:** in every boot the clock never froze for 2 minutes and never hitched for more than a few seconds, and the
  ping log has no gap over 5 s; every line stayed inside the dialog (wrapped); the five boots' per-mod lines agree;
  the knob, priority, plan and summary lines are as above; the last Play is the fast path; no crash and nothing
  not-expected above. Then Claude records in `docs/NX_NOTES.md` ("Prepare yields to the console") the extraction cost
  of the pace and of the priority, the threads' result (and whether 3 threads become a default: only on the rule
  above) and the rename's cost.

### Q-S1c-11: Prepare remembers the unpacked sizes on Switch 1 (two mods set aside, "Checking mods" timed; then the fast path; the heavy six-mod set, FF7_PERF=1; about 15 minutes)

Status: **passed** (2026-12-21: planning 36.2 s -> 0.13 s. Only a mod with LZMA entries gets `.ff7r-sizes`: one of the six). (Queued 2026-12-21, S1c loading stops Task 17). Handheld, stock clocks, the heavy six-mod set, all
prepared (as Q-S1c-8c left the cache). Runs first in the session, right before Q-S1c-10's battles, on the same card:
the build below has Task 14 in it, so Q-S1c-10 needs no build of its own. No gameplay: each Play stops at the title.
A card built at or after Task 18 carries it too; Q-S1c-12 then follows Q-S1c-10 in the same session.

Why: Q-S1c-8c's plans ("Checking mods") took 39-40 s, most of it 16,474 LZMA heads read in 10,314 reads, though only 3
of the 6 mods had changed. Task 17 keeps each archive's unpacked sizes in its cache folder's `.ff7r-sizes`, valid for
the copy of the archive whose stamp made it: an unchanged mod's sizes now come from that one small file. This entry
checks that the unchanged mods' sizes come from the files and that "Checking mods" falls far below 40 s. The first
Play of this build has no `.ff7r-sizes` anywhere yet, so Play 1 makes them (and times the old plan, as the baseline),
Play 2 is the check, Play 3 the fast path.
- **Build (Claude, at queue time; heavy, run it alone):** a fresh Switch 1 kit made at or after the Task 17 commit (the
  launcher is in the NRO), then
  `"$PY" builder/ff7nx_build.py --console switch1 --kit build/kit/kit-switch1-<V>.zip --ff7 "$FF7_INSTALL" --llvm "$FF7_NX_STORE/llvm/23.1.5" --out build/q-switch1`
  (the same `--out`: the lift is reused). Expected: exit 0 and `stage: ... for switch1`. Push with `--push-only --out
  build/q-switch1` when FTP is up.
- **Card (Claude, over FTP):**
  - `config/launcher.json`: read, not edited. Everything that fits, `modcache_clear_on_close` absent or false, the six
    mods on; otherwise Claude asks the tester to change them in Settings > Mod cache, as in Q-S1c-8.
  - Claude lists `modcache/` (each folder's file count and size, and whether it has `.ff7r-prepared` and
    `.ff7r-sizes`) and records it. Every mod should have its `.ff7r-prepared` and none a `.ff7r-sizes` (this build
    makes them). A mod without a marker is unpacked by Play 1: Claude says so before going on.
  - Move `logs/nx.log`, `logs/ff7.log`, `logs/FFNx.log` and every `logs/launcher*.log` aside (a new folder under
    `logs/`), and list `atmosphere/crash_reports/`. Between the Plays Claude copies the logs and does not move them, so
    the launcher's four logs (`launcher.log`, `launcher.prev.log`, `launcher.prev2.log`, `launcher.prev3.log`) build up
    and their rotation is checked at the end.
  - `config/env.txt`: `FF7_PERF=1`, and no `FF7_PREPARE_*` line. Claude records the file before and after.
  - Do not touch prod.keys, title.keys or other key files on the card. Claude changes only `config/env.txt`, `logs/`,
    `modcache/` as below and `modcache-aside/`.
  - **Before Play 1, Claude:** moves SYW Battle's `.ff7r-prepared` (only that file) to
    `modcache-aside/syw.ff7r-prepared.q11-1`. With one marker gone the fast path is off: the plan runs over all six
    mods, reads every head (no `.ff7r-sizes` yet) and writes each mod's `.ff7r-sizes`; SYW Battle's files are all
    there, so nothing is unpacked.
  - **Before Play 2, Claude:** lists `modcache/` again (each folder of a mod with LZMA entries should now have `.ff7r-sizes`; one
    without it is named before going on), then moves the Avalanche Arisen and SYW Battle cache folders whole into
    `modcache-aside/` as `<name>.q11-2` (a rename on the same card is instant), with their `.ff7r-stamp`,
    `.ff7r-prepared` and `.ff7r-sizes`, as Q-S1c-8c did. Prepare remakes both; the other four mods are unchanged.
  - **Before Play 3:** nothing changes on the card.
- **The tester's steps.** Handheld. Three Plays; Claude says "go" before each.
  - HOME is safe while the Play dialog shows ("Preparing mods…", "Checking mods", "Unpacking mods"); come back with the
    game's icon. Neither HOME nor docking is safe from the black screen after the dialog until the title, nor from
    the black screen after Quit to launcher until the launcher shows. Stay handheld.
  - **Each Play:** close ftpd (press Plus) and start "FF7 Recomp NX" from the donor title (if the title shows, Quick
    menu (hold Minus, press Plus) -> Quit to launcher). Press Play and press nothing else (B would skip the unpacking).
    The screen shows "Preparing mods…" for a few seconds, then "Checking mods: n of m": **start a stopwatch when
    "Checking mods" first shows and stop it when it gives way** (to "Unpacking mods: x of y GB (n files)", or to the
    black screen when there is nothing to unpack). Note the time. Then black until the title. At the title: Quick menu
    -> Quit to launcher (black for up to 15 s; press nothing), then Exit: hbmenu shows. Start ftpd and tell Claude
    "Play N done" with the "Checking mods" time; leave ftpd's screen up.
    - **Play 1** (the baseline): "Checking mods" about as long as Q-S1c-8c's (about 40 s), then black (nothing to
      unpack).
    - **Play 2** (the check): "Checking mods" far shorter, then "Unpacking mods" for the two mods (about 300 MB: a few
      minutes, as Q-S1c-8c's boots), then black.
    - **Play 3** (the fast path): the dialog goes within about 1 s.
  - After Play 3 Claude pulls the logs, then goes on to Q-S1c-10 (its step 1 starts the game again).
- **What Claude reads** (strings checked against `src/mods/mods.cpp` on 2026-12-21). Each Play's Prepare lines are in
  the `launcher.prev.log` pulled after it (the launcher that ran it; `launcher.log` is the one Quit to launcher
  started):
  - **Play 1:** for each mod with LZMA entries `[mods] prepare: <mod>: .ff7r-sizes not used (there is none yet): its <n>
    compressed size(s) read from the archive`; the plan line `[mods] prepare: plan <ms> ms (<n> compressed size(s): 0
    from .ff7r-sizes, <n> read in <k> read(s) taking <ms> ms, <f> folder(s) listed taking <ms> ms), paused <ms> ms`
    with n near 16,474; 0 extracted.
  - **Play 2:** a `.ff7r-sizes not used (there is none yet)` line for Avalanche Arisen and SYW Battle only. The plan
    line's `<c> from .ff7r-sizes` is the four other mods' counts from Play 1's lines added up, and its `<r> read` the
    two mods'; its plan ms (and the stopwatch) far below Play 1's. The per-mod lines `[mods] prepare: <mod>: N
    extracted, M MB, T ms` for those two mods only.
  - **Play 3:** the one fast path line, ending `unchanged since the last run (inputs <hash>): no size read, no folder
    listed`.
  - **The card after Play 3:** the two folders Play 2 made have the same file names and sizes as their aside copies,
    and their `.ff7r-sizes` are byte for byte the aside ones (the same copy of each archive). `logs/` holds
    `launcher.log` and `launcher.prev.log` to `launcher.prev3.log`, the four latest launcher starts in order (each Play
    is two starts: the one that ran it and the one Quit to launcher started): `launcher.log` the start after Play 3,
    `launcher.prev.log` Play 3's, `launcher.prev2.log` the start after Play 2, `launcher.prev3.log` Play 2's (each
    matches the copy Claude pulled of it). Then Claude deletes `modcache-aside/` and says so.
  - Not expected: a `.ff7r-sizes not used` line for any of the four unchanged mods in Play 2 (its reason is the
    finding), `.ff7r-sizes not written`, `cannot write .../.ff7r-sizes`, `launcher: Play: mods not prepared (...)`,
    `, cancelled`, `, N failed`, a new `atmosphere/crash_reports/` entry.
- **Pass:** Play 2's unchanged mods' sizes all come from `.ff7r-sizes` (its plan line's `from .ff7r-sizes` count as
  above, no `not used` line for them), its "Checking mods" well under half of Play 1's and far below 40 s, Play 3 is the
  fast path, the four launcher logs are there in that order, and no crash. Then Claude records the two Plays' plan lines and
  stopwatch times in `docs/NX_NOTES.md` ("Mod cache markers and Prepare", the `.ff7r-sizes` paragraph).

### Q-S1c-10: the battle clock on Switch 1 (FF7_BATTLE_CLOCK's default, the heavy six-mod set, FF7_PERF=1; 6 or more battles with the heaviest fight available; about 20 minutes)

Status: **passed** (2026-12-21: 6 battles, 53 s of them at 460.8 MHz, 1.34% of battle frames over 25 ms with the Guard Scorpion and its Tail Laser). (Queued 2026-12-20, S1c loading stops Task 14). Handheld throughout, the heavy six-mod set all
prepared (as Q-S1c-11 leaves the cache), no clock knob set: the default is what is measured. Runs right after Q-S1c-11,
in the same session, on its card and build (Task 17's, which has Task 14 in it): no new build or push is needed then
(the Build bullet below is for running it on its own).

Why: Q-S1c-9 measured battles at 384 MHz with about 1.2% of frames over 25 ms (3.4% at stock), the slow frames in
bursts during big effects. Task 14 makes that the default: Switch 1's handheld battles run the GPU at 384 MHz (apm
`0x00020004`) and boost to 460.8 MHz (`0x92220008`) only while frames run late; fields, menus and the world map stay at
stock. This entry checks three things: battles hold the 384 MHz result or better, the boost fires during big effects
(not in the battle's first frames, which the entry grace leaves out), and nothing stays raised outside battles or after
an exit.
- **Build (Claude, at queue time; heavy, run it alone):** a fresh Switch 1 kit made at or after the Task 14 commit,
  then `"$PY" builder/ff7nx_build.py --console switch1 --kit build/kit/kit-switch1-<V>.zip --ff7 "$FF7_INSTALL" --out
  build/q-switch1` (the same `--out` as Q-S1c-8, so the lift is reused: Task 14 changes FFNx's library and the
  runtime, not the lift). Expected: exit 0 and `stage: ... for switch1`. Push with `--push-only --out build/q-switch1`
  when FTP is up.
- **Card (Claude, over FTP):**
  - Move `logs/nx.log`, `logs/ff7.log`, `logs/FFNx.log` and `logs/launcher.log` aside (a new folder under `logs/`), and
    list `atmosphere/crash_reports/`.
  - `config/env.txt`: `FF7_PERF=1`. Take out any `FF7_BATTLE_CLOCK` (the default, 2, is measured), `FF7_PERF_APM_ALT`
    (it turns the policy off), `FF7_PREPARE_THREADS`, and any `FF7_GL_NOFINISH`, `FF7_GL_BUFRING` or `FF7_PATH_INDEX`
    (all at their defaults). Claude records the file before and after.
  - `config/launcher.json`: read, not edited. The six mods are on and their cache is prepared; otherwise Claude tells
    Zak, as in Q-S1c-8.
  - Do not touch `prod.keys`, `title.keys` or other key files, saves, or `atmosphere/`. Claude changes only
    `config/env.txt` and `logs/`.
- **Zak's steps.** Handheld throughout; Claude says "go" once the card is ready. Nothing on screen shows the clock: the
  boosts are in the log only, so play normally.
  - When HOME and docking are safe: while walking a field, and on hbmenu. Not safe: during a field fade, the battle
    swirl, a battle (from the swirl to the field coming back), the save screen, or the black screen after Quit to
    launcher. Do not dock at all during this entry: a docked battle sets nothing and does not count.
  1. Close ftpd (press Plus) and start "FF7 Recomp NX" from the donor title. Press Play. If the "Preparing mods" dialog
     shows for more than a few seconds, say so (the cache was not all prepared). At the title, load a save near the
     heaviest fight available: a boss, and limit breaks and a summon if possible.
  2. Walk a field for about 30 s. The screen shows the field as usual. (This is the stock baseline in the sys lines.)
  3. Fight 6 or more battles, the heaviest fight among them. Screen: the swirl, then the battle; at the end the victory
     screen, then the field again. Use limit breaks and a summon when you can. Let one battle run 30 s or more after its
     effects die down (choose no command for a while: that is the quiet spell the boost should drop back in).
  4. Walk a field for about 30 s after the last battle.
  5. Quick menu (hold Minus, press Plus) -> Quit to launcher (black for up to 15 s; press nothing), then Exit: hbmenu
     shows. Start ftpd and tell Claude "battles done"; Claude pulls the logs.
  6. Optional, if there is time: Claude says go, start the game again, enter a battle and, once the battle screen
     shows, press HOME and close the software (the system exit path, restoring stock from inside a battle). Then start
     it once more and, at the title, Quick menu -> Quit to launcher -> Exit. Start ftpd and tell Claude "session done".
     Claude pulls the logs and restores `config/env.txt` as it was before this entry.
- **What Claude reads** (strings checked against `src/nx/nx_perf_sys.c` and `src/nx/nx_perf.c` on 2026-12-20), in
  nx.log, then `tools/nx/perf_report.py logs/nx.log` (its "battle clock" section sums the battles):
  - The start-up line: `nx: battle clock: FF7_BATTLE_CLOCK=2 (unset: Switch 1's default): handheld battles run at
    0x00020004 ...`.
  - One line per battle: `nx: battle clock: battle <k>: 384 MHz, boosted <n> time(s), <s> s at 460.8 MHz, <j> frame(s)
    judged`. The judged count should be most of the battle's frames.
  - With FF7_PERF, one line per change: `nx: battle clock: battle <k>: 0x92220008 (... MHz) rc 0x0 (late frames <n> of
    the last 30); apm reads back 0x92220008, ... clocks now <cpu>/<gpu>/<mem> MHz ...`; the GPU reads 384 in battles
    and 460 while boosted, and the `(left)` change sets `0x00020003`.
  - The field sys lines read the stock configuration (`apm conf 0x00020003`, GPU 307).
  - Not expected: `failed (rc`, `no frame judged in`, `docked: nothing set`, a new `atmosphere/crash_reports/` entry.
    After the optional HOME close, the next start's first sys line reads stock.
- **Expected:**
  - Battle windows (mode 1) with frames over 25 ms at about 1.2% (Q-S1c-9's 384 MHz) or better.
  - Boosts during the big effects (limits, summons, the boss's attacks), each back to 384 within about 5 s of them; a
    few seconds at 460.8 MHz per heavy battle, none or little in light ones.
  - Fields at stock; clean exits.
- **Watch for:** boosts that come only in a battle's first seconds after the 60-frame grace (the entry's uploads still
  counted as GPU-late), or none at all in the heaviest fight with frames over 25 ms in its windows (the rule too strict).
  Either is a reason to revisit the rule's numbers, not a failure.
- **Pass:** battle frames over 25 ms at or under about 1.2%; every battle has its line with frames judged; fields at
  stock; no `failed (rc` or `no frame judged` line; no crash. Then Claude records the numbers in `docs/NX_NOTES.md`
  ("Loading stops (S1c)", the battle clock paragraph).

### Q-S1c-12: the battle's .P files in memory on Switch 1 (FF7_PFILES_RAM 0, then the default; the `//` probes; write and close timed; the heavy six-mod set, FF7_PERF=1; 4 or more battles; about 25 minutes)

Status: **passed** (2026-12-21: the first frame of a repeated battle entry 158-166 ms, no `.P` file on the card). (Queued 2026-12-21, S1c loading stops Task 18). Handheld, the heavy six-mod set all prepared, the
battle clock at its default. When: on the next card built at or after the Task 18 commit. If that card is ready before
Q-S1c-11 and Q-S1c-10's session starts, that session runs Q-S1c-11, then Q-S1c-10, then this entry, all on it (it
carries Tasks 14 and 17; Q-S1c-10 then measures with the `.P` files in memory, which changes battle entry only, and its
entry grace leaves that out). Otherwise this entry runs in the next session.

Why: at every battle (and once at boot) the game builds its 16 polygon-type `.P` files, writes each to the card and
reads it straight back: 32 opens, 32 stats and 16 writes and closes per battle, about 190-270 ms of Q-S1c-9's ~480 ms
battle-entry frame 1. Task 18 keeps them in memory (`FF7_PFILES_RAM`, default 1), answers FFNx's `direct/<lgp>//name`
probes from the path index (53 failing opens per field return in Q-S1c-9), and times FFNx's writes and closes and the
regeneration itself (`write`, `close`, `seek`, `pgen`, `pmem` on the hitch files line). Half A is stock (`=0`), half B
the default, in one session.
- **Build (Claude, at queue time; heavy, run it alone):** a fresh Switch 1 kit made at or after the Task 18 commit,
  then `"$PY" builder/ff7nx_build.py --console switch1 --kit build/kit/kit-switch1-<V>.zip --ff7 "$FF7_INSTALL" --llvm
  "$FF7_NX_STORE/llvm/23.1.5" --out build/q-switch1` (the same `--out`: the lift is reused; Task 18 changes FFNx and the
  runtime, not the lift). Expected: exit 0 and `stage: ... for switch1`. Push with `--push-only --out build/q-switch1`
  when FTP is up (once, for the whole session when Q-S1c-11 and Q-S1c-10 run first).
- **Card (Claude, over FTP):**
  - Do not touch prod.keys, title.keys or other key files on the card. Claude changes only `config/env.txt` and
    `logs/`, and reads the game folder's listing.
  - Move `logs/nx.log`, `logs/ff7.log`, `logs/FFNx.log` and every `logs/launcher*.log` aside (a new folder under
    `logs/`), and list `atmosphere/crash_reports/`.
  - `config/env.txt`: `FF7_PERF=1` and, for half A, `FF7_PFILES_RAM=0`; no `FF7_BATTLE_CLOCK`, `FF7_PERF_APM_ALT`,
    `FF7_PATH_INDEX`, `FF7_PROBE_SKIP` or `FF7_GL_*` line (all at their defaults). Claude records the file before and
    after.
  - `config/launcher.json`: read, not edited. The six mods are on and prepared; otherwise Claude tells the tester, as
    in Q-S1c-8.
  - Claude lists the game folder (`ff7-recomp-nx/game/`) and records the 16 `.P` files' sizes and modification times
    (`TF2D.P` ... `SGT3D.P`; Q-S1c-9's sessions made them). Listing 1.
- **The tester's steps.** Handheld throughout; Claude says "go" before each half.
  - When HOME and docking are safe: while walking a field, and on hbmenu. Not safe: a field fade, the battle swirl, a
    battle (from the swirl until the field shows again), the save screen, the black screen after Play until the title,
    and the black screen after Quit to launcher until the launcher shows. Do not dock during this entry.
  - **Half A (stock, `FF7_PFILES_RAM=0`):**
    1. Close ftpd (press Plus) and start "FF7 Recomp NX" from the donor title. Press Play (the "Preparing mods" dialog
       should go within about a second; say so if it shows longer). Black, then the title. Load the save Q-S1c-9 used
       (a field with random battles).
    2. Walk until a battle starts: the swirl, then the battle. Win it (the victory screen, then the field again). Do 2
       battles or more this way. Between battles, walk through one field change and back (a fade, the next field, then
       back again).
    3. Quick menu (hold Minus, press Plus) -> Quit to launcher (black for up to 15 s; press nothing), then Exit: hbmenu
       shows. Start ftpd and tell Claude "half A done"; leave ftpd's screen up.
  - **Between the halves (Claude, over FTP):** pull the logs (copy, not move); list the game folder again (listing 2:
    the 16 `.P` times should be newer than listing 1's: half A wrote them at boot and at each battle); take the
    `FF7_PFILES_RAM=0` line out of `config/env.txt` (the default, 1, is measured); list the game folder once more right
    before saying go (listing 3).
  - **Half B (the default):** the same three steps as half A, 2 battles or more and one field change and back, then
    Quit to launcher -> Exit, start ftpd and tell Claude "half B done".
- **What Claude reads** (strings checked against `patches/ffnx/nx-0025-generated-p-files-in-memory.patch` and
  `src/nx/nx_perf.c` on 2026-12-21), in nx.log (the `ffnx:` lines also in FFNx.log), then `tools/nx/perf_report.py
  logs/nx.log` for each half:
  - The state line, once per start: half A `ffnx: FF7_PFILES_RAM=0: stock: the game's generated .p files are made on
    the card and read back from it`; half B `ffnx: FF7_PFILES_RAM=1 (unset: the default): the game's generated .p files
    (made, then read back: the battle's 16 polygon files) are kept in memory, not on the card`.
  - Once per start, both halves: `ffnx: FF7_PERF: the battle's .p regeneration (0x670DA4, called at 0x68A638 + 0xD3) is
    timed through a shim: pgen on the hitch files line` (installed only with FF7_PERF=1).
  - Half B only, once: `ffnx: FF7_PFILES_RAM: after the first battle's regeneration: 16 file(s) in memory, <N> bytes
    (<names>)`. Expected: the 16 `.P` names and tens of KB. Any other name in the list is a finding (FFNx's cache-file
    rule caught a file the game made in CREATE mode).
  - **The game folder:** listing 3 to the listing after half B: the 16 `.P` modification times and sizes unchanged
    (nothing of them reached the card in half B, boot included).
  - **Battle entry, frames 1-3** (the first three `hitch mode 1 ... battle <formation>` lines after each swirl; compare
    the warm battles, 2 onwards, of each half): frame ms; `fopen n (fail n)` and `stat n`; `write`, `close`, `seek`;
    `pgen n/ms` (1 per battle, in frame 1); `pmem c/r`; `timed` and `unattributed`.
    - Half A (stock): about Q-S1c-9's frame 1 (~480 ms warm at a 16 KB read buffer; Task 8's 64 KB default is a little
      faster): fopen about 44, stat about 41, `write` about 160 and `close` 32 or more with ms of their own, `pmem 0/0`,
      and `pgen 1/...` holding most of the frame. The hitch file lines name `.P` opens and closes.
    - Half B: `pmem 16/16`, fopen about 12, stat about 9, no `.P` among the named hitch files, `write` and `close`
      under a few ms in all, `pgen` far below half A's, and frame 1 about 280 ms or less. Half A's `write` and `close`
      ms are what the card's writes and closes of the `.P` files cost (untimed before Task 18; `unattributed` no longer
      shows them, as `pgen` now times the whole regeneration, its CPU included).
  - **Field entries and returns** (the hitch lines with `battle -` after a field change, and the field after each
    battle): `fopen ... (fail N)` near 0 in both halves (Q-S1c-9 had 53 at each field return, all `direct/char//*.P`),
    and `absent` higher by about as many. No `hitch file ... fail direct/...//...` line.
  - Not expected: `FF7_PFILES_RAM: ... cannot be kept in memory`, `a mod replaces it`, `read from the card: it was not
    made in memory this run`, `no memory to`, `opened to write in mode`, `the battle's .p regeneration is not timed`, `is called directly, not timed`,
    `invalid version in polygon file`, `could not open file ...P`, a new `atmosphere/crash_reports/` entry. Battles look
    as in half A (models, effects).
- **Pass:** half B's battle entries have `pmem 16/16` and no `.P` file call on the card, its frame 1 is well below half
  A's (about 200 ms less), the `.P` times do not change during half B, field returns show no failing `//` opens, and
  no crash. Then Claude records the two halves' frame 1-3 numbers in `docs/NX_NOTES.md` ("Loading stops (S1c)", the
  generated `.P` files paragraph).

### Q-S1c-13: the world map on Switch 1, stock and with an external world mesh (a world map save in slot 2; FF7_PERF=1; three short boots, a fourth only if the picture has holes, then the tester's own full mod set; about 50 minutes)

Status: **measured** (2026-12-21: no holes from the culling. Stock map 25-28 ms of game work a frame; the external mesh lit about 63 ms of GPU time, unlit about 9. Tasks 22 to 24 follow from it). (Queued 2026-12-21, S1c loading stops Task 19). Replaces Q-S1c-3. Handheld, stock clocks. When: on the
next card built at or after the Task 19 commit; it can run in the same session as Q-S1c-10 to Q-S1c-12, after them.

Why: the world map was never measured on Switch 1, and a mod with an external world mesh (FFNx's
`enable_worldmap_external_mesh`) used to submit about 7,000 draws a frame there: every piece of the mesh several times,
and each twice with Advanced lighting on. Task 19 draws only the copies the camera can see, and into the shadow map only
those the light can reach (`FF7_WORLDMESH_CULL`, default 1): in the Mac headless run about 400 draws a frame at the usual
camera angle and up to about 1,700 looking far ahead. The Mac has no GPU, so the frame times, and whether the picture has
holes, are this entry's to answer.
- **Build (Claude, at queue time; heavy, run it alone):** a fresh Switch 1 kit made at or after the Task 19 commit, then
  `"$PY" builder/ff7nx_build.py --console switch1 --kit build/kit/kit-switch1-<V>.zip --ff7 "$FF7_INSTALL" --llvm
  "$FF7_NX_STORE/llvm/23.1.5" --out build/q-switch1` (the same `--out`: the lift is reused; Task 19 changes FFNx and the
  runtime, not the lift). Expected: exit 0 and `stage: ... for switch1`. Push with `--push-only --out build/q-switch1`
  when FTP is up.
- **Card (Claude, over FTP):**
  - Do not touch prod.keys, title.keys or other key files on the card. Claude changes only `config/env.txt`,
    `config/launcher.json` (step below), `logs/` and `game/save/save00.ff7`.
  - The save: pull `game/save/save00.ff7` and keep the copy. The world map save is that same file with its slot 1 copied
    to slot 2 and slot 2 set to start on the world map (outside Midgar, the party of slot 1). Check first that the
    card's file is still the one the copy was made from (byte for byte); if it has changed, make the copy again from the
    card's. Slot 1's bytes must be the same in both. Push it as `game/save/save00.ff7`.
  - Move `logs/nx.log`, `logs/ff7.log`, `logs/FFNx.log` and every `logs/launcher*.log` aside (a new folder under
    `logs/`), and list `atmosphere/crash_reports/`.
  - `config/env.txt`: `FF7_PERF=1`; no `FF7_WORLDMESH_CULL` and no other `FF7_*` test line. `config/launcher.json`: keep
    a copy; it must have no `ffnx_extra` yet. Claude records both before and after.
- **The tester's steps.** Handheld throughout; Claude says "go" before each boot. The boots differ only in the settings:

  | Boot | Mods | Setting | Who sets it |
  |---|---|---|---|
  | 1 | all off | none | the tester, in Mods |
  | 2 | only the mod with the external world mesh, its options at their defaults | none | the tester, in Mods |
  | 3 | as boot 2 | `"ffnx_extra": {"enable_lighting": "false"}` in `config/launcher.json` | Claude, over FTP |
  | 4, only if boot 2 or 3 had holes | as boot 2 | that `ffnx_extra` out, `FF7_WORLDMESH_CULL=0` in `config/env.txt` | Claude, over FTP |
  | 5 | the tester's own full mod set | `ffnx_extra` and `FF7_WORLDMESH_CULL` out | the tester (Mods) and Claude (FTP) |

  - When HOME and docking are safe: HOME while standing still on the world map or in a town, and on hbmenu; docking only
    on hbmenu. Not safe: the black screen after Play until the title, any fade (into the map, a town, or back), the
    battle swirl, a battle until the map shows again, the save screen, and the black screen after Quit to launcher until
    the launcher shows. Do not dock during a boot.
  - **Do not make or load a save state on the world map or in this entry at all.** Never save over slot 1. To save from
    the menu on the map (boot 1 only, once), use slot 3.
  1. Close ftpd (press Plus), start "FF7 Recomp NX" from the donor title, set the boot's mods, and press Play. The
     screen is black until the title shows (with mods, "Preparing mods" may show first: let it finish). Press nothing.
  2. Continue, the first save file, **slot 2**. The screen goes black, then the world map shows, the player outside
     Midgar. With the mesh mod the black, or a still picture, can last several seconds more. The player cannot move
     at first: press OK (A) until he can. **Walk down first**: up goes back into Midgar.
  3. Boot 1 only: open the menu, save to slot 3 (not 1 or 2), and close the menu.
  4. Walk for 2 minutes. During the walk turn the camera all the way round once, slowly (the right stick with the mesh
     mod; without it the game's own camera buttons). With the mesh mod, also tilt the camera up until the land far
     ahead shows, and turn once more: that is the most the map draws. Watch the edges of the screen and the far land for
     ground that is missing, or that appears late while turning, and shadows that vanish near the player. Say what and
     where; a photo helps.
  5. Have one battle (the swirl, the battle, the victory screen, then the map again), and count roughly how long the
     map takes to come back. The party is small and weak: a game over costs nothing (load slot 2 again).
  6. Enter one town (Kalm, north-east) and come straight out. Its scenes may be odd: slot 2 is early in the story.
  7. Quick menu (hold Minus, press Plus) -> Quit to launcher (black for up to 15 s; press nothing), then Exit: hbmenu
     shows. Start ftpd and tell Claude "boot <n> done" and what you saw; leave ftpd's screen up. Claude pulls the logs
     (FFNx.log keeps only the latest start) and makes the next boot's change.
- **What Claude reads** (strings checked against `src/nx/nx_perf.c` and
  `patches/ffnx/nx-0026-external-world-mesh-culling.patch` on 2026-12-21), then `tools/nx/perf_report.py logs/nx.log`:
  - nx.log, `nx: perf: mode 2 n ...` (the world map): work, limit, `rt submit`, `gpu` (about 1.6 times that in real time
    on this console), `draws`, `present`, and with the mesh `| wmesh kept <n> shadow <n> of <shapes x 9>`. `kept` and
    `shadow` should be near the Mac's: about 200 and 190 at the usual angle, `kept` up to about 1,500 looking far
    ahead; with lighting off (boot 3) `shadow 0`. `undrawn` says how many frames the catch-up skipped.
  - FFNx.log: `FF7_WORLDMESH_CULL=1 (unset: the default): external world mesh: ...` once (boot 4: `=0: ... FFNx's own
    tests only`), and `External world mesh: loaded <n> shapes, <n> vertices, <n> textures (<n> files): parse <n> ms,
    textures <n> ms, vertices <n> ms, upload <n> ms` at every load (expected at the
    first entry, after the battle and after the town; not after the menu).
  - The hitch lines at each entry to the map: how long the stop is, and how much of it is that load.
  - Not expected: `runs interpreted` in FFNx.log, `External mesh: could not`, a new `atmosphere/crash_reports/` entry.
- **After the last boot (Claude):** put back `config/env.txt`, `config/launcher.json` and the card's own
  `game/save/save00.ff7`, unless the tester wants to keep the world map slots.
- **Pass:** no crash; boot 1's world map logged; no ground or shadow missing in boot 2 that boot 4 shows; boot 5 runs. The
  frame times are data: they say what merging the mesh's pieces (Task 20) has to win, and whether lighting (boot 3
  against 2) or the pixels are the limit. If boot 4 shows ground that boot 2 lacks, `FF7_WORLDMESH_CULL=0` is the way
  back and the place is a bug to fix. Then Claude records the numbers in `docs/NX_NOTES.md` ("Loading stops (S1c)", the
  external world mesh paragraph).

### Q-S1c-14: the CPU boost on stalled frames (FF7_LOAD_BOOST=alt, FF7_PERF=1, the heavy six-mod set; one boot, 6 or more battles and 4 or more field changes; about 20 minutes)

Status: **closed** (2026-12-21: the boost gains 10-15 ms a battle entry and about 60 ms a field load. Not wanted: steady frames matter more than shorter loads, and it is to be removed). (Queued 2026-12-21, S1c loading stops Task 21). Handheld, the heavy six-mod set all prepared, the
battle clock at its default. Same card and session as Q-S1c-12, after it, when the card is built at or after the Task 21
commit; otherwise on the next card that is.

Why: a battle entry is about 676 ms of stalled frames, mostly CPU work (Task 18's `.P` files in memory take part of it
away). `FF7_LOAD_BOOST` runs a stalled frame (40 ms or more of the game's own work) with the CPU at 1785 MHz and the GPU at
76.8 MHz, until the first drawn frame with under 25 ms of own work. With `alt` every second
stall of the run is boosted, so one boot has both. What nobody knows yet: how much shorter the stops get, what the slow
GPU costs the frames right after, and what the boost and the battle clock do to each other's configuration.
- **Build (Claude, at queue time; heavy, run it alone):** a fresh Switch 1 kit made at or after the Task 21 commit, then
  `"$PY" builder/ff7nx_build.py --console switch1 --kit build/kit/kit-switch1-<V>.zip --ff7 "$FF7_INSTALL" --llvm
  "$FF7_NX_STORE/llvm/23.1.5" --out build/q-switch1` (the same `--out`: the lift is reused; Task 21 changes the runtime,
  not the lift). Expected: exit 0 and `stage: ... for switch1`. Push with `--push-only --out build/q-switch1` when FTP is
  up.
- **Card (Claude, over FTP):**
  - Do not touch prod.keys, title.keys or other key files on the card. Claude changes only `config/env.txt` and `logs/`.
  - Move `logs/nx.log`, `logs/ff7.log`, `logs/FFNx.log` and every `logs/launcher*.log` aside (a new folder under
    `logs/`), and list `atmosphere/crash_reports/`.
  - `config/env.txt`: `FF7_PERF=1` and `FF7_LOAD_BOOST=alt`; no `FF7_BATTLE_CLOCK`, `FF7_PERF_APM_ALT` (it turns the boost
    off), `FF7_PFILES_RAM` or `FF7_GL_*` line (all at their defaults). Claude records the file before and after.
  - `config/launcher.json`: read, not edited. The six mods are on and prepared; otherwise Claude tells the tester, as in
    Q-S1c-8.
- **The tester's steps.** Handheld throughout; Claude says "go" once the card is ready. Nothing on screen shows the boost.
  - When HOME and docking are safe: while walking a field, and on hbmenu. Not safe: a field fade, the battle swirl, a
    battle (from the swirl until the field shows again), the save screen, the black screen after Play until the title,
    and the black screen after Quit to launcher until the launcher shows. Do not dock during this entry.
  1. Close ftpd (press Plus) and start "FF7 Recomp NX" from the donor title. Press Play (the "Preparing mods" dialog
     should go within about a second; say so if it shows longer). Black, then the title. Load the save Q-S1c-9 used (a
     field with random battles).
  2. Walk until a battle starts: the swirl, then the battle. Win it (the victory screen, then the field again). Do 6
     battles or more, 8 if there is time.
  3. After the 1st, 2nd, 4th and 5th battle, go through one field change (a fade, then the next field), and back when it
     suits: 4 field changes or more in all, not one after every battle, so that the battles do not all fall on the same
     side of the alternation.
  4. Say if a battle's first second, or the field right after a fade, stutters or looks slower than usual, and in which
     battle.
  5. Once, while walking a field: press HOME, wait 5 seconds, and go back into the game. The field shows and moves as
     before.
  6. Quick menu (hold Minus, press Plus) -> Quit to launcher (black for up to 15 s; press nothing), then Exit: hbmenu
     shows. Start ftpd and tell Claude "boost done"; Claude pulls the logs and restores `config/env.txt` as it was before
     this entry.
- **What Claude reads** (strings checked against `src/nx/nx_perf_sys.c` and `src/nx/nx_perf.c` on 2026-12-21), in nx.log,
  then `tools/nx/perf_report.py logs/nx.log` ("CPU boost", "CPU boost stalls" and "CPU boost
  split"):
  - The start-up line: `nx: load boost: FF7_LOAD_BOOST=alt: every second stall (the 2nd, 4th, ...) runs with the CPU boost
    ...`.
  - For stalls 2, 4 and 6: `nx: load boost: stall <n>: on, <ms> ms into its frame's own work; apm reads back
    0x... (rc 0x0), clkrst clocks <cpu>/<gpu>/<mem> MHz` and `nx: load boost: stall <n>: off, <ms> ms after the on; ...`.
    The on should read 1785 and 76 MHz, 40 to 60 ms into the own work. The off is read before the battle clock sets its
    configuration again: it says what the boost's end restores.
  - After such an off: `nx: battle clock: battle <k> (set again after the CPU boost): 0x... rc 0x0 ...; ... clocks now
    ...`: 384 in a battle, 307 outside.
  - **Every stall, boosted or not:** `nx: load boost: stall <n>: length <ms> ms, boosted|not boosted, mode <m> battle
    <formation> #<battle>, gap <ms> ms, after 5 max <ms> ms`. The length is taken the same way in both arms: from
    the tick the stalled frame began at to the tick at which the first good drawn frame (under 25 ms of own work) ended.
    That frame is in it, about 50 ms at 76.8 MHz against 17.
  - **The verdict's numbers:** the report's "CPU boost stalls" (median length per mode, `on` against `off`) and its line
    `battle entries (each battle's first load, without the run's first battle): off <n>, median <ms> ms, next 5 <ms>/<ms>
    ms; on <n>, median <ms> ms, next 5 <ms>/<ms> ms: boosted <ms> ms shorter|longer` (next 5: the longest of the 5 frames
    after, median/max).
  - **An entry in two stalls.** When its middle frame has under 25 ms of own work (likelier with the boost), the first stall
    ends there and a second begins at the same tick (`gap 0.0 ms`). The report adds stalls of one mode and battle less than
    100 ms apart, gaps included, in both arms alike: the entry's length is again from its first tick to its last good
    frame's. It counts for its first stall's arm. With `alt` the second stall is in the other arm, which can only make the
    boost look worse (a boosted entry ends unboosted). The report's last line says how many loads were mixed.
  - Do not add up hitch lines for this: a frame the boost brings under 50 ms has none. The report's "CPU boost split of the
    hitch frames" is for looking into a slow stall only.
  - **The boosted time beyond the last stalled frame:** for stalls 2, 4 and 6, and as `boosted outside these frames` in the
    hitch split. One drawn frame at most is meant: about 50 ms, plus up to 10 ms for the pump. Not expected: `its boost was
    stopped at the 3000 ms cap`, which says that the off rule failed.
  - The end: `nx: load boost: this run: <n> stall(s), <n> boosted, <s> s boosted, <n> stopped at the 3000 ms cap`.
  - The boost's lines are written 3 s after the last one, so they stand a little later in the log than what they tell.
  - The sys lines: outside stalls the CPU at 1020, the GPU at 307 in fields and 384 or 460 in battles. The battle lines
    still have most of their frames judged.
  - Not expected: `failed (rc`, `the frame limiter's wait was not seen to end`, a GPU at 76 MHz in more
    than an odd sys line, a new `atmosphere/crash_reports/` entry.
- **Watch for:** fewer than 2 battles in one of the groups (the alternation counts every stall, the swirl's, the
  fields' and short ones inside battles too): then the entry is not answered, and a second boot with another number of
  field changes is needed.
- **Pass:** the report's battle entries at least 80 ms shorter boosted (median), their next 5 frames no worse than the
  others', no `failed (rc`, no stop at the cap, no crash. Then `NX_BOOST_DEFAULT` becomes `NX_BOOST_ALL` and Claude records
  the numbers in `docs/NX_NOTES.md` ("Loading stops (S1c)", the CPU boost paragraph). Otherwise the default stays 0, with
  the numbers. If they fall short and most boosted entries were mixed, one more boot at `FF7_LOAD_BOOST=1` comes before
  the verdict: its boosted entries against this boot's others.

### Q-S1c-15: the world map's terrain in native code on Switch 1 (FF7_WORLD_NATIVE's default, FF7_PERF=1; no mod, then the external mesh with lighting off; two short boots, a third only if something looks wrong; about 25 minutes)

Status: **passed** (2026-12-22: 8.4-9.8 ms of game work a frame on the open stock map, 60 FPS; with the external mesh unlit 8-14 ms. The ground that appears in rows at the far edge is there with `FF7_WORLD_NATIVE=0` too: the game draws 5 by 5 blocks). (Queued 2026-12-21, S1c loading stops Task 22). Handheld, stock clocks. When: on the next card built at or
after the Task 22 commit.

Why: the open world map took 22-28 ms of the game thread on Switch 1, and 20-33 ms with an external world mesh and
lighting off. Nearly all of it was the game's own terrain transform, lifted x87 code. It now runs in native code with the
same results; in the Mac headless run a frame has about a third of the instructions. The milliseconds are this entry's to
give. The aim is at most 12 ms of game-thread work in the open map, with and without the mesh.
- **Build (Claude, at queue time; heavy, run it alone):** a fresh Switch 1 kit made at or after the Task 22 commit, then
  `"$PY" builder/ff7nx_build.py --console switch1 --kit build/kit/kit-switch1-<V>.zip --ff7 "$FF7_INSTALL" --llvm
  "$FF7_NX_STORE/llvm/23.1.5" --out build/q-switch1` (the same `--out`: the lift is reused, Task 22 changes the runtime
  only). Expected: exit 0 and `stage: ... for switch1`. Push with `--push-only --out build/q-switch1` when FTP is up.
- **Card (Claude, over FTP):** as Q-S1c-13's card step: the world map save in slot 2, the logs moved aside, copies of
  `config/env.txt`, `config/launcher.json` and `game/save/save00.ff7` kept. Do not touch prod.keys, title.keys or other
  key files on the card. `config/env.txt`: `FF7_PERF=1`; no `FF7_WORLD_NATIVE` and no other `FF7_*` test line.
- **The tester's steps.** Q-S1c-13's, its safety rules included (no save state on the map, never save over slot 1, no
  docking during a boot, HOME only where that entry says). Per boot: Continue, slot 2, OK (A) until the player can move,
  walk **down** first; steps 4 to 7 of Q-S1c-13 (the 2 minute walk with a full camera turn, one battle, one town and out,
  Quit to launcher).

  | Boot | Mods | Setting | Who sets it |
  |---|---|---|---|
  | 1 | all off | none | the tester, in Mods |
  | 2 | only the mod with the external world mesh | `"ffnx_extra": {"enable_lighting": "false"}` in `config/launcher.json` | the tester (Mods), Claude (FTP) |
  | 3, only if something looked wrong | the boot that looked wrong | the same, and `FF7_WORLD_NATIVE=0` in `config/env.txt` | Claude, over FTP |

  Look for: ground that is missing, flickers or is bent wrongly (above all at the edges of the screen and far away), wrong
  light on the ground, and Cloud or a vehicle standing in or above the ground. Say what and where; a photo helps.
- **What Claude reads** (strings checked against `src/host/ff7_world_native.c` and `src/nx/nx_perf.c` on 2026-12-21):
  - ff7.log: `[world] FF7_WORLD_NATIVE=1 (unset: the default): the world map's terrain runs natively` at the start, then on
    the map `[world] terrain: 4 of 4 functions native, the game's own code` (boot 1) or `... FFNx's external mesh (no bend;
    the game's triangles are not built, nothing draws them)` (boot 2). A `[world] 0x... is not native` line names a patch it
    does not know. `[world] 0x0075F68C ran lifted: the game marked a triangle` can come once and is harmless.
  - nx.log, then `tools/nx/perf_report.py logs/nx.log`: `nx: perf: mode 2 n ...`: `work` and `| terrain <avg>/<max> blocks
    <n>`. Compare with Q-S1c-13's boots 1 and 3 (work 16.6 at the start and 21.7-27.7 in the open with no mod; 20-33 with
    the mesh). `blocks` should be 16 at the start and up to 25 in the open.
  - Not expected: `runs interpreted` in FFNx.log, a new `atmosphere/crash_reports/` entry.
- **After the last boot (Claude):** put back `config/env.txt`, `config/launcher.json` and the card's `save00.ff7`.
- **Pass:** the picture as before, no crash, `work` at most 12 ms in the open map in both boots. Then Claude records the
  numbers in `docs/NX_NOTES.md` ("Loading stops (S1c)", the native terrain paragraph). If the picture is wrong and boot 3
  is right, `FF7_WORLD_NATIVE=0` is the way back and the difference is a bug to fix. If `work` stays over 12 ms, `terrain`
  says whether the rest is here or elsewhere.

### Q-S1c-16: Advanced lighting with the lean lit programs on Switch 1 (the external mesh mod, lighting on; FF7_LIGHT_LEAN=alt, then the default; FF7_PERF=1; two boots, a third for the models' lights with lighting off, a fourth for the stock map lit; about 40 minutes)

Status: **passed** (2026-12-22). Boot 1 (`alt`): `gpu` 6.4-6.9 at the usual map camera, 7-8 in battles, 8.3 in Kalm; the look was
accepted. Boots 2 to 4 ran with Q-S1c-17: Cloud is lit in boot 3; boot 4's picture is whole (the ground near Midgar is dark there, and
just as dark with lighting off: the game's own ground, which Advanced lighting does not touch).

Why: with Advanced lighting on the world map took about 63 ms of GPU time and battles about 50. Task 24 draws the same
light with a much shorter shader and a shadow map a sixteenth the size. The Mac draws the frames but says nothing about
their time, and it has never run the OpenGL ES shaders. The aim is 9 or less in the `gpu` column at the usual map camera and
in battles. The tester's eyes decide whether the look holds in motion.
- **Build (Claude, at queue time; heavy, run it alone):** a fresh Switch 1 kit made at or after the Task 24 commit, then
  `"$PY" builder/ff7nx_build.py --console switch1 --kit build/kit/kit-switch1-<V>.zip --ff7 "$FF7_INSTALL" --llvm
  "$FF7_NX_STORE/llvm/23.1.5" --out build/q-switch1` (the same `--out`: the lift is reused). Expected: exit 0 and `stage:
  ... for switch1`. The staged `game/shaders/` must hold the 9 new files, `FFNx.lighting.lite.*` and
  `FFNx.field.shadow.lite.*` (`*.gles.*`). Push with `--push-only --out build/q-switch1` when FTP is up: the NRO alone is not
  enough (without those files the game says so and uses FFNx's programs).
- **Card (Claude, over FTP):** as Q-S1c-13's card step: the world map save in slot 2, the logs moved aside, copies of
  `config/env.txt`, `config/launcher.json` and `game/save/save00.ff7` kept. Do not touch prod.keys, title.keys or other
  key files on the card. `config/env.txt`: `FF7_PERF=1` and the boot's line below; no other `FF7_*` test line.
  `game/FFNx.lighting.toml` must be the kit's own (`shadowmap_resolution = 4096`), and "Shadow detail" in Settings must show
  "Default (Low)": a size chosen there wins over what this entry tests.
- **The tester's steps.** Q-S1c-13's, its safety rules included (no save state on the map, never save over slot 1, no
  docking during a boot, HOME only where that entry says). Only the external world mesh mod on.

  | Boot | Setting | Who sets it |
  |---|---|---|
  | 1 | `FF7_LIGHT_LEAN=alt` in `config/env.txt` | Claude, over FTP |
  | 2 | that line out | Claude, over FTP |
  | 3 | as boot 2, and `"ffnx_extra": {"enable_lighting": "false"}` in `config/launcher.json` | Claude, over FTP |
  | 4 | the mesh mod off, `"ffnx_extra": {"enable_lighting": "true"}` | the tester (Mods), Claude (FTP) |

  1. Boot 1. Continue, slot 2, OK (A) until the player can move, walk **down** first. A label at the top left says which
     light draws the picture, `Light: LEAN` or `Light: FFNx`; it changes every 10 seconds. The FFNx turns are slow: that is
     expected.
  2. Stand still through one change, then walk through two, then turn the camera slowly through two. Tilt it up to the far
     land through two more. Look at: shadows that jump, crawl or flicker while you move, dark stripes on the ground, a line
     where shadows start or stop, Cloud's own light. Say under which label.
  3. One battle, as long as it lasts through two changes (defend if needed): the shadows under the fighters, light spots on
     arms and swords, faces.
  4. One town (Kalm), two changes while walking about. Then Quit to launcher.
  5. Boot 2: the same walk, one battle and the town, without the label. Say how smooth it feels.
  6. Boot 3: a minute on the map with a full camera turn. Cloud should be lit as on the map without the mod, from above,
     whatever way the camera looks (Task 23). He has no round shadow there.
  7. Boot 4: a minute on the game's own map with Advanced lighting on, with a full camera turn. No picture of it exists yet:
     say if Cloud or the ground is missing, black, or lit in a way that changes as the camera turns.
- **What Claude reads** (strings checked against `patches/ffnx/nx-0028-lean-lit-programs.patch` and `src/nx/nx_perf.c` on
  2026-12-22):
  - nx.log, at the start: `ffnx: FF7_LIGHT_LEAN=alt: the lean lit programs with their shadow map, and FFNx's with its own, in
    turns of 10 s of play, named on the screen (1024x1024)`; boot 2 `ffnx: FF7_LIGHT_LEAN=1 (unset: the default): the lean lit
    programs with their shadow map (1024x1024)`; boot 3 `... Advanced lighting is off: no lean program made`. `the size
    chosen` there means that "Shadow detail" was not at its default.
  - First of all, the `bgfx OpenGL ES trace` and any shader error in it: the lean shaders run here for the first time, and a
    program that does not link leaves every lit model and the mesh's ground missing, with no other line.
  - `ffnx: FF7_LIGHT_LEAN: a mod's <normal maps|PBR maps|image based lighting> ... left out by the lean lit programs ... (said
    once)`: only with a mod that brings such maps; expected then.
  - `ffnx: FF7_LIGHT_LEAN: a draw needs FFNx's full program: <reason> (said once)`: in towns `a face drawn the PSX's way`
    is expected. Any other reason on the map or in a battle: how many draws it takes is `full` on the frame line.
  - Not expected: `is missing: FFNx's lit programs and shadow map`, `its lean program is missing`, `no 16 bit depth texture`,
    a new `atmosphere/crash_reports/` entry.
  - The frame lines (mode 2 the map, 1 battles, 0 fields): `gpu` and `| lit lean: lean <n> full <n> box <units>`. On the
    map about 200 lean and 0 full, box 12000 at the usual camera, 20000 looking far. `tools/nx/perf_report.py logs/nx.log`:
    boot 1's `lit sets:` line per mode has both sets' `gpu` in one run.
  - The start: `prog+` in the first res line, and the time to the title against the card before (up to about 0.4 s more).
- **After the last boot (Claude):** put back `config/env.txt`, `config/launcher.json` and the card's `save00.ff7`.
- **Pass:** `gpu` at 9 or less at the usual map camera (307 MHz) and in battles (460.8 MHz), no fault the tester sees under
  LEAN and not under FFNx (softer shadow edges are expected), and Cloud lit in boot 3. Then Claude records the numbers in
  `docs/NX_NOTES.md` ("Advanced lighting on Switch 1"). Over 9: Task 25 (clock and scale). A fault in the picture:
  `FF7_LIGHT_LEAN=0` is the way back, and "Shadow detail" at Medium says whether the shadow map's size is the cause.

### Q-S1c-17: an external world mesh at 60 looking at the horizon (Tasks 29 and 30; the external mesh mod, lighting on; FF7_PERF=1; four boots, with what was left of Q-S1c-16; about 45 minutes)

Status: **passed** (2026-12-22, kit 0.1.0-159). The tester: "holds at basically a consistent 60fps", no visual fault seen. Boot 1, lit,
7,642 map frames: 230-280 draws looking at the horizon (1,000-1,760 before), `rt submit` 5-6 ms (28-46), 1.64% over 25 ms with the
loads in it; the late windows have `gpu` 9.3-10.1, so the GPU is what is left (Task 36). Boot 3, lighting off: 0.43%. Boot 4, the game's own
map: 0.34%. The ring: 12 buffers at the menu's first use, then none. The look at the ground: 331-337 ms a load. Boot 2 was left
out (Q-S1c-16's boot 1 is the "before"), and so was the town and back (now in Q-S1c-18).

Why: with the lean light the map holds 60 at the usual camera, but looking at the horizon it fell to 20-30 (1,000-1,760 draws a
frame, about 23 us each on the render thread). Most of those pieces lie behind the world's bend. Task 29 leaves them out, Task
30 draws neighbours with the same texture as one: the mesh takes 204-269 draws a frame looking at the horizon instead of
1,514-1,619, and 84-123 instead of 243-354 at the usual camera, in the Mac headless run. The Mac says nothing about
time. The aim is 60 at every camera angle.
- **Build (Claude, at queue time; heavy, run it alone):** a fresh Switch 1 kit made at or after the Task 30 commit, then
  `"$PY" builder/ff7nx_build.py --console switch1 --kit build/kit/kit-switch1-<V>.zip --ff7 "$FF7_INSTALL" --llvm
  "$FF7_NX_STORE/llvm/23.1.5" --out build/q-switch1` (the same `--out`: the lift is reused). Expected: exit 0 and `stage:
  ... for switch1`. No shader and no other card file changed since Q-S1c-16's card; `--push-only --out build/q-switch1` sends
  what differs.
- **Card (Claude, over FTP):** as Q-S1c-16's card step (the world map save in slot 2, the logs moved aside, the copies kept,
  "Shadow detail" at "Default (Low)", no key files touched). `config/env.txt`: `FF7_PERF=1` and the boot's lines below; no
  `FF7_LIGHT_LEAN` and no other `FF7_*` test line.
- **The tester's steps.** Q-S1c-13's, its safety rules included (no save state on the map, never save over slot 1, no docking
  during a boot, HOME only where that entry says). Only the external world mesh mod on, but for boot 4.

  | Boot | Setting | Who sets it |
  |---|---|---|
  | 1 | none | - |
  | 2, short | `FF7_WORLDMESH_HORIZON=0`, `FF7_WORLDMESH_MERGE=0` and `FF7_GL_TRANSIENT_RING=0` in `config/env.txt` | Claude, over FTP |
  | 3 (Q-S1c-16's) | those lines out, and `"ffnx_extra": {"enable_lighting": "false"}` in `config/launcher.json` | Claude, over FTP |
  | 4 (Q-S1c-16's) | the mesh mod off, `"ffnx_extra": {"enable_lighting": "true"}` | the tester (Mods), Claude (FTP) |

  1. Boot 1. Continue, slot 2, OK (A) until the player can move, walk **down** first. Walk about for a minute at the usual
     camera, then turn it slowly all the way round.
  2. Tilt the camera up until the horizon shows. For two minutes walk and turn with it like that, along the mountains too and
     with the camera pushed into a hillside. Look for: ground that is missing, land that pops in or out at the horizon while
     you turn, flickering where two pieces of ground meet, shadows that vanish. Say how smooth it feels.
  3. One battle and back: count how long the map takes to return. The town (Kalm) and back, the same. In the town and in
     the battle look at the shadows and faces once more (Q-S1c-16's boot 2).
     Back on the map, open the quick menu (hold Minus, press Plus) and leave it open for ten seconds, then close it (Task 31's
     transient buffers: the menu is what draws with them).
  4. Quit to launcher, Exit, ftpd, "boot 1 done".
  5. Boot 2, five minutes: the usual walk, one full turn at the usual camera, one with the horizon in view. It should be as slow
     there as before. Say if anything was on the screen that boot 1 did not show, and where. On the map open the quick menu for
     ten seconds here too (hold Minus, press Plus), as in boot 1.
  6. Boot 3: a minute on the map with a full camera turn, and one looking at the horizon. Cloud should be lit from above, whatever
     way the camera looks. He has no round shadow there.
  7. Boot 4: a minute on the game's own map with Advanced lighting on, with a full camera turn. No picture of it exists yet: say
     if Cloud or the ground is missing, black, or lit in a way that changes as the camera turns.
- **What Claude reads** (strings checked against `patches/ffnx/nx-0029-external-world-mesh-horizon.patch`,
  `nx-0030-external-world-mesh-joined.patch` and `src/nx/nx_perf.c` on 2026-12-22):
  - FFNx.log, once: `FF7_WORLDMESH_HORIZON=1 (unset: the default): external world mesh: what the world's bend hides is not drawn` and
    `FF7_WORLDMESH_MERGE=1 (unset: the default): external world mesh: neighbouring pieces with the same texture are one draw` (boot
    2: both `=0`). At each load `FF7_WORLDMESH_HORIZON: the ground covers the map (2176 of 2187 shapes are opaque ground, holes in it:
    1, ...` and `FF7_WORLDMESH_MERGE: 2176 of 2187 shapes may be drawn together, 11 on their own`; `off for this mesh` is not
    expected. The proof that the test runs is a line of its own, once per load, soon after: `FF7_WORLDMESH_HORIZON: in use: <n> pieces
    behind the bend left out of its first frame (said once per load)`. Not expected, and the first thing to look at when `kept` stays
    high: `FF7_WORLDMESH_HORIZON: not used while <reason>: every piece is drawn then (said once per load)`. After the `covers the
    map` line of a load one of these two must follow. Boot 2 has none of the three.
    `External world mesh: its ground looked at in <n> ms`: what the look costs a load (a few hundred ms at most expected).
  - The frame lines, mode 2: `| wmesh kept <n> shadow <n> of 19683 draws <picture>+<shadow map>`: about 45-80 kept
    and 33-52+51-71 draws at the usual camera, 160-490 kept and 88-175+94-116 draws looking at the horizon (boot 2: draws equal kept
    and shadow, up to about 1,450+190 here).
    `draws` (all of them) with `rt submit`: about 0.7 + 0.0227 x draws ms is what the old draws cost; joined ones may
    cost less, as they set nothing but their range. `gpu`, `undrawn`, `present`, `lit`.
  - Task 31 (`patches/bgfx/nx-0008`, strings checked against it and `src/nx/nx_perf_sys.c` on 2026-12-22), nx.log, once at start:
    boot 1 `nx: perf: tring: FF7_GL_TRANSIENT_RING=1 (unset: Switch 1's default): bgfx writes each frame's transient vertex/index
    buffer through a ring of 3 GL buffers sized to the bytes used (no 8 MB of buffers made per frame)`; boot 2 `nx: perf: tring:
    FF7_GL_TRANSIENT_RING=0: stock: bgfx deletes and makes its 6 MB + 2 MB transient buffers in every frame that uses one`. The
    window's `res:` line of mode 2 (the map) ends with `| tbuf+ <n> <MB>MB <ms>ms` in every window where a frame used a transient
    buffer: n is the GL buffers made, MB their storage, ms the time of those updates on the render thread. Boot 2 (stock): n is
    2 for each frame the quick menu, a banner or a booster icon was drawn in, 8 MB each pair (the ten seconds of the menu: 600
    frames, 1,200 buffers, 4,800 MB), and the ms is the cost the ring saves (inferred 5.9 ms a frame, never measured).
    Boot 1 (ring): n is a handful over the whole run (the first frame of each of the two Frame's buffers makes 3 and then grows,
    so under about 40 in all), MB well under 100, and ms a fraction of boot 2's. n growing with the frames in boot 1 means the ring
    is not holding. `tools/nx/perf_report.py` prints the `tbuf:` line with the GL buffers made a frame. Look at the quick menu
    in both boots: text and boxes whole, nothing flickering or one frame late.
  - Boot 1 against boot 2 in the same view: `rt submit`, `gpu`, frames undrawn. `tools/nx/perf_report.py logs/nx.log` has both
    `wmesh` columns.
  - Q-S1c-16's: no shader error in the `bgfx OpenGL ES trace`; `FF7_LIGHT_LEAN: a draw needs FFNx's full program: ...` in
    towns only, for `a face drawn the PSX's way`; boot 3 `... Advanced lighting is off: no lean program made`.
  - Not expected: a new `atmosphere/crash_reports/` entry.
- **After the last boot (Claude):** put back `config/env.txt`, `config/launcher.json` and the card's `save00.ff7`.
- **Pass:** 60 (`undrawn` near 0, `present` in the first column) looking at the horizon while turning, nothing missing that boot 2
  shows with the camera above the ground, Cloud lit in boot 3, boot 4's picture whole. Then Claude records the numbers in
  `docs/NX_NOTES.md` ("Behind the world's bend", "Joined pieces"). If `rt submit` is short but `gpu` is over 9 at the horizon:
  384 MHz on the map while lit, then opaque pieces without blending (addendum 13). Ground missing: which of the two knobs at 0 brings
  it back says where the fault is.

### Q-S1c-18: back on the world map without loading its mesh again (Task 28; Task 33: the frames after a load; Task 32: the uploads themselves; Task 36: the GPU clock on the lit map; the external mesh mod, lighting on; FF7_PERF=1; two boots, about 30 minutes)

Status: **passed** (2026-12-22, kit 0.1.0-168, boot 1). The tester: "very good! Nothing weird, no breaks or glitches", and the way back to
the map "super quick". The return from a battle or the town: one frame of 0.40 s (7 s before); the first entry 5.6 s (5.1 + 5.8 s before).
Changes of place in Midgar 153-227 ms, and no second frame of 50-60 ms. Map frames over 25 ms: 0.15% in the windows of map only, 0.48% with
the mixed ones, loads counted; the map never boosted in 7 visits. Lowest free heap 1,549 MB, no trend. Five clean exits, no `uncached`.
HOME and sleep on the map: the clock stays. Boot 2 was left out: the logs of the card before are the "before". One thing was
left: slight frame skips in some stretches while circling the camera at the horizon, which the log does not show (Task 37, Q-S1c-20).

Why: every battle and every town on the way unloaded the mod's world mesh, and the return loaded it again: a frame of 2.7 s, then one
of 3.9 s. Task 28 keeps it. The Mac headless run shows that it is used again after towns, battles and save states, and that memory
does not grow; it cannot show the console's times or its memory.
Task 33: after a change of place two frames of 56-60 ms followed, in play, while the load's textures were still being made. That wait
is now part of the load (`FF7_GL_LOAD_DRAIN`). The Mac has no OpenGL ES: only the console can show that it helps and that every
picture is right.
Task 32: each texture level cost about 1.25 ms, because the driver made and destroyed a buffer for it. It uses them again now
(`FF7_GL_BOCACHE`). Expected: the mesh's textures 3.9 s -> about 0.6 s, a field's 48 ms -> 15-30. Only the console can show the times, that
no buffer is used again too early (that would be a wrong texture), and that the way out is still clean.
Task 36: with lighting on, the GPU was at its limit looking at the horizon (Q-S1c-17: 1.6% of the map's frames over 25 ms). The lit map
now runs at a GPU clock of 384 MHz, and at 460.8 while frames run late, as battles do (`FF7_MAP_CLOCK`). Both boots have it.
- **Build (Claude, at queue time; heavy, run it alone):** as Q-S1c-17's build line, from a fresh Switch 1 kit made at or after the
  Task 36 commit (the same `--out build/q-switch1`: the lift is reused). No shader and no other card file changed for these tasks.
- **Card (Claude, over FTP):** as Q-S1c-17's card step. `config/env.txt`: `FF7_PERF=1`, and boot 2's line below; no other `FF7_*`
  test line.
- **The tester's steps.** Q-S1c-17's safety rules: no save state on the map, never save over slot 1, no docking during a boot.
  Only the external world mesh mod on.

  | Boot | Setting | Who sets it |
  |---|---|---|
  | 1 | none | - |
  | 2, short | `FF7_WORLDMESH_KEEP=0`, `FF7_GL_LOAD_DRAIN=0` and `FF7_GL_BOCACHE=0` in `config/env.txt` | Claude, over FTP |

  0. Task 32, leaving and starting again, **twice**, at the start of boot 1: Continue, slot 2, on the map walk a few steps, Quit to
     launcher, Exit. Wait 10 s in hbmenu, then start FF7 Recomp NX again. Do all of that once more. Say if hbmenu or the start after it
     shows an error, a crash report or a black screen that stays. The third start is the one that goes on with step 1.
  1. Boot 1. Continue, slot 2, OK (A) until the player can move, walk **down** first. Walk about for half a minute. Look at the ground
     and the shadows, so that you can compare. Task 32: the map should come up some seconds sooner than on earlier cards. Look well at
     the ground's textures in the first seconds: one that belongs somewhere else, black, or flickering.
  2. One battle and back. Count how long the map takes to return, and look at the first seconds: ground whole, textures right, water
     and the like still moving.
  3. The town (Kalm) and back. The same. **Stay near the entrance and turn round at once:** further in, the story of this save starts and
     does not let the player out.
  4. Now battles and the town entrance in any order until the map has returned **five times** in all. Say if a return is slower than the
     others, or if anything looks different from the first visit.
  5. Tilt the camera up to the horizon and walk and turn like that for a minute, slow turns too (Task 36). Say if it stutters, and
     where. Then, standing on the map with no battle or load on the screen: press HOME, wait 10 s, go back into the game and walk for 20 s. Then
     press the power button (sleep), wait 10 s, wake the console, go back and walk for 20 s. Say if the frame rate is lower afterwards, or
     the sound or picture is wrong. HOME and sleep are safe here and wherever the player can walk; not on a black screen or during a load.
  6. Quit to launcher **from the map**. Play again, Continue, **slot 1** (Task 33): walk through three screens, then back through them:
     three first visits, three returns. Walk on at once each time. Look at the first second after each change: a texture that is wrong,
     black, missing or flickers (the one thing Task 32 could get wrong; it would show right here, and in a battle's first second), a flash of
     another picture, a jerk as Cloud starts to walk. Say where. Quit to launcher, Exit, ftpd, "boot 1 done".
  7. Boot 2, about eight minutes: slot 2, the map, one battle and back (it should take as long as it used to, 6 s or so). Quit to launcher, Play,
     slot 1, the **same three screens** and back. Say if the start after each change is less smooth than in boot 1, or the black screen shorter,
     and if anything looked wrong in one boot and not in the other. Quit to launcher, Exit, ftpd.
  A wrong texture in boot 1 and not in boot 2 needs a third, short boot at the same place with `FF7_GL_BOCACHE=0` alone. Else there is none.
- **What Claude reads** (strings checked against `patches/ffnx/nx-0031-external-world-mesh-kept.patch` and `src/nx/nx_heap.c` on 2026-12-22):
  - FFNx.log, once: `FF7_WORLDMESH_KEEP=1 (unset: the default): external world mesh: it stays loaded when the map is left, while there is
    memory for it` (boot 2: `FF7_WORLDMESH_KEEP=0: external world mesh: loaded again at every return to the map`).
  - Boot 1, once in the whole boot: `External world mesh: loaded 2187 shapes, ...` and `FF7_WORLDMESH_KEEP: loaded: wm0, 359 textures of
    21.1 MB, buffers of 17.3 MB, in <n> ms`. Five times each: `FF7_WORLDMESH_KEEP: kept: wm0, 359 textures, 38.3 MB (free: at least <n>
    MB; the reserve is 512 MB)` and `FF7_WORLDMESH_KEEP: used again: wm0, 2187 shapes, 359 textures (382 file names checked in <n> ms,
    nothing read)` (up to about 15 ms expected; the Mac takes 1). At the end `FF7_WORLDMESH_KEEP: unloaded with the renderer`.
  - Not expected: `FF7_WORLDMESH_KEEP: not kept: ...`, `dropped: ...`, `not used again: ...`. Each says why.
  - Boot 2: the first line, then `External world mesh: loaded ...` at every entry and none of the others.
  - nx.log: `nx: heap total 2049 MB, free <n> MB (newlib mallinfo)`, every 10 s. In battles and towns at most about 90 MB less free
    than in boot 2 (the mesh is 38 MB, Task 32's pool up to 48; in boot 2 bgfx's shared buffers keep what the mesh made them grow by,
    so it may as well be more). On the map more free than in boot 2, as the CPU's copies are gone. The same place on the first and on
    the fifth visit: no trend downwards. Lowest so far 1,413 MB; under 551 MB the mesh would be dropped.
  - `nx: frames: mode 2 ...` and `nx: perf: hitch mode ...` after each return: boot 2 has frames of about 2,700 and 3,900 ms, boot 1 what is
    left without the mesh. `res:` of the window: `tex+` without the mesh's 359.
  - Not expected: a new `atmosphere/crash_reports/` entry (the textures are now freed at the exit, before the renderer goes down).
  - Task 33 (strings checked against `src/nx/nx_perf_sys.c`, `src/nx/nx_perf.c` and `patches/ffnx/nx-0032-load-texture-uploads-drained.patch` on
    2026-12-22), nx.log, once at the start: boot 1 `nx: perf: load drain: FF7_GL_LOAD_DRAIN=1 (unset: Switch 1's default): after a frame of
    50 ms or more, the limiter's pause not counted, that made 8 textures or 2 MB, the game waits for their uploads at once (not in the next
    two frames)`; boot 2 `nx: perf: load drain: FF7_GL_LOAD_DRAIN=0: off: the two frames after a load wait for its texture uploads`.
  - Boot 1: the hitch line of each load ends in `| drain <textures>/<MB>/<ms> finish <ms>` (after `unattributed`). `ms` is what the load
    is longer by: 50-85 expected for a field without Task 32, 20-50 with it. `finish` is the render thread's `glFinish`, a part of
    it. The load frame's `frame` holds the wait, `work` does not. The map's first entry has one of about 1,200 ms (the mesh's textures;
    5,600 without Task 32).
  - The two frames after each of the six changes of place. Boot 2: `nx: perf: hitch mode 0 ...` lines of 50-60 ms with `bgfx.frame`
    30-51 right after the load's line. Boot 1: none (about 17-20 ms, then 21-30, so no hitch line for them); in `nx: frames: mode 0`
    the last buckets hold the loads alone. When a load ends a 5 s window (about one field load in ten, the map's first entry
    more often than not), its wait is not in that window's line but in the next one's, in its first frame: `max` there is the wait
    plus about 17 ms. The hitch line always has it at the load. If the second one is still over 33 ms, its `rt submit` says what is left (the
    textures' first draw).
  - Boot 2 has no `drain` on any line.
  - Not expected: a `drain` in a frame that is no load (walking, inside a battle, the menu); one in the quick menu or in a movie; `ffnx:
    FF7_GL_LOAD_DRAIN: 8 load frames close together waited for their texture uploads, and the next one made ...`. `nx: perf: load drain:
    ... not understood` means a wrong line in `env.txt`. `tools/nx/perf_report.py logs/nx.log` counts the waits.
  - Task 32 (strings checked against `src/nx/nx_perf_sys.c`, `src/nx/nx_perf.c`, `src/nx/libdrm_nouveau/source/nouveau.c` and
    `src/nx/nx_gl_bocache.h` on 2026-12-22), nx.log, once a start: boot 1 `nx: perf: bocache: FF7_GL_BOCACHE=1 (unset: Switch 1's default): the
    OpenGL driver keeps deleted buffers and uses them again (up to 16 MB of upload buffers and 32 MB of textures, 256 of each; none with under
    640 MB of the heap free)`; boot 2 `nx: perf: bocache: FF7_GL_BOCACHE=0: off: the OpenGL driver makes and destroys a buffer for each texture upload`.
  - The `res:` lines, both boots: the end `| bo hit <n> <MB>MB <ms>ms made <n> <MB>MB <ms>ms del <n> <ms>ms`, and `tex+ ... (rt <ms>ms)`, the
    render thread's time for making textures. Boot 2: `hit 0`; `made` and `del` say how much of the 1.25 ms a level is really here. Boot 1:
    in the window of the map's first entry about 6,000 hits and 1,000 made (the storage of a BC1 to BC7 texture is always made, only its upload
    buffers come back); `rt` about 1,000-1,300 ms against boot 2's 5,700, and at boot 2's returns 3,900. The six changes of place: `rt` 15-30 ms
    against about 48. `tools/nx/perf_report.py logs/nx.log` prints `driver buffers:` with the ms of each.
    Few hits, or a hit that takes over 0.2 ms: the pool does not get its buffers back in time; read `made` against `del`.
  - At every way out with the knob at 1 (four in boot 1), before the teardown lines: `nx: gl buffers: the driver closes: <n> buffer(s) of <MB> MB
    in the pool freed in <ms> ms (in the run: <n> used again, <n> made, <n> over the cap, gave way 0 time(s))`. Then `nx: gpu teardown (game):
    after the renderer's shutdown: nv service closed`, and `heap walk before: region ..., 9 block(s): ... 6 other mapped block(s)` as on earlier
    cards, no block with `uncached`. A line with `uncached`, or no `the driver closes` line, means pages that go back to the loader unusable: stop there.
  - Once at most: `nx: gl buffers: the pool is full of upload buffers (16 MB or 256 of them): the oldest go (said once)`, or `full of textures (32 MB
    or 256 of them)`.
    Not expected: `nx: gl buffers: the pool gives way: ...`, `a second GPU channel is in use: ...`, `a buffer of <n> KB could not be made: ...`,
    `the GPU's counter <n> could not be read (0x...): ...`, `the GPU's counter <n> reads <n>, past the last submission <n>: not believed ...` (the last
    two are safe, but there will be few hits).
  - Task 36 (strings checked against `src/nx/nx_perf_sys.c` and `src/nx/nx_perf.c` on 2026-12-22), nx.log, once a start, both boots:
    `nx: battle clock: FF7_BATTLE_CLOCK=2 (unset: Switch 1's default): handheld battles run at 0x00020004 ...` and `nx: battle clock:
    FF7_MAP_CLOCK=2 (unset: Switch 1's default): the handheld world map, while Advanced lighting draws it, runs at 0x00020004 (1020/384/1331.2
    MHz), boosted to 0x92220008 (1020/460.8/1331.2 MHz) while frames run late (3 of the last 120 drawn frames over 17.5 ms ...`.
  - Each change: `nx: battle clock: map visit <k>: 0x00020004 (1020/384/1331.2 MHz) rc 0x0 (late frames <n> of the last 120); apm reads back
    0x00020004, clkrst clocks now 1020/384/1331 MHz; apm session held until stock is back`. The first one comes at the map's first drawn
    frame. In step 5 `0x92220008` may come, and `0x00020004` again about 5 s after the last late frame. Into the town or the menu:
    `map visit <k> (left): 0x00020003`.
  - Step 5's HOME and sleep: the next sys lines' `apm conf` still reads `0x00020004` (or `0x92220008`). `0x00020003` there on the map means that the
    system dropped the setting and the port did not notice: then the clock has to be set again when the focus comes back.
  - A battle and back: no `0x00020003` line between the map, the battle and the map, unless the results screen stayed open for more than
    10 s. One line each: `nx: battle clock: map visit <k>: 384 MHz, boosted <n> time(s), <s> s at 460.8 MHz, <j> frame(s) judged`, the
    same with `battle <k>`, then the next `map visit`.
  - Step 5's windows: `nx: frames: mode 2 n <n> ... >25ms <n>`, `nx: perf: mode 2 ... undrawn <n> ... gpu <avg>/<max> ... | apm 0x00020004`
    (or `mixed`, `0x92220008`), and the sys line's `apm conf`. Q-S1c-17 had `gpu` 9.3-10.1 there, undrawn 12-24; expected about 7.5-8 and few.
    `tools/nx/perf_report.py logs/nx.log` sums the visits ("battle clock on the map").
  - Step 6, Quit from the map: `map visit <k> (the game's teardown): 0x00020003` or `(exit)`, then the visit's line.
  - Not expected: `failed (rc`, `no frame judged in`, `docked: nothing set`; a `0x92220008` in the first seconds of a visit (a load taken for
    late frames); step 5 with frames over 25 ms and no `0x92220008` (the rule too slow).
- **After the last boot (Claude):** put back `config/env.txt` and the card's `save00.ff7`.
- **Pass:** Task 36: in boot 1 under 1% of the map's frames (mode 2) over 25 ms, the loads left out, step 5's windows taken alone too, and
  stock back after every way out. The rest: five returns, one load, the picture as at the first visit, no trend in the free memory, a
  clean exit from the map. Then Claude
  records the return's length and the memory in `docs/NX_NOTES.md` ("Between visits"). Task 33: no 50-60 ms frame after a change of place in
  boot 1, no wrong texture the tester sees there and not in boot 2; the numbers go to "Texture uploads after a load". A wrong picture
  in boot 1 only: the third boot says whether `FF7_GL_BOCACHE=0` or `FF7_GL_LOAD_DRAIN=0` is the way back. Task 32: the mesh's textures in
  about 1 s, clean ways out each time, and no wrong texture; the numbers go to "The driver's buffers".

### Q-S1c-19: towns at 60: the background tiles and the matrix functions in native code (Tasks 34 and 35; lighting on; FF7_PERF=1; one boot, a second only if something looks wrong; about 12 minutes)

Status: **passed** (2026-12-22, kit 0.1.0-180). The tester saw no difference between the turns: map, Kalm, a battle, a reactor. `work` of the
native windows against the lifted ones: Kalm at the entrance 7.9 against 13.2 ms (tiles 0.5 / 3.7, models 0.9 / 2.9), a reactor field 3.9 / 6.2, battles
9.6 / 11.4 (medians of few windows), the map 7.5 / 8.1. No frame of Kalm left out in either turn. Lowest free heap 1,549 MB, clean exits.

Why: in Kalm a drawn frame cost the game thread about 14.8 ms and an undrawn one 10.2 (Q-S1c-17's log), so the town did not hold 60.
Task 34 makes the background's tiles in native code (`FF7_FIELD_NATIVE`), Task 35 the matrix functions of the models. Both give the
same results to the bit in the Mac's comparisons, which say nothing about the console's time. Expected: 1.5-2.5 ms less for the tiles,
1-2 for the matrices (Task 35's count: about 1.3 M instructions a frame less in Kalm). Aim: `work` at 11 ms or less in the native turns.
- **Build (Claude, at queue time; heavy, run it alone):** as Q-S1c-17's build line, from a fresh Switch 1 kit made at or after the
  Task 35 commit (the same `--out build/q-switch1`: the lift is reused). No shader and no other card file changed for these tasks.
- **Card (Claude, over FTP):** as Q-S1c-17's card step (the world map save in slot 2, the logs moved aside, the copies kept).
  `config/env.txt`: `FF7_PERF=1` and `FF7_FIELD_NATIVE=alt`; no other `FF7_*` test line.
- **The tester's steps.** Q-S1c-17's safety rules: no save state on the map, never save over slot 1 or slot 2, no docking during the boot.
  Advanced lighting on.

  | Boot | Setting | Who sets it |
  |---|---|---|
  | 1 | `FF7_FIELD_NATIVE=alt` | Claude, over FTP |
  | 2, only if something looked wrong | `FF7_FIELD_NATIVE=0` | Claude, over FTP |

  **What the screen shows.** Top left a small label, `Game code: NATIVE` or `Game code: LIFTED` (the old code; `NATIVE, 5 of 6` or `LIFTED
  (native refused)` would be news: write it down); it changes by itself every 10
  seconds, everywhere in the game. That is the test, not a fault. At a change of place the screen goes black, or the old picture stands
  still, for up to a few seconds, and the label may stand still with it. Leave the console alone then. HOME is safe wherever the player
  can walk, not on a black screen or during a load. Docking is not safe in this boot.
  1. Continue, **slot 2**, OK (A) until the player can move, walk **down** first, then into the town (Kalm).
  2. **Stay near the entrance:** further in, the story of this save starts and does not let the player out. No houses. Stand still at the
     entrance for a minute, so that each kind of turn comes three times. Then walk to and fro near the entrance for another.
     Look at the picture when the label changes: a gap, a line or a flicker in the background, a piece of it in the wrong place, and people with a
     limb in the wrong place or turned wrongly, or whose light and shade jump. Say in which turn (NATIVE or LIFTED), and whether one of them
     feels smoother.
  3. Leave the town (Task 35: the same code moves every model). On the map walk for 20 seconds and look at the player's arms and legs in both
     turns. Then fight one battle and take your time, so that both turns come at least twice: the party's and the enemies' limbs and weapons,
     standing, attacking and falling. HOME is safe on the map while the player can walk, not in the battle or at its start and end.
  4. Quit to launcher from the map. Play again, Continue, **slot 1**: walk through three Midgar screens and back. Stand still in each for 20
     seconds, so that both turns come. Look at the background as in step 2, at its moving parts too (lights, steam, signs), and at anything
     drawn in front of Cloud (pillars, pipes).
  5. Quit to launcher, Exit, ftpd, "done".
  Something wrong in the NATIVE turns only: say where; Claude sets boot 2's line, and the same place once more.
- **What Claude reads** (strings checked against `src/host/ff7_field_native.c`, `src/host/ff7_matrix_native.c`, `src/nx/nx_perf.c` and
  `tools/nx/perf_report.py` on 2026-12-22):
  - ff7.log, once a start: `[field] FF7_FIELD_NATIVE=alt: a field's background tiles and the engine's matrix functions run natively and as
    lifted, in turns of 10 s, the native code first`, then `[engine] matrix functions: 4 of 4 native, the game's own code`. In the first field:
    `[field] background tiles: 2 of 2 functions native, the game's own code`. Then every 10 s
    `[field] FF7_FIELD_NATIVE=alt: from here the lifted code`, `... the native code`.
  - Not expected without a mod's hext: `[field] 0x006465FB is not native: ...` or `0x006464BA`, `[field] the call ...`, `[field] a tile outside of the
    page lists ...`, `[field] page <n>: its vertices overlap ...`, `[engine] 0x... is not native: ...` (one of `0066CC3B`, `0066C56E`, `0067A5AF`,
    `00683B33`), `[engine] 0x...: a call writes its result over part of what it reads: such calls run lifted`. The two about tiles and the
    last one are safe: the picture is right, only slower.
  - nx.log, the `nx: perf: mode 0` lines: `| field tiles <n> <ms> models <n>/<parts> <ms> draw <ms> undrawn <ms>`, and at the end `| native
    on|off|part|none|mixed` (`part`, `none`: some or all functions refused, so that turn is no native one: read the `is not native` lines first).
    Kalm: tiles about 1,450. In the `off` windows `tiles` about 2-3 ms and `models` 5-7 are expected; in the `on` ones `tiles`
    under 1, `models` 1-2 less than in the `off` ones (Task 35), `undrawn` under 10. Battle and map windows (`mode 1`, `mode 2`) have the tag
    and no field part: compare their `work`. A tile's record in memory is 4 KB long, and native code has to walk through them too: if `tiles` stays
    over 1 ms in the `on` windows, look there first (fetching ahead).
  - `tools/nx/perf_report.py logs/nx.log` ends in `native code in turns (FF7_FIELD_NATIVE=alt)`: per mode, native against lifted, `work`
    (the median window's), `tiles`, `models`, `draw` and `undrawn`; half the windows hold both turns and are left out. `work` counts the undrawn frames inside an interval too: compare `undrawn` first.
- **After the last boot (Claude):** put back `config/env.txt` and the card's `save00.ff7`.
- **Pass:** no fault in the picture that is in the NATIVE turns only, and `work` at 11 ms or less in Kalm's native windows without undrawn
  frames. The numbers go to `docs/NX_NOTES.md` ("A field's background tiles in native code", "The engine's matrix functions in native code"). If `models` is mostly `draw`, FFNx's
  uniforms per draw come next.

### Q-S1c-20: skips at the horizon: is it where in a refresh the frames come? (Task 37; lighting on; FF7_PERF=1; one boot of its own, about 6 minutes)

Status: **done, the default stays 0** (2026-12-23, kit 0.1.0-186). Boot 1: the tester saw skips **only in `LOCK`** ("far more often than it didn't"), `EDGE` "was
always smooth"; `NOT HELD` for some seconds after HOME, the first `LOCK` after it smooth, the later ones not. So the place in the refresh is the cause, but what counts is
when the GPU is done, not the queue call: `LOCK` put the GPU's end 0.1-1.6 ms before the next refresh, `EDGE` 5-7 ms (GPU 11-13 ms at the horizon). Next: Task 38, Q-S1c-21. The event
came through a vi session of its own (`vi:u`); 59.9999 Hz, samples within 0.04 ms. Boot 2: the freeze watcher works on the console: 8 pictures (the start and the map's load), 27-40 us each, a clean
end. The first try (kit 0.1.0-180) held nothing: the window's vi session refused a second open.

Why: in Q-S1c-18 the picture skipped a little, in stretches, while the camera circled at the horizon, and the log had almost every frame on
time. The frame limiter and the screen both run at 60 Hz, but where in a refresh the frames arrive is left to chance and then stays. If that is
just before a refresh, a slightly slow frame misses it and the old picture stays once more. This boot holds the frames by turns at a good place
(`LOCK`, 4 ms after a refresh) and at a bad one on purpose (`EDGE`, 1 ms before one), and the log now counts repeated pictures.
- **Build (Claude, at queue time; heavy, run it alone):** as Q-S1c-17's build line, from a fresh Switch 1 kit made at or after the
  Task 37 commits (the same `--out build/q-switch1`: the lift is reused). No shader and no other card file changed for this task.
- **Card (Claude, over FTP):** as Q-S1c-17's card step (the world map save in slot 2, the logs moved aside, the copies kept).
  `config/env.txt`: `FF7_PERF=1`, `FF7_PACE=alt` and `FF7_FREEZE_WATCH=0` (no thread is paused while the timing is judged); no other
  `FF7_*` test line. For the second boot `FF7_PERF=1` only.
- **The tester's steps.** No save state on the map, no saving over a slot, no town in this boot, no docking (the TV is a later question).
  Advanced lighting on, the external world mesh mod on, as in Q-S1c-18.

  **What the screen shows.** Top left a small label, `Frame timing: LOCK` or `Frame timing: EDGE`. It changes by itself every 10 seconds. That is the
  test, not a fault; at the change one frame is a little longer, so do not count the first second after it. `Frame timing: OFF` in the
  first half minute after the start is fine: wait on the map until it is gone before you begin with step 2. If it is still there after a minute, write it
  down, skip steps 2 and 3 and go to the end of step 4: the test can say nothing then. `Frame timing: NOT HELD` means that the turn did not get the frames to its place:
  what the picture does then says nothing about either turn. A short one is no harm; say about how often it is there. At a change of place the screen goes black, or the old
  picture stands still, for up to a few seconds: leave the console alone then. HOME is safe on the map while the player can walk, not on a
  black screen or during a load.
  1. Continue, **slot 2**, OK (A) until the player can move, walk **down** first.
  2. Stand still, tilt the camera up to the horizon, and turn it in circles for **two minutes**, evenly, as when it skipped before. Look at the far ground
     and at the label. Say in which turns it skips: `EDGE` only, both the same, `LOCK` only, or none. Leave out what you see under `NOT HELD`.
  3. Still on the map, no battle: press HOME, wait 10 seconds, go back into the game. Turn the camera in circles for **another minute** and look again
     (the timing begins anew after HOME). Say the same.
  4. A battle that comes in between: fight it, then go on with the step. Quit to launcher from the map, Exit, ftpd, "done".
  5. Second boot, when Claude has changed the setting: Continue, slot 2, a minute on the map, Quit to launcher, Exit, ftpd, "done". If it crashes or stays
     black for over a minute at the map's load, that is the watcher: say so; `FF7_FREEZE_WATCH=0` leaves it out.
- **What Claude reads** (strings checked against `src/nx/nx_refresh.c`, `src/host/ff7_pace.c`, `src/nx/nx_perf.c` and `tools/nx/perf_report.py` on
  2026-12-22):
  - nx.log, once at the start: `nx: pace: FF7_PACE=alt: the frame limiter holds the frames 4 ms after a refresh (LOCK) and 1 ms before one, on purpose
    (EDGE), in turns of 10 s, the one in use named on the screen`. About 1.5 s after the first frame: `nx: refresh: <Hz> Hz (<ms> ms, <n>% from 60 Hz)
    over 1.3 s; the last 3 samples within <ms> ms`, and again `over 3<n> s` (or so) half a minute later. Expected: 60.000 Hz, samples within 0.2 ms.
  - After HOME: `nx: refresh: back in focus: measured anew` (or `the program stood still: ...`), then the rate again.
  - Before that, once: `nx: refresh: the display's event through a vi session of its own (vi:u), display id <n>` or `... through the window's session,
    display id <n> (OpenDisplay's)`. Both are good. `... display id <n> (a guess: not proven to be this display's)` is less: the event may be another
    display's, the place in the refresh is not proven, and `LOCK` may hold a wrong one. "Skips in both" or "skips in `LOCK`" is then no verdict ("skips
    in `EDGE` only" still is one). Which way it was goes to `docs/NX_NOTES.md`.
    The ways that did not work have a line each: `nx: refresh: <way>: <step> failed (rc 0x<n>, 2<nnn>-<nnnn>)` or `<way>: the event did
    not signal in 4 waits of 20 ms (rc 0xea01, 2001-0117)`. A silent way takes about 5 s, so the label may say `OFF` for up to half a minute at the start. (The first card, of 6a2a1bf, had
    `viOpenDefaultDisplay failed (rc 0x1272)`: the window's session refuses a second open.)
  - Not expected: `nx: refresh: no way left: the display's refreshes are not known: none counted, FF7_PACE holds nothing` (the lines before it
    say how each way failed), `the display's event did not signal in 4 waits of 20 ms (rc ...)`,
    `about <n> Hz, more than 0.3% from 60 Hz`, `the samples disagree by more than 0.5 ms`. With any of them the label says `OFF`, nothing is held or
    counted, and the test says nothing.
  - ff7.log: every 10 s `[pace] FF7_PACE=alt: from here EDGE (each frame 1 ms before a refresh, on purpose)`, `... from here LOCK`; and for each
    turn `[pace] in place: LOCK: the last 60 queue calls came 4.0 ms after a refresh (<n> to <n>), 12.7 before the next`, for `EDGE` 15.7 and 1.0 (measured
    numbers, a few tenths to either side). Some `EDGE` turns may say `[pace] EDGE is not held: the last 60 queue calls came <n> ms after a refresh (<n> to
    <n>), not 15.7; <n> of them within 1.5 ms of it`: the display's queue was full, and the turn says nothing. `LOCK is not held` is not expected; with
    many of either the test says nothing. Not expected: `[pace] catch-up is off ...`. `[pace] the frames do not follow the limiter ...` takes longer than a
    turn: only `FF7_PACE=1` can say it.
  - The `nx: perf: mode 2` lines: `| refresh ok <n> repeat <n> double <n> margin <avg>/<min> gpu late <n>` and at the end `| pace lock|edge|none|mixed` (`none`: not held). In
    `lock` windows a margin of about 12.7 and no repeats; in `edge` ones about 1.0 with repeats and doubles.
  - `tools/nx/perf_report.py logs/nx.log` ends in `frame timing in turns (FF7_PACE)`: per mode, the two turns' repeats and margins side by side
    (windows with both, and those not held, are left out and counted). The jump at a turn, a load or HOME is not in the repeats.
  - The way out, each time: `nx: refresh: the display's event closed, and its vi session (CloseDisplay rc 0x0)` (without the second half when it came
    through the window's session), then the teardown lines as on earlier cards. No new `atmosphere/crash_reports/` entry.
- **After the boot (Claude):** put back `config/env.txt` and the card's `save00.ff7`.
- **Pass / how to read it:** it skips in `EDGE` only: the place in the refresh is the cause, and `FF7_PACE=1` becomes Switch 1's default. The same in
  both, though the log says `lock` had no repeats: it is not the cause; next are the single submits of 11-15 ms (two threads on one core). It
  skips in neither: repeats in the `edge` windows say that a repeat is not seen, or that the system shows a late frame all the same; keep 0, and ask
  again when a stretch comes back. `LOCK` with repeats in the log: 4 ms is the wrong place (try 3 to 6), or the samples are late: compare
  `samples within`, `margin` and `rt submit`.

### Q-S1c-21: skips: the frames held by when the GPU is done (Task 38; lighting on; FF7_PERF=1; one boot of its own, about 6 minutes)

Status: **passed** (2026-12-23, kit 0.1.0-191). The tester saw `LOCK` smooth. Counted in the held windows: `LOCK` 0 repeats in 1,213 pictures on the map, 2 in 1,653 in
battles, 0 in 301 in the town; `EDGE` 186 in 1,228 (15%), 244 in 1,397 (17%), 141 in 552 (26%). `nvGpuGetTimestamp` works: read in 0.021 ms, no reading off the one
before. `NOT HELD` for some seconds after the first map load, with 7 repeats as the camera went to the horizon, and in one later `LOCK` turn, with none: the display's
queue was full, a picture in reserve (`docs/NX_NOTES.md`); later builds leave that alone and say `RESERVE`.
`FF7_PACE=1` is Switch 1's default from here on. Not tried: docked, sleep, 30 FPS (`docs/NX_NOTES.md` says what the code does there).

Why: in Q-S1c-20 the picture skipped in `LOCK` and never in `EDGE`. What counts is when the GPU is done with a frame, 11 to 13 ms after it was handed
over: `LOCK` had put that right before a refresh. Now `LOCK` means that the GPU is done 6 ms after a refresh, `EDGE` that it is done right at one, on
purpose. If that is right, it is the other way round this time: `EDGE` skips, `LOCK` does not. The log now counts what is seen, by the GPU's own times.
- **Build (Claude, at queue time; heavy, run it alone):** as Q-S1c-17's build line, from a fresh Switch 1 kit made at or after the
  Task 38 commits (the same `--out build/q-switch1`: the lift is reused). No shader and no other card file changed for this task.
- **Card (Claude, over FTP):** as Q-S1c-17's card step (the world map save in slot 2, the logs moved aside, the copies kept).
  `config/env.txt`: `FF7_PERF=1`, `FF7_PACE=alt` and `FF7_FREEZE_WATCH=0` (no thread is paused while the timing is judged); no other
  `FF7_*` test line.
- **The tester's steps.** No save state on the map, no saving over a slot, no docking. Advanced lighting on, the external world mesh mod on, as in
  Q-S1c-20.

  **What the screen shows.** Top left a small label, `Frame timing: LOCK` or `Frame timing: EDGE`. It changes by itself every 10 seconds. That is the
  test, not a fault; at the change one frame is a little longer, so do not count the first second after it. `Frame timing: OFF` in the first
  seconds after the start is fine: wait on the map until it is gone. If it is still there after a minute, write it down, skip steps 2
  to 6 and go to step 7: the test can say nothing then. `Frame timing: NOT HELD` means that the turn did not get the frames to its place: what the
  picture does then says nothing about either turn. A short one, also after HOME, is no harm; say about how often it is there. At a change of place the
  screen goes black, or the old picture stands still, for up to a few seconds: leave the console alone then. HOME is safe while the
  player can walk, not on a black screen, during a load, or in the battle and at its start and end.

  In every step say in which turns it skips: `EDGE` only, `LOCK` only, both, none; and in how many of them, roughly.
  1. Continue, **slot 2**, OK (A) until the player can move, walk **down** first.
  2. Stand still, tilt the camera up to the horizon, and turn it in circles for **two minutes**, evenly, as in Q-S1c-20.
  3. Walk about for **one minute** and swing the camera to and fro as in normal play. If a battle comes, that is step 5.
  4. On the map, no battle: press HOME, wait 10 seconds, go back into the game. Turn the camera at the horizon in circles for **one minute**.
  5. **One battle.** Take your time, about a minute, so that both turns come two or three times.
  6. Into the town (Kalm), **at its entrance only:** further in, the story of this save starts and does not let the player out. No houses. Walk to and
     fro at the entrance for **one minute**. Then leave the town.
  7. Quit to launcher from the map, Exit, ftpd, "done".
- **What Claude reads** (strings checked against `src/nx/nx_refresh.c`, `src/host/ff7_pace.c`, `src/host/ff7_shown.c`, `src/nx/nx_perf.c` and
  `tools/nx/perf_report.py` on 2026-12-23):
  - nx.log, once at the start: `nx: pace: FF7_PACE=alt: the frame limiter holds the frames so that the GPU is done 6 ms after a refresh (LOCK) or right at
    one, on purpose (EDGE), in turns of 10 s, the one in use named on the screen`; then as in Q-S1c-20 `nx: refresh: the display's event through a vi session of its
    own (vi:u), display id <n>` and the rate, 60.000 Hz.
  - Right after the first rate, new: `nx: refresh: the GPU's counter: read in <n> ms`. It says that the GPU's own times are used. Write the number to `docs/NX_NOTES.md`.
    Instead `the GPU's counter: nvGpuGetTimestamp failed (rc 0x<n>, ...): the GPU's end is worked out from the queue calls, to about 0.5 ms`, or `the best of 3
    readings took <n> ms, more than 0.1: ...`: the test still counts, but the numbers are 0.5 ms exact. Not expected: `<n> ms off the reading before` in
    steady play (after HOME it may come once): the two counters would not run 32 to 1, and nothing here could be believed.
  - ff7.log, not expected: `[pace] no GPU times (<n> of the 8 it takes): ...` (nothing is held, the label says `OFF`), `[pace] the GPU's times do not fit the reading
    of its counter ...`, `[pace] catch-up is off ...`, `[pace] the frame rate is "Original" ...`.
  - ff7.log, for each turn: `[pace] in place: LOCK: GPU done 6.0 ms after a refresh (<n> to <n>, by the last 60 queue calls and the <n> ms it takes from there)`, `EDGE` about
    0.0; or `[pace] EDGE is not held: ...`. When it is over, `[pace] LOCK over: 540 pictures, <n> repeats, <n> lost; GPU done <n> ms after a refresh (<n> to <n>)`.
    After `<n> repeats` there may be `(<n> of them with a late queue call: may not have been seen)`: over 10 ms after a refresh. A card older than that
    part (kit 0.1.0-191) does not have it: count them from the repeat lines' `queue call`.
    The model expects per turn at the horizon about 1 repeat in `LOCK` and 13-19 in `EDGE`, in battle 0 and 16-25, in the town 0 and 9-15.
  - ff7.log, for each repeat (60 in the run, at most 20 of them of `EDGE`): `[pace] repeat: LOCK 4.3 s, mode 2 43.2 s, log window 23: queue call <n> ms after a refresh, GPU done
    <n> after the same one (<n> ms of work), none waiting before it`. "GPU done" over 16.7 with more than 16.7 ms of work: a long GPU frame, which no
    place helps. A queue call over about 10-16 ms after a refresh: the picture may have had a refresh more than the count knows of, so that repeat may not have been seen.
  - The `nx: perf: mode <n>` lines: `| shown ok <n> repeat <n> lost <n> room <avg>/<min> early <avg>/<min> queue <avg> start <avg> two <n> gpu late <n>` and at the end
    `| pace lock|edge|none|mixed`. `lock`: `early` about 6, `room` about 10.7. `start` about -0.3 (a lower one: the driver sent the frame earlier). A large `two` in an `edge`
    window: a picture in reserve, which makes an `EDGE` turn smooth.
  - `tools/nx/perf_report.py logs/nx.log` ends in `frame timing in turns (FF7_PACE)`: per mode, the two turns side by side.
  - The way out: `nx: refresh: the display's event closed, and its vi session (CloseDisplay rc 0x0)`, then the teardown lines as on earlier cards. No new
    `atmosphere/crash_reports/` entry.
- **After the boot (Claude):** put back `config/env.txt` and the card's `save00.ff7`.
- **Pass / how to read it:** skips in `EDGE` only, and at most 3 repeats a minute counted in `LOCK`: `FF7_PACE=1` becomes Switch 1's default. Skips in `EDGE` only,
  but more counted in `LOCK`: the same default, and one picture in reserve is the next task. Skips in both: the default stays 0; read the repeat lines
  of the `LOCK` turns first. Skips in neither: compare `two` and the counted repeats of the `EDGE` turns; if they were counted and not seen, the count is wrong.
  The 3 a minute are judged on the standing turns at the horizon (step 2), without the repeats with a late queue call. Write down both numbers: at the horizon
  `LOCK` puts the queue call at about 10 ms itself, and in the model half to nearly nine tenths of the repeats that were really there fell on the late side.

### Q-S2-1: the world map on Switch 2 with everything of S1c (the tester's own 15 mods, an external world mesh among them; one session, about 10 minutes)

Status: **passed** (2026-12-23, kit 0.1.0-189, over 0.1.1-rc1's files: the NRO and nine new `*.lite.*` shaders). Never run on that console before: the native terrain,
tiles and matrix functions, the culled, joined and kept world mesh. All were active (FFNx.log and ff7.log). The tester: "everything seemed perfectly smooth", "exiting battles
loaded the map near-instantly". Handheld and docked (4K), the horizon in both, three battles and back, Kalm, two starts and exits.
- Frames over 25 ms, loads counted: the map 44 of 15,263 (0.29%), battles 14 of 2,427 (0.58%), Kalm 8 of 2,103 (0.38%).
- The map's first entry 6.3 s (the mesh mod went into the mod cache then), 1.9 s at the second start; back from a battle 0.34-0.51 s.
- Lowest free heap 1,716 of 3,072 MB. The mod cache of 0.1.1-rc1 was kept.
- `FF7_LIGHT_LEAN` is not needed on this console: FFNx's own lit programs hold 60.
- Left out: from Kalm back to the map (the kept mesh was used again after battles). `FF7_PERF=1` has not run on a Switch 2 with the freeze watcher and the timer on the
  card's calls.

### Q-S1-5: the borealis launcher on Switch 1 (deko3d), dock changes, HOME, Play and both exits

Status: **passed** (2026-12-18; results in `docs/NX_NOTES.md`, "Console results: Q-S1-5, Q-S1-6 and the heavy-mod table"). (Queued 2026-12-17, S1b Task 3). **Preconditions:** Q-S1-3 has passed (the game reaches the title
screen on Switch 1), and S1a's pending card is done: Q-S1-2 run 3, Q-S1-3 attempt 3 and Q-S1-4 use the stub
launcher's NRO from `build/nx1-game`, and the combined card (Q-S1-6's Build line) replaces that NRO on the SD card.
Until then the card stays built, not pushed (S1b pre-flight P3).
- **Build (changed 2026-12-17, one card with Q-S1-6):** Q-S1-5 and Q-S1-6 run from **one card**, built by the builder
  with `--console switch1` from a fresh Switch 1 kit made at or after 39da59b (the 10 s-hitch fix and the exception-stack fix). The
  command is in Q-S1-6's Build line. Q-S1-5 runs first; Q-S1-6 follows on the same card only if Q-S1-5 passes.
  `build/nx1-game-q5` (built at the commit that queued this entry) is **superseded: do not push it.** It predates the
  S1a time-session leak fix, so it would crash on the 4th NRO start in one hbloader session, and a second card build
  costs about 30 minutes. Cost if this is wrong: Q-S1-5 also tests the builder's path, which is more coverage.
  The NRO is the borealis launcher on deko3d (no SDL3), its romfs has `shaders/{fill_vsh,fill_fsh,fill_aa_fsh}.dksh`.
  S1a's `build/nx1-game` and `build/nx1-stage` stay as their entries describe them.
- **Card (Claude):** the combined card from Q-S1-6's Build line (`build/q-switch1`; FFNx.toml seeded with
  `renderer_backend = 1`, the `*.gles.*` shader set). When the preconditions hold and Switch 1 FTP answers
  (`"$PY" -I tools/nx/ftp.py ls /`, `$FF7NX_CONSOLE` from `tools/env.local.sh`, port 5000), push it with Q-S1-6's
  `--push-only` command.
  The NRO goes to `sdmc:/switch/ff7-recomp-nx/ff7-recomp-nx.nro`, in place of the stub launcher's (one NRO per hbmenu
  folder); Q-S1-2's `/switch/ff7nx-bringup/` stays. Before Zak runs it, move `logs/nx.log`, `logs/ff7.log`,
  `logs/launcher.log` and `logs/launcher.prev.log` aside on the card (to `logs/pre-q-s1-5/`), and check that
  `config/env.txt` sets no `FF7NX_LAUNCHER_UI` or `FF7NX_L_*` switch.
- **Zak's steps (one sitting).** Do each step only once the previous one shows on screen. **Start in handheld** (the
  console out of the dock). Don't dock, undock or press HOME before step 3.
  1. Hold R on the donor title and start "FF7 Recomp NX". The screen is black for up to 15 s, then the launcher's
     Home tab appears. Press nothing while it is black.
  2. Compare it with the Switch 2 launcher: the same tabs, layout, fonts, colours and sounds. Visit each tab: Home,
     Mods, Get mods, Saves, Settings and Game files. Game files must say nothing is missing. In Settings > Frame rate
     there is no "120 FPS (experimental)". In Get mods, type a search with the on-screen keyboard.
  3. With a page showing (not while it is black), **dock** the console and wait 5 s: the launcher must fill the TV,
     with no black border or stretched corner (the picture may go black for a moment while it switches). Then
     **undock** and wait 5 s: the launcher must fill the handheld screen the same way.
  4. Press HOME, wait 5 s on the HOME menu, and come back. The launcher must carry on where it was. No focus line is
     logged for this: the launcher runs focus mode `SuspendHomeSleep` (no Notify), so the OS suspends it outright and no
     message arrives (as on Switch 2; NX_NOTES "HOME (focus)").
  5. Go to Home and press Play at once. The screen goes black while the game starts: up to 2 minutes on the first
     start, when the shaders compile. Press nothing, and don't dock or press HOME until the title screen shows. Then
     continue the game or start a new one.
  6. Quick menu (hold Minus, press Plus) → Quit to launcher. The screen is black for up to 15 s, then the launcher
     returns. Press nothing while it is black.
  7. On Home, choose **Quit to hbmenu**. The console returns to hbmenu.
  8. Leave hbmenu up for 10 s, then start another homebrew from it (ftpd will do). Say whether an nx-hbmenu crash
     report appeared at any point (it must not).
- **What Claude reads (over FTP after step 8):**
  - `launcher.log` (step 6's launcher start) and `launcher.prev.log` (step 1's start, kept by the launcher since S1b
    P4): borealis' `switch: ...` lines (they appear only on a failure: the resolution, the display event), its
    `resetFramebuffer` line after each dock change in step 3, and any deko3d or shader-load error;
  - `nx.log`, split at its `==== nx boot ====` markers (step 1's launcher, step 5's `--play` game, step 6's launcher):
    - `nx: launcher: borealis up (1280x720)` and `nx: launcher: window 1280x720 (handheld) at the start` at step 1;
      then at step 3 `nx: launcher: window 1920x1080 (docked)` and `nx: launcher: window 1280x720 (handheld)`, one line
      each;
    - after step 4's HOME visit the launcher carries on; there is no `focus: Background` or `InFocus` line (see step 4);
    - `nx: launcher: Play gate (settle 0 ms): go`, `nx: next load: envSetNextLoad("...", "... --play") rc 0x0`, then
      the `--play` start;
    - at each launcher exit (steps 5 and 7): `nx: launcher exit: focus handling mode SuspendHomeSleep (rc 0x0),
      wireless priority Default (rc 0x0), swap interval 1 (rc 0x0)`, then `nx: gpu teardown (launcher): after the
      renderer's shutdown: nv service closed` (deko3d's device gone with borealis' exit; a `STILL OPEN` there, then
      `nvExit xN`, means borealis left it and the teardown closed it: note it), and the heap walk lines;
    - `nx: heap total N MB, free N MB (newlib mallinfo)`: the launcher's idle heap, 3 s after the first frame;
    - no new `logs/crash.txt`;
  - the card's `game/FFNx.toml` after Play: `renderer_backend = 1` and `ff7_fps_limiter = 3`;
  - the 10 s hitch (fixed in f19965a): with catch-up on (the default), no frame of 60 ms or more in steady mode 0/1
    windows (n ≥ 295) of step 5's game, read with `python3 tools/nx/frame_report.py` or the `nx: frames:` lines.
- **Pass:** the launcher looks and works as on Switch 2, follows both dock changes at full screen, survives HOME, Play
  reaches the game, Quit to launcher brings it back, Quit to hbmenu returns cleanly, and hbmenu stays up and starts
  another homebrew with no crash report.

### Q-S1-6: the Switch 1 parity pass (launcher, mods, save states, Quick Launch, focus park, applet mode) and the heavy-mod memory measurement

Status: **passed** (2026-12-18 and 19, in several sittings; results in `docs/NX_NOTES.md`, "Console results: Q-S1-5, Q-S1-6 and the
heavy-mod table"). Not run here: the world map (done since: Q-S1c-13 to Q-S1c-21) and the full set of 15 mods (Part G: the
last test before the release has it). (Queued 2026-12-17, S1b Task 9). **Precondition:** Q-S1-5 has passed. It runs from the same card as
Q-S1-5; if Q-S1-5 found problems, they are fixed first, each in its own commit, and the card is rebuilt.
- **Build (Claude, at queue time; heavy, run it alone):**
  `"$PY" builder/ff7nx_build.py --console switch1 --kit build/kit/kit-switch1-<V>.zip --ff7 "$FF7_INSTALL" --llvm "$FF7_NX_STORE/llvm/23.1.5" --out build/q-switch1`,
  where `<V>` is the fresh kit built for this card (at or after 39da59b (the 10 s-hitch fix and the exception-stack fix)). Expected:
  exit 0 and `stage: ... for switch1`. The fixed `--out` keeps the lift and compile cache.
- **Claude, at push time, after the builder stages the card:** seed `trace_movies = true` into the card's
  `game/FFNx.template.toml` (FFNx logs `prepare_movie:` only with it). Not into `game/FFNx.toml`: the launcher's Play
  writes `FFNx.toml` again from the template (`write_ffnx_toml`), so a seed there is lost. Set it back to `false` after
  the run.
- **Push (Claude, when Switch 1 FTP is up):**
  `"$PY" builder/ff7nx_build.py --push-only --out build/q-switch1 --ftp "$FF7NX_CONSOLE"`. Before each run, move
  `logs/nx.log`, `logs/ff7.log`, `logs/FFNx.log` and `logs/launcher.log` aside on the card (a new folder under
  `logs/`), and again between the parts marked "new logs", so each run's peak is its own. `FFNx.log` keeps only the
  latest start (pre-flight P5), so read it before the next start.
- **Zak's steps.** Do each step only once the previous one shows on screen. Start in handheld.
  - **Part A, the launcher.**
    1. Hold R on the donor title and start "FF7 Recomp NX". The screen is black for up to 15 s, then the launcher
       shows. Press nothing while it is black.
    2. **Get mods:** press Install on a small data mod from the catalog. While it downloads, the page shows its
       progress; docking and HOME are safe then. Every newly installed mod arrives switched ON.
       **Heavy mods:** in Get mods, find Echo-S and press Install, then Install a second heavy texture pack (Zak's
       choice, from the catalog). The page shows progress while each one downloads. These are large downloads,
       possibly several GB and many minutes over Wi-Fi. Docking and HOME are safe during the download; keep the
       console on the charger or docked so it doesn't sleep. Docking and HOME stay safe until you press Play in step 4.
       When the downloads have finished, open Mods: the list shows all three mods switched ON. To turn a mod on or
       off, press A on its row in Mods; the row's right side then reads On or Off. Turn Echo-S and the second pack
       OFF, keeping only the small catalog mod on, and check the list shows exactly that before step 4.
       Parts E and F turn the heavy mods on one at a time.
       If a heavy pack isn't in the catalog, copy it into the card's `/ff7-recomp-nx/mods/` folder by hand instead
       (the Mods tab lists it). A failed or stalled download is itself a result: note what the page showed.
    3. **Settings:** turn on "Show the frame-rate counter"; set Rumble to Strong; set Start -> Quick Launch on;
       confirm again that there is no 120 FPS row.
    4. Press Play. The screen is black for up to 2 minutes (the shaders compile on the first start): press nothing,
       and don't dock or press HOME until the title shows.
  - **Part B, the game.** Docking and HOME are safe once you are walking in the field.
    1. Load a save or start a new game. Walk a field for 2 minutes.
    2. Fight a battle and feel the rumble.
    3. Watch a movie: the reactor bombing, or any FMV.
    4. **Focus park:** with music playing in the field, press HOME, wait 10 s, and come back. The music resumes.
    5. **Save state:** Quick menu -> Save state, then Load state. While the quick menu is open the game stays still
       (music paused). Then Quit to launcher: the screen is black for up to 15 s, then the launcher shows. Press
       nothing while it is black.
    6. From the launcher: Play, then Continue (black screen as in Part A step 4, shorter now; press nothing, no dock
       or HOME until the game shows). Load the save state again.
    7. **World map (Q-S1-4's open step):** if Zak has a world-map save by now, load it and walk the world map for
       2 minutes. If there is none, say so.
    8. Quick menu -> Quit to hbmenu: the screen is black for a few seconds, then hbmenu shows; docking and HOME are
       safe once hbmenu shows.
  - **Part C, Quick Launch.**
    1. Start "FF7 Recomp NX" from hbmenu (hold R on the donor title). The launcher may flash for a moment, then the
       game starts by itself: the screen is black until the title shows (up to 15 s for the launcher, then the
       game's usual black). Press nothing, and don't dock or press HOME until the title or a field shows.
    2. Quit to launcher: the screen is black for up to 15 s, then the launcher stays (it does not start the game
       again). Press nothing while it is black; docking and HOME are safe once the launcher shows.
    3. (Dropped 2026-12-19: holding B at start. Horizon does not report a button that is already held when the program
       sets up its controllers, so it could not work, and it was not discoverable.) **Covered by Q-S1c-1 step 1**
       (2026-12-19: a one-shot test crash, `config/test_crash_once.txt`, makes the crashed run). The failsafe is the crash check,
       tested by a future console run: after a game run that ended in a crash (the run marker `logs/running` is left
       behind), the next start from hbmenu skips Quick Launch, shows the toast `Quick Launch was skipped because the
       game didn't close properly last time.`, and logs `Quick Launch: skipped: the last game run did not end cleanly`.
       A clean Quit, Quit to launcher or Quit to hbmenu leaves Quick Launch on. Turn Quick Launch off, and Exit.
  - **Part D, applet mode** (M2-R29).
    1. From the HOME menu, open the Album. hbmenu opens; start "FF7 Recomp NX". The screen stays on hbmenu for a
       moment, then a plain text screen replaces it (no game and no launcher load). Its header is `ff7-recomp-nx` and
       its footer is `Press A, B or + to exit.` Press nothing until the text shows; HOME is safe once it shows.
    2. The text screen says `Launch ff7-recomp-nx by holding R while starting a game (title takeover). Applet mode
       does not have enough memory.` A, B or + dismisses the screen: press A, back to hbmenu. Press HOME to close the Album.
  - **Part E, heavy mod 1: Echo-S** (new logs).
    1. Start "FF7 Recomp NX" (hold R on the donor title). In Mods, turn Echo-S on and make sure the catalog mod and the second pack are off.
    2. Press Play. The first start with a new mod set takes longer, up to 3 minutes of black screen while the mod's
       files are read: press nothing, and don't dock or press HOME until the title shows.
    3. Load a save that is in a field with voiced scenes, or start a new game and play to the first voiced scene.
       Play for 10 minutes: a field walk, two scene changes, a battle and a movie. Stay in handheld for the first 5
       minutes, then dock for the last 5. Docking is safe once you are walking in the field, not during a black
       screen.
    4. If the game stops with an error message, note the message and press A. The launcher comes back; that is a
       result, not a failure of the pass. Otherwise, Quick menu -> Quit to launcher.
  - **Part F, heavy mod 2: the second heavy texture pack (Zak's choice)** (new logs).
    1. In Mods, turn the second pack on and make sure Echo-S and the catalog mod are off. Press Play. The black screen can last up to 3
       minutes: press nothing, and don't dock or press HOME until the title shows.
    2. Play the same 10 minutes as in Part E (handheld first, then docked), choosing fields and a battle the pack
       retextures. End with Quick menu -> Quit to launcher: black for up to 15 s, press nothing, then the launcher
       shows.
    3. (new logs) Then, in Mods, turn Echo-S back on, so Echo-S and the second pack are both on and the small catalog
       mod is off. Play, and walk one field for 2 minutes. Same black-screen
       rule. Claude cannot move the logs aside between these two runs (the game is running), so it splits this run's
       lines out of `nx.log` at its `==== nx boot ====` marker.
    4. As in Part E, an error message is a result: note it and press A. Otherwise, Quick menu -> Quit to hbmenu.
- **What Claude reads (exact strings, checked against `src/` on 2026-12-17):**
  - `launcher.log`, and `nx.log`'s `nx: launcher: ...` lines (split at the `==== nx boot ====` markers);
  - the heavy-mod downloads, in `launcher.log`: `launcher: queue: <id> <phase>` lines (`Starting`, then the progress
    phases, `Installing`, `Installed`; or `Paused`, `Waiting`, `Failed`, `Cancelled`), `launcher: queue: <mod name>:
    <error>` for a failure, `launcher: fetch <tag>: HTTP <code> from <bytes>`, `launcher: install <name>: <error>`,
    `launcher: un7z: N block(s), unpacks to N MB, largest dictionary N MB` (and `un7z: ended at block N of N`), and
    `launcher: queue: restored <id> (resume from N)` after a restart. A failed or stalled multi-GB download on
    Switch 1 is a result to record (Task 10), not a pass failure;
  - the Quick Launch lines: `nx: launcher: Quick Launch: Play (a start from the homebrew menu)`,
    `nx: launcher: Quick Launch: not this start (back from the game)` and, after a crashed run,
    `nx: launcher: Quick Launch: skipped: the last game run did not end cleanly (<what showed it>)` (the run marker
    was still there; nx.log's boot line says `previous run did NOT exit cleanly`);
  - the focus park (Part B step 4): `nx: in the background (HOME menu or sleep): game paused`, then
    `nx: back in focus: game resumed` (a quick menu open at the time logs `nx: back in focus: the quick menu still
    holds the game; ...` instead). Both are a pass if the music resumes. If the OS suspended the process outright,
    there are no such lines: the log shows the gap in its timestamps and `nx: frames: ...` windows instead, and
    Zak's note on the music decides;
  - the movie passes with either: a `prepare_movie: <name>; <codec>/<audio codec> WxH ...` line for the FMV (needs
    `trace_movies = true`, seeded at push time); or no `[ffnx] movie <name> skipped: built without FFmpeg` line
    together with Zak's note that the movie played;
  - the rumble lines: `nx: rumble: HD rumble on ...`, `nx: rumble: N vibration device(s) for pad id ...`, any
    `nx: rumble: vibration call ... failed`, and the game's `[rumble] strong` and `[rumble] party|enemy ...` lines;
  - `[quickmenu] save state: slot N (asked for; ...)` and both `[quickmenu] load state: slot N (asked for; ...)` lines,
    and `[quickmenu] paused (mode N ...)` while the menu is open (Part B step 5);
  - the clean exits: `nx: exit target requested: ...`, then `nx: exit: all N thread(s) made have ended ... -> return
    to hbloader`, and the next boot's `==== nx boot ==== (clock N; previous run exited cleanly ...)`;
  - the applet-mode refusal: `nx: launch check: applet type N, SystemResourceSizeTotal ...` (N is not 0) and
    `nx: FATAL: Launch ff7-recomp-nx by holding R while starting a game (title takeover). Applet mode does not have
    enough memory.`, then `nx: console message dismissed`;
  - for each run (Parts B, E, F and F's combined run), the memory headroom:
    - for F's combined run, only the lines after its `==== nx boot ====` marker count;
    - the lowest `free` in the ten-second `nx: heap total N MB, free N MB (newlib mallinfo)` lines, the heap peak;
    - `nx: guest window blocks (before release): N block(s), N MB mapped of the N MB window ...` and
      `nx: guest window before release: process memory used N MB of N MB ...`, the guest window's peak (it only grows);
    - any GPU or texture memory line FFNx or bgfx logs. None is known on Switch 1 today; if there is none, say so;
    - any out-of-memory line, with the budget it names: `nx: FATAL: ...` lines, the error screen's text, and
      `guest heap exhausted` or `guest static block full` messages (none carry a budget today; the pass records the
      wording as it is);
  - the frame-rate counter's readings (Zak reads them off the screen, docked and handheld) and the
    `nx: frames: mode N n N p50 ... max ... >25ms N` lines, with `python3 tools/nx/frame_report.py` as in Q-S1-4;
  - the 10 s hitch (fixed in f19965a): with catch-up on (the default), no frame of 60 ms or more in steady mode 0/1
    windows (n ≥ 295), read with `python3 tools/nx/frame_report.py` or the `nx: frames:` lines;
  - no new `logs/crash.txt`.
- **Pass:** the launcher, mods, save states, Quick Launch and focus park work as on Switch 2, applet mode is refused with
  the message, and the two heavy mods either run (with their memory numbers recorded) or end in the error dialog with
  the budget logged. Task 10 reads these logs for the heavy-mod table.

### Q-S1-4: frame times on Switch 1 (M3-R2's bar: under 1% of frames over 25 ms, movie windows left out)

Status: **done** (2026-12-17; the world map was measured later, in Q-S1c-13 to Q-S1c-21. Queued 2026-12-16, S1a Task 6).
- **Launch A** (scale 2) is in `logs/q-s1-4a/`. Zak started a new game and played fields and battles docked, then
  undocked; the end ran at 3x speed.
- **Launch B** (scale 1, docked) is in `logs/q-s1-4b/`.
- **Both launches' first try** crashed at the Play relaunch with 2345-0038: the time-service leak below.
- **The results** are in NX_NOTES "Switch 1 (S1a)":
  - docked field and battle pass at scale 1;
  - at scale 2 docked, field fails at 1.49%, about half of it movie edges (0.78% without them), and battle passes;
  - one stall of about 75 ms every 10 s: the game thread's stderr writes, confirmed in the catch-up path by the
    `catchup=off` run (2026-12-17, `logs/hitch-off/`) and fixed in f19965a (ff7.log's stdio is buffered). The console
    check rides on Q-S1-5 and Q-S1-6 (their "What Claude reads").
- **The world map is not covered** (no save there). That step stays open and rides on Q-S1-6's card: after Q-S1-6
  Part B, if Zak has a world-map save by then, load it, walk the world map for 2 minutes, then Quick menu -> Quit to
  hbmenu. Claude cuts that segment as in "What Claude reads" below. The rest of the entry is kept as it ran.

Original status: it runs after Q-S1-3 passes (the game must start, show the title screen and survive a dock change
first). Unmodded Switch 1 at stock clocks: before the run Zak checks that sys-clk (or any overclock tool) is not
raising the donor title's clocks; the `nx: clocks` line in nx.log then shows what the run saw.
- **Build:** `FF7NX_LAUNCHER=stub bash tools/nx/build_switch1.sh --game` at the commit that queued this entry (it adds
  the `nx: clocks cpu N MHz gpu N MHz emc N MHz (clkrst rc 0x..)` line after the first frame window).
- **Card (Claude, before Zak; Switch 1 FTP `<console-ip>:5000` up):** stage with `"$PY" tools/nx/stage_sd.py stage
  --console switch1 "$FF7_INSTALL" build/nx1-stage` and push it with `"$PY" tools/nx/stage_sd.py push build/nx1-stage`;
  `internal_resolution_scale = 2` in `FFNx.toml` for launch A. Note the size of `logs/nx.log` so only this run's lines are read.
- **Launch A (scale 2), Zak's steps.** Do each step only once the previous one shows on screen. After Play the screen
  can stay black for up to 2 minutes while the game and FFNx start (the pipeline cache is warm after Q-S1-3, so it
  is usually shorter); loads can pause the picture; press nothing then. Start docked, and do not dock, undock or press
  HOME except where a step says so.
  1. Hold R on the donor title and start "FF7 Recomp NX"; the stub screen's A (Play) starts the game; wait for the
     title screen.
  2. Load a save (Continue) to a free-roam field (Sector 1 after the reactor, or any field where you can walk).
  3. Walk around that field for 2 minutes without opening menus.
  4. If a save that reached the world map is on the card: load it and run on the world map for 2 minutes. If there is
     none, say so; Claude notes the world map as not covered.
  5. Fight two battles (any random battle; let each end on the victory screen).
  6. Undock (the picture goes to 1280x720 and may pause for a moment; wait until it moves again). Walk a field for 1 minute,
     then fight one battle.
  7. Quick menu (hold Minus, press Plus) -> Quit to hbmenu. (The next launch needs the FFNx.toml change below, so
     tell Claude the run is done and leave the console on hbmenu.)
- **FTP up (Claude):** pull `logs/nx.log` and copy it aside, set `internal_resolution_scale = 1` in `FFNx.toml` on the
  card, and say when it is done.
- **Launch B (scale 1), Zak's steps.** Docked from the start (dock it before launching, and leave it).
  1. Start "FF7 Recomp NX" as before; wait for the title screen; Continue to the same field as launch A.
  2. Walk that field for 2 minutes.
  3. Fight one battle.
  4. Quick menu -> Quit to hbmenu.
- **What Claude reads:**
  - nx.log: the `nx: clocks` line (stock values, or the rc if the read failed); `nx: window ... (docked)` and
    `(handheld)` lines and the `nx: frames: mode N` lines. Claude cuts each segment at the dock line and the mode
    changes: `python3 tools/nx/frame_report.py <nx.log> --from '<line re>' --to '<line re>'`, once per segment (field
    docked, world map, battles, field undocked, battle undocked, then launch B's field and battle);
  - per segment and mode: windows, frames, p50, p99, max, the % over 25 ms raw and with the 15 fps movie windows left
    out, PASS or FAIL against under 1%. A scale-2 FAIL with a scale-1 PASS is the answer to "does Switch 1 hold 60 fps
    only at 1x"; both failing sends the work to the GPU/CPU split (Task 7 onward).

- **Time-service leak re-check (added 2026-12-17; rides on this card or the next one).** On 2026-12-17 the 4th NRO
  start in one hbloader session (stub, game, Quit to hbmenu, stub) crashed in libnx's `__appInit`: Result 0x4D59
  (2345-0038, `LibnxError_InitFail_Time`). Cause: `user_clock()` in `src/nx/nx_log.c` called `timeInitialize()`
  without `timeExit()`, so each start left time sessions open in hbloader. Fixed: the clock read now closes what it
  opens. The check is 5 NRO starts in a row from one hbloader session, no crash. Zak's steps, each only once the
  previous one shows on screen:
  1. Start from hbmenu without relaunching hbmenu in between (do not reboot or restart hbloader first). Open
     "FF7 Recomp NX"; the stub screen shows its Play prompt.
  2. Press A (Play). The screen can stay black up to 2 minutes while the game starts; press nothing, do not dock and
     do not press HOME. Wait for the title screen.
  3. Quick menu (hold Minus, press Plus) -> Quit to hbmenu. Wait until the hbmenu grid shows; it is then safe to
     press HOME or dock.
  4. Repeat steps 1 to 3 two more times (three rounds, stub + game each, so 6 NRO starts counting the relaunch).
  How a failure looks: at step 1 or 2 the leak shows as an error screen ("An error has occurred", code 2345-0038, or
  a crash report) instead of the stub screen or the game's black-then-title picture, usually on the 4th start. If it
  shows, stop; the next try works only because the crash restarted hbloader. A black screen under 2 minutes after
  Play is normal, not a failure. At step 3 a failure is hbmenu not coming back (a black screen that stays, or the
  console returning to the Home menu).
  Pass: all three rounds reach the stub screen and the title screen, hbmenu comes back each time, and no error
  screen or crash report appears.
  **Result: passed** (card 3, 2026-12-17, `logs/card3/`): 3 rounds plus the bring-up, 7 boots in one hbloader
  session. Every boot logged "previous run exited cleanly", and `atmosphere/crash_reports` had no new entry (its
  listing matched the one taken before the card). Claude read `logs/nx.log` for the signal: one
  `==== nx boot ==== (clock N; ...)` line per start. The plan expected 6; the card had 7 (the three rounds' 6 plus
  the bring-up's), and no error screen. The clock value was not part of the check.

### Q-S1-3: the game on Switch 1 (OpenGL ES on switch-mesa, the stub launcher)

Status: **passed on attempt 3** (Zak, 2026-12-17, build g5c1ea61, logs in `logs/q-s1-run3/`). Handheld, stock clocks
(cpu 1020, gpu 307, emc 1331 MHz).
- **The run:** credits, title, new game, the first battle, a save state saved and loaded, then Quit to hbmenu, with
  no crash.
- **The log:** bgfx's render thread `stack 8192 KB`; `ffnx: bgfx renderer OpenGL ES 3.1 (no fallback), 1280x720`;
  12 threads made and all closed; `nv service closed` at the gpu teardown; the heap restored to 3184 MB.
- **hbmenu** was fine afterwards.

It ran after Q-S1-2 (the bring-up proves EGL, the heap-backed guest window and the dock changes first; if Q-S1-2
fails, fix that before this run).

Attempt 1 (2026-12-16): the stub launcher refused Play, "Missing game file: ...FFNx.flat.vk.vert" (the Switch 1 game
asked for Vulkan's shader set); fixed by 96d0cd1. Attempt 2 (2026-12-16, logs in `logs/q-s1-23/`): Play started the
game, `ffnx: bgfx renderer OpenGL ES 3.1 (no fallback)`, then a data abort (esr 0x92000047, a write) in Mesa's
`_mesa_glsl_parse` < `_mesa_glsl_compile_shader` on bgfx's render thread (nx.log's thread 3, `stack 128 KB`): libnx's
pthread_create gives a thread without a stack size 128 KB, and Mesa's GLSL compiler on FFNx's shaders overran it.
Fixed by the commit "nx: bgfx's render thread gets an 8 MB stack on Switch 1 (Mesa compiles GLSL on it)"
(`patches/bgfx/nx-0004-nx-gles-render-thread-stack.patch`; a render thread that cannot be made is logged and shown
with the graphics error screen through `nx_fatal`, not a hang).
- **Build:** `bash tools/build_ffmpeg_nx.sh --switch1` (once), then `FF7NX_LAUNCHER=stub bash tools/nx/build_switch1.sh
  --game` on the `switch1` branch at the commit that queued this entry: `build/nx1-game/ff7-recomp-nx.nro` (libnx 4.12,
  A57 code, FFNx on bgfx OpenGL ES 3.1 with switch-mesa's EGL linked statically, FFmpeg from `build/ffmpeg-switch1`,
  the stub launcher; the ELF's `ldadd`/`cas`/`swp`/`ldapr` scan is in the task's report).
- **Card (Claude, before Zak; Switch 1 FTP `<console-ip>:5000` up):** stage with
  `"$PY" tools/nx/stage_sd.py stage --console switch1 "$FF7_INSTALL" build/nx1-stage` (FFNx.toml seeded with
  `renderer_backend = 1`, the `*.gles.*` shader set) and push it with `"$PY" tools/nx/stage_sd.py push build/nx1-stage`
  (FF7NX_CONSOLE from `tools/env.local.sh`): the NRO goes to `sdmc:/switch/ff7-recomp-nx/ff7-recomp-nx.nro`, beside
  Q-S1-2's `/switch/ff7nx-bringup/` folder, which stays. Note the sizes of `logs/nx.log` and `logs/ff7.log` (or move them aside),
  so only this run's lines are read; no `FF7_GUEST_BACKEND` in `config/env.txt`.
- **Zak's steps (one launch).** Do each step only once the previous one shows on screen. After Play the screen can
  stay black while the game and FFNx start (the first run compiles its shaders: allow up to 2 minutes before calling
  it a hang), and loads can pause the picture; press nothing then. Don't dock, undock or press HOME before step 6.
  1. Hold R on the donor title and start "FF7 Recomp NX"; the stub screen's A (Play) starts the game.
  2. The credits and the title screen, with music.
  3. New game.
  4. Walk the reactor to the first battle and fight it.
  5. Quick menu (hold Minus, press Plus) → Save state, then Load state.
  6. Undock, then dock again once.
  7. Quick menu → Quit to hbmenu.
- **What Claude reads:**
  - ff7.log: `[ff7] start: first frame, screen ... after N ms` and the title screen's, `[ffnx-android] pipeline cache:
    ... (N kept; build nx-mesa-gles-<VERSION>)`, `[quickmenu] save state` and the load, the guest window's
    `[guest_mem/nx] backend heap ...` at start and at exit `heap backend release: ... unmapped` and `the heap is back to
    N MB`;
  - nx.log: `ffnx: bgfx renderer OpenGL ES (no fallback), WxH` (or the `ffnx: FATAL` line with bgfx's OpenGL ES
    trace), bgfx's render thread `nx: thread N made: ... stack 8192 KB, priority 0x3b` (attempt 2's crash), `nx: window 1280x720 (handheld)` / `1920x1080 (docked)` at start and with each dock change, the
    `nx: frames:` lines per game mode, the heap lines and the heap restore at exit, and `exit (logs closed, marker
    removed)`, with no new `logs/crash.txt`; at Quit to hbmenu, after `[ffnx] teardown: cleanup done`, the
    `nx: gpu teardown (game):` lines (nv open or closed, the heap walks, `nvExit xN`), and from Zak that **hbmenu came
    back** (no new nx-hbmenu crash report, Q-S1-2 run 2);
  - `game/FFNx.log`: the renderer lines (`OpenGL ES`) and any GL or shader error (a shader switch-mesa refuses names
    itself: `Failed to compile shader`); a fix goes in a new `patches/ffnx/nx-NNNN-*.patch` or
    `src/ffnx_port/shader_gles*.cpp`, never `external/` alone.

### Q-S1-2: the Switch 1 bring-up (OpenGL ES on switch-mesa, the heap-backed guest window, dock changes)

Status: **passed on run 4** (Zak, 2026-12-17, card 3, bring-up g18f9780, logs in `logs/card3/`, the last boot).
- **`[check] summary: 66 PASS, 0 FAIL`**, then `[check] PASS guest window released`.
- **`[check] PASS still locked at exit: 0 block(s)`**: the thread fix is proven.
- **hbmenu** stayed up, with no new crash report.
- **One constant 1 MB host hole** is in the stack region, at the same address in every boot of the session from its
  first boot. It is pre-existing in hbloader's process, not ours: its size and type match the main-thread stack. It
  does not grow. Run 3's 132 KB thread-mirror hole is gone.

It needs Q-S1-1's findings only (done), so it runs on its own.

Run 1 (2026-12-16, logs in `logs/q-s1-2/`): **crashed** on the first frame of the colour loop (t+67 s, a data abort,
far 0x0, in bgfx's `RendererContextGL::submit`). What passed before it: the heap backend (1728 MB reserved, 2 host holes
skipped, 1 GB committed, fresh pages zero, both pattern verifies), `bgfx::init` on OpenGL ES 3.1 (GL_RENDERER NV120,
Mesa 20.1), the 1280x720 window check, audren. Root cause: bgfx's `embedded_shader.h` has no ESSL for
`BX_PLATFORM_NX`, so the clear quad's programs were never made and the first touched view read program 0 from an
arena never allocated. Fixed by the commit "nx: bgfx's embedded OpenGL ES shaders on Switch 1 (the clear quad); the
bring-up checks them and shows its network phase" (`BGFX_PLATFORM_SUPPORTS_ESSL=1` on nx-gles; the bring-up now
FAILs, then stops, if the clear quad has no programs). The dock and HOME presses fell inside the 63 s network checks,
which block the loop with nothing on screen (R20): the screen is now pink for that phase, and the steps below wait for
the colours. Two of the five HTTPS checks (`untrusted`, `wronghost`) timed out (curl 28) in place of being refused.

Run 2 (2026-12-16, logs in `logs/q-s1-23/`): **64 PASS, 0 FAIL**, the dock changes, HOME, pad and tone included, and a
clean exit at Plus (guest window released, heap restored to 3184 MB, `nx: exit (logs closed, marker removed)`); then
**hbmenu crashed** (a data abort in nx-hbmenu at 0x7769727000, page aligned, inside the heap this NRO had: 0x7769000000).
Hypothesis: switch-mesa leaves libnx's nv service open after `eglTerminate`, and nvInitialize's 8 MB transfer memory
(heap pages with no permission, borrowed, while it lives) outlives the NRO in hbloader's process. Run 3 checks and
fixes it on the way out: after `bgfx::shutdown`, `src/nx/nx_gpu_teardown.c` logs whether nv is still open, walks the
heap region for blocks that are not plain heap, closes nv (`nvExit` until its refcount is 0) and walks again
(commit "nx: close the nv service switch-mesa leaves open, after the renderer's shutdown (hbmenu crashed after the
bring-up)"). The steps are the same; only the exit changed.

Run 3 (2026-12-17, Switch 1 OLED, logs in `logs/q-s1-run3/`): **56 PASS, 0 FAIL**, a clean exit (guest window
released, heap restored to 3184 MB); then **hbmenu crashed again**: a data abort at 0x798b127000 (`crash-1250.log`, pc
in nx-hbmenu). **Run 2's hypothesis is disproven:** the GPU teardown logged the nv service already closed. Its heap
walk named the culprit: [0x798b127000, +0x21000), borrowed, perm 0, starts exactly at the crash address (run 2's fault
was at the same heap offset). 0x21000 is a default 128 KB libnx thread stack: the bring-up's detach check detached a
`std::thread` and nothing ever closed it (the bring-up's `pthread_detach` hook only returns 0; libnx's `threadCreate`
leaves the stack's heap pages borrowed until `threadClose`, and nothing is closed when an NRO returns), so hbmenu,
loaded into the same heap, faulted on its stack. The other blocks were accounted for: the 7 MB block at the heap's
start is hbloader's mapping of the bring-up's own NRO image (0x651000 + 0xafb18 rounded, below the heap hbloader
handed over); the 8 KB device block, the 0x25000 block and the second 0x21000 block are the audio output's mempool,
audren's work buffer and the feeder's stack (closed by the audio close). Fixed by the commit "nx: the bring-up closes
every thread it makes (an unclosed detached std::thread's stack crashed hbmenu, Q-S1-2 run 3); a still-locked check
before main returns": the detach check waits for both detached threads to end, reaps them the way the game's pump
does (`pthread_join`) and checks each stack's heap is plain again and its mirror unmapped; core threads a timeout left
running are closed at the exit; the audio is closed before the exit check; and a new `[check] ... still locked at
exit` walks the heap before main returns and lists every block of the bring-up's own heap that is not plain heap (it
must list none). The steps are the same as run 3's.
- **Build:** `bash tools/nx/build_switch1.sh --bringup --out build/nx1-bringup-t2` on the `switch1` branch at the
  commit that queued run 4: `build/nx1-bringup-t2/ff7nx-bringup.nro` (libnx 4.12, A57 code, bgfx OpenGL ES 3.1 on
  switch-mesa's EGL, linked statically; the ELF's `ldadd`/`cas`/`swp`/`ldapr` scan is in the task's report).
  `build/nx1-bringup` keeps run 3's build.
- **Card (Claude, before Zak; Switch 1 FTP `<console-ip>:5000` up):** upload `build/nx1-bringup-t2/ff7nx-bringup.nro`
  as `sdmc:/switch/ff7nx-bringup/ff7nx-bringup.nro` (the same path as before); note the sizes of
  `/ff7-recomp-nx/logs/nx.log` and `/ff7-recomp-nx/logs/ff7.log` (or move them aside), so only this run's lines are
  read; list the existing `atmosphere/crash_reports` entries, so "no new entry" can be judged; no `FF7_GUEST_BACKEND` in `config/env.txt` (the title's SystemResourceSize 0 picks the heap backend by itself).
- **Zak's steps (one launch):**
  1. Hold R on the donor title (the title takeover) and start "ff7-recomp-nx bring-up". It first checks memory and
     the network: the memory checks run for the first 2-3 s and the screen is **not pink yet** (press nothing); then the pink appears
     and the screen is **pink and still** for up to 2.5 minutes (usually under a minute). Press nothing,
     don't dock or undock, and don't press HOME while it is pink: those wait until it ends. When the screen starts
     cycling through colours (purple, yellow, teal, orange, grey, one a second), leave it 10 s.
  2. With the colours cycling (not while it is pink), undock, then dock again: the picture fills the screen each time
     (no black border, no stretched corner) and goes on cycling colours. Docking and undocking are safe from here on.
  3. With the colours cycling, press HOME: the HOME menu shows. Wait 5 s, and come back: the colours cycle again.
  4. With the colours cycling, press A, B, X and Y (the screen turns red, green, blue, white while each is held), hold
     Y for the tone, then press Plus. The screen goes black for a second or two (the exit checks), then hbmenu's list
     appears. Don't press HOME, dock or undock until hbmenu's list shows. Then scroll hbmenu's list for 10 s: it must
     stay up (no crash screen); after that HOME and docking are safe again. If a crash screen appears instead, take a
     photo of it, then dismiss it.
  - After a fatal or error screen in the bring-up, hbmenu may still crash: that is the known fatal-path limit, not
    this bug.
- **What Claude reads:**
  - nx.log: every `[check]` line, the summary, and the guest window's release `[check] ... guest window released`;
  - the guest window (Task 4b): `bringup: guest_mem_init(0x80000000, 0) ... backend heap ... window 1728 MB granted`,
    `[check] PASS heap backend: window 1728 MB granted` and `... window base ... is 2 MB aligned`, the
    `bringup: host hole guest [...]` lines (expect 0 host holes at guest_mem_init; a 132 KB host hole means a
    thread-stack mirror leaked: run 3 had one, the leaked std::thread) and the `mem step ... skipped: it holds a host hole` lines, the commit
    `[check]` lines (the commit target, `MB committed of the`, freshly committed memory reads zero, the two pattern
    verifies, `guest_mem_committed`, `svcQueryMemory sees`) and the release `[check]`; in ff7.log the
    `[guest_mem/nx] backend heap (SystemResourceSizeTotal 0 MB)` line, `heap backend: reserved [...]`, its
    `heap backend: host hole guest` lines (expect 0 at guest_mem_init; a 132 KB hole means a thread-stack mirror
    leaked), the heap-size lines (`heap backend: the kernel heap is N MB ... before the
    first commit`, `heap backend release: ... unmapped`, `the heap is back to N MB`) and nx.log's heap restore;
  - the renderer: `bgfx::init(OpenGL ES, no fallback, ...)`, the `[check] PASS bgfx::init` line,
    `[check] INFO GL_VENDOR '...', GL_RENDERER '...', GL_VERSION '...'`, `[check] PASS bgfx's embedded OpenGL ES
    shaders: N program(s) ...` (run 1's crash), the `frames presented` check, and the `bgfx OpenGL ES trace` (EGL's
    config and extensions; on a failure, the reason);
  - the display: `nx: window 1280x720 (handheld)` or `nx: window 1920x1080 (docked)` at start and after each dock
    change (with `nwindowSetDimensions rc`), `nx: display WxH`, `display size change #N`, `bgfx::reset ... -> WxH`
    and `[check] PASS after bgfx::reset: the window is WxH ..., the backbuffer WxH` for each change;
  - the audren tone check (`the audren feeder pulls about 48000 frames a second`) and the `tone on`/`tone off` lines;
  - focus: `focus park #1` and `focus resume #1` (the HOME visit), and any loop-gap lines;
  - the pad `[check]` lines for A, B, X, Y, the `network checks: the screen stays pink` line and the HTTPS (`tls`)
    `[check]` lines;
  - the detached threads (run 3's leak): `bringup: detach std::thread: ...` and `bringup: detach pthread: ...` (each
    `ended`, `the end alone left the stack locked`, `reaped by pthread_join`, `now the stack's heap is plain and the
    mirror unmapped`), `[check] PASS detach: std::thread detach returned, pthread_detach rc 0, both ran 1/1` and
    `[check] PASS detach: both detached threads ended and their stacks were released`;
  - the exit (runs 2 and 3's hbmenu crash): after `bringup: bgfx::shutdown done`, the `nx: gpu teardown (bringup):`
    lines (`nv service closed`, the `heap walk before` blocks: no 0x21000 borrowed block other than the audio feeder's
    in the 'heap walk before' lines (offsets shift: the t2 image is 0x703000); the `[check] ... still locked at exit`
    line is the verdict; the audio's three blocks are still there at that point), `bringup: audio output closed before the exit
    check`, then **`[check] PASS still locked at exit: 0 block(s), 0 KB, not plain heap in this NRO's heap [...]`**
    (outside it: 1 below, hbloader's mapping of the NRO image, about 7 MB, and the guest window's sources above, which
    its atexit release unmaps), and `core test threads still open: 0`. A FAIL there lists each locked block on a
    `bringup: still locked at exit: [0x..., +0x...) type ... attr ... perm ...` line: that is what hbmenu would fault
    on. Then `nx: exit (logs closed, marker removed)`; and from Zak, that **hbmenu came back** and stayed up (no new
    `atmosphere/crash_reports` entry for nx-hbmenu or hbloader).

### Q-S1-G1: the heap backend on Switch 2 (release gate before the switch1 branch is rebased onto nx)

Status: **passed** (2026-12-23, the bring-up of 2449998 on a Switch 2, `FF7_GUEST_BACKEND=heap`): 1,728 MB granted, 1,024 MB
committed and verified, released to 0 MB, the heap restored, a clean exit. One `[check] FAIL`, the check's own fault: `still locked at
exit: not walked: ... own heap [0x4d10200000, 0x4d10200000)`. libounce's malloc takes the whole of newlib's fake heap at its first use
and leaves its two bounds equal, so the check found no heap to look at. It now asks `nx_heap_own` (the range `__libnx_initheap`
handed over); the game's own walk at the GPU teardown is Switch 1's only and never used those bounds. The next Switch 2
bring-up shows the check's answer.
Was: **open** (queued 2026-12-16, S1a ruling R17). **A gate:** it must pass before the `switch1` branch is rebased
onto `nx`. Task 4b changed what Switch 2 does with a title that has no system resource memory: it takes the heap
backend in place of the hold-R refusal, and the heap backend has never run on Switch 2. If it fails, the fix is to
keep the refusal under `__SWITCH2__`.
- **Build:** `bash tools/nx/build_switch2.sh --bringup` on the `switch1` branch: `build/nx-bringup/ff7nx-bringup.nro`.
- **Card (Claude, before Zak; FTP `$FF7NX_CONSOLE` up):** upload it as `sdmc:/switch/ff7nx-bringup/ff7nx-bringup.nro`;
  note the sizes of `logs/nx.log` and `logs/ff7.log`. Either take over a title whose SystemResourceSize is 0 (none
  known on Switch 2 yet), or add `FF7_GUEST_BACKEND=heap` to `config/env.txt` for the run on the usual donor title
  (and take it out afterwards).
- **Zak's steps:** hold R on the donor title, start "ff7-recomp-nx bring-up", wait while the screen is pink and still
  (the network checks), then once the colours cycle leave it 10 s and press Plus. The console
  returns to hbmenu, and HOME works from there (close hbmenu's title from HOME: no error).
- **What Claude reads:** ff7.log's `[guest_mem/nx] backend heap (SystemResourceSizeTotal N MB[, forced])`,
  `heap backend: reserved [...]` and its host hole lines, `heap backend: the kernel heap is N MB ... before the first
  commit`, and the release's `heap backend release: ... unmapped` and `the heap is back to N MB`; nx.log's
  `[check] PASS heap backend: window 1728 MB granted`, the commit `[check]` lines (fresh pages read zero, both
  pattern verifies, `svcQueryMemory sees`), `[check] PASS guest window released ... 0 MB still mapped`, the heap
  restore, `bringup done`, and `exit (logs closed, marker removed)`; no new `logs/crash.txt`.
- **Added:** the Switch 2 bring-up now also carries the thread reap and the still-locked check. Read the
  `[check] ... still locked at exit` line. A FAIL there names its blocks, and it blocks the gate only if hbmenu then
  crashes.

### Q-S1-1: the memory probe on Switch 1

Status: **done** (Zak, 2026-12-16: six titles, two of them NRO forwarders; every one has SystemResourceSize 0; findings
in `docs/NX_NOTES.md`, "Memory spike", "Switch 1"). The probe now writes `memspike-<program id>.txt` per title. Build: `make -C tools/nx/memspike CONSOLE=switch1` (libnx 4.12.0, A57
code; the `ldadd`/`cas`/`swp`/`ldapr` scan of the ELF finds none). The NRO is uploaded to the Switch 1 card (FTP <console-ip>:5000
answered) as `sdmc:/switch/ff7-recomp-nx/ff7nx-memspike.nro`; nothing else on the card was touched.
1. Hold R on the donor title (the title takeover that hbmenu starts), and start "FF7NX memory probe".
2. Wait for "memspike done" on the screen, then press Plus.
3. If the log says SystemResourceSizeTotal 0, repeat once with one other game as the donor title.

Claude reads `/ff7-recomp-nx/logs/memspike.txt` over FTP (`ftp.py get`):
- TotalMemorySize, the heap the loader handed, Total - Used after the shrink, and the largest heap accepted (probe B search);
- A2's result and its microseconds per 32 MB;
- SystemResourceSizeTotal, and the `spike: stack region` and `spike: probe B` lines (design 6.6);
- the applet type (`appletGetAppletType`).

### Q-DBG-2: FF7_TRAIL, the crash flight recorder

Status: **steps 0-2 passed, step 3 running** (2026-12-17 00:08 UTC, logs `logs/q-dbg-2-r1/`). Zak, 2026-12-16: "We
have had enough unexplained crashes now to motivate me to really drill down to the cause."
- **Run 1 (steps 0-2):** the launcher wrote `FF7_DEBUG=1`; both game runs logged `debug mode on (FF7_DEBUG=1): watchdog
  on, trail on`; quit to hbmenu was `exit(0)`, `2 watcher thread(s) stopped after 7 ms`, all 35 threads ended, no
  trail.txt left on the card. Zak: "a slight hitch at the beginning of battles that I think is new, but otherwise no
  slowdowns". nx.log's battle frame windows: the first battle after the update opened with a 1092.6 ms frame and 17 + 7
  frames over 25 ms in the next two windows; the run's second battle, run 2's battle (the same as 0.1.0-rc2: 291 ms
  opening, then max 30 ms) and run 3's (one 233 ms frame) did not. The first Play logged `launcher: kit updated: caches
  cleared (77 MB)` (Clear it after updates): run 1's battles unpacked their mod files again. The shader cache was kept
  (same key, 53 entries, 7814 -> 8029 KiB). So the hitch is the one-time cache refill, not the trail; if it shows in
  later sessions, the next check is a run with `FF7_TRAIL=0` beside `FF7_DEBUG=1`. Not a release: it goes out with the next one (`docs/release/unreleased.md`).
- **Build:** kit `0.1.0-24-g503db0f` (FF7_TRAIL and Debug mode), built and pushed by the builder (`--out
  build/q-m4b-4-r5`, then `--push-only`) at 23:40 UTC 2026-12-16; the card's NRO 156524949 bytes, as built. env.txt
  then held `FF7_BATTLE30=0`, `FF7NX_PAD_LAYOUT=nintendo`; nx.log 1492338 bytes.
- **Card (Claude):** env.txt drops `FF7_WATCHDOG=1` (debug mode covers it); note nx.log's size.
- **Steps (Zak):**
  0. In the launcher, Settings > Troubleshooting > Debug mode: on.
  1. Play as usual: a few loads from the load menu (the window both load-time aborts were in), a field walk, a
     battle. Watch for anything slower than before (the trail writes `logs/trail.txt` five times a second).
  2. Quit to hbmenu from the quick menu.
  3. Keep playing on this build with Debug mode on until a crash, then start the launcher once and turn FTP on.
- **Log lines Claude reads:**
  - env.txt: `FF7_DEBUG=1` (the launcher wrote it at Play). ff7.log: `[ff7] debug mode on (FF7_DEBUG=1): watchdog
    on, trail on`, `[trail] FF7_TRAIL on: sdmc:/ff7-recomp-nx/logs/trail.txt every 200 ms`, `[watchdog]` lines; at step 2 `[ff7] teardown: 2
    watcher thread(s) stopped after N ms`, the exit back to hbloader, and no `logs/trail.txt` left.
  - The frame log (`nx: frames:`) against Q-DBG-1's: no new slow frames from the trail.
  - After a crash: `logs/trail.crash.txt`, named in nx.log and crash.txt's header (`its trail as trail.crash.txt`). It
    says which threads were in which scopes in the last 200 ms: the render thread inside a Vulkan call, the game thread
    in a texture or mod file, the feeder mixing, or every probed thread idle (Mesa's threads, unprobed).

### Q-DBG-1: the watchers stop at the exit; the crashed run's ff7.log is kept

Status: **passed** (run 2, 2026-12-16 22:01-22:03 UTC, kit 0.1.0-19-gfd52308; logs `logs/q-dbg-1-r2/`, nx.log after
byte 1442629). Not a release: it goes out with the next one (`docs/release/unreleased.md`).
- **Run 2:** every start logged `nx: guest window reservation (static initialisation): [guest_mem/nx] reserved [...]
  in the alias region [...] (1 blocks walked)`, the region moving with each new hbmenu process. Step 2's game closed
  from HOME was kept as ff7.closed.log (`8788 bytes; no crash report of this program`, crash.txt: `no error report`,
  its `[watchdog]` lines to the end), ff7.crash.log left as the 21:08 copy, and the launcher then started at once (the
  "cannot reserve" failure not seen again; its cause will be in nx.log if it is). Step 3: the launcher closed from
  HOME takes the close as an exit request (`exit request 1`) and exits cleanly, so there was no unclean end to keep
  (the step's expected "wrote no ff7.log" line was wrong); both kept logs unchanged.
Zak keeps `FF7_WATCHDOG=1` on his own card for crash hunting (the 2026-12-16 battle data abort, see Q-M4b-1); with
0.1.0 every Quit then ended at the HOME menu with no relaunch (the watcher thread never ended: `nx: exit: 1 thread(s)
still running -> svcExitProcess`).

**Run 1 (2026-12-16 evening, kit 0.1.0-14-gc11c119; logs `logs/q-dbg-1/`, `logs/q-dbg-1b/`, `logs/q-dbg-1c/`).**
- Step 1 **passed**: `[ff7] teardown: 1 watcher thread(s) stopped after 1 ms`, `nx: exit: all 14 thread(s) made have
  ended ... -> return to hbloader`, the launcher back in 1217 ms.
- Step 3's check was met by a real crash instead (Q-M4b-1, below): the next start logged `the crashed run's ff7.log
  kept as ff7.crash.log (8642 bytes)`, with the line in crash.txt's header.
- Step 2 **passed**: `exit: all 17 thread(s) made have ended`, `exit to hbmenu: Quit to hbmenu, no next load`.
- Step 4 did not run as written: the launcher had already pressed Play (20:59:08), so HOME then Close ended the game
  run. The next start (21:08) kept that run's log as ff7.crash.log, **replacing the real crash's copy** (saved in
  `logs/q-dbg-1/`): a HOME then Close and a crash looked the same. Now told apart by the error reports
  (`ff7.closed.log`, NX_NOTES "The crashed run's ff7.log").
- **Found: "cannot reserve the guest window (0x80000000 bytes) for the guest static block (rc -1)"** (error 3--0000)
  on both launches (20:59:37, 21:00:11) in the hbmenu process started after that close, from the usual host title
  (OoT; all 104 good starts in nx.log used it). Closing hbmenu and starting it again fixed it. The cause was not
  logged: guest_mem_horizon.c's reason went to stderr before main. Now captured (NX_NOTES "What the guest window's
  reservation said"); M4b-R21's known issue (HOME, then the next NRO load) may be the same thing.

- **Build (run 2):** the kit `build/kit/kit-switch2-0.1.0-19-gfd52308.zip` (`bash tools/nx/build_kit.sh` on the clean
  tree at fd52308; gate PASS), built by the builder (`--out build/q-m4b-4-r5`; the exit-path guard passes on its ELF),
  then `--push-only`. Card prep done: crash.txt moved to `logs/crash.qdbg1.txt`, nx.log 1442629 bytes before run 2.
- **Card (Claude, before Zak; FTP up):** env.txt keeps `FF7_WATCHDOG=1`; note nx.log's size; move any
  `logs/crash.txt` aside.
- **Steps (Zak):**
  1. Start the launcher: nothing to do but check it opens. Exit.
  2. Play, and in the game press HOME and Close the software. Start hbmenu again (hold R on the usual game) and
     start the launcher. If it says it could not start, start it once more, then close hbmenu from HOME and start it
     again.
  3. In the launcher (do not press Play), press HOME and Close the software. Start hbmenu and the launcher again, and
     Exit.
- **Log lines Claude reads:**
  - Every start: `nx: guest window reservation (static initialisation): [guest_mem/nx] reserved [0x...,0x...) in the
    alias region ... (N blocks walked)`.
  - Step 2's next start: `the crashed run's ff7.log kept as ff7.closed.log (N bytes; no crash report of this
    program)`, and `logs/ff7.crash.log` unchanged (still the 21:08 copy). A "could not start" leaves
    `[ffnx] guest_mem said: ...` and `[ffnx] at the failure: ...` in nx.log.
  - Step 3's next start: `nx: the crashed run wrote no ff7.log of its own ...`; ff7.crash.log and ff7.closed.log
    unchanged.

### Q-REL-6: 0.2.0, the final test on both consoles after the rebase (the tester's own 15 mods)

Status: **passed** (2026-12-24, handheld; kit 0.1.1-224, then 0.1.1-233 for what is marked (b)).
**Not tested: docked.** The tester waived it for this release: docking has not been a problem on either console so far, and handheld is the harder case. The 120 FPS docked check of
"Both consoles before publishing", step 4, was not run either.
- **Switch 2, regression and exit test: passed.** At 120 FPS over 25 ms: field 0.16%, battle 0.24%. A state saved and loaded. Nine clean exits, and the expected unclean one after HOME, then Close.
- **Switch 1, exit test: passed.** Settings no longer freezes while the cache is counted (43,680 files in 12.7 s).
- **Switch 1, session 1, unpacking:** 13,959 files, 3,716 MB in 20.5 min, nothing left out; the console stayed awake. The dialog stood at 0.0 GB for minutes and its time left ran from 120 to 220 min: fixed (counts files, steadier time).
- **Session 2, battles:** 5.40% over 25 ms, GPU 15.0 ms on average at the top clock (6 mods: 1.37%, 10.8 ms); a battle's start 0.8-1.5 s (6 mods: 0.3-0.5 s). The target of 1% is missed with all 15 mods; the maintainer took it for 0.2.0, README says so, and 0.2.1 looks at it.
- **Session 3, world map:** 2.96% over 25 ms, 1.7% repeated pictures; into Kalm 8.1 s; HOME and sleep fine.
- **Session 4:** a state loaded after two restarts; closed from HOME in a battle, the next start and battle were normal.
- **Session 5, movies: failed, then fixed.** No movie of a mod opened, on either console, and the picture stayed black (NX_NOTES, the movie part).
- **(b) Movies again, both consoles: passed.** New Game with the mods' movies: the opening plays to its end at 30 FPS on both, no gap in the sound on Switch 1. On Switch 2 the field after it holds 120 FPS.
- **(b) Switch 2, one failed Play, then all good.** The first Play after the update never reached the game: the launcher ended cleanly (memory given back, all threads ended, next load accepted), and the next program
  did not start; no error report. The second try, with the same steps in the log, worked. HOME was not pressed in that launcher. One failure in 89 such loads in this console's log since 2026-12-11. Taken as M4b-R21's known
  issue (the next NRO load) though it came without a focus loss this time; cause not found. README's "The game can crash in its first few seconds. This is rare. Start it again." covers it.
- **(b) Session 6, a mod removed, installed and unpacked again: passed.** "Finish later" stopped the removing, the next Play finished it (3,034 entries, 36 s); installed again, only this mod unpacked: 2,941 files, 2,855 MB in 8 min 26 s,
  56,624 of 56,624 there. A second mod was updated in the same start without trouble.
- **(b) Free play: passed.** Seven game runs, all clean exits, no crash, one short gap in the sound. Longest run about 11 min: field 2.21% over 25 ms (loads included), battles 5.96%; free heap 1,450 MB after the first minutes, 1,400 MB at the end
  over many new areas, 1,350 MB at the lowest. **Not covered: 30 minutes in one run**; the candidate's test has it.
- **(b) CRT filter:** short runs in the same place: field 8.6 to 11.0% over 25 ms with it, 4.0% without; battles 3.4 to 5.6%, 3.0% without. Too short for more than a hint.
- **(b) `nx_check --full`** on 419619d: all 54 steps passed.

### Q-REL-5: 0.1.0-rc2, the five fixes

Status: **passed** (Zak, 2026-12-16: "All looks good"). `nx-v0.1.0` was then moved to rc2's commit (dc2d06e). The `ff7-recomp-nx-0.1.0-rc2-windows-x64.zip` from the rc2 draft, on Zak's Windows PC, with the
same work folder as rc1:
1. **Builder (B11, B13):** the guided start builds. `builder.log` has `work: removed ...` lines for rc1's unpacked kit
   and object folders. Start a second build and press Ctrl-C once while it compiles: it stops, no `clang` stays in
   Task Manager, and `builder.log` ends with `stopped (Ctrl-C)`. Then build again to the end and push.
2. **Self-test (B12):** `ff7nx-builder --self-test` shows 6/6 PASS.
3. **Shortcut popup (E3):** in the game at 120 FPS, at 3x speed, hold L3: "Waiting for shortcut input.." stays up for
   as long as the mode is on, and goes away when it ends.
4. **Conflict notes (L14):** with two mods that conflict, open the Mods page and let its check finish, then open one of
   the installed mods' pages: it lists its own conflict notes. Then on the Mods page turn one of them off and leave
   the page at once; that mod's partner's page shows no notes, or the new ones, never the old ones.

Logs to `logs/q-rc2/`: `builder.log`, `nx.log`, `launcher.log`.

### Q-REL-4: 0.1.0-rc1, the Windows package

Status: **passed** (Zak, 2026-12-15). The `ff7-recomp-nx-0.1.0-rc1-windows-x64.zip` from the draft, on Zak's Windows PC
with his FF7: the guided start built and pushed "without a hitch"; on the console Home showed 0.1.0-rc1 and the game
played. One start crashed while loading a save (2168-0002, no pc): Q-M4b-1, a known issue for 0.1.0 (Zak); the retry
was fine. Logs in `logs/q-rc1/`.

### Q-REL-3: music with Arranged Soundtrack on Original

Status: **passed** (run 2026-12-15): music heard on both options (Zak). Run 1 (Original): one
`music: OB not in music/vgmstream, playing the game's data/music_ogg copy` line and no "neither" line; run 2 (Arranged):
no fallback lines. FFNx.toml had the mod's `music/vgmstream` both times; clean starts and exits, no `logs/crash.txt`.
Run 1 logged no line for its battle (the save is in the reactor, whose scripted battles may keep the field track); the
card's "one line per track heard" was not met to the letter, and no track went unplayed.

Queued 2026-12-15. Found on the console the same day: "[Tsunamods] Arranged Soundtrack" with its option
on **Original** played no music, because its FFNxConfig points FFNx at `music/vgmstream`, which the rerelease does not
have. Fix: `patches/ffnx/nx-0017` (a track missing there plays the game's own `data/music_ogg` copy; NX_NOTES "Music
under a music mod's other option").

- **Build:** the kit `build/kit/kit-switch2-0.0.0-geda4512.zip`, built by `bash tools/nx/build_kit.sh --release`
  from the clean tree at `eda4512` ("ffnx: a missing external music track falls back to the game's data/music_ogg
  (nx-0017)"). The NRO is from `builder/ff7nx_build.py --kit <that kit> --ff7 "$FF7_INSTALL" --llvm <store>/llvm/23.1.5`
  into `build/q-m4b-4-r5` (.text sha256 `be2182d45e26c241…`, NRO 156463509 bytes; the same `--out` as Q-REL-2, whose
  NRO it replaces). Home shows `0.0.0-geda4512`.
- **Card (Claude, before Zak; FTP up):** keep the card as it is; move any `logs/crash.txt` aside; note the sizes of
  `logs/nx.log` and `game/FFNx.log` so only this run's lines are read; push with
  `ff7nx_build.py --push-only --out <store>/build/q-m4b-4-r5 --ftp "$FF7NX_CONSOLE"`.
- **Zak's steps (one session):**
  1. In the Mods tab, Arranged Soundtrack on (on the card since Q-M4b-4; install it if not), its option on **Original**. Play, and
     load a save or start a new game. The field music plays (the original soundtrack); move to a second field with
     other music, then one battle (the battle theme and the fanfare play).
  2. Quick menu → Quit to launcher. Set the option to **Tsunamods Arranged**. Play again: the same field and a battle
     play the **arranged** music.
  3. Quit to hbmenu.
- **What Claude reads:**
  - Run 1, ff7.log (and FFNx.log, the same text as INFO lines): one
    `[ffnx] music: <name> not in music/vgmstream, playing the game's data/music_ogg copy` per track heard (the field
    tracks, `bat`, `fanfare`), each name once however often it plays; no `is in neither ... no music for it` line for a
    track the game asked for.
  - Run 2: no `playing the game's data/music_ogg copy` lines at all (the mod's own files are found under
    `music/vgmstream`). FFNx.log has no `NxAudioEngine::playMusic` traces unless trace_music is on, so Zak's report
    (arranged music heard) decides it.
  - Both runs: FFNx.toml (`game/FFNx.toml`) has `use_external_music` true and `external_music_path` music/vgmstream
    (the mod's FFNxConfig, written both times), nx.log shows clean starts and exits (`previous run exited cleanly`,
    `exit (logs closed, marker removed)`), and no new `logs/crash.txt`.

### Q-REL-2: the release link on the console

Status: **passed** (run 2026-12-15). Clean starts and exits (HOME then Close is the expected unclean one), no romfs-missing
lines, 120 Hz requested and withdrawn. U5's "One moment…" could not be produced on Switch 2 (the menu sounds load before
a press), so U5 stays covered by its host tests. One crash (data abort 2168-0002) came from a mod installed without the
mod it depends on: not a port bug. No music under Arranged Soundtrack on Original led to Q-REL-3. Its NRO in
`build/q-m4b-4-r5` has since been replaced by Q-REL-3's build; the values below are the build that was run.

Queued 2026-12-15. One session on the release build: the clang-compiled, ld.lld-linked NRO the player's
builder makes (kit format 2, LLVM 23.1.5), with Tasks 8-10's fixes in it. It does not block the remaining release
work. A failure is debugged before the release (Task 17), and the release waits for it.

- **Build:** the kit `build/kit/kit-switch2-0.0.0-g31de09e.zip`, built by `bash tools/nx/build_kit.sh --release` from the clean tree at
  `31de09e` (real licence texts; the launcher romfs trimmed to what the launcher uses, R30: no borealis demo fonts or
  images). Home shows `0.0.0-g31de09e`. The NRO is from `builder/ff7nx_build.py --llvm .../llvm/23.1.5` into `build/q-m4b-4-r5` (.text
  sha256 `a22e2f91b6d2de61…`, NRO 156459413 bytes).
- **Card (Claude, before Zak; FTP up):**
  - Keep the card as it is.
  - Move any `logs/crash.txt` aside.
  - Push with `ff7nx_build.py ... --out <store>/build/q-m4b-4-r5 --push-only --ftp "$FF7NX_CONSOLE"`.
  - Expected: exit 0, and `config/launcher.json` and `config/env.txt` unchanged.
- **Zak's steps (one session):**
  1. **Launcher, Play, Quit to launcher.** Start the launcher and press Play straight away, while the menu sounds are
     still loading (U5).
     - Play shows "One moment…" under it, then starts on its own.
     - Play a minute, then the quick menu → Quit to launcher.
  2. **Play's wait gives way (U5).** On the launcher that comes back, press Play straight away again. While "One moment…" shows,
     switch to another tab.
     - The game must not start once you have left Home.
     - Go back to Home and press Play: it starts.
  3. **Quit to hbmenu** from the game's quick menu. Then start the launcher again and **Quit to hbmenu from the
     launcher** too (so both exits are covered).
  4. **HOME → Close** from the game (start it once more from hbmenu → launcher → Play).
  5. **A battle and a save:** one battle, then save at a save point. Restart, Continue, and check that the save loads.
  6. **One mod install** from the Mods tab. Check the toast's count (U2): it counts only mods newly added, so pressing
     Install again on the same mod adds none and shows no toast.
  7. **120 FPS at 1× and 8×** (Settings, then Play): the field and one battle at each.
  8. **The visible fixes:**
     - Settings shows the stored aspect and speed as Play uses them (U1).
     - The Save states page's "In game:" line names − (Minus), not Select (U6).
     - **E1:** in the field, press L3 ("Waiting for shortcut input.."), then at once −+L to save a state. The save
       message stays up for its usual time and is not wiped when the shortcut window ends, about 1.5 s after L3.
     - If the launcher ever says Play was refused, note it (L7: don't try to make it happen).
     - **R30 (the trimmed romfs):** while moving around the launcher, check that all text shows (no empty boxes), the
       button hints at the bottom show their A/B/+ glyphs, the battery and Wi-Fi icons top right show, and the cursor
       highlight looks as before.
  9. Finish with Quit to hbmenu.
- **What Claude reads (nx.log, the new lines; `logs/crash.txt`):**
  - Every start says `previous run exited cleanly`.
  - `launcher: UI up (kit 0.0.0-g5334e5c)`.
  - Clean exits: `all ... thread(s) made have ended` and `exit (logs closed, marker removed)`.
  - No new `logs/crash.txt`. If there is one, check that its reports are ours first (E2: `nx: error report k/N` lines,
    ProgramId).
  - U5: `the menu sounds' load has ended: Play goes ...`, and no Play start after a tab switch.
  - L7, only if a refusal happened: `nx: launcher: Play refused: sockets <action> (...)`, then `the downloads carry on`
    or `the network stays closed`, then a clean exit.
  - E1 has no log line; Zak's report decides it.
  - R30: no borealis `could not load` / missing-resource lines (`romfs:/...` not found) in nx.log.
  - 120 FPS frame windows at 1× and 8×, compared with Q-REL-1's clang line: 600 frames per 5 s at 1×, p50 ~12.2 ms at
    the top speed.

### Q-REL-1: which compiler the release builder ships (Arm GCC or clang against today's devkitA64 GCC)

Status: **done** (2026-12-14, Zak: "All three seemed to work well and with comparable performance"). Results from
nx.log (`logs/q-rel-1/`, the lines after byte 743877; 6 boots, all clean exits, no crash report):
- field at 1x, 120 FPS: all three identical: 600 frames per 5 s window, p50 8.3 ms, p99 8.5 ms;
- field at the top speed (six windows each): devkitA64 p50 12.8 ms (~390 frames per 5 s), Arm GCC 12.8 ms (~389),
  **clang 12.2 ms (~410), about 5% faster**;
- battles: not controlled (speed and scenes differ), no build worse than another;
- the Arm GCC run's 3.1 s mode-15 frame is the quick menu's pause before Quit to hbmenu, not a hitch.
The test NROs were deleted from the card afterwards. Earlier: open (queued 2026-12-14). Release packaging: devkitPro asks that its toolchains not be redistributed, so the
player download cannot bundle devkitA64. The candidates: Arm's own GNU toolchain (GCC 15.2, redistributable) or upstream
LLVM clang (23.1.5). This compares the game code that each one compiles, at the same flags. The engine, launcher and exit
path are unchanged: only the 836 lifted game files differ, and the link is today's devkitA64 one, with the run 6 kit
`v2.0.10-306-ga09cea9`. Throwaway spike builds, outside the repo, in `<store>/spike/`: built by
`scripts/spike_build.py` (`armgcc` or `clang`) from `build/q-m4b-4-r5`'s cached lift.

| hbmenu name | on the card | game code compiled by | compile time (836 files, 3 jobs, background) | NRO |
|---|---|---|---|---|
| FF7 Recomp NX | `/switch/ff7-recomp-nx/ff7-recomp-nx.nro` (run 6, as is) | devkitA64 GCC 16.1.0 | about 26 min | 183.4 MB |
| FF7 recomp (Arm GCC test) | `/switch/ff7nx-armgcc.nro` | Arm GNU Toolchain 15.2.rel1 | 27.1 min | 183.2 MB |
| FF7 recomp (clang test) | `/switch/ff7nx-clang.nro` | LLVM clang 23.1.5 | 12.6 min | 160.5 MB |

Setup (Claude, once FTP is up): put the two test NROs at the paths above and note nx.log's size, so that only this run's
lines are read. Nothing else on the card changes. Each NRO relaunches itself (argv[0]), and nx.log records each boot's
`self path`, so one log covers all three.

Steps (Zak), once for each of the three builds, in the table's order:
1. Only before the first: Settings → turn 120 FPS (experimental) on. The setting is shared by all three builds, and 120 FPS
   gives 8.3 ms frames, which shows CPU headroom that 60 FPS hides.
2. Start the build from hbmenu → Play → load the same save each time (one field screen, the same spot).
3. Stand still for 30 s at 1x.
4. L3 + R up to the highest speed (8x by default). Stand still for 30 s, then walk around for 20 s.
5. Back to 1x. If a battle starts, play about 30 s of it; don't go looking for one.
6. Quick menu → Quit to hbmenu.
7. Note anything that looks or sounds wrong, and which build it was in (graphics, text, music, a crash).
Afterwards, turn 120 FPS back off if you prefer it off.

Claude reads nx.log, split by boot, and compares the frame lines per game mode. At 1x/120 FPS: p50, p99 and the
share over 8.4 ms (bucket 0 → 1). At 8x: p50 and p99. Lower is better. A build that matches or beats
devkitA64 with no visible faults is a candidate; Arm GCC is preferred on a tie (it stays the compiler we already know).
The test NROs are deleted from the card afterwards.

### Q-M4b-1: the logo-movie data abort (how often, and when)

Status: **reopened, tracked after 0.1.0** (Zak, 2026-12-15: a known issue for the release, README "A rare crash at
start"). **Seen again 2026-12-16 20:53:13 UTC** (kit 0.1.0-14-gc11c119, Q-DBG-1's build, 15 mods, 60 FPS, the watchdog
on): Continue from the title's load menu about 15 s after the start, 2168-0002, no pc. ff7.crash.log ends exactly as rc1's
ff7.prev.log does: `[ff7] start: screen 20`, `[winmm] timeSetEvent(17 ms, cb 0x0040AB81, periodic) -> 1`, `[guest_abi]
null host pointer passed as guest 0 (argument type Pc)`, then nothing (a clean load logs `screen 0` next). Two crashes
now stop in that one window, between a save picked from the load menu and the field's first frame, with different mods
(2 against 15) and frame rates (120 against 60). The last `[watchdog]` sample (the second before the abort) has the game
thread in ordinary engine code (`0x00676578` engine_get_game_object most, no import), which points at another thread
or at a fault within that last second. **Not reproduced on the Mac** (2026-12-16, the scratchpad loop
`repro_load.sh`: Zak's card save00.ff7, quickboot Continue into the field, map 124, the watchdog on, three guest bases
in turn): 9 of 9 clean with no mods (`logs/repro-load-20261216-160655`) and 9 of 9 clean with the card's field mods
(NinoStyle Chibi Field Models, Enhanced Stock UI with the card's options, Gameplay Tweaks;
`logs/repro-load-20261216-163929`). The Mac build has no Vulkan driver, audio output or their threads (Noop renderer,
null audio), so those are left: the next step is per-thread breadcrumbs on the console. Earlier: the 2026-12-16 17:57:41 data abort 60 s into a battle (not a load; not
reproduced in a later half hour of reactor-escape battles; logs `logs/crash-20261216-1757/`). Seen again on 0.1.0-rc1 (2026-12-15 22:29:51 UTC, the Windows-built NRO): about 7 s after a game start, while
loading a save from the title's load menu (ff7.log's last screen 20, no screen 0), 120 FPS, a fresh pipeline cache,
mods AbyssWolf Avatars and Arranged Soundtrack; error 2168-0002, no pc; the next start (60 FPS) was fine. Logs in
`logs/q-rc1/`. Before: deferred indefinitely (Zak, 2026-12-14: not investigated; reopen if it shows up again). Earlier: deferred, report a repeat, no dedicated run (Zak, 2026-12-04: it looks like a fluke; a later polish round). Seen once in 7 launches on the Q-M4a-4 re-run (2026-12-04, v2.0.10-180-g6c69616): a system data
abort (error 2168-0002) about 5 s after start, during the first logo movie. No pc is available on Switch 2.

- **Build:** whatever is on the card (v2.0.10-180-g6c69616 or later); no special setup.
- **Steps (Zak), whenever convenient, alongside other checks:**
  1. Launch from hbmenu and Play about 10 times, letting the logo movies play each time (don't skip them).
  2. Note any crash: which launch, and roughly when (which logo, how many seconds in), and whether it came straight
     after a Quit to launcher relaunch (the one crash did).
- **Log lines Claude reads:** `logs/crash.txt` (every crash is appended), `nx.log` (`previous run did NOT exit
  cleanly`, the boot clock, the threads made before the end), `ff7.log`/`ff7.prev.log` when the crash was one of the
  last two launches.

### Q-M4b-2: movies at 2x/3x game speed (frame lines)

Status: **open**, low priority (Zak, 2026-12-04: movies stutter at 2x/3x, lower than the 1x rate).

- **Build:** as on the card.
- **Steps (Zak):** the opening FMV (New Game) at 1x, then again at 2x (quick menu or boosters.txt), letting each
  play for 20 s or so.
- **Log lines Claude reads:** `nx.log` `nx: frames: mode 0 ...` lines for each window (frame times and the >25 ms
  share at 1x against 2x), and `ff7.log`'s movie lines.

## Closed and superseded (records, kept for the data; do not run)

### Q-M4b-4 run 6: run 5's follow-ups (R5-1, R5-2, R5-3 the crash after more testing)

Status: **run 6 done** 2026-12-14 (kit v2.0.10-306-ga09cea9): **passed** (Zak: "All looks good, couldn't get it to crash, chalking it
up to either a fluke or something that the latest round fixed."). Queued 2026-12-14. A short pass on the card run 5 left.

- **Run 6 results (Zak's pass; logs `logs/q-m4b-4/r6`, not committed):**
  - Steps 1-2 passed (R5-1 text width, R5-2 the D-pad to the options dialog's buttons).
  - Step 3: options dialogs opened about 20 times (Jessie Mod, Arranged Soundtrack, New Threat 2.0, HD Battle Scenes, Curse Ring
    Challenge, AbyssWolf Avatars); Trim… then Cancel on Arranged Soundtrack twice and on Jessie Mod once; New Threat 2.0.iro trimmed
    for good (756 files, 92508401 bytes; shown "trimmed" afterwards); 79 focus breadcrumbs; no `launcher: ui: freed the focused
    view` line; no crash. R5-3 was not reproduced (never located): recorded as not reproduced after nx-0006 and the mod_page fix.
  - Step 4: clean exit to hbmenu (`all 168 thread(s) made have ended`, `exit (logs closed, marker removed)`), no `logs/crash.txt`
    on the card, no `running` marker.
  - Card test edits: none were made by Claude in runs 1-6 (no env.txt line was added for a test; step 11's `FF7_BATTLE120=1`
    was never set), so nothing to restore.


- **Build:** the kit `build/kit/kit-switch2-v2.0.10-306-ga09cea9.zip`, built by `bash tools/nx/build_kit.sh`, no `--allow-dirty`, from the
  clean tree at or after `ba6fcc3` (the R5 fix round: borealis nx-0006) and its docs commit (gate PASS). Home shows
  `v2.0.10-306-ga09cea9`. Run `bash tools/setup.sh` first so external/borealis carries nx-0001..nx-0006.
- **Card (Claude, before Zak; FTP up):** keep the card as it is. Move `logs/crash.txt` aside if there is one. Run, on the
  Mac, `"$PY" builder/ff7nx_build.py --kit build/kit/kit-switch2-v2.0.10-306-ga09cea9.zip --ff7 "$FF7_INSTALL" --out build/q-m4b-4-r5 --ftp "$FF7NX_CONSOLE"` (run 5's --out: its lift and objects are reused, only the link and the push run).
  Expected: exit 0, and `config/launcher.json` and `config/env.txt` on the card unchanged.
- **Zak's steps:**
  1. **A long dialog (R5-1):** Mods → a mod with options → Y → Trim…. The text is left-aligned and uses the box's
     width (a margin like the options dialog's, the scroll bar clear of the text); the right stick scrolls it; the
     D-pad reaches both buttons. Press Cancel.
  2. **The options dialog's buttons (R5-2):** Y on a mod with several options (or option pictures), so the dialog
     scrolls. D-pad down through the options: past the last one the frame scrolls toward the text under it, and the
     focus goes on to Done / Trim… (borealis may hand the focus to the buttons before the very end of the text is
     shown; that is expected). D-pad up goes back to the options and on to the top. Change an option, then Done.
  3. **What crashed run 5 (R5-3), several times:** Arranged Soundtrack (or another .iro mod with options) → Y → change
     an option → Trim… → read the confirm → Cancel; then Y again on mods with options and move around a lot with the
     D-pad (up and down through the options and to the buttons and back), open an option's list and pick a value, B
     out. Repeat this three or four times, mixing in B and Done. If it crashes, note roughly what was last pressed.
  4. **Quit to hbmenu.**
- **What Claude reads:** nx.log: clean starts and exits (`previous run exited cleanly`), `launcher: UI up (kit v2.0.10-306-ga09cea9)`,
  no new `logs/crash.txt`; the new breadcrumb lines (`launcher: ui: focus in ...`, `launcher: mods: options of ...`,
  `launcher: trim ...: dry run ...`, `... confirm opened/cancelled`), and any `launcher: ui: freed the focused view
  <class>` line (nx-0006: the focused view was freed; the launcher cleared the focus and recovered it instead of
  crashing; the class names the place to fix).

### Q-M4b-4 run 5: run 4's follow-ups (R4-1 the crash after a trim, R4-2, R4-3)

Status: **run 5 done** 2026-12-14 (kit v2.0.10-300-g763bfc6): step 1 passed in part: the trim confirm's text was
left-aligned but used only part of the box's width (R5-1: the long form kept borealis' 115 px side padding), the right
stick scrolled it, and the D-pad reached the trim confirm's buttons; but in a mod's options dialog (the scrolling form)
the D-pad could not get from the option rows down to Done / Trim... (R5-2: borealis' NATURAL frame never let the focus
out of its content). Step 2 passed: "Trim for good" on [Retexture] HD Battle Scenes (`trim [Retexture] HD Battle
Scenes: done, 583 file(s), 523084508 bytes`), no crash after the message (R4-1 confirmed fixed). Zak then kept testing
(Arranged Soundtrack on, its single option off, Trim... to read the confirm, Cancel, then a lot of D-pad navigation in
options dialogs) and the launcher died with a data abort about 20 s after that Trim... (R5-3; nx.log's last line
`launcher: mods: [Tsunamods] Arranged Soundtrack.iro on`). The error report was read at the relaunch afterwards:
2168-0002 data abort at 15:12:53 UTC (10:12:53 local), about 1 s after nx.log's last present line, no pc (Switch 2
reports carry none); kept as `crash.r5.txt` on the card, the local copy in `logs/q-m4b-4/r5/relaunch/`. Step 3 was not
reached in that run. R5-1 and R5-2 fixed in `bee7e46`; R5-3 not located by code reading
(investigation in the SDD folder, r5-investigation.md): `bee7e46` adds UI breadcrumbs to nx.log (the dialog or page
the focus is in, the options dialog's and the trim's steps) so the next crash's last line says where it was, and fixes
a latent freed-focus case on a mod's page. The fix round `ba6fcc3` completes that mod-page fix (the focus now moves to
a live view before the rows are freed) and adds borealis nx-0006: a freed focused view clears the focus, which is
recovered before the next input and draw, and nx.log names its class (`launcher: ui: freed the focused view ...`).
Re-checked in "Q-M4b-4 run 6" (under "Open"). Queued 2026-12-14. The run's
entry, as it was queued:

(Was: open, queued 2026-12-14.) - **Build:** the kit `build/kit/kit-switch2-v2.0.10-300-g763bfc6.zip`, built by `bash tools/nx/build_kit.sh`, no `--allow-dirty`, from the
  clean tree at or after `b15c919` and its docs commit (gate PASS). Home shows `v2.0.10-300-g763bfc6`.
- **Card (Claude, before Zak; FTP up):** keep the card as it is. Move `logs/crash.txt` aside if there is one. Run, on the
  Mac, `"$PY" builder/ff7nx_build.py --kit build/kit/kit-switch2-v2.0.10-300-g763bfc6.zip --ff7 "$FF7_INSTALL" --out build/q-m4b-4-r5 --ftp "$FF7NX_CONSOLE"` (run 5's --out: its lift and objects are reused, only the link and the push run).
  Expected: exit 0, and `config/launcher.json` and `config/env.txt` on the card unchanged.
- **Zak's steps:**
  1. **A long dialog (R4-2, R4-3):** Mods → a mod with options → Y → Trim… (or the conflict report's "All details"). The
     text is left-aligned; the right stick scrolls it up and down (the focus stays where it is); the D-pad still reaches
     both buttons. Press Cancel.
  2. **Trim for good (R4-1):** on a mod with options Zak doesn't mind trimming (another small mod like AbysWolf's; the
     AbysWolf pack is trimmed already): Y → Trim… → Trim for good. The progress dialog shows, then the "Trimmed ..."
     message: NO crash. Press OK: no crash, and the mod's note says "trimmed". The focus goes back to that mod's row (if OK is pressed
     very quickly it may land on "Profile" instead: that is fine, say which).
  3. **Quit to hbmenu.**
- **What Claude reads:** nx.log: clean starts and exits (`previous run exited cleanly`), no new `logs/crash.txt`,
  `launcher: UI up (kit v2.0.10-300-g763bfc6)`, and step 2's `launcher: trim <mod> queued`, `started`,
  `<mod>: done, N file(s), M bytes` (the launcher's own lines go to nx.log, not launcher.log).

### Q-M4b-4 run 4: R3-1 (the long dialog text)

Status: **run 4 done** 2026-12-14 (kit v2.0.10-296-g3ca2653): step 1 passed in part: the trim confirm's text wrapped
inside the box and both buttons could be reached, but the text was centred (R4-2: Zak prefers it left-aligned) and the
right stick did not scroll it, it moved the focus to Cancel / Trim for good instead (R4-3). Zak then pressed "Trim for
good" on the AbysWolf Avatar Pack: the mod was trimmed (launcher log: `trim AbyssWolf Avatars: done, 1 file(s), 262292
bytes`) and the launcher then crashed, 2168-0002 data abort (R4-1, `logs/q-m4b-4/r4/crash.txt`; the relaunch showed
the mod trimmed). Step 2 was not reported. Quit to hbmenu after the relaunch: clean. R4-1: the "Trimmed ..." message
was open when the Mods page rebuilt its rows (Change::Library), and closing it gave the freed row the focus back
(borealis' focus stack); investigation in the SDD folder (r4-investigation.md). Fixed in `b15c919` (borealis nx-0004:
a freed view leaves the focus stack; the Mods page rebuilds only while it is on top), with R4-2 (long dialog text set
left) and R4-3 (borealis nx-0005 and StickScrollFrame: the right stick scrolls a long dialog's text). Re-checked in
"Q-M4b-4 run 5" (its record is above). Queued 2026-12-14. The run's entry, as it was queued:

(Was: open, queued 2026-12-14.) - **Build:** the kit `build/kit/kit-switch2-v2.0.10-296-g3ca2653.zip`, built by `bash tools/nx/build_kit.sh`, no `--allow-dirty`, from the
  clean tree at or after the R3-1 fix and its docs commit (gate PASS). Home shows `v2.0.10-296-g3ca2653`.
- **Card (Claude, before Zak; FTP up):** keep the card as it is. Run, on the Mac,
  `"$PY" builder/ff7nx_build.py --kit build/kit/kit-switch2-v2.0.10-296-g3ca2653.zip --ff7 "$FF7_INSTALL" --out build/q-m4b-4-r4 --ftp "$FF7NX_CONSOLE"`.
  Expected: exit 0, and `config/launcher.json` and `config/env.txt` on the card unchanged.
- **Zak's steps:**
  1. **Mods → the AbysWolf Avatar Pack (or any mod with options) → Trim:** the message wraps inside the box and scrolls
     with the D-pad or stick if it is long. Then move to Cancel with the D-pad (check both buttons can be reached) and
     press it (do not trim).
  2. **A short message looks as before:** e.g. Mods → Remove a mod → Cancel.
  3. **Quit to hbmenu.**
- **What Claude reads:** nx.log: clean starts and exits; launcher.log: `launcher: UI up (kit v2.0.10-296-g3ca2653)`.

### Q-M4b-4 run 3: run 2's follow-ups (R2-1 refused, R2-2, R2-3)

Status: **run 3 done** 2026-12-14 (kit v2.0.10-292-g6ca06e1): steps 1-3 and 5 passed. Step 4: both directions refused with
the right popups (ff7.prev.log: an English state in French refused; ff7.log: a Français state in English refused), no
crash, the ç drew right (Zak: "all looked good"); the last sub-step (an English state saved and loaded in English) left no
line in the logs: same-language loads stand on run 2 and the Mac runs. All exits clean, no crash.txt. One new issue, R3-1
(Mods → a mod → Trim: the confirm dialog's long text ran on one line outside the box; photo
`logs/q-m4b-4/r3/r3-1-trim-dialog.jpg`), fixed (`text_dialog`, ui_util.hpp: long plain-text dialogs scroll in a frame) and
re-checked in "Q-M4b-4 run 4" (its record is above). Queued 2026-12-13. The run's entry, as it was queued:

(Was: open, queued 2026-12-13.) A short pass on the card run 2 left: it re-checks run 2's three follow-ups (their
fixes are in the run 2 record under "Closed and superseded").

- **Build:** the kit `build/kit/kit-switch2-v2.0.10-292-g6ca06e1.zip`, built by `bash tools/nx/build_kit.sh`, no
  `--allow-dirty`, from the clean tree at or after `cc3b486` and its docs commit (gate PASS). Home shows
  `v2.0.10-292-g6ca06e1`.
- **Card (Claude, before Zak; FTP up):** keep run 2's card as it is (`config/`, `mods/`, `downloads/`, `catalogs/`, the
  saves and the save states stay). Move `logs/crash.txt` aside if there is one. Run, on the Mac,
  `"$PY" builder/ff7nx_build.py --kit build/kit/kit-switch2-v2.0.10-292-g6ca06e1.zip --ff7 "$FF7_INSTALL" --out build/q-m4b-4-r3 --ftp "$FF7NX_CONSOLE"`.
  Expected: exit 0, and `config/launcher.json` and `config/env.txt` on the card unchanged (read them back).
- **env.txt:** as run 2 left it.
- **Zak's steps:**
  1. **Get mods (R2-3):** the Refresh and Installed labels show a refresh icon and a tick, not boxes. If they are boxes,
     say so: the fallback is plain text ("Refresh", "Installed").
  2. **Home (R2-2):** the "No downloads waiting" row lines up with the other rows (the same left text margin) and has its
     own separator under it.
  3. **Mods (R2-3):** the plain-text labels read well: "Warning:" lines (a mod with a warning), "Moving:" (moving a mod
     in the list) and the "trimmed" note.
  4. **A state from another language (R2-1, M4b-R45), both ways:** Game files → Language: English. Play → Continue,
     save a state (− + L). Quit to launcher. Game files → Language: Français. Play → Continue, then load the state
     (− + R): it is refused, with the popup "Cannot load the state: This save state was made with the game in English.
     Set the language back to English to load it.", and the game keeps running. Walk into a new area: no crash. Now
     save a state here (− + L: this one is French). Quit to launcher, set English, Play → Continue, and load it
     (− + R): it is refused, with "... made with the game in Français. Set the language back to Français to load it."
     (say whether the ç draws right). Save a state (− + L) and load it (− + R): it loads. Walk into a new area.
  5. **Quit to hbmenu** from Home: hbmenu shows, with no error dialog.
- **What Claude reads:**
  - nx.log at each start: `previous run exited cleanly`; at each exit: `all N thread(s) made have ended`, no
    `svcExitProcess`;
  - launcher.log: `launcher: UI up (kit v2.0.10-292-g6ca06e1)`; `launcher: setting game_language = 2`, then `= 1`;
  - ff7.prev.log (the French launch of step 4; each game launch moves ff7.log there): `[savestate] refused: made in
    English (menu_us.lgp), the game runs in Français (menu_fr.lgp)` and `[savestate] Cannot load the state: This save
    state was made with the game in English. Set the language back to English to load it.`, no `unknown shim key`, and
    the game going on after it (nothing new in `logs/crash.txt`);
  - ff7.log (the English launch of step 4): `[savestate] refused: made in Français (menu_fr.lgp), the game runs in
    English (menu_us.lgp)`, then `[savestate] loading at host stack depth ...` and `[savestate] State loaded`.

### Q-M4b-4 run 2: the follow-up pass (F1, F3-F9 re-checked, #133, #115)

Status: **run 2 done** 2026-12-13 (kit v2.0.10-287-g2df6ed4): passed, but for R2-1, R2-2 and R2-3 below, which are
fixed and re-checked in "Q-M4b-4 run 3" (passed, but for R3-1: see its record). Queued 2026-12-12 (the M4b final-review fix wave). One batched
pass on the card run 1 left: it re-checked run 1's follow-ups F1-F9 (their fixes and rulings are in the run 1 record
below), the final review's two upstream adaptations (#133 `44705fb`, #115 `d76fc7e`), and the run 1 items Zak asked to
see again.

- **Run 2 results (Zak's pass; logs `logs/q-m4b-4/r2`, not committed):**
  - Passed: every step but the three below and step 11. #133's first part held: the English state loaded under French
    and the next sound played.
  - Step 11 (`FF7_BATTLE120=1`): skipped by Zak.
  - R2-1, step 7: after the English state was loaded under French, the next field transition crashed (data abort
    2168-0002, 2 of 2; English again was fine). The Jessie Mod was on, but it is not the cause: an English state loaded
    under French crashes with no mods on the Mac too
    (the working note `r2-lang-investigation`). A state holds the LGP archives' tables of
    contents, not the archives, which are the running language's. **Fixed by refusing the load** (M4b-R45, `cc3b486`): a
    state made in another language is refused before anything is touched, with a popup naming that language, and the
    game plays on. Re-checked in run 3.
  - R2-2, Home: "No downloads waiting" was a bare label tucked left, above the divider. **Fixed**, `71b667e` (a row with
    its own separator). Re-checked in run 3.
  - R2-3, Get mods: "⟳ Refresh" and "✓ Installed" drew boxes (the Switch font lacks U+27F3 and U+2713). **Fixed**,
    `71b667e` (Material icons for those two, plain text for the launcher's other symbols). Re-checked in run 3.

- **Build:** the kit `build/kit/kit-switch2-v2.0.10-287-g2df6ed4.zip` (sha256 `f54f32cd016431ea…`), built 2026-12-12 by `bash tools/nx/build_kit.sh`, no
  `--allow-dirty`, from the clean tree at 2df6ed4 (gate PASS). `<VERSION>` below is `v2.0.10-287-g2df6ed4`; Home shows
  it.
- **Card (Claude, before Zak; FTP up):** keep run 1's card as it is (`config/`, `mods/`, `downloads/`, `catalogs/`, the
  saves and the save states stay: the builder never writes `config/`). Move `logs/crash.txt` aside if there is one. Run,
  on the Mac,
  `"$PY" builder/ff7nx_build.py --kit build/kit/kit-switch2-v2.0.10-287-g2df6ed4.zip --ff7 "$FF7_INSTALL" --out build/q-m4b-4-r2 --ftp "$FF7NX_CONSOLE"`.
  Expected: exit 0, and `config/launcher.json` and `config/env.txt` on the card unchanged (read them back).
- **env.txt:** as run 1 left it (`FF7_BATTLE30=0`, `FF7NX_PAD_LAYOUT=nintendo`). Step 11 alone adds a line.
- **Zak's steps:**
  1. **Start and F1 (touch sound):** start FF7 Recomp NX from hbmenu; Home shows `<VERSION>`. Tap a row: one cursor
     sound, not two. Drag a list (Settings, Get mods) with the finger starting on a row: no sound at all. A D-pad move
     still plays the cursor sound once.
  2. **Every page fits (F4-F7):** the sidebar is narrower than in run 1 and its labels fit. Home: Continue's (and
     Start's) note sits under its title, with the separator under the note (no overlap). Get mods: the mod names are not
     cut by a wide sidebar (the list is wider). Save states and saves: each slot's "Empty" (or note) has space above
     the separator. Downloads, the SD-card browser (Save states and saves → "Import saves…", then B) and Get mods: every
     row fits between the page's left text margin and the right edge, nothing runs past the right edge. Glance at Game
     files, Settings, Mods and a mod page too.
  3. **Previews (F8), both picture contexts:** a mod page (Get mods → [Retexture] HD Battle Scenes, and AbyssWolf
     Avatars) and the Mods options dialog (Mods → AbyssWolf Avatars → Y): each picture keeps its shape at the box's top
     left, and nothing is drawn beside it (no columns of repeated edge pixels, left or right).
  4. **Catch-up and Sharpen:** as run 1's step 19 (Settings → Frame rate → "Skip frames to keep normal speed" on by
     default; off → Play → a heavy scene may slow; on again. Settings → Display → Sharpen 50 % → Play: crisper; back to
     off).
  5. **The speed shortcut (F3), in game at 1x:** click L3 (press and let go), then tap R once: the speed popup says
     1.5x (exactly one step of +0.5x). Click L3, tap L: back to 1x. Click L3, then hold R: after a short pause it
     climbs about every 150 ms (roughly 6-7 steps a second) up to 8x and stops there. Do the same from 2x and from 3x: the
     same pace at every speed, and R never reaches the game while the mode is on. Expected, not failures: while L3 is held
     the game ignores the pad (on purpose, for the L3 chord); the "Waiting for shortcut input.." popup may fade while
     the mode is still on (it ends 1.5 s after the last press). Then hold L3 for about 3 s and let go: the pad comes
     back about 1.5 s later (note how long it felt). Then Settings → Frame rate → "120 FPS (experimental)", Play, set 2x,
     and repeat the hold-R climb: the same pace as at 60 FPS, up to 8x, and R never reaches the game. Set 1x and 60 FPS
     again.
  6. **Jessie Mod's text boxes (F9, M4b-R43):** Mods: Jessie Mod on. Settings → Game options → "Text boxes fit their
     text" on. Play, and go to the Reactor 1 ladder (field `nmkin_3`, where run 1 showed "My leg got s"): Jessie's
     line is shown whole. Without that setting the Jessie Mod's own window is narrower than the line (its 91 px against
     Steam's 134), so a cut there is the mod's, not the port's.
  7. **#133, a save state across a language change** (if Français is not offered, use any other language Game files
     lists; if English is the only one, skip this step and say so): Game files → Language: English. Play → Continue, walk a few steps,
     save a state (− + L). Quit to launcher. Game files → Language: Français. Play → Continue, then load the state
     (− + R): it loads, and the next sound (a cursor move in the menu, a footstep, a battle) plays; no crash. Play on for
     a minute. Then set English again.
  8. **#115, New Threat (lastmap's grey tiles):** Get mods: search `New Threat`, install it (any conflict dialog: accept),
     and turn it on in Mods. Play to the title, then Quit to launcher (the log line below is the check). If a save at
     the end of the game is to hand (the field before Bizarro Sephiroth): load it, and the field shows no grey blocks.
     Turn New Threat off again afterwards if it gets in the way of the other steps.
  9. **Quit to hbmenu** from Home: hbmenu shows, with no error dialog.
  10. **HOME → Close** from the launcher at idle, then start again: no message about the last run.
  11. **Optional, FF7_BATTLE120=1 (M4b-R41):** Claude adds `FF7_BATTLE120=1` to `config/env.txt` over FTP. Settings →
      Frame rate → "120 FPS (experimental)" → Play, and fight a battle: the counter shows near 120 in battle too. Note
      anything wrong in the battle (effects, ATB, damage numbers, sound). Quit, set 60 FPS, and Claude removes the line.
- **What Claude reads:**
  - nx.log at each start: `previous run exited cleanly`; at each exit: `all N thread(s) made have ended`, no
    `svcExitProcess`; `nx: launcher: the system asked the program to exit` for step 10;
  - launcher.log: `launcher: UI up (kit <VERSION>)`; `launcher: setting game_language = 2` (and `= 1`), `launcher: setting
    ffnx.ff7_field_autosize_text_box = true`; no `launcher: preview <url>: ...` failure for the two previews; New Threat's
    `launcher: queue: <id> <phase>` lines;
  - ff7.log / ff7.prev.log, step 7: the save, then after the language change the load's lines, among them
    `[savestate] <n> host function pointers renumbered (another build or other mods)` when the two runs numbered them
    differently, and no `refused`; the game going on after the load (nothing new in `logs/crash.txt`);
  - ff7.log, step 8: `[mods] <New Threat's name>: field script lastmap: 2 background layer(s) off at the start, as in this
    release of the game` (the count may be 1), and on the card `modfix/d0-lastmap.chunk.1` (or `f0-...`) beside `game/`;
  - launcher.log at each launcher exit: the `audio: closed: ...` line, and whether `audio: mempool <n> not removed (Remove
    refused)` shows again (run 1 logged it at 5 of 15 closes; step 15 there expected none);
  - step 4: `[boosters] defaults: ... catch-up on` (`off` for the off launch) and `sharpen` in `game/FFNx.toml`;
  - step 6: `ff7_field_autosize_text_box = true` in `game/FFNx.toml`;
  - step 11: `nx: nwindowSetFrameRates(120,60,vrr) rc 0x0 (fps limiter 4)` and the battle's frame lines; `config/env.txt`
    with `FF7_BATTLE120=1` while it runs, and without it afterwards.
- **Not run here (known, left for later):** HOME followed by the next NRO load can crash before the next NRO's log header
  (Q-M4b-3). If it happens after step 10, note it and carry on.

### Q-M4b-4 run 1: console round 2, the M4b exit test (design §7), ONE batched pass

Status: **run 1 done** 2026-12-11 (kit v2.0.10-269-gdb83bee): passed, but for the follow-ups F1-F9 below, which are
fixed or ruled on and re-checked in "Q-M4b-4 run 2" (under "Open"). Queued 2026-12-11 (M4b Task 18). This entry also
carried the in-app keyboard check (Q-M4b-5, M4b-R38) as steps 2, 3 and 7, and the notes the M4b tasks carried over.

- **Run 1 results (Zak's pass; logs `logs/q-m4b-4/r1`, not committed):**
  - Passed: 25 boots, each `previous run exited cleanly`; every exit `all N thread(s) made have ended`, no `svcExitProcess`.
    The exit test (steps 1-9) with AbyssWolf Avatars and the Jessie Mod. GDrive (Curse Ring Challenge). Resume across
    a relaunch: `restored ... (resume from 98532089)` then HTTP 206. HOME → Close during the 7z unpack: the item restored
    at full size and installed from the kept download. The keyboard: in-app only, no library applet. 120 FPS:
    `nwindowSetFrameRates(120,60,vrr) rc 0x0 (fps limiter 4)`, the counter near 120 on a field, the withdrawal at exit
    (so M4b-R13's request is no longer provisional). Button map (`nx: button map 1,0,...`), the layouts, the save import
    (1 save), menu sounds (but see the audio line below). Not reached: the trim's "Waiting…" (the start-up warm-up
    was too quick to catch, a flash; Zak: fine). Catch-up and Sharpen go to run 2: the logs hold only `catch-up on`
    launches.
  - Not a follow-up yet: 5 of the 15 launcher audio closes logged `audio: mempool 0 not removed (Remove refused): its
    memory stays until audrenExit`, which step 15 expected never to see (the memory is freed at `audrenExit`). Read
    again in run 2.
  - F1 touch played the cursor sound twice: **fixed**, `db11c88` (one sound per tap).
  - F2 at 120 FPS, battles stay at 60: **known limitation** (M4b-R41, as upstream: mode 4 runs battles at x4 unless
    `FF7_BATTLE120=1` is in env.txt; the row says "Field at 120; world map and battles at 60"). Optional try in run 2.
  - F3 in game, L3 then R stepped the speed several times a tap: **fixed**, `3c52a7d` and `f0c6aeb` (patches/ffnx/nx-0015:
    one step a press, a held L1/R1 repeats on wall-clock time, the mode ends on wall-clock time).
  - F4 Home: Continue's note ran over its title: **fixed**, `e3ddcd2`.
  - F5 Get mods: the sidebar too wide, mod names cut: **fixed**, `74f5c7e` (sidebar 410 → 250, page sides 40).
  - F6 Save states: "Empty" hard against the separator: **fixed**, `e3ddcd2`.
  - F7 Downloads (and the SD browser): rows ran past the right edge: **fixed**, `74f5c7e`.
  - F8 previews: the picture's edge pixels drawn out to the box's edges (mod page, options dialog): **fixed**, `d0bbf84`.
  - F9 in game, text boxes cut ("My leg got s") with the Jessie Mod: **the mod's own windows** (M4b-R43: `nmkin_3`'s
    window is 91 px in the mod against 134 in the Steam release; it would cut on PC too). No port change; run 2 checks
    it with "Text boxes fit their text" on.

- **Build:** the kit `build/kit/kit-switch2-<VERSION>.zip`, built by `bash tools/nx/build_kit.sh` (no `--allow-dirty`) from
  the clean tree at the commit "nx: M4b ready for the console exit test". `<VERSION>` is `git describe` of that commit
  (`v2.0.10-<N>-g<hash>`); it is printed by the build and recorded in
  the working note `task-18-report`. Any later commit changes the kit's version, so rebuild
  from the commit that is then the tip and use the version that build prints.
- **Mods (M4b-R31; catalogs fetched 2026-12-11 from the two default catalogs, `qhimm.xml` and `sega.xml`; a catalog's
  `DownloadSize` is in KB):**
  - **Exit-test mod (found in step 2, installed in step 4, checked in steps 6, 7 and 8): AbyssWolf Avatars** (Qhimm catalog, User Interface, `iros://Url/...AbyssWolf.7z`,
    a `.7z` Url, 3440 KB in the catalog, 440 KB on the server, mod author AbyssWolf). The catalog says "Custom character
    avatars by AbyssWolf": in game, the character avatars in the main menu (and on the save/load screen) are AbyssWolf's
    art, not the original portraits. Search for `AbyssWolf`.
  - **The `.7z` Url mod: Jessie Mod** (Qhimm catalog, Miscellaneous, `iros://Url/.../Misc/JessieMod.7z`, a `.7z` Url,
    1980 KB in the catalog, 828 KB on the server). The Qhimm catalog still links it as a `.7z` Url, so M4b-R31's first
    choice stands. Its change ("Talk to Jessie in the Elevator to have her temporarily join your party") needs the
    Shinra elevator, so it is only installed here (step 4), not looked for in game.
  - **The GDrive mod (step 9): Curse Ring Challenge** (Qhimm catalog, Gameplay, `iros://GDrive/1mHgKmHynUN7oMXtO9bUeujnooPjZEH0m`,
    152 KB in the catalog, v1.2). Still GDrive. It installs as an `.iro` (not checked in game).
  - **The large Url mod (steps 10, 11): [Retexture] HD Battle Scenes** (Qhimm catalog, Battle Textures,
    `iros://Url/.../BattleTextures/[Retexture]FelixLeonhartMagochocoboBloodshotTeam_Avalanche.7z`, a `.7z` Url). The
    server says 322,791,818 bytes (about 308 MiB; the catalog's own figure, 498,000 KB, is too high), and answers a Range
    request with 206 (checked with curl). It is the smallest Url `.7z` over 300 MB, and under 1 GB, in either catalog.
    Its other `.7z` Url neighbours are larger: HD Field Scenes 791 MB, SYW Spells Textures 517 MB, Finishing Touch 1.09 GB.
    The catalog does not say what unpacks to: read `launcher: un7z: dictionary <n> MB, unpacks to <m> MB` from nx.log;
    step 11 needs <m> over 100 MB (HD battle scenes should unpack well over that; if it does not, say so and use HD Field
    Scenes instead).
- **Card (Claude, before Zak):**
  1. `ftp.py mv` M4a's folders aside: `/ff7-recomp-nx` to `/ff7-recomp-nx.m4a`, and `/switch/ff7-recomp-nx` to
     `/ff7-recomp-nx.m4a/switch-nro`. The card is clean, and the old saves are kept.
  2. Copy one of Zak's own PC saves from `/ff7-recomp-nx.m4a/game/save/` to `/ff7-import/` on the card, for the import row.
  3. Run, on the Mac,
     `"$PY" builder/ff7nx_build.py --kit build/kit/kit-switch2-<VERSION>.zip --ff7 "$FF7_INSTALL" --out build/m4b-exit --ftp "$FF7NX_CONSOLE"`.
     Expected: exit 0. There is no `config/launcher.json` on the card (a first run).
- **env.txt:** as the builder staged it (no `FF7NX_L_KBD`, so the in-app keyboard is on).
- **Zak's steps, the exit test (design §7):**
  1. Start FF7 Recomp NX from hbmenu. The launcher shows Home with the kit's version. Moving the cursor with the D-pad
     plays FF7's cursor sound, once per move (not the cursor sound and an error buzz together; touch plays the cursor
     sound only).
  2. Get mods: the catalogs refresh (the progress line, then the lists). Open Latest, then a category, then search with the
     in-app keyboard (`ff7l::open_text_keyboard`, M4b-R32) for `AbyssWolf`. With the D-pad type the name, Shift (Y, or the
     key) one-shot for the capital, X or the Space key for a space, B for Backspace. After using touch, the first A press
     only switches borealis back to button input and presses nothing; press A again.
  3. The keyboard, in full (from Q-M4b-5): tap keys, Shift, Del and OK with touch; the row shows the text. Reopen the
     field: it starts with the text and focus is on OK. Hold B until the text is empty (the page stays open), release B,
     press B once more: the page closes and the row is unchanged. Reach the 32-character limit: further keys do nothing; OK with
     `+`. Also, with the same keyboard, type a profile name (Mods page, "New profile"; the limit there is 40) and
     open Settings → "Add a catalog…" (the catalog link field) once, then cancel with B.
  4. Install AbyssWolf Avatars. Accept the conflict dialog if one shows. Downloads shows Downloading, Installing, then
     Installed. Then install Jessie Mod too (the small `.7z` Url path).
  5. Settings → Display: turn on "Show the frame-rate counter", and set the aspect to "4:3, original".
  6. Mods: AbyssWolf Avatars is listed and enabled.
  7. Play. The game shows the FPS counter, the 4:3 side bars, and AbyssWolf's avatars in the main menu. (Every Play in
     this round, here and in steps 13, 16, 17, 18 and 19, must reach the game: write down any that crashes before the game
     starts, with the step number. No extra Plays are needed.)
  8. Quick menu → Quit to launcher. Mods: the mod is still installed and enabled. Settings still show the changes.
  9. On Home, "Quit to hbmenu": hbmenu shows, with no error dialog.
- **Also in this round:**
  10. **GDrive:** install Curse Ring Challenge. Installed.
  11. **Resume across a relaunch:** start [Retexture] HD Battle Scenes. At about 30 %, press HOME and Close. Start again:
      Downloads shows it continuing from about 30 %, not 0. Let it finish (it is a `.7z` under 1 GB: this measures the
      memory during a 7z unpack).
  12. **HOME → Close during a 7z unpack:** remove the mod, then install HD Battle Scenes again (it installs from the kept
      download if one is left). While Downloads shows Installing, press HOME and Close. Start again: Mods never lists a
      half mod; Downloads lists the item again and it installs from the kept download (or shows Failed with the Java's
      "the launcher closed while installing this mod. Retry, or remove it from the list" if the process died, and Retry
      installs it).
  13. **Save import:** Save states and saves → "Import saves…". The file browser starts at the top of the card
      (`sdmc:/`): pick the folder `ff7-import`, then the save file (only folders, zips and save-named files are listed; B
      closes the browser). A "Reading the saves…" toast shows, then a message reading `<file name>: 1 save imported into
      Save 1. In game: Continue, then pick Save 1.` (the number may differ if Save 1 is in use). Play → Continue: that
      save loads.
  14. **HOME → Close** from the launcher at idle. Start again: no message about the last run.
  15. **Menu sounds:** cursor, OK, back and error are audible. Settings → Menu sounds off: silent. Then on again. At the
      end of a list, holding the D-pad: the error buzz must not stutter at the key-repeat rate (listen).
  16. **120 FPS:** Settings → Frame rate → "120 FPS (experimental)" → Play. The counter reads near 120 on a field. Quit to
      launcher, and set 60 FPS again.
  17. **Button map:** Controller → swap A and B → Play. A cancels in a menu. Quit to launcher, then Reset.
  18. **Layouts:** Settings → Controller → "Button positions": "Xbox positions" → Play → the confirm and cancel buttons
      follow the Xbox positions; back to "Nintendo positions" → Play → the usual ones. `config/env.txt` shows
      `FF7NX_PAD_LAYOUT=` as chosen, and every other line of it is unchanged.
  19. **Catch-up and Sharpen:** Settings → Frame rate → "Skip frames to keep normal speed" is on by default; play a heavy
      field or a battle at 60 FPS and the game keeps normal speed (no slow motion). Turn it off → Play: the game may play
      slower in a heavy scene. Turn it on again. Settings → Display → Sharpen: pick 50 % → Play: the picture is crisper
      than at "off", then set it back to off.
  20. **The FFNx edits of #122 and #116:** with a sound mod enabled (any mod with sfx), play a battle and a field: sound
      effects are not cut off after a while or until a restart, and a repeated sound restarts cleanly. A mod with a
      field-model list does not crash the game.
  21. **Mod Trimmer, "Waiting…":** on a mod's page, Trim… while the start-up mod check is still running (right after a
      start with many mods): the dialog shows "Trimming <mod>…" with "Waiting for the mod check to finish…" on a line under it at the same time (that
      line becomes a percentage once the trim runs), then closes when done;
      Cancel while it waits leaves the mod untouched. Trim an `.iro` once and look at the mod afterwards (Horizon unlink of
      an open file; a `.bak` replaced through `replace_keep_bak`).
  22. **Start-up warm-up time:** with the real mods folder (the mods above plus Zak's own, if any), note how long after the
      launcher shows Home the mod pages stop saying "Checking your installed mods for conflicts…"; and that Remove is
      refused only while that warm-up runs.
  23. **Quit to hbmenu** from Home: clean.
- **What Claude reads:**
  - nx.log at each launcher start:
    - `nx: mode launcher`;
    - `nx: launcher services: opened (0 failed)`;
    - the heap lines;
    - `launcher: catalog refresh: 2 catalogs, N mods` and any `launcher: catalog problem:` lines;
    - for the keyboard: `nx: launcher: keyboard opened (<field>, onscreen, max 32): no library applet`, then
      `nx: launcher: keyboard done (<n> chars, onscreen)` for each OK (none for a B cancel), `FF7NX_L_KBD=onscreen` in the A/B
      line, and no `library applet: the system keyboard` line; the focus timeline shows no change but the start;
    - each install's `launcher: queue: <id> <phase>` and `launcher: fetch <id>: HTTP <code> from <bytes>` lines;
    - for a 7z, `launcher: un7z: dictionary <n> MB, unpacks to <m> MB` with the heap lines before and after;
    - `nx: launcher: Play`, and the next-load line;
  - nx.log at each exit: `all N thread(s) made have ended`, and no `svcExitProcess`;
  - for steps 11, 12 and 14, `nx: launcher: the system asked the program to exit`, the clean exit lines, and no unclean
    marker on the next start;
  - for step 11, `launcher: queue: restored <id> (resume from <bytes>)` and `launcher: fetch <id>: HTTP 206 from <bytes>`;
  - for step 12, the unpack's `cancelled` and, on the next start, the item's restore line. Also (the carried
    `std::timed_mutex` note): if a second 7z is queued while one unpacks and then cancelled while waiting, the cancel must
    return within a second (Horizon emulates the timed mutex; fallback `try_lock` + `sleep_for(50ms)`);
  - for step 15, `launcher.log` has the `audio: closed: voices stopped, update, mempool detached, update, removed, voices dropped, audrvClose,
    audrenExit, memory freed` line and no `audio: mempool <n> not removed (...)` line;
  - for step 21, `launcher: trim <file> queued`, `started`, `done, N file(s), M bytes`, and any `launcher: trim: put ... back`;
  - for step 22, the `launcher:` warm-up lines and the time between Home and the last "Checking" row;
  - for the `utime` note: a save import or a mod placement logs no `utime` failure;
  - in game mode:
    - `nx: button map 1,0,2,...`;
    - `nx: nwindowSetFrameRates(120,60,vrr) rc 0x0 (fps limiter 4)`, then 60 again, and the withdrawal line at game exit;
    - FFNx's `show_fps`; `[boosters] defaults: ... catch-up on` (and `off` after step 19) and `sharpen` in `FFNx.toml`;
    - the mod's overlay lines;
    - M3-R2's frame lines;
  - on the card: `config/launcher.json` holding the settings (`catch_up`, `sharpen`, `pad_layout`), `mods/profile.xml`,
    `mods/catalog_installed.json`, and `game/FFNx.toml` with `show_fps = true` and `aspect_ratio = 0`.
- **Not run here (known, left for later):** HOME followed by the next NRO load can crash before the next NRO's log header
  (Q-M4b-3, closed as worked around). If a step above is followed by that crash, note which step and carry on; it is not a
  Q-M4b-4 failure unless it also happens with no HOME press.

### Q-M4b-5: the in-app keyboard (round 9, build/try8), BATCHED with the next console round (Tasks 14-16), not run on its own

Status: **superseded by Q-M4b-4** (M4b-R38, 2026-12-11: folded into Q-M4b-4 as steps 2, 3 and 7; do not run on its own). Was: open, queued 2026-12-10. Build: the Task 14-16 round's NRO. Record build (round 9, not uploaded): `v2.0.10-240-g096681d`, `build/try8/ff7-recomp-nx.nro`, 181733585 bytes, sha256 60c30832c45ef7bd375fa82e20235a6e2dc809717a171f3c9798aec08a87d53e. This record build predates round 9 fix round 1 (held-B, pop-before-on_ok, focus start, atexit-free layout); the next console build (Tasks 14-16) carries the fixes and runs the ELF guards.
1. From hbmenu start FF7 Recomp NX (no env.txt, so `FF7NX_L_KBD=onscreen`). Choose "Type": the keyboard page opens. (After using touch, the first A press only switches borealis back to button input and presses nothing; press A again.)
2. With the D-pad type a name (say `Cloud`), using Shift (Y, or the key) for the capital: Shift is one-shot, so only
   the next character is capital. Use X (or the Space key) for a space, B for Backspace.
3. Again with touch only: tap keys, tap Shift, tap Del, tap OK. The row shows the text.
4. Reopen "Type": it starts with the text and focus is on OK. Hold B until the text is empty (the page stays open), release B, then press B once more: the page closes and the row is unchanged.
5. Reach 32 characters: further keys do nothing. Then OK with `+`.
6. Play three times (Quit to hbmenu is not needed; Play returns through the game's exit as before). Expect 0 crashes
   and no focus loss logged (`nx.log` focus timeline shows no change but the start).
Expect in nx.log: `nx: launcher: keyboard opened (Type, onscreen, max 32): no library applet`, then
`nx: launcher: keyboard done (<n> chars, onscreen)` for each OK (none for a B cancel), and `FF7NX_L_KBD=onscreen` in the
A/B line. No `library applet: the system keyboard` line.

### Q-M4b-3 try 7: launcher -> Play with the focus handling mode fixed (round 8), arms F, C (G optional)

Status: **not uploaded, awaiting controller** (M4b Task 2 fix round 8, 2026-12-06). Nothing goes to the card until the
controller says so. Why: try 6 showed any focus loss (system keyboard or HOME) while the application's focus handling
mode is SuspendHomeSleepNotify can make the NEXT NRO loaded into the process die before main. SDL3 sets that mode in
SWITCH_VideoInit; the stub launcher, which keeps libnx's SuspendHomeSleep, was 5/5 clean
(the working note `q-m4b-3-sdl-borealis-investigation`).

- **Changes:** the launcher sets SuspendHomeSleep right after borealis' createWindow (`FF7NX_L_FOCUSMODE=default`, the
  default; `sdl` leaves SDL's mode, the control). `FF7NX_L_SETTLE_MS` now defaults to 0 and borealis' nx-0003 clear is
  off unless `FF7NX_L_SYSBTN_CLEAR=1`. The game keeps SuspendHomeSleepNotify by default (`FF7NX_G_FOCUSMODE=notify`):
  its HOME pause (audio and rumble) needs the Background focus state, which only Notify delivers.
  `FF7NX_G_FOCUSMODE=default` gives the game SuspendHomeSleep, which trades the in-game HOME pause for the test (arm G).
  The focus timeline line now counts every applet hook type. nextload.txt carries `fm=default|sdl`.
- **Build:** `v2.0.10-237-gf185684` (commit f185684; borealis re-patched with tools/setup.sh first, round 8 fix round 1), `tools/nx/build_switch2.sh --game` (brls), kept at
  `build/try7/ff7-recomp-nx.nro` (181729489 bytes, sha256 823640315dbae5aa79a3e1b8e630380c5688e44a2793890d38163890747d5256). Not staged or uploaded. Pushed to the card, once the controller
  approves, as try 6 would have been (that one file with `tools/nx/ftp.py put`). The hbmenu title line shows the version.
- **env.txt per arm (Claude sets it over FTP; Zak uses FF7NX_L_KBD=system for keyboard runs):**
  - arm F: `FF7NX_L_KBD=system` for the keyboard half, none for the HOME half (shipping defaults: launcher default,
    game notify);
  - arm C: `FF7NX_L_KBD=system` and `FF7NX_L_FOCUSMODE=sdl`;
  - arm G (optional): `FF7NX_G_FOCUSMODE=default`.
- **Zak's steps (about 10-15 minutes):**
  1. **Arm F (shipping defaults):** 8 times: Type with the system keyboard, OK, Play at once (no HOME). Then 8 times:
     press HOME in the launcher, wait about 2 s, go back, Play. Expect 0/16 if the mode is the cause.
  2. **Arm C (`FF7NX_L_FOCUSMODE=sdl`):** 8 times: system keyboard, OK, Play. Expect about 3/8 (try 6 arm K).
  3. **Arm G (optional, `FF7NX_G_FOCUSMODE=default`; this trades the in-game HOME pause for the test):** 5 times: start
     the game, press HOME in the game and come back, then Quit to launcher from the quick menu. Expect 0 crashes.
  After a crash: "Something went wrong": OK and start again from hbmenu; a black screen over 15 s: HOME, Close the
  software, start again. Restore as in try 6 if KaiHEN or hbmenu misbehave.
- **Log lines Claude reads (nx.log):**
  - the start, `nx: launcher A/B (env.txt): FF7NX_LAUNCHER_UI=brls FF7NX_L_EXITLOCK=1 FF7NX_L_CONVERGE=1
    FF7NX_L_FAILSAFE=1 FF7NX_L_KBD=<k> FF7NX_L_SETTLE_MS=0 FF7NX_L_DRAIN=1 FF7NX_L_FOCUSMODE=<m> FF7NX_L_SYSBTN_CLEAR=0<end>`,
    per arm: arm F's keyboard half `KBD=system FOCUSMODE=default`, no `: the default`; arm F's HOME half `KBD=picker
    FOCUSMODE=default`, ending `: the default`; arm C `KBD=system FOCUSMODE=sdl`, no `: the default`; arm G `KBD=picker
    FOCUSMODE=default`, ending `: the default` (FF7NX_G_FOCUSMODE is the game's and not in this line);
  - arms F and G: `nx: launcher: focus mode SuspendHomeSleep after createWindow rc 0x0`; arm C: `nx: launcher: focus mode
    left as SDL set it (SuspendHomeSleepNotify)`;
  - arm G in the game: `nx: appletSetFocusHandlingMode(SuspendHomeSleep) rc 0x0` (default games log `(SuspendHomeSleepNotify)`);
  - each Play: `nx: launcher: focus timeline: ...; hooks: focus N, resume N, operation-mode N, performance-mode N, other N`
    (a resume with no focus message stamps the time, so it shows as `0 change(s)` with a last-change time; the census's
    `resume` count tells that case apart from no event at all);
  - a crash at the next start: `nx: FAILED RELAUNCH: ...; the launcher before it: la=<k> focus_ms=<ms> msgs=<m> fm=<default|sdl>`.
- **What decides it:** arm F 0/16 and arm C crashing: the mode is the cause, keep the launcher call (and consider the SDL
  source patch for LunaNX). Arm F crashing after HOME only: add borealis' system-button patch (the investigation's
  secondary fix). Arm F crashing after the keyboard: the mode is not enough; back to Zak. Arm G runs the game under
  SuspendHomeSleep, so a crash there means the game's mode is NOT the cause (the exit crashes without Notify too: look
  at the exit path itself); 0/5 there says nothing against Notify. **No arm tests the shipping game path** (game on
  notify, HOME in the game, Quit to launcher); if try 7 is clean it stays untested until a later run.

### Q-M4b-3 try 6: launcher -> Play with no library applet (round 7: Fixes A, B, C), arms 1, 3, 4, 5 (2 optional)

Status: **superseded by try 7** (console: any focus loss under SDL's SuspendHomeSleepNotify mode can kill the next NRO). Was: **not uploaded, awaiting controller** (M4b Task 2 fix round 7, 2026-12-05). Nothing goes to the card until the
controller says so. Why: try 5 run A crashed 7 of 16 Plays, every one after the system keyboard (and Zak pressed HOME
on each of those Plays too); run C, with no keyboard and no HOME, crashed 0 of 8
(the working note `q-m4b-3-focus-investigation`). nx.log did not log HOME, so the keyboard
and HOME were never separated. This round separates them.

Everything new runs in the launcher, before exit(). Game mode, the --play load and the exit path after the atexit
handlers are as in try 5 (tests/nx/test_exit_path_guard.py unchanged, also run on the linked ELF; the new
tests/nx/test_launcher_no_libapplet.py checks on the ELF that no launcher function calls a library applet except the
`FF7NX_L_KBD=system` branch).

- **Fix A (the default):** "Type" opens a borealis page instead of the system keyboard: an OK row, then
  "Character 1" to "Character 32", each opening a list of characters (A picks, B backs out of the list). The text so
  far shows at the top. OK (or +) keeps it; B on the page goes back without it. No library applet is shown.
  `FF7NX_L_KBD=system` brings the system keyboard back (the control arms).
- **Fix B:** Play waits until focus has been InFocus for `FF7NX_L_SETTLE_MS` (default 3000) since the last focus change
  or keyboard return, and never while the keyboard is open. A Play pressed too early shows "One moment: Play is ready in
  N s" at the bottom and "one moment" on the Play row; the row clears when Play is allowed, and Play is pressed again.
  `FF7NX_L_SETTLE_MS=0` turns the wait off. After borealis has gone, the launcher takes the applet messages still
  queued (at most 0.5 s) and logs the focus before exit(); `FF7NX_L_DRAIN=0` turns that off. Every focus change
  (keyboard on top = OutOfFocus, HOME = Background, back = InFocus) is now an nx.log line.
- **Fix C:** borealis' system-button thread no longer spins after a HOME or Capture press (patches/borealis/nx-0003;
  `FF7NX_L_SYSBTN_CLEAR=0` is the old behaviour).

- **Build:** `v2.0.10-231-g454f4de` (commit 454f4de), `tools/nx/build_switch2.sh --game` (brls), kept at
  `build/try6/ff7-recomp-nx.nro` (181729489 bytes, sha256 56dad91c51c5ac50d257fd83db60d6737b42195a6638cf77494931e1fc493219). Not staged or uploaded. Pushed, once the
  controller approves, as try 5 was: that one file with `tools/nx/ftp.py put` to `/switch/ff7-recomp-nx/ff7-recomp-nx.nro`
  (the romfs is inside the NRO; nothing else on the card changes). The hbmenu title line shows the version.
- **Card, before the push (Claude, over FTP):** rename any `logs/nextload.txt`, `logs/crash.txt` and
  `logs/ab_rotate.txt` to `*.try5.txt`; keep a copy of `config/env.txt` if there is one, then remove it (arm 1 runs
  on the defaults). Note nx.log's line count, so each arm's lines can be found.
- **env.txt per arm (Claude sets it over FTP before each arm, and reads nx.log after it):**
  - arm 1: no env.txt (or no `FF7NX_L_` lines): the picker, settle 3000, drain on;
  - arm 3: `FF7NX_L_KBD=system` and `FF7NX_L_SETTLE_MS=0`;
  - arm 4: `FF7NX_L_SETTLE_MS=0`;
  - arm 5: `FF7NX_L_KBD=system` and `FF7NX_L_SETTLE_MS=0`;
  - arm 2 (optional, last): `FF7NX_L_KBD=system` (settle at its default, 3000).
  Each launcher start logs its switches, so a mixed-up env.txt shows in the log.
- **Zak's steps, 8 Plays per arm, in the order 1, 3, 4, 5, then 2 if there is time (about 50 minutes in all).** In
  every arm, after each Play note what happened, with the Play's number:
  - the game starts: at the title (or the logos) open the quick menu and choose Quit to launcher;
  - "Something went wrong" / "Problem occurred": press OK and start FF7 Recomp NX again from hbmenu;
  - the dialog "The game can't be started safely right now...": OK, then HOME, Close the software, start again;
  - the screen stays black for more than 15 seconds after Play: HOME, Close the software, start again.
  1. **Arm 1 (Fix A):** start FF7 Recomp NX from hbmenu. Choose "Type": the picker page opens. Set Character 1, 2 and
     3 to any letters (A on a row, pick a letter, A), check the text at the top, then OK. The Type row shows the 3
     letters. Press Play at once. **Do not press HOME** in this arm. Repeat from "Type" (on the launcher page that Quit
     to launcher brings back, or after a fresh start) for 8 Plays.
  2. **Arm 3 (the control: the system keyboard alone):** choose "Type": the system keyboard opens. Type 3 letters,
     OK. Press Play at once. **Do not press HOME.** 8 Plays.
  3. **Arm 4 (HOME alone):** use the picker as in arm 1 (3 letters, OK), then press HOME, wait on the HOME menu for
     about 2 seconds, and go back to the game. Press Play at once. 8 Plays.
  4. **Arm 5 (keyboard, then hbmenu):** start from hbmenu, choose "Type", type 3 letters on the system keyboard, OK.
     Then choose "Quit to hbmenu" (not Play). hbmenu should show: note it if it does not, or if anything else goes
     wrong there. Start FF7 Recomp NX again from hbmenu and press Play at once, with no "Type" and no HOME in this
     start. That is 1 Play; 8 in all.
  5. **Arm 2 (optional, Fix B alone with the keyboard):** as arm 3, but Play may say "One moment". Wait for the Play
     row's "one moment" to clear (about 3 seconds after the keyboard closed), then press Play. 8 Plays.
  6. Leave the card as it is: Claude reads the logs over FTP.
- **What Zak should see:**
  - arms 1 and 4: no system keyboard at all; the picker page with an OK row and 32 character rows;
  - arms 3, 5, 2: the system keyboard, as in try 5;
  - arm 2: a "One moment: Play is ready in N s" message when Play is pressed within 3 s of the keyboard closing;
  - in no arm should Play show "One moment" when nothing took the focus (arm 1), and no arm should break hbmenu or
    KaiHEN.
- **Restore, at once, if KaiHEN or hbmenu misbehaves at all** (hbmenu does not open, another homebrew will not start,
  any KaiHEN error, an error that names the loader): stop the run. Claude puts back the M4a NRO,
  `build/m4a-exit/sd/switch/ff7-recomp-nx/ff7-recomp-nx.nro` (v2.0.10-180-g6c69616), at
  `/switch/ff7-recomp-nx/ff7-recomp-nx.nro` over FTP, and Zak reboots the console. If FTP is not up, Zak reboots
  first, then Claude restores the NRO.
- **Log lines Claude reads (nx.log, exact text; `<...>` is a value):**
  - each launcher start: `nx: launcher A/B (env.txt): FF7NX_LAUNCHER_UI=brls FF7NX_L_EXITLOCK=1 FF7NX_L_CONVERGE=1
    FF7NX_L_FAILSAFE=1 FF7NX_L_KBD=<picker|system> FF7NX_L_SETTLE_MS=<0|3000> FF7NX_L_DRAIN=1` (arm 1 ends in
    `: the default`), then `nx: launcher: focus at the start: <InFocus|...>; Type uses <the D-pad picker (no library
    applet)|the system keyboard (FF7NX_L_KBD=system: a library applet)>; Play settles <S> ms after a focus change`;
  - the picker (arms 1, 4): `nx: launcher: picker opened (Type, 32 positions): no library applet`, then `nx:
    launcher: picker done (3 chars)` (or `nx: launcher: picker cancelled (0 chars)`);
  - the keyboard (arms 3, 5, 2): `nx: launcher: library applet: the system keyboard (FF7NX_L_KBD=system), <k> in this
    start`, then `nx: launcher: swkbd done (3 chars)` (borealis calls back before openForText returns), the focus
    lines, and last `nx: launcher: library applet returned (the system keyboard); focus now <state>`;
  - every focus change, as it came: `nx: launcher: focus: <InFocus|OutOfFocus|Background> at <ms> ms after the
    launcher start` plus ` (a library applet on top)` for OutOfFocus and ` (HOME menu or sleep)` for Background (arm
    4 must show a Background line before each Play; arms 1 and 3 none);
  - each Play: `nx: launcher: Play`, then `nx: launcher: focus timeline: <n> change(s); <last <state> <ms> ms before
    Play|no change since the start (<state>)>; library applets shown <k>[ (last returned <ms> ms before Play)];
    OutOfFocus seen <h>; Background (HOME) seen <b>`, then one of `nx: launcher: Play gate (settle <S> ms): go`,
    `... waited <W> ms`, `... wait <ms> ms more (focus <state>): not yet (FF7NX_L_SETTLE_MS=0 turns the wait off)` or
    `... refused: library applet open`; then try 5's `Play check` line;
  - after borealis has gone, before exit(): `nx: launcher exit: before exit(): focus <state> held <ms> ms, <m> applet
    message(s) drained (<types>|none), operation mode <0|1>, exit request <0|1> (drained, <t> ms)`;
  - a good Play: `nx: next load: envSetNextLoad(...) rc 0x0`, then `nx: relaunched in <n> ms (next load: play)`;
  - a crash, at the next start: `nx: FAILED RELAUNCH: the next load (play) set <ms> ms ago never reached its main;
    this start is from hbmenu (no argument); the launcher before it: la=<k> focus_ms=<ms> msgs=<m>` and the error
    report lines (la is the number of keyboards shown in the dead launcher start; focus_ms how long it had been in
    focus at exit());
  - launcher.log (only the last start's survives): `SWITCH_SYSTEM_BUTTON: button=1 not claimed: event cleared
    (nx-0003)` after a HOME press (button 0 is Capture).
- **What decides it** (0 crashes in 8 at try 5's rate has a chance of about 1%):
  - **Arm 1 0/8 and arm 3 at least 2/8:** the keyboard is the trigger and Fix A removes it. Keep the picker.
  - **Arm 3 0/8:** the keyboard alone does not trigger it; try 5's crashes needed HOME as well (or were chance).
    Arm 4 then decides.
  - **Arm 4 crashes:** HOME alone is a trigger. Keep Fix B on (`FF7NX_L_SETTLE_MS=3000`, the default) and repeat arm 4
    at the default next round; the timeline and before-exit lines give each crash's timing.
  - **Arm 5:** Quit to hbmenu and the next Play fine while arm 3 crashes: the bad state is the launcher process's own
    (H1), not KaiHEN's reload (H2). A crash here (at hbmenu, or the Play after it) points to the reload (H2), and the
    "exit to hbmenu and start the game from there" fallback would not help.
  - **Arm 2 0/8 with arm 3 crashing:** the settle wait alone is enough (H1a, a time window).
  - **Arm 1 crashes:** Fix A is not enough. The FAILED RELAUNCH line should show `la=0`; the next step is exit-path or
    loader work, which goes back to Zak.
- **Files Claude fetches:** `logs/nx.log`, `logs/crash.txt`, `logs/launcher.log`, `logs/nextload.txt` if present.

### Q-M4b-3 try 5: launcher -> Play with the Play fail-safe (rounds 5 and 6)

Status: **failed, superseded by try 6** (run 2026-12-05: run A, 16 interrupted Plays, 7 crashed before the game's main
with clean Play checks and clean heap leases; run C, 8 Plays with no keyboard and no HOME, 0 crashed). The text below
is kept as it was run. Was: **not uploaded, awaiting controller** (M4b Task 2 fix round 6, 2026-12-05). Nothing goes to the card until
the controller says so; Zak's ruling is that the console comes back only when we are very confident the launcher exits
cleanly. This entry replaces round 5's try 5 (never run): the build below has round 5's changes too.

Everything new runs in the launcher, before exit(). Game mode, the --play load and the exit path after the atexit
handlers are as in try 3 (tests/nx/test_exit_path_guard.py, also run on the linked ELF).

- **Round 5 (kept):** once borealis has gone, `SDL_Quit()`, the focus handling mode and the wireless priority back to
  the defaults, the 120 Hz request withdrawn; the services closed; the malloc arena (the heap the next load reuses at
  the same addresses) walked with svcQueryMemory and waited for while a block is still lent or IPC-mapped.
- **Round 6, at Play (borealis still up):** the menu sounds' audren and the sockets are closed, then the launcher waits
  up to 3 s for the memory it saw those services take: the sockets' at start, audren's at the first sound, and any
  keyboard memory still lent after the keyboard closed (the "lease watch").
  - All given back: borealis is torn down and Play goes ahead as before.
  - Still held: no teardown and no next load. A dialog says "The game can't be started safely right now. Press HOME
    and close the software, then start it again." Play stays disabled; the rest of the page works (silent, offline).
- **Round 6, after the teardown:** the whole arena again, with the threads' own stacks left out (round 5 counted
  them as lent), waited up to 3 s. If a block is still lent and the exit would load the game, the launcher sets no
  next load and does not return to hbmenu either (hbloader loads both into this heap). The screen stays black until
  HOME -> Close; the process then ends through exit() with no next load. If HOME -> Close came already, after Play
  was pressed (during its 3 s wait, say), the launcher sets no next load and exits at once.
- **Controls:** `FF7NX_L_FAILSAFE=0` (rotation variant `nofailsafe`) is round 5's Play: no close and check at Play,
  and a lease still held after the teardown is only logged. `FF7NX_L_CONVERGE=0` with it (variant `legacy`) is try
  3's exit.

- **Build:** `v2.0.10-225-gf60672b` (fix round 6 and its review fixes, commit f60672b; NRO 181688529 bytes, built and
  linked on the Mac, not staged or uploaded), `tools/nx/build_switch2.sh --game` (brls), pushed with `stage_sd.py push` (no --reseed),
  once the controller approves. The hbmenu title line shows the version.
- **Card, before the push:** remove try 4's `logs/boot_stage.txt` and `logs/ab_rotate.txt`; rename any
  `logs/nextload.txt` and `logs/crash.txt` to `*.try4.txt`; keep a copy of the card's `config/env.txt`.
- **env.txt for run A:** no `FF7NX_L_` lines at all (every switch at its default; the fail-safe on).
- **Run A, steps (Zak), about 20 minutes.** Every borealis Play that crashed in tries 2 and 3 came after the launcher
  had been interrupted (the keyboard opened, or HOME and back), so every Play here is interrupted first:
  1. Start FF7 Recomp NX from hbmenu.
  2. On the launcher page: open "Type", type 3 letters and press OK, then press HOME and go back to the game.
  3. Press Play. One of four things happens; note which, with the Play's number:
     - the game starts: at the title (or the logos), open the quick menu and choose Quit to launcher;
     - the dialog "The game can't be started safely right now...": press OK, then HOME, Close the software, and start
       FF7 Recomp NX again from hbmenu;
     - the screen stays black for more than 15 seconds after Play: press HOME, Close the software, and start again
       from hbmenu;
     - "Something went wrong": press OK and start again from hbmenu.
  4. Repeat steps 2-3 until there are **16 Plays**. Plays from both kinds of launcher start count.
  5. Leave the card as it is: Claude reads the logs over FTP.
- **Run B, the control (after Claude has read run A, about 10 minutes):** Claude sets env.txt to the one line
  `FF7NX_L_FAILSAFE=0`. Zak repeats steps 1-4 for **8 Plays**. This is round 5's Play: a crash here, with run A clean,
  says the fail-safe is what helps. Claude puts env.txt back afterwards.
- **Restore, at once, if KaiHEN or hbmenu misbehaves at all** (hbmenu does not open, another homebrew will not start,
  any KaiHEN error, an error that names the loader): stop the run. Claude puts back the M4a NRO,
  `build/m4a-exit/sd/switch/ff7-recomp-nx/ff7-recomp-nx.nro` (v2.0.10-180-g6c69616), at
  `/switch/ff7-recomp-nx/ff7-recomp-nx.nro` over FTP, and Zak reboots the console. If FTP is not up, Zak reboots
  first (try 4's breakage cleared with a reboot), then Claude restores the NRO.
- **Log lines Claude reads (nx.log, exact text; `<...>` is a value):**
  - start: `nx: launcher A/B (env.txt): FF7NX_LAUNCHER_UI=brls FF7NX_L_EXITLOCK=1 FF7NX_L_CONVERGE=1
    FF7NX_L_FAILSAFE=1: the default` (run B: `FF7NX_L_FAILSAFE=0` and no `: the default`);
  - the watch, at start and after the keyboard: `nx: launcher: lease watch: <socket|audren|swkbd> holds 0x<addr>
    +0x<size> (<kb> KB): the Play check waits for it`. Expected: one `socket` line at each start, one `audren` line
    at the first sound; a `swkbd` line only if the keyboard's memory was still lent once it closed. Device-mapped
    heap new in a watch gets `nx: launcher: lease watch: <what> device-maps 0x<addr> +0x<size> (<kb> KB): logged
    only, not waited for` (audren's mempool, if the audio service maps it for the DSP);
  - Play (run A): `nx: launcher: Play`, `nx: launcher services: socket closed at Play (the rest close after
    borealis)`, then one of:
    - `nx: launcher: Play check: <n> watched lease(s), <k> still held at first, all given back after <ms> ms (<p>
      pass(es))`: Play goes ahead;
    - `nx: launcher: Play check: no service was seen taking heap (...)`: Play goes ahead;
    - `nx: launcher: Play check: STILL HELD after <ms> ms ...: <k> of <n> watched lease(s), <kb> KB; the first:
      <what> 0x<addr> +0x<size>`, then `nx: launcher: FAIL-SAFE at Play (dialog-and-stay): ...`: the dialog;
  - a later Play in the same launcher start: `nx: launcher: Play refused: the fail-safe stopped a Play earlier in this
    launcher start`;
  - after the teardown (both runs): `nx: launcher exit: heap leases: ...` as in round 5, now ending in `; thread stacks
    left out: <kb> KB (<n> block(s) only stacks); <g> stack(s) whose mirror was not seen counted as leases` when
    there were any (expected `<g>` = 0), and the `heap block` lines;
  - HOME -> Close after Play was pressed: `nx: launcher exit: FAIL-SAFE: the system asked the program to exit after
    play was chosen (<n> block(s) still lent): exit() with no next load` (run B: `... after play was chosen; the
    exit goes ahead (FF7NX_L_FAILSAFE=0)`);
  - run A, still lent after the teardown: `nx: launcher exit: FAIL-SAFE after the teardown: <n> block(s) still lent:
    no next load and no return to hbmenu ...`, any `nx: launcher exit: FAIL-SAFE: <n> block(s) still lent after <s>
    s (was <m>) ...` while it waits, then at HOME -> Close `nx: launcher exit: FAIL-SAFE: the system asked the program
    to exit after <s> s ...` and `nx: exit to hbmenu: no next load`;
  - run B, still lent: `nx: launcher exit: <n> block(s) still lent; exit to play goes ahead (FF7NX_L_FAILSAFE=0)`;
  - a good Play: `nx: next load: envSetNextLoad(...) rc 0x0`, then at the game's start `nx: relaunched in <n> ms
    (next load: play)`;
  - after a crash, at the next start: `nx: FAILED RELAUNCH: ...` and the `nx: error report <k>/<n>: ...` lines.
- **What decides it:**
  - Run A has no crash in 16 interrupted Plays (dialogs and black screens allowed, each with its log lines): the
    fail-safe holds. If run B then crashes, the leases were the cause.
  - A dialog or a black screen comes with the block that was held: that block names the service (socket, audren,
    swkbd, or after the teardown its address and size). That is the next fix's target.
  - Run A crashes with a clean Play check and clean heap leases: the leases are not the (only) cause; theory 1b
    (applet, display or hid state) is next, and the launcher -> hbmenu -> Play route becomes the fallback to discuss.
  - Every Play in run A gets the dialog: the watch is catching something that is never given back while borealis is
    up (a false alarm). Run B's lines and the watched block's address say which; FF7NX_L_FAILSAFE=0 is the way round
    until it is fixed.
- **Files Claude fetches:** `logs/nx.log`, `logs/crash.txt`, `logs/launcher.log`, `logs/nextload.txt` if present.

### Q-M4b-3 try 4: launcher -> Play dies before the game's first log line (diagnostic build)

Status: **failed, harmful, reverted** (2026-12-05). Both Plays crashed at once (variants `base` and `all`). Each
crash also left KaiHEN unable to open hbmenu until a reboot, which try 3's crashes never did. Both exit trails stop
right after `__nx_win_exit done`. The instrumentation itself (the --wrap on libounce's exit calls, and the raw
fsp-srv session held through `__appExit`) is the prime suspect. Fix round 5 removed all of it, and
tests/nx/test_exit_path_guard.py keeps it out. The text below is kept as it was run. M4b Task 2 fix round 4. Try 3 passed the exits (no `still
running` lines) but Play still crashes now and then: "Something went wrong" with no code, and the `--play` load
writes nothing. Across tries 2 and 3, Play from a launcher started from hbmenu crashed 1 time in 3; Play from a
launcher reached by Quit to launcher crashed 2 times in 2. This build changes nothing by default. It adds:

- `logs/boot_stage.txt`: every load and every exit writes its stages, each one flushed, from the moment the SD card
  is mounted inside libnx's start-up to the old NRO's last call before it returns to hbloader. The next start
  copies the file into nx.log as `nx: boot trail:` lines, then empties it;
- a failed relaunch is now noticed: the next start finds `nextload.txt` still there, with a target that does not
  match how it was started. It then reads every error report since the Play (any error code, not only 2168-)
  into nx.log and `crash.txt`;
- launcher-only A/B switches in env.txt, rotated so that one pass tries them all with no env.txt edits;
- borealis', SDL's and Mesa's own output in launcher mode goes to `logs/launcher.log`.

- **Build:** `v2.0.10-210-g49564a7` (Task 2 fix round 4, commit 49564a7), `tools/nx/build_switch2.sh --game` (brls), pushed with
  `stage_sd.py push` (no --reseed). The hbmenu title line shows the version.
- **env.txt (set by Claude on 2026-12-05, with try 3's `nextload.txt` and `crash.txt` renamed to `*.try3.txt` so
  that they don't look like a new failure):** one line,
  `FF7NX_L_ROTATE=base,all,stub,base,all,gpuearly`
  Each launcher start (from hbmenu or by Quit to launcher) takes the next variant, in turn, and logs it. The count
  is kept in `logs/ab_rotate.txt` (not on the card yet, so the pass starts at `base`). The variants:
  - `base`: as try 3 (the control for the crash itself);
  - `all`: no exit lock, `SDL_Quit()` after borealis, and the focus-handling and wireless modes put back to the
    defaults before the exit;
  - `stub`: M4a's console page instead of borealis, with no launcher services (the control: no borealis at all);
  - `gpuearly`: Mesa's GPU device and the window closed by the launcher while nx.log is still open, not by the
    process exit.
- **Steps (Zak), about 20 minutes:**
  1. Start FF7 Recomp NX from hbmenu.
  2. Press Play. When the game reaches the title (or the logos), open the quick menu → Quit to launcher. On the
     `stub` variant the page is the plain text console: press A for Play there.
  3. Repeat step 2 until **24 Plays** in all (4 rounds of the 6 variants). Play from both kinds of launcher start
     counts.
  4. Whenever "Something went wrong" shows: press OK, start FF7 Recomp NX again from hbmenu and carry on counting.
     Note roughly which Play numbers crashed (it helps, but the logs have it too).
  5. Leave the card as it is: Claude reads the logs over FTP.
  If `all` never crashes and `base` does, Claude splits `all` into `exitlock0`, `sdlquit` and `applet` for a try 5.
- **Log lines Claude reads (nx.log, exact text, `<...>` is a value):**
  - at each launcher start: `nx: launcher A/B: rotation start <n> of '<list>' (6 variants): variant '<name>'`, then
    `nx: launcher A/B (env.txt): FF7NX_LAUNCHER_UI=<brls|stub> FF7NX_L_EXITLOCK=<0|1> ...`;
  - at each start: `nx: boot trail (<file>, <n> line(s), ...)`, one `nx: boot trail: t=<ms> <stage>` line for each
    stage, then `nx: boot trail: the last stage before this load: t=<ms> <stage>`. The stage names are
    `exit: ...` (the old NRO: `__nx_gpu_exit begins/done`, `__nx_win_exit ...`, `appletExit ...`,
    `_serviceGuardCloseAll ...`, `back to hbloader next (__nx_exit)`) and `load: ...` (`sdmc mounted`, `userAppInit`,
    `static initialisation begins`, `main`);
  - after a crash, on the next start: `nx: FAILED RELAUNCH: the next load (play) set <n> ms ago never reached its
    main; this start is <...>`, then `nx: error report <k>/<n>: <code>: <meaning> (report time ...)` and
    `nx: error report <k>/<n> fields: <key=value; ...>` (or `nx: no error report since then`). The same text is
    appended to `logs/crash.txt` with the line `last boot stage before this start: <stage>`;
  - a good Play: `nx: relaunched in <n> ms (next load: play)` in the game's log;
  - `gpuearly`: `nx: launcher A/B: __nx_gpu_exit returned after <n> ms; __nx_win_exit now`, and in
    `logs/launcher.log` Mesa's `Native GPU at exit: ...` lines;
  - `all`: `nx: launcher A/B: SDL_Quit() done` and `nx: launcher A/B: focus handling mode SuspendHomeSleep (rc 0x<rc>),
    wireless priority Default (rc 0x<rc>)`.
- **What decides it:** the stage at which a failed Play stopped. If it is in the old NRO's exit (no `back to hbloader
  next`), the teardown is at fault, and the last `exit:` line names the step. If it is after `back to hbloader next`
  with no `load:` line, it is hbloader or the new NRO's crt0 before the SD card is mounted, and the error code says
  which (`2347-` hbloader, `2345-` libnx's start-up, `2168-` a fault). If it is a `load:` line, the new NRO died at
  that point. Then: the crash rate for each variant (`stub` crashing as well rules borealis out).
- **Files Claude fetches:** `logs/nx.log`, `logs/crash.txt`, `logs/boot_stage.txt`,
  `logs/launcher.log`, `logs/ab_rotate.txt`.

### Q-M4b-3: console round 1, the borealis spike

Status: **closed as worked around (2026-12-10; M4b-R32)**, was open, try 3 run (exits passed; Play still crashes now and then: see Q-M4b-3 try 4 above), try 3 uploaded 2026-12-05 (see Build (try 3)). M4b Task 2: borealis (zakthompson/borealis@6bd27895, Moonlight's) and SDL3 in the game NRO's launcher mode, with the launcher-only services (M4b-R4; the exit lock is released by the process exit, M4b-R4/R5 as amended). A failure on the link, the exit or the memory stops the M4b plan for Zak (M4b-R17); a swkbd failure falls back to a D-pad character picker.

- **Try 1 (v2.0.10-197-g2f05ea3): FAILED at start.** Up to `nx: launcher: borealis up (1920x1080)` (heap free
  3043 -> 2822 MB), then `nx: launcher: borealis failed: Unable to load XML file "romfs:/xml/xml/spike.xml": error 3`
  (the code passed "xml/spike.xml"; borealis prepends "xml/"). The failure path stopped borealis' workers, but the
  NVK device thread and SwitchInputManager's system button thread were still running, so the exit took
  svcExitProcess. Fixed in try 2: the name is "spike.xml" (checked by tests/nx/test_launcher_xml.sh, in the `--game`
  build and nx_check --fast), and the failure path runs borealis' own exit (quit + one mainLoop pass), which deletes
  the platform and so ends both threads. Log copy: `<store>/archive/sdd-m4b/console/qm4b3-try1/nx.log`.
- **Try 2 and 2b (v2.0.10-205-gc644cbd): the page passed, Quit to launcher FAILED.**
  - The launcher page steps passed. The borealis cost was about 222 MB of heap. Play reached the game.
  - Try 2's first Play: the `--play` NRO died before its log header. This is plausibly the same cause.
  - Quick menu → Quit to launcher (try 2b, nx.log lines 1580-1690): `nx: exit: thread id <n> still running: entry
    +0x9b5f1a0, made from +0x9b5f2c4 < +0x9365274 < +0xf5954 < ...` three times, then `3 thread(s) still running ->
    svcExitProcess (HOME menu)` and "Something went wrong".
  - The cause: borealis' global thread pool (`ThreadPool::_global = new ThreadPool(...)`, thread_pool.cpp:105,
    made from `_GLOBAL__sub_I_thread_pool.cpp`). It started its worker threads at static initialisation, before main,
    in game mode too, where nothing stops them.
  - The fix (try 3): `patches/borealis/nx-0001-lazy-global-thread-pool.patch` makes the pool on first use. The
    `--game` build now runs `tests/nx/test_static_init_threads.py`, which fails if any `.init_array` entry reaches a
    thread start; on the try 2 ELF it names this pool.
  - Logs: `<store>/archive/sdd-m4b/console/qm4b3-try2/` and `.../qm4b3-try2b/`.
- **Build (try 3):** `v2.0.10-207-g6e60240` (Task 2 fix round 3, commit 6e60240; the NRO's title line in hbmenu
  shows it), `tools/nx/build_switch2.sh --game` with FF7NX_LAUNCHER=brls, staged in `build/nx-stage` and pushed with
  `stage_sd.py push` (no --reseed).
- **Try 3, what to look at first:** at each Quit to launcher, and at the game's exit, the line `nx: exit: all <n>
  thread(s) made have ended (...) -> return to hbloader`, with no `still running` lines. Then the whole list below.
- **env.txt:** unchanged (no `FF7NX_RELAUNCH` line).
- **Steps (Zak):**
  1. Start FF7 Recomp NX from hbmenu. The spike page shows within a few seconds, at full resolution, with text drawn.
  2. Scroll the 20 rows with the D-pad and the stick, flip the toggle, open the dialog and close it with A and with B.
  3. "Type": the system keyboard shows. Type `abc`, then OK. The row shows `abc`. Open it again and press B (cancel).
  4. Leave the page idle for 10 seconds.
  5. Play: the game reaches the title. Watch the logos (Q-M4b-1). Quick menu → Quit to launcher: the spike page
     shows. Do Play and Quit to launcher five times in all, noting any crash during the logos.
  6. On the spike page, "Quit to hbmenu": hbmenu shows, with no error dialog.
  7. Start again from hbmenu. Press HOME, then Close the software. Start again from hbmenu: the spike page shows, with
     no message about the last run.
- **Log lines Claude reads (nx.log), exact text (`<...>` is a value):**
  - start: `nx: mode launcher (no arguments)`;
  - `nx: launcher services: opened (0 failed)` (a failure is logged first as
    `nx: launcher services: <service> failed (rc 0x<rc>)`);
  - `nx: launcher: borealis up (1920x1080)` (or the handheld size);
  - two heap lines, `nx: heap total <n> MB, free <n> MB`: the first straight after `borealis up` (at start), the
    second 3 s after the first frame (at idle). The idle heap is recorded as the borealis cost;
  - step 2: `nx: launcher: toggle on` (and `nx: launcher: toggle off` for each flip back), and
    `nx: launcher: dialog OK` for the A close (the B close logs nothing);
  - step 3: `nx: launcher: swkbd done (3 chars)`, then
    `nx: launcher: swkbd done (0 chars): cancelled, or the keyboard did not open`;
  - step 5: `nx: launcher: Play`, then `nx: next load: envSetNextLoad("<self>", "<... --play>") rc 0x0`. In game mode:
    no `nx: launcher services:` line (the game is unaffected), and its M3 frame lines;
  - at each launcher exit (Play, step 6, step 7):
    `nx: launcher services: closed (the exit lock is released at the process exit)`, then
    `nx: exit: all <n> thread(s) made have ended (<n> ended unclosed, <n> no longer ours) -> return to hbloader`; never
    `nx: exit: <n> thread(s) still running ... -> svcExitProcess (HOME menu)`;
  - step 6: `nx: launcher: Exit`;
  - step 7: `nx: launcher: the system asked the program to exit`, then the same exit lines. The exit lock is released
    only by the process exit (libnx's `userAppExit`, after the atexit handlers: the thread line, the logs' close and the
    clean-exit marker; ruling M4b-R4/R5 as amended), so the next start's boot line reads
    `==== nx boot ==== (clock <n>; previous run exited cleanly; ...)` and there is no
    `nx: the previous run did not exit cleanly; ...` line;
  - lines that must NOT appear anywhere in the round: `nx: launcher: Play refused: <file> missing` (the card's game
    folder is complete), `nx: launcher: borealis failed: <what>`, `nx: launcher: borealis could not start
    (Application::init)`, and the failure path's teardown lines: `nx: launcher: borealis shut down after the failure
    (Application::exit)`, `nx: launcher: borealis' worker threads stopped after the failure (no window)`,
    `nx: launcher: borealis' shutdown after the failure failed too: <what>` and `nx: launcher: the failure was inside
    borealis' exit: not run again`. If a failure does happen, the teardown line after it must be followed by the
    `all <n> thread(s) made have ended` exit line (no svcExitProcess) when it is the `shut down ... (Application::exit)`
    one.

## Done

- Q-S1c-1 (2026-12-19, Switch 1 handheld, no mods and Echo-S): done; battles are limited by bgfx's render thread (its
  glFinish after every swap serialises CPU submit and GPU work). Analysis: the working note `analysis-q-s1c-1`;
  follow-up Q-S1c-2.
- Q-M4b-4 run 6 (2026-12-14, kit v2.0.10-306-ga09cea9): passed; R5-1 and R5-2 confirmed fixed, R5-3 (the crash after more testing) not reproduced in about 20 options dialogs and a trim for good. Q-M4b-4 is done. Record under "Closed and superseded".
- Q-M4b-4 run 5 (2026-12-14, kit v2.0.10-300-g763bfc6): step 1 text left-aligned but narrow (R5-1), the right stick
  scrolls, the D-pad reaches the trim confirm's buttons (pass) but not the options dialog's (R5-2); step 2 "Trim for
  good" on [Retexture] HD Battle Scenes, 583 files, 523084508 bytes, no crash after the message (pass: R4-1 fixed);
  further testing then a data abort (R5-3, not located: breadcrumbs added); step 3 not reached. R5-1, R5-2 fixed in
  `bee7e46`. Re-checked in Q-M4b-4 run 6. Record under "Closed and superseded".
- Q-M4b-4 run 4 (2026-12-14, kit v2.0.10-296-g3ca2653): the trim confirm wrapped inside the box with both buttons
  reachable; R4-2 (long text centred: now left), R4-3 (the right stick moved the focus instead of scrolling: now it
  scrolls) and R4-1 ("Trim for good" trimmed the mod, then a 2168-0002 crash: a closing dialog gave the focus to a row
  the Mods page had rebuilt away) fixed in `b15c919`. Re-checked in Q-M4b-4 run 5. Record under "Closed and superseded".
- Q-M4b-4 run 3 (2026-12-14, kit v2.0.10-292-g6ca06e1): passed but for R3-1 (the trim confirm's long text ran on one line outside the dialog: long plain-text dialogs now scroll in a frame, `32a3bc0`); the cross-language save-state refusal (M4b-R45) confirmed both ways. Re-checked in Q-M4b-4 run 4. Record under "Closed and superseded".
- Q-M4b-4 run 2 (2026-12-13, kit v2.0.10-287-g2df6ed4): passed but for R2-1 (an English state loaded under French crashed at the next field transition: now refused, M4b-R45 `cc3b486`), R2-2 and R2-3 (launcher layout and glyphs, `71b667e`); step 11 skipped by Zak. Re-checked in Q-M4b-4 run 3. Record under "Closed and superseded".
- Q-M4b-4 run 1 (2026-12-11, kit v2.0.10-269-gdb83bee): the M4b exit test passed; follow-ups F1-F9 fixed or ruled on (F2 known limitation, F9 the mod's windows), re-checked in Q-M4b-4 run 2. Record under "Closed and superseded".
- Q-M4b-3 (2026-12-10): worked around, not fixed. The in-app keyboard (round 9) removes the keyboard trigger; HOME-then-next-load remains a known issue (try 6/7 data, LunaNX reproduces). Entries kept under "Closed and superseded" for the data. Q-M4b-5 (2026-12-11, M4b-R38): folded into Q-M4b-4.
- M2 rounds 1–4 (2026-12-02/03): all passed. See NX_NOTES "M2 console bring-up".
- M3 console pass (2026-12-03, Switch 2, builds 1-3: v2.0.10-110-g326b23e, v2.0.10-122-gb66bca1, v2.0.10-123-gc236667). Summary in NX_NOTES "M3"; the full console results are in the SDD folder.
- Q-M3-1 (2026-12-03, build 1 v2.0.10-110-g326b23e): passed. Bring-up 50 PASS / 0 FAIL including detach; the game reaps detached threads. Doc fixes: the bring-up NRO lives at `/switch/ff7nx-bringup/ff7nx-bringup.nro` (hbmenu lists one NRO per folder), and it runs until Plus is pressed, not "to an end".
- Q-M3-2 (2026-12-03, build 1): passed. The fatal dialog stayed up; after OK all 21 threads ended and the heap was restored.
- Q-M3-3 (2026-12-03, build 1): passed. Steady 60 FPS in field, battle and menu (p99 <= 18 ms); spikes only at transitions.
- Q-M3-4 (2026-12-03, builds 1-2): passed. Manual save/load (build 1: depth 6560, shims 250/250); scripted launch A (build 2): save 27 MB in 0.6 s, load at the same depth, savemap checksum equal, 5 refusal checks passed, exit 0 after 15.9 s; quickboot `resume 1` loaded slot 1 (build 2, launch B). A state made by another build is refused by design, so resume needs a state from the same build. The savestate script runs during the train-arrival scene (before player control), so its 2 s walk moves nothing (minor, deferred: a wait-for-control step).
- Q-M3-5 (2026-12-03, build 1): passed. DataTest redirect, HextTest including the delayed write, profile; the game offers Save.
- Q-M3-6 (2026-12-03, build 1): passed. Logos and the opening FMV play; `sqlogo.avi` is absent in the Steam install (expected).
- Q-M3-7 (2026-12-03, build 1): passed. Limiter engaged at most once per second, one stall, one underrun, audio fine; HOME during a battle and back OK. Doc fix: HOME uses the system suspend, so no focus-park/paused/resumed lines are logged (do not expect them).
- Q-M3-8 (2026-12-03, build 2): passed. Rumble on the Pro Controller and the handheld Joy-Con (boosters rumble=2).
- Q-M3-9 (2026-12-03): build 2 failed (the overlay drew nothing: FFNx `Overlay::Render` looped on ImGui 1.92.9's always-0 `CmdListsCount`); fixed by nx-0012 (c236667); build 3 (v2.0.10-123-gc236667) passed. Docked 3840x2160 scale 6 and handheld 1920x1080 scale 3, both readable; speed 1-3x, Game menu (Triangle), save/load slot 3, Quit exit(0); FFNx.log `overlay: first frame drawn: 1 draw list(s), 460 vertices ... 2 draw call(s) in view 255`. Known behaviour (final review) then: the menu did not pause the game (in battle the ATB gauges kept filling while it was open). The menu now pauses the game (FF7_QUICKMENU_PAUSE, on by default; NX_NOTES "In-game quick menu"); the pause on the console is Q-M3-15 (open).
- Q-M3-10 (2026-12-03, build 2, docked): passed. 30 minutes: exit 0 after 1825.7 s, 107608 frames, saves 10 / loads 10, heap free 2144-2150 MB (one +4 MB step at minute 26, flat after), threads 9 flat, p50 16.7 ms, p99 19.7-20.9 ms. No battle reached from the slot. Observation: each minute's max frame is ~75-101 ms even without a state cycle (open in NX_NOTES "M3").
- Q-M3-11 (2026-12-03, build 2): passed. The built-in font fix applied once with the test hext neutralised (`[font] letter widths m w M W 8 -> 10`), text overlap gone; 5 saves in a row to slot 1, 0 failures; the Horizon rename returns EEXIST (errno 17) and the helper's fallback logged once.
- Q-M3-12 (2026-12-03): (a) passed on build v2.0.10-131-g1c978eb. Continue from a save in the first reactor (field 124, nmkin_4) started the field music at once (FFNx.log `ff7_field_music_id_to_midi_id: field_music_id=1`, `NxAudioEngine::playMusic: MAKORO`, `ff7_play_midi: music_id=6`). (b) seen on builds 2-3: no music after Continue from an md1stin save until the first battle. That is the original game's behaviour (the exe skips field 0x74 at 0x00613C74), and Zak chose to leave it.
- Q-M3-14 (2026-12-03, build v2.0.10-131-g1c978eb): passed. A state was saved in a battle, then the game was quit and relaunched. Loading it at the title was refused by design. After Continue, the load made the 250 shims at the load's check (`[shims] made 250 (at the load's check; the state lists 250)`), loaded at host stack depth 6560 (saved at 6560) with 0 missing, and went back into the battle. No boot-time shim registrar is needed.
- Q-M3-15 (2026-12-03, build v2.0.10-131-g1c978eb): passed. The menu held the game in the field and in battle: ATB stood still, there was no jump at the close, sound paused and resumed cleanly, and the opening FMV carried on in time (Zak). ff7.log has a `paused`/`resumed` pair for every opening, at 59-60 rounds a second (e.g. `resumed (mode 1 battle) after 1.7 s held (101 rounds)`). Launch 1's ff7.log rotated away, so the FMV step rests on Zak's eyes.
- Q-M3-13 (2026-12-03, build v2.0.10-131-g1c978eb): passed by Zak's ruling. The play session was about 12 minutes over 3 launches, all clean exits (return to hbloader), covering the pause, the battle state after a relaunch, and Continue music. The other gate items had passed on the console earlier the same day (Q-M3-3 frames, Q-M3-4 states, Q-M3-5 mods, Q-M3-9 quick menu and booster, the 30-minute Q-M3-10 soak). Zak waived a by-hand new game to the Sector 7 slums: the soak covers leaks, and frame pacing will be watched in later milestones. Frames in this session: battle 0.37-0.58% over 25 ms (p99 median 17-21 ms). Field 1.0% and 1.85% over 25 ms; most of the latter is five 5 s windows of frames at exactly ~200 ms, cause unknown (open in NX_NOTES "M3"). The frame-log pump's "window took" stayed at or under 0.17 ms.
- Q-M4a-1 (2026-12-03, build v2.0.10-137-g86817c1): passed. Steps 1-6: relaunches in 3690, 3728, 3708 and 4184 ms, heap override 8791 MB on every launch, Quit to hbmenu and the stub's Exit both a clean exit with no next load. Step 8: boot error 71 (loading the exe), relaunch to the stub in 3726 ms, Exit. Step 7 (`FF7NX_RELAUNCH=0`) skipped by ruling (the Mac tests cover it). Step 9 (HOME → Close on the stub): no dialog, but nx.log ends after the stub line and the next boot said the previous run did not exit cleanly, with no error report: the system ended the process before the stub saw the exit request. Carried to M4b: the real launcher must handle the pending exit request as game mode does (M2-R22).
- Q-M4a-2 (2026-12-03, build v2.0.10-142-g89e72c3): route 1 (switch-curl over libnx `ssl`) chosen. Run 1: 4/5 on each route, a curl 28 connect timeout to badssl.com (route 1 `expired`, route 2 `untrusted`), so rerun by the queue rule. Run 2: route 1 5/5 (summary 53 PASS / 0 FAIL; catalog 200, 119709 bytes; setups 200, 3776 bytes; expired, untrusted and wronghost all curl 60); route 2 5/5 (55/0; mbedTLS named expiry, untrusted CA and CN mismatch). Route 2 removed. See NX_NOTES "TLS (M4a)".
- Q-M4a-3 (2026-12-04, build v2.0.10-161-gf35953b, Curved TV CRT on; Zak played the reactor escape at 1x: "smooth 60fps throughout"): passed. Field (mode 0): 9391 frames, 2.91% over 25 ms raw; 251 of the 273 are 66.7 ms frames from the escape's field FMVs at their source 15 fps (five consecutive 5 s windows with p50 66.7 ms). Excluding those, about 0.25%; typical per-window p99 16.9 ms, with isolated 190-367 ms hitches at transitions. Battle: 4730 frames, 0.17%, p99 median 16.9 ms. Menu: 777 frames, 0.77%, p99 median 19.2 ms. M3-R2 PASS (field FMV frames, content rate, are excluded from its over-25 ms count: M4a ruling, NX_NOTES "M4a"). Claude restored the card's FFNx.toml from the copy.
- Q-M4a-4 (2026-12-04, kits v2.0.10-174-gc26be7e then v2.0.10-180-g6c69616): passed on the re-run. The builder's
  NRO from the kit played; relaunches 3721/3744/3728 ms; the player's edits (2x, FPS counter) survived run 2 (3 seed
  files kept); the first run's Quit to hbmenu failure (a movie decoder left open by a load during the opening FMV)
  is fixed and proven (load and teardown release lines, 0 threads still running). Card test edits reverted. One logo-
  movie data abort seen on the re-run: Q-M4b-1. Details in NX_NOTES "M4a".
