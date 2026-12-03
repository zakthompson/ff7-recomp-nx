# Console verification queue

Checks that need the real Switch 2 (or Switch 1), queued so that work never waits on the console.
Each entry lists the build to run, the steps, what to look for, and the log lines Claude reads
afterwards over FTP. Run them in order; one launch can often cover several entries.

Claude stages every build into `build/nx-stage` and uploads it once FTP is up. To set up a
check, Claude also sets `sdmc:/ff7-recomp-nx/config/env.txt`.

Status: **open** (not run yet), **passed**, **failed** (with a note), **superseded** (a later
build covers it).

## Open

### Q-M3-1: detached threads (`pthread_detach` hook)

Status: **open**. Verifies the `__syscall_thread_detach` signature assumption (platform map E.3).

- **Build:** the bring-up NRO (`bash tools/nx/build_switch2.sh --bringup`, staged to `build/nx-stage`), version
  string from its NACP ("ff7-recomp-nx bring-up" 0.2.0, git describe of the M3 task 1 commit).
- **env.txt:** no new settings (the defaults).
- **Steps:** launch the bring-up NRO from hbmenu and let it run to its normal end (the pad and tone checks are
  optional for this entry).
- **Should see:** no abort at startup; the run reaches "bringup done".
- **Log lines Claude reads** (`sdmc:/ff7-recomp-nx/logs/nx.log`): `bringup: pthread_create rc 0, pthread_detach rc 0`,
  `bringup: pthread_join (reap) of the detached thread rc 0` and `[check] PASS detach`. A `pthread_detach rc 88` means
  the hook was not linked; a crash or abort in the check means the signature is wrong. For the game NRO (any later
  run that detaches, such as a state save): `[savestate] pthread_detach rc 0` in ff7.log and `nx: reaped N detached
  thread(s)` in nx.log.
- **Required game-NRO observation:** in any game run that saves or loads a state, nx.log shows `nx: reaped N
  detached thread(s)` and no `join left the detached thread` line.
- **Superseded in part by M3 Task 6:** save states no longer detach their thread (it is joined: Q-M3-4), so a state
  save no longer logs `[savestate] pthread_detach rc` or causes a reap. The game-NRO reap observation now needs a
  thread that detaches (a mod profile's hext or mod-cache threads, M3 Task 7).
- **Also (M3 Task 2, sdmc paths beside `game/`):** with the staged `sdmc:/ff7-recomp-nx/boosters.txt`, ff7.log shows
  `[boosters] defaults:` and an `[achievements] N in the set` line (both found by `ff7_paths_parent`, no `..`), and
  `sdmc:/ff7-recomp-nx/achievements/ff7-local.txt` exists afterwards. If `[boosters] defaults:` is missing, the parent
  of `sdmc:/ff7-recomp-nx/game` did not resolve.
- **Also (M3 Task 3, log and exit hardening):** any game run's nx.log lines should still be whole lines (one write
  each, under a lock). With `FF7_GUEST_BASE=...` added to env.txt, nx.log shows `nx: FF7_GUEST_BASE/FF7_GUEST_GUARD in
  env.txt ignored`. `logs/crash.txt` only appears after a real crash and now appends a `==== crash report read back
  ... ====` block per crash (a second crash keeps the first). The shortened boot-failure dialog (codes 66/70/71/72)
  shows only if a boot fails (e.g. a damaged `ff7_en.exe`: error 71, two sentences). A runtime `static_fatal` and the
  1->0->1 title double move (`[nx-test] the cursor moved ...`) need no special run; they are only reached by a fault.

### Q-M3-2: runtime static_fatal dialog (`FF7_TEST_FATAL=1`)

Status: **open**. Verifies that a fatal dialog raised on the game thread after main stays up and exits cleanly (M3
Task 3 fix round 1: the park watchdog must not end the process under the dialog).

- **Build:** the game NRO (`bash tools/nx/build_switch2.sh --game`, staged to `build/nx-stage`) with the Task 3 fix round.
- **env.txt:** `FF7_TEST_FATAL=1`.
- **Steps:** launch the game from hbmenu (title takeover). About 5 s after the first frame the error applet appears.
  Leave it up for at least 20 s, then press OK.
