# Console verification queue

Checks that need the real Switch 2 (or Switch 1), queued so that work never waits on the console.
Each entry lists the build to run, the steps, what to look for, and the log lines Claude reads
afterwards over FTP. Run them in order; one launch can often cover several entries.

Claude stages every build into `build/nx-stage` and uploads it once FTP is up. To set up a
check, Claude also sets `sdmc:/ff7-recomp-nx/config/env.txt`.

Status: **open** (not run yet), **passed**, **failed** (with a note), **superseded** (a later
build covers it).

## Open

### Q-M4a-4: the M4a exit test (the builder's NRO from the engine kit, relaunch, seed files kept)

Status: **open**. The M4a milestone gate (plan Task 11). The game NRO is built on the Mac by builder v1 from the
player's own FF7 and the clean-tree engine kit, staged and pushed over FTP by the builder itself.

- **Build:** the kit `bash tools/nx/build_kit.sh` makes from the "nx: M4a ready for the console exit test" commit,
  without `--allow-dirty`: `build/kit/kit-switch2-v2.0.10-174-gc26be7e.zip` (VERSION `v2.0.10-174-gc26be7e`, no
  `-dirty`; 18380870 bytes, sha256 `d9b954f6c91218310b368c9b450956429d1460e56f44c2b90f2e51da8253e94b`; built
  and gated in Task 11b, see NX_NOTES "M4a"). The NRO and the stub launcher show `v2.0.10-174-gc26be7e`.
- **Prerequisites:**
  - FTP up on the console (`192.168.1.27:1337`);
  - the kit from the "nx: M4a ready" commit (above);
  - Q-M4a-3 read and its `FFNx.toml` restored on the card, so step 1's move doesn't carry the CRT-on file into
    `.m3`: **met** (2026-12-04; Q-M4a-3 is Done below).
- **env.txt:** nothing extra.
- **Steps:**
  1. **The card (Claude).** Move M3's folders off the card's paths with `ftp.py mv` (paths relative to the card's
     root, no `sdmc:` prefix): `/ff7-recomp-nx` to `/ff7-recomp-nx.m3`, and `/switch/ff7-recomp-nx` to
     `/ff7-recomp-nx.m3/switch-nro` (out of `/switch`, so hbmenu doesn't list the old NRO). The card is clean and
     M3's saves are kept.
  2. **Run 1 (Claude, on the Mac):**
     `"$PY" builder/ff7nx_build.py --kit build/kit/kit-switch2-v2.0.10-174-gc26be7e.zip --ff7 "/Volumes/Overflow/FINAL FANTASY VII Steam Edition" --out build/m4a-exit --ftp 192.168.1.27:1337`.
     Expected: exit 0, and `ftp: … 0 seed files kept`.
  3. **Zak plays:**
     - start from hbmenu: the stub shows the kit's version;
     - A: the game starts;
     - a new game to the first field;
     - a state save and a load from the quick menu;
     - Quit to launcher: the stub shows;
     - A, then Continue (or the state);
     - Quit to hbmenu: hbmenu shows, with no error dialog.
  4. **The player's edits (Claude, over FTP).** Change `boosters.txt` to `speed=2` and `FFNx.toml`'s
     `show_fps = true` on the card.
  5. **Run 2 (Claude).** Run the builder again, the same command. Expected: `compile: 0 compiled`, and
     `ftp: … K seed files kept` with K ≥ 2.
  6. **Zak:** start, then A. The FPS counter shows and the speed is 2x: the edits survived.
  7. **TLS.** Q-M4a-2 passed by the chosen route (route 1, libnx `ssl`), and the spec line (§6.6/6.7) says which.
- **Log lines Claude reads:**
  - `sdmc:/ff7-recomp-nx/logs/nx.log`: for each launch the mode (`nx: mode game|launcher (...)`), next-load
    (`nx: next load: envSetNextLoad(...) rc 0x0`, `nx: exit to hbmenu: ...`) and relaunch (`nx: relaunched in N ms
    (next load: ...)`) lines, and no `FAIL`;
  - the frame lines (`nx: frames: mode M ...`, M3-R2: per mode p99 at most 20 ms and under 1% over 25 ms, field
    movie frames left out by the M4a ruling);
  - `build/m4a-exit/builder.log` from both runs.
- **First run (2026-12-04, v2.0.10-174-gc26be7e): failed at the last Quit to hbmenu** (the system's "a problem
  occurred" dialog; nx.log `exit: 3 thread(s) still running -> svcExitProcess`). Zak had loaded a state during the
  opening FMV; the movie's FFmpeg decoder, which the loaded game no longer knew of, kept its 3 frame threads to the
  exit. Fixed: a load releases the open movie first, and the teardown releases any movie still open (NX_NOTES "M4a",
  "The movie leak at a load"). Needs a kit with the fix.
- **Re-run after the movie-leak fix** (with steps 1-7 above, on the new kit):
  - Kit `kit-switch2-v2.0.10-180-g6c69616.zip` (sha256 b2be892acfcdd45f03e56985558abce0d64912eb5e0969c0c6e5fbf56fa3ae5c), built and staged 2026-12-04 (builder run 3, no
    `--ftp`: link .text sha256 57fd4be4…f63ffa, 56 files changed). Claude pushes it with `--ftp` when the Switch is back;
    the card's test edits (boosters.txt speed=2, FFNx.toml show_fps=true) are reverted after this re-run.
  1. New Game, then load a state during the opening FMV (quick menu, Load state).
  2. Play briefly, then Quit to hbmenu: hbmenu shows, with no error.
  3. nx.log shows the movie-release line and no svcExitProcess: ff7.log `[savestate] load: the open movie
     (...opening.avi) was released first (...)`, and nx.log `teardown done after N ms: K other thread(s) awaited,
     0 still running` with no `svcExitProcess` line.
  - Also worth a look (same fix, the teardown half): Quit to hbmenu *during* a field movie. ff7.log
    `[ffnx] teardown: a movie was still open (...): released (its decoder threads joined)`, and hbmenu with no error.
- **After:** when it passes, Claude marks spec §9 risk 5 retired (done 2026-12-03 by Q-M4a-1; check it still says
  so) and commits "nx: M4a exit test passed on Switch 2".

## Done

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
