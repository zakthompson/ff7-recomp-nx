# Console verification queue

Checks that need the real Switch 2 (or Switch 1), queued so that work never waits on the console.
Each entry lists the build to run, the steps, what to look for, and the log lines Claude reads
afterwards over FTP. Run them in order; one launch can often cover several entries.

Claude stages every build into `build/nx-stage` and uploads it once FTP is up. To set up a
check, Claude also sets `sdmc:/ff7-recomp-nx/config/env.txt`.

Status: **open** (not run yet), **passed**, **failed** (with a note), **superseded** (a later
build covers it).

## Open

### Q-M3-12: field music after Continue (title screen, FF7's own save file)

Status: **open for (a)**; (b) observed 2026-12-03 (builds 2-3): no music after Continue from an md1stin save until the first battle, the original game's behaviour; Zak decided to leave it. The console report "no field music after Continue until the first battle" came from a save in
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

### Q-M3-13: M3 exit test (milestone gate)

Status: **open**. The M3 "Switch 2 playable" gate, played by hand by Zak on the Switch 2 with the current game NRO
(`bash tools/nx/build_switch2.sh --game`, staged with `stage --test-mods`).

- **Build:** the staged game NRO; the two test mods (DataTest, HextTest) active.
- **Steps and should see:**
  - a new game played by hand to the Sector 7 slums;
  - a game save at a save point, then a load from the title;
  - a state save and load (Q-M3-4 passed 2026-12-03);
  - widescreen check: 16:9, no stretching;
  - the frame lines meet M3-R2;
  - the speed booster;
  - the quick menu;
  - the two test mods active;
  - 30 minutes with no crash (the soak, Q-M3-10, passed 2026-12-03; this is the same bar in the play session).
- **Pass:** every item holds; then commit "nx: M3 exit test passed on Switch 2".

### Q-M3-14: battle save state resumed after a relaunch

Status: **open** (final review I2). A save state names the host functions (FFNx shims) the game had made when it was
taken, by shim key; a load refuses a key this run has not made (M3-R19, `ss_check`). Some shims are made lazily, the
first time a battle needs them, so a state taken in a battle and loaded in a fresh launch, before any battle, may name
keys the new run does not have yet. Q-M3-4 and the soak loaded states only in the run that made them, or from the field.

- **Build:** the current game NRO; the same NRO for both launches (a state from another build is refused by design).
  **env.txt:** empty (no `FF7_QUICKBOOT`).
- **Steps:**
  1. Play into any battle. During the battle, save a state with **Minus+L** (it saves to the current slot; Minus+Left
     or Minus+Right before it shows and changes the slot, "Slot N: ..."). Wait for "State saved (... MB, ... s)".
  2. Quit from the quick menu (hold Minus, press Plus; Quit). Relaunch ff7-recomp-nx from hbmenu.
  3. Continue (or New Game) from the title and, in the field before any battle, load that slot (a load at the title
     screen is refused by design): **Minus+R** (loads the current slot, which is remembered across launches), or the
     quick menu's Load state and pick the same slot. (`FF7_QUICKBOOT=resume N` in env.txt does the same at boot, but
     keep env.txt empty here so the run is the player's path.)
- **Should see:** the state loads into the battle and the battle carries on (commands work, it can be won or fled).
  ff7.log: `[shims] state: N functions, P placed now, 0 missing`, then `[savestate] loading at host stack depth ...`;
  the "State loaded" message (FFNx.log `savestate: State loaded`).
- **Failed means:** the load is refused. ff7.log: `[savestate] refused: unknown shim key "<key>" at 0x... (no function
  this run made has it)`, and the message "Cannot load the state: it calls a host function this run does not know (an
  unknown shim key)" (FFNx.log `savestate: Cannot load the state: ...`). That would mean shims made lazily in
  battle are missing after the relaunch; the planned remedy is to make the battle shims at boot (a registrar), not
  done unless this check fails.

### Q-M3-15: the quick menu pauses the game

Status: **open**. The quick menu now holds the game while it is open (`FF7_QUICKMENU_PAUSE`, on by default): no game
frame runs, so the battle's ATB gauges and timers, field and world-map movement and the play-time clock stand still,
the picture stays behind the menu, and sound and rumble are off. The Mac fixture proves the game's counters stand still
(`tools/run_headless_mac.sh --m3 quickmenu`); this checks it on the console, with the real picture and sound. See
NX_NOTES "In-game quick menu".

- **Build:** v2.0.10-131-g1c978eb (the game NRO from 1c978eb). **env.txt:** empty (no `FF7_QUICKMENU_PAUSE`: the pause
  is on).
- **Steps:**
  1. Get into a battle (any random battle). Wait until the party's and the enemies' ATB gauges are part-filled, not
     full, and note where they are.
  2. Open the quick menu (hold Minus, press Plus). Leave it open for 10 s, touching nothing.
  3. Close it with B. Watch the gauges at the moment the menu closes.
  4. Open it again, move the cursor up and down a few rows, save a state to a slot (Save state, pick a slot, A), then
     close it. Then open it once more, load that slot (Load state, the same slot, A), and close it.
  5. Optional: in the field, open the menu while Cloud is walking or an animation plays, wait, close it.
  6. Required (the only check of the FFmpeg movie clock): start a new game and open the menu during the opening FMV
     for 5 s, then close it.
- **Should see:**
  - while the menu is open the battle picture stays frozen behind it: no gauge moves, nothing animates, the music and
    sound effects stop; the menu still moves and answers;
  - when it closes, the gauges carry on from where they were (no jump), and the music picks up where it stopped,
    without a crackle or a stutter;
  - (step 6) the movie carries on from the frame it stopped on, in time with its music, without skipping ahead;
  - the save and the load work from the paused menu ("State saved", "State loaded"; after the load the loaded scene
    shows behind the menu);
  - ff7.log: `[quickmenu] pause: on (...)` once at start; for each opening `[quickmenu] open`, then
    `[quickmenu] paused (mode 1 battle): the game is held at the end of its frame; sound and rumble off`, and at the
    close `[quickmenu] close (B)`, then `[quickmenu] resumed (mode 1 battle) after 10.x s held (6xx rounds); sound on`
    (about 60 rounds a second); `[audio] audren: paused (voice stopped)` and `[audio] audren: resumed (voice restarted;
    the feeder refills it)` around them; for the load in the hold `[quickmenu] pause: a state was loaded: one game frame
    runs to draw it, then the game is held again (sound stays off)` and `[quickmenu] paused again (mode ...)`.
  - nx.log: the `nx: frames:` lines through the pause show the held rounds: p50 ~16.7 ms, though some windows may sit
    at ~33 ms (a round paces to its own 1/60 s deadline and the present may also wait for vsync, so it can drop to
    30 Hz at times; that is fine). What must not appear is one long frame at the close: the window holding the resume
    has no max near the time the menu was open (nothing near 10 s, nor over ~100 ms).
- **Failed means:** the gauges move (or jump forward at the close), sound keeps playing or crackles/stutters at the
  close, the menu stops answering, the FMV skips ahead or drifts from its music after the close, an `nx: frames:` max
  near the held time at the resume, or the log has `[quickmenu] paused` without a matching `[quickmenu] resumed`.
  To compare, `FF7_QUICKMENU_PAUSE=0` in env.txt gives the old behaviour (`[quickmenu] FF7_QUICKMENU_PAUSE=0: ...`).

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