- **Should see:** the dialog text starts "ff7-recomp-nx stopped: FF7_TEST_FATAL=1: a forced guest static block
  failure"; after OK a clean return to hbmenu (the heap is restored; no crash).
- **Log lines Claude reads:** nx.log `nx: FATAL after main, off the main thread: ff7-recomp-nx stopped: ...`, `nx: exit(1)
  handed over by another thread`, `nx: FATAL: ff7-recomp-nx stopped: ...`, `nx: error applet shown`, `nx: heap restored`,
  `nx: exit (logs closed, marker removed)`; and NO `exit on the main thread has not finished` line. ff7.log shows
  `[nx-test] FF7_TEST_FATAL=1: ...`. Remove the setting afterwards.

### Q-M3-3: 60 FPS frame-time evidence (M3-R2)

Status: **open**. Reads the per-mode frame-time log (M3 Task 4) against the 60 FPS criterion.

- **Build:** the game NRO (`bash tools/nx/build_switch2.sh --game`, staged to `build/nx-stage`), version string as
  shown in nx.log at boot.
- **env.txt:** nothing extra.
- **Steps:** handheld: launch the game and play about 2 minutes: walk around a field, enter one battle (fight a few
  turns), open the menu for a while. If at the dock, do the same docked (a second run).
- **Should see:** smooth 60 FPS. M3-R2 passes when, per mode, p99 frame time is at most 20 ms and under 1% of frames
  are above 25 ms.
- **Log lines Claude reads** (`sdmc:/ff7-recomp-nx/logs/nx.log`): one `nx: frames: mode M n N p50 .. p99 .. max ..
  >25ms K (b0/b1/b2/b3/b4/b5 buckets)` line per game mode every 5 s (buckets: <8.4, <16.8, <25, <33.4, <50, >=50 ms);
  `ouncevk: present/acquire/submit count .. total .. max ..` lines beside them; at the first window
  `nwindowGetPresentInterval` and `vi2QueryDisplayRefreshRate` read-backs. If the criterion fails, the result also
  sets Task 13's resolution-scale decision (a shortfall a setting can fix is fixed in M3; anything else goes to M5).
  Note: a mode-transition frame (for example a field to battle load) is counted in the new mode, so a battle's max and
  >25 ms include the transition hitch; the 5 s logging stall itself is excluded and reported as `nx: frames: log took`.
- Also confirms the first-field null-pointer fix (Task 5, guest_abi.h): the field loads without a crash and nx.log may show one `[guest_abi] null host pointer passed as guest 0` line.

### Q-M3-4: save states on Horizon (save, load, cross-launch resume)

Status: **open**. Confirms the M3 Task 6 code that only the console runs: the host stack depth measured from the game
thread's entry frame (`nx_main.c` game_thread), the shim keys as offsets from `__start__`, the build id (the version
and a hash of the NRO's code from `__start__` to `__rodata_start`), and the joined save/load thread. All of it is
PROVISIONAL until this passes.

- **Build:** the game NRO with M3 Task 6 (`bash tools/nx/build_switch2.sh --game`, staged to `build/nx-stage`); its
  version is the `[savestate] build id "v2.0.10-...` line in ff7.log.
- **Launch A (same-session cycle, scripted):** env.txt `FF7_QUICKBOOT=newgame` and `FF7_TEST_M3=savestate`. Launch from
  hbmenu and put the controller down: quickboot starts a new game, and at the first field (after the opening movie)
  the script saves slot 1, walks up for 2 s, loads slot 1 and exits to hbmenu by itself (about 40 s after the title).
  Should see: Cloud jump back to where he stood at the save; a clean return to hbmenu.
- **Launch B (cross-launch resume):** env.txt `FF7_QUICKBOOT=resume 1` only (remove `FF7_TEST_M3`). Launch: quickboot
  starts a new game again and, in the field, loads slot 1 from launch A. Should see: Cloud at the same position as at
  launch A's save. Then play a little: Minus+L saves, Minus+R loads (slot 1); quit with HOME -> Close.
- **Log lines Claude reads** (`sdmc:/ff7-recomp-nx/logs/ff7.log` and `nx.log`; launch A's ff7.log is `ff7.prev.log` after launch B):
  - launch A: `[savestate] host stack depths are measured from the game thread's entry frame`; `[savestate] build id
    "<version> text <hash>" (N MB of code hashed in T ms)`; `[shims] keys are offsets from __start__ (0x...)`;
    `[savestate] saving at host stack depth D, guest esp 0x...`; `[savestate] State saved (.. MB, .. s)`;
    `[savestate] loading at host stack depth D (saved at D)`; `[m3-test] savemap checksum after the load: 0x..., at
    the save 0x...: equal`; `[m3-test] step 11: exit 0` (FFNx.log: `savestate: N texture sets rebuilt`);
    `[savestate] exit: save/load thread joined`.
  - launch B: `quickboot: resume the save state`; `[savestate] loading at host stack depth D (saved at D)` with the
    same D as launch A (and the same build id); `[shims] state: N functions, 0 placed now, 0 missing`; `State loaded`.
  - launch A also: `[savestate] refused: unknown shim key "off:...` and `[m3-test] savestate_unknown_shim_key_refused
    passed` (M3-R19: a state naming a host function this run did not make is refused, nothing committed);
    `[savestate] refused: ffnx-files names a path outside the game and save-state folders` and `[m3-test]
    savestate_ffnx_files_outside_refused passed` (fix round 1: a state's open files only under game/ or savestates/;
    if a real save in launch A is refused with an `R_FILES`/`ffnx-files` line, note the path: the console's paths
    are spelled differently from the Mac's).
  - **How long a save takes on the console** (fix round 1, an observation, not a pass/fail): note the `State saved
    (.. MB, .. s)` figures from launch A and from the Minus+L saves in launch B, and how long the game visibly pauses
    at the save (the Mac: ~31 MB, ~0.1 s pause; the write is on the worker thread). Several seconds of write is fine;
    a visible pause over ~0.5 s is worth a note.
  - both launches (fix round 1, M3-R23): note the `[shims] made N (at the load's check; the state lists M)` lines. In
    launch B, N below M means the resume was refused for a shim the new launch had not made yet (the cross-launch
    gap); the Mac shows 212 and 212 at the first field.
  - launch B: no `refused: unknown shim key` line (a resume right after the opening needs no function launch A made
    later; if one shows, the state used a shim this launch had not made yet: note which).
  - neither launch: `host stack depth unavailable on Horizon`, `refused: made by build`, `pthread_detach rc`, or a
    `still runs after 8000 ms` line. A `Cannot load the state: the game is somewhere a state cannot be loaded (host
    stack differs)` with a `stack check:` line means the entry-frame depth is not stable on the console.
- Afterwards remove `FF7_QUICKBOOT` from env.txt (or set it back to what it was).

### Q-M3-5: mods through a hand-written profile (`stage --test-mods`)

Status: **open**. The mod loader on Horizon: a data mod (redirect), a hext mod (the delayed file) and a profile that
needs no mod manager. (Q-M3-1 covers the detached-thread side.)

- **Build:** the game NRO (`bash tools/nx/build_switch2.sh --game`), version string as shown in nx.log at boot.
- **Stage:** `python3 tools/nx/stage_sd.py stage <FF7 install> build/nx-stage --test-mods` (then push, or copy
  `sd/ff7-recomp-nx/mods/` to the card): `mods/profile.xml`, `mods/DataTest` (a copy of the game's own KERNEL.BIN) and
  `mods/HextTest` (`6CA3F9 = F9`, and the same write after `Delay=3000`). Made from your install, never committed.
- **env.txt:** `FF7_PATH_TRACE=1` (for the `(mod)` line).
- **Steps:** launch, play the first field for 5 minutes (or until the main menu shows Save in a field where it is
  normally unavailable), then quit from the in-game menu.
- **Should see:** the game boots to the field unchanged, Save is available in the main menu, no abort in 5 minutes and
  a clean exit to hbmenu (no dialog).
- **Log lines Claude reads** (`sdmc:/ff7-recomp-nx/logs/ff7.log`):
  `[mods] DataTest "M3 data test" 1.0`, `[path] ... kernel.bin -> .../mods/DataTest/data/lang-en/kernel/KERNEL.BIN
  (mod)`, `[hext] HextTest hext/save_anywhere.hext: code write 0x006CA3F9`, `[hext] delayed 1 write(s) after 3000 ms`,
  and `mods/hext_status.txt` with both HextTest rows `applied`. No `[mods] skipped` and no `[path] refused`.
- If you save or load a state during this run, note the `sdmc:/ff7-recomp-nx/mods/...` form of any path in the
  `[savestate]` lines (a state saved while a modded file is open names it; it must be accepted on load).
- Also try, if you like: edit `mods/profile.xml` to add `<Mod Path="Nope"/>` and `<Mod Path="sdmc:/x"/>`: each logs
  one `[mods] skipped ...` line and the game still boots.

### Q-M3-6: FFNx movies with FFmpeg (the logos and the opening FMV)

Status: **open**. The FFmpeg n9.0.2 kit (VP8, Vorbis, Matroska) cross-built for libounce, linked into the game NRO;
software decode on the game thread.

- **Build:** the game NRO (`bash tools/nx/build_switch2.sh --game`; the kit is `tools/build_ffmpeg_switch2.sh`), version
  string as shown in nx.log at boot.
- **env.txt:** no new settings (the defaults); add `trace_movies = true` to FFNx's own config only if the frame lines
  below are missing.
- **Steps:** boot from a new start and watch the logos (Eidos, Square) and the opening FMV with the sound on; let the
  opening play to the first field.
- **Should see:** the logos and the opening play with picture and sound in sync, no stall, then the field. (If a movie is
  black or silent, say which.)
- **Log lines Claude reads** (`sdmc:/ff7-recomp-nx/logs/ff7.log`, FFNx.log under `game/`): `FFMpeg movie player plugin
  loaded` and one `prepare_movie: eidoslogo...; vp8/vorbis 1280x960` line per movie (no `movies are skipped`), no
  `prepare_movie: couldn't ...` error, and the `nx: frames:` lines during the movies (p50/p99 frame time of 1280x960
  VP8 software decode at 30 fps, the heaviest case). A build without the kit logs `[ffnx] movie ... skipped: built
  without FFmpeg` instead.

### Q-M3-7: audio hardening (output at startup, soft limiter, audren wait timeout)

Status: **open**. The Horizon-only audio changes of M3 Task 9 (PROVISIONAL, marked in `ff7_audio_out_audren.c`): the
output opens at startup, a soft limiter sits on the mixed sum, and the audren feeder waits for frames in 100 ms slices
so shutdown is never held up.

- **Build:** the game NRO (`bash tools/nx/build_switch2.sh --game`, staged to `build/nx-stage`), version string as
  shown in nx.log at boot.
- **env.txt:** no new settings (the defaults: limiter on, output opened at startup). To compare, `FF7_AUDIO_LIMITER=0`
  in a second run.
- **Steps:** boot to the title and listen to the music while you move the cursor (music plus cursor SFX at once); press
  HOME and come back; put the console to sleep and wake it; then leave the game idle at the title for a minute and
  quit from the in-game menu.
- **Should see:** the music with the cursor SFX on top, no crackle or pop (SFX loud over the music is the case the
  limiter is for); after HOME and after sleep/wake the audio resumes by itself; a clean exit to hbmenu with no delay.
- **Also (winmm forward, M3 Task 9):** FFNx's `ff7_sfx_stop_channel_6` (external/FFNx/src/sfx.cpp:534) calls
  `timeKillEvent` on the game's channel-6 stop timer when that timer handle is set. A headless title or field run never
  reaches it (the Mac `--ffnx` and `--m3 field` runs log the game's 17 ms `timeSetEvent` and no kill). Channel 6 is the
  game's special long-effect sound channel; no single action is known to set its stop timer, so: add `trace_sfx = true`
  to FFNx.toml, then play a field and one battle (cast a spell or summon, use Limit breaks, let a few turns pass) and
  open and close the menu. Note which actions put `ff7_sfx_stop_channel_6` in FFNx.log.
- **Log lines Claude reads** (`sdmc:/ff7-recomp-nx/logs/ff7.log`, `nx.log`): at startup `[dsound] output opened at
  startup`, `[audio] limiter: on (...)` and `[audio] audren 48000 Hz s16 stereo: 4 wave buffers ...` (all before the
  first `DirectSoundCreate`/`[dsound] mixer:` line); `[audio] audren: paused` / `resumed` around HOME and sleep;
  for the winmm forward, each `[winmm] timeKillEvent(N): not an FFNx timer, forwarded to the guest's timers -> killed (0)`
  line (with `ff7_sfx_stop_channel_6` just before it in FFNx.log); a `-> no such guest timer (97)` line instead means the
  handle was stale or not the game's (note it);
  `[audio] limiter engaged: sum peak ...` only while loud (at most one a second); NO `[audio] audren: no frame event
  for ...` line at rest (a line during HOME or sleep is expected; one while idle at the title means audren stopped
  signalling; the line is `[audio] audren: no frame event for 100 ms: stall N begins`, said at the first timed-out slice,
  and `stall N ended: ...` when frames resume); at exit `[audio] audren closed: feeder joined` and no `the feeder did not stop within 1 s`.

### Q-M3-8: HD rumble (Pro Controller, handheld, rumble booster)

Status: **open**. The Horizon-only HD rumble back end of M3 Task 10 (PROVISIONAL, marked in `nx_platform.c`): the game's
rumble events (field shakes, battle hits) play as HID vibration on the active pad, stop by a deadline from the frame tick,
and go neutral on HOME, sleep and exit.

- **Build:** the game NRO (`bash tools/nx/build_switch2.sh --game`, staged to `build/nx-stage`), version string as
  shown in nx.log at boot.
- **env.txt:** no new settings (default on). To compare, `FF7_RUMBLE=0` in a second run: nx.log must say the back end is off
  and nothing vibrates.
- **boosters.txt:** `sdmc:/ff7-recomp-nx/boosters.txt` needs the line `rumble=2` (strong; `rumble=1` is light, 70%; `rumble=0`
  off, the default when the line is absent). Edit it before the run; keep the existing `speed=`, `encounters=` and
  `battle=` lines.
- **Steps:** with the Pro Controller: load a save, walk into a field screen that shakes if one is near, then fight a battle
  (take a hit, deal a hit, let a character fall). Repeat handheld (Joy-Con attached, undocked). Optionally pull the
  Joy-Cons off mid-run (undock or swap controllers) and trigger a hit again; press HOME during a rumble; quit from the menu.
- **Should see:** a short buzz on each hit and during field shakes, which stops by itself within the effect's time (no
  stuck buzz); silence after HOME and after quitting. Zak reports whether he felt it, on which pad, and whether it
  feels too weak or too strong (the 160/320 Hz band split is a tuning call).
- **Log lines Claude reads** (`sdmc:/ff7-recomp-nx/logs/nx.log`, `ff7.log`): nx.log `nx: rumble: HD rumble on ...
  hidPermitVibration(true) rc 0x0`, `nx: rumble: 2 vibration device(s) for pad id 0x.. style 0x..` and one `nx: rumble:
  device N: type T position P mounted M` per device (type 1 is a linear resonant actuator; a second set of lines after
  an undock or controller swap); `nx: rumble: neutral (focus park)` and `(teardown)` when one was in progress; NO
  `vibration call on device ... failed` lines (a few with an rc would be the first real evidence of what HID refuses on
  the Switch 2); ff7.log `[rumble] ...` lines show the game's own events. With `FF7_RUMBLE=0`: `nx: rumble: FF7_RUMBLE=0:
  the HD rumble back end is off` once.

### Q-M3-9: in-game quick menu, booster icons, achievement banner, Quit

Status: **open**. M3 Task 11 (PROVISIONAL, marked in `quickmenu.cpp` and `nx_platform.c`): the quick menu is an ImGui
window drawn by FFNx's overlay (nx-0010), opened by a button combo, driving save states, the boosters, the game's menu and
Quit; booster icons and the achievement banner draw through the same overlay.

- **Build:** the game NRO (`bash tools/nx/build_switch2.sh --game`, staged to `build/nx-stage`), version string as
  shown in nx.log at boot.
- **env.txt:** no new settings (the quick menu is on by default, combo `minus+plus`). To compare, `FF7_QUICKMENU=0` in a
  second run: the combo must do nothing (Minus and Plus reach the game as before), and no icons or banner draw.
  **Fallback:** if the overlay misbehaves (a hang, a crash or garbage on screen when the menu opens, a booster is on or
  an achievement unlocks), add the line `FF7_QUICKMENU_OVERLAY=0` to env.txt: FFNx's overlay is then never started (no
  menu window, icons or banner; the combo still opens the menu undrawn and its actions still work), so the rest of the
  game can still be played and checked. Note what happened before the fallback.
- **Steps:** load a save into a field. Hold **−** (Minus), and while holding it press **+** (Plus): the quick menu opens
  in the middle of the screen. Note whether the text is easy to read handheld. Move with the d-pad, choose with **A**,
  back/close with **B**, close with **+**.
  1. Choose *Save state*, pick slot 2 with the d-pad, press A; wait for "State saved"; close with B.
  2. Walk a few steps, open the menu again (hold −, press +), choose *Load state*, slot 2, A: you are back where you saved.
  3. Choose *Speed* once (2x): the speed icon appears top right; choose it twice more (3x, then 1x: the icon goes).
     Toggle *Random battles* off (icon "No random battles") and back on.
  4. Close the menu with B while still holding B a moment: the game must not react to that B (no cancel sound or
     action) until you let go.
  5. Open the menu, choose *Game menu*: the quick menu closes and the game's own menu opens.
  6. Dock the console and repeat opening the menu on the TV: note whether the text is readable at the TV's resolution.
  7. Start a battle (walk until one starts), open the quick menu in the battle, toggle *Battle enhancement* on (icon
     "Battle+"), close; the party's HP/MP stay full. Optionally open the menu during the battle and choose *Game menu*:
     it must say nothing happens there (no Triangle press in battle).
  8. Open the menu and choose *Quit to hbmenu*: a clean return to hbmenu, no dialog, no hang.
  If an achievement unlocks during the run, a banner shows top centre for 6 s.
- **Should see:** the menu opens only with − held before +, never with + alone; the − press itself does reach the game
  before + is pressed (by design, as with −+L/−+R; e.g. in the field it may toggle the pointer), but + and the button
  that closed the menu do nothing in the game; the save and load work as with −+L/−+R; the booster icons show while a booster is
  on; Quit returns to hbmenu.
- **Log lines Claude reads** (`sdmc:/ff7-recomp-nx/logs/ff7.log`, `nx.log`, `FFNx.log`): ff7.log `[quickmenu] on: open with
  minus+plus (buttons 0x0020 held, then 0x0010 pressed; ...)` once at the first frame; `[quickmenu] overlay: framebuffer
  1920x1080, font scale 3 ...` (handheld) and a second one docked if the TV mode differs (e.g. `3840x2160, font scale 6`);
  `[quickmenu] open` / `[quickmenu] close (B)` per use; `[quickmenu] save state: slot 2 (asked for; ...)` then
  `[savestate] saving at host stack depth ...` (FFNx.log `savestate: State saved`); `[quickmenu] load state: slot 2 ...`
  then `[savestate] loading at ...` (FFNx.log `savestate: State loaded`); `[quickmenu] speed: 2x|3x|1x`, `[quickmenu]
  random battles: off|on`, `[quickmenu] battle enhancement: on|off`; `[quickmenu] game menu: Triangle (0x8000) pressed
  ...`, `... the pad is the game's again; Triangle down`, `... Triangle up` (and in a battle `[quickmenu] game menu: not
  here (mode N) ...`); `[quickmenu] achievement banner: "..."` if one unlocked; at Quit `[quickmenu] quit: exit(0) from the
  game thread ...`, then nx.log `nx: teardown on the game thread ...` and the usual clean exit lines; ff7.log `[quickmenu] overlay: on (...)` once at the first frame; FFNx.log `overlay:
  started for the host overlay (Vulkan)` once and NO `overlay: could not start`; then, when the menu first shows, FFNx.log
  `overlay: first frame drawn: N draw list(s), V vertices, I indices -> D draw call(s) in view 255 (the backbuffer,
  WxH; ...)` once, with D > 0 and WxH the screen's (nx-0012; before it the overlay submitted nothing and the menu was
  invisible), and NO `overlay: ImGui made ... but no draw call reached bgfx`. With `FF7_QUICKMENU=0`: `[quickmenu]
  FF7_QUICKMENU=0: the quick menu is off ...` once and no `[quickmenu] open`. With `FF7_QUICKMENU_OVERLAY=0`:
  `[quickmenu] FF7_QUICKMENU_OVERLAY=0: FFNx's overlay is not used ...` once and no `overlay: started` in FFNx.log.

### Q-M3-10: 30-minute soak (state cycling, heap, threads, frame times)

Status: **open**. M3 Task 12: `FF7_TEST_M3=soak` (`src/ffnx_port/test_m3.cpp`) plays by itself for `FF7_SOAK_MIN` minutes
(default 30) with the console left alone, and logs one line a minute. The Mac soak (3 and 30 minutes) proved the loop, the
state cycling and flat heap and thread counts, but the headless field character does not move there, so no battle was
reached: the battles and the real heap figures are this check's.

- **Build:** the game NRO (`bash tools/nx/build_switch2.sh --game`, staged to `build/nx-stage`), version string as shown
  in nx.log at boot (and in ff7.log's `[savestate] build id "v2.0.10-...`).
- **env.txt:** two lines, `FF7_TEST_M3=soak` and `FF7_QUICKBOOT=resume 1` (loads save-state slot 1 in a field: any state
  with the party in a field where a random battle can start, e.g. a Sector 7 slums state made with the quick menu; with
  none, the quickboot starts a new game, where the opening's guards are the only battle and the soak mostly walks).
  Optional: `FF7_SOAK_MIN=N` for a shorter run. The soak saves and loads **slot 2** (never slot 1).
- **Steps:** launch from hbmenu and put the controller down. **Leave the console alone for 30 minutes**, docked or
  handheld (docked is the case to cover first: TV-mode clocks; handheld on a second pass if time allows, on the charger).
  Auto-sleep must be off for the 30 minutes (Settings > Sleep Mode > Auto-Sleep: Never, both for playing and for media),
  and no touching of the pad, no HOME. The run ends by itself: the game returns to hbmenu (about 31 minutes after launch).
- **Should see:** Cloud walking the four directions in the field; now and then the game's menu opening and closing, the
  quick menu opening and closing, and the screen jumping back when the slot 2 load lands (every 3 minutes, the first at 1
  minute); battles playing themselves out with OK presses when they start. No game over, no freeze, no crash dialog; a
  clean return to hbmenu.
- **Log lines Claude reads** (`sdmc:/ff7-recomp-nx/logs/ff7.log`, `nx.log`, `FFNx.log`):
  - one line a minute, grep `[soak] min` in ff7.log:
    `[soak] min N: heap free X MB used U MB, threads T, saves S loads L, battles B, mode M, frames p50/p99 A/B ms (n F, max C ms)`
    (minute 0 is the baseline; X is nx's heapGetFreeSize, T the registered threads). Trend to judge: free heap monotonic
    within a few MB (no growth over 50 MB across the run), threads flat, p99 <= 20 ms in the field, saves and loads rising
    by one per cycle, battles rising when the party meets some;
  - `[soak] start: 30 minute(s) ...` first, `[soak] begin: mode 0` when the loop starts, `[soak] cycle N: ...` and
    `[soak] cycle N done: saves S loads L` per cycle, and at the end `[soak] done: 30 minutes, F frames, saves S loads L,
    battles B, heap free min X MB ..., threads T` then `[m3-test] step 3: exit 0` (a `[soak] FAIL:` line or
    `[m3-test] FAIL` means exit 4 or 5: game over, a stuck save or load, or a refused load);
  - nx.log: `nx: frames: mode M ...` every 5 s (the console's own frame histogram, to compare with the
    soak's p50/p99), `nx: thread N made` lines (a count that keeps climbing between the first and last minute is a leak),
    `nx: exit: all N thread(s) made have ended` at the end, and no `EXCEPTION`/crash report (`logs/crash.txt` absent); the
    next boot's header says the previous run exited cleanly; no `registry FULL`; FFNx.log: `savestate: State saved` and
    `State loaded` once per cycle, and none of `Cannot load the state`.

### Q-M3-11: letter widths (m w M W) and save states past the 2nd save

Status: **open**. Two fixes found on the console: the built-in m/w/M/W width fix (8 -> 10, `src/host/ff7_font_width.h`
and `ff7_hext.cpp`) and `ff7_rename_replace` (Horizon's `rename` does not overwrite: save states stopped at the 3rd save).

- **Build:** the game NRO after this change. **env.txt:** no test hext installed (remove the width hext that was on the
  console), no `FF7_FONT_WIDTH_FIX`.
- **Should see:** field dialogue "C'mon newcomer. Follow me." and the menu's "Time" and "Limit" read cleanly (no letter
  overdrawn after an m or a w); `[font] letter widths m w M W 8 -> 10 (FF7_FONT_WIDTH_FIX=0 disables)` is in ff7.log,
  once per run. With `FF7_FONT_WIDTH_FIX=0` the old overdraw returns and the log says `left at 8: FF7_FONT_WIDTH_FIX=0`.
  With a UI mod that writes the width table (Finishing Touch, Enhanced Stock UI) the log says `left at the mods' values`.
- **Save states:** save slot 1 four or more times: every save logs `savestate: State saved`, none logs `cannot replace the
  file`; the first use of the fallback logs `[ff7] rename over an existing file fails here (errno N): removing the target
  first (...)` once, and slot 1's `.bak` is the previous save.

### Q-M3-12: field music after Continue (title screen, FF7's own save file)

Status: **open**. The console report "no field music after Continue until the first battle" came from a save in
md1stin (field 116, the opening's train-station field). The game's own field music code skips that field on purpose
(`cmp field_id, 0x74` at 0x00613C74, in the exe; the opening movie starts the music there, at movie frame 1760), so
silence there until a battle is the original game's behaviour, not the port's. This check confirms that every other
field gets its music. See `.superpowers/sdd/2026-12-03-nx-m3-switch2-playable/fix-music-report.md`.

- **Build:** any current game NRO. **env.txt:** empty (no `FF7_QUICKBOOT`).
- **Steps:** (a) Continue from a save made anywhere other than md1stin (any save point, e.g. the end of the first
  reactor or Sector 7); (b) optionally Continue from the md1stin save.
- **Should see (a):** music starts on arriving in the field. FFNx.log, after `END OF MENU SYSTEM!!!` / `MODE_FIELD` /
  `Field Start`: `ff7_field_music_id_to_midi_id: field_music_id=N`, then `ff7_music_sound_operation_fix: AKAO call
  type=10 ...` (or 14), then `NxAudioEngine::playMusic: field_<name>_N (M) ...` and `ff7_play_midi: music_id=M`.
- **Should see (b):** silence until the first battle ends (expected, vanilla). The log has the field id 116
  (`ambient/field_116...`), `ff7_field_music_id_to_midi_id: field_music_id=0`, no `AKAO call type=10` and no
  `ff7_play_midi` after it; after the battle `sfx_operation_resume_music` plays `OB (2)`.
- **Failed means:** (a) also shows `ff7_field_music_id_to_midi_id` without a following `AKAO call type=10/14` or
  `ff7_play_midi`, on a field other than 116.

## Done

- M2 rounds 1–4 (2026-12-02/03): all passed. See NX_NOTES "M2 console bring-up".
