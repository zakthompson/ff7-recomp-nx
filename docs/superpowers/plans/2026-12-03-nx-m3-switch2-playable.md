# ff7-recomp-nx M3: Switch 2 Playable Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Make FF7 playable on the Switch 2 with the engine's features (spec §7 M3): a new game
played to the Sector 7 slums, with:
- a game save and load, and a save-state save and load;
- widescreen and 60 FPS;
- the boosters and the quick menu;
- a data mod and a hext mod through a hand-written profile;
- no crash in 30 minutes.

**Architecture:** M2 left the game booting to the title. Most of M3 is turning on engine features
that are already compiled in but not wired up on NX:
- the per-frame hook is empty;
- `pthread_detach` returns ENOSYS;
- the shim VAs are off;
- FFNx's ImGui overlay is dead code;
- rumble is a stub;
- FFmpeg is missing.

Every feature is proved first on the Mac headless runner, through a scripted fixture that walks a
new game into the field (Task 5). Then each feature's console check is **queued** in
`docs/NX_CONSOLE_QUEUE.md`, and nothing waits on it (Zak, 2026-12-03). Code that rests on
unverified console behaviour is marked provisional in the ledger until its queue entry passes.

**Tech Stack:**
- C11/C++17;
- Apple clang for the Mac runs;
- devkitA64 GCC 16.1 with libounce and OunceVK (Switch2.cmake, Ninja);
- FFNx 1.25.2 (ported) with its ImGui overlay;
- FFmpeg n9.0.2, cross-built for libounce;
- SoLoud and audren;
- Python 3 (pytest).

**Spec:** `docs/superpowers/specs/2026-12-02-ff7-recomp-nx-design.md`, sections §6.2, §6.3,
§6.4, §6.8, §6.9, §7 (M3) and §8.

**Inputs this plan rests on (read them; don't re-derive them):**
- `/Volumes/Overflow/ff7-recomp-nx/analysis/m3-map-engine-features.md`: findings F1–F10, the
  save-state gaps, the mod profile format, the test mods (§6.5), the overlay seam (§5.3), and the
  Mac-testable table (§9).
- `/Volumes/Overflow/ff7-recomp-nx/analysis/m3-map-platform.md`:
  - A: the FFmpeg recipe;
  - B: rumble;
  - C: frame pacing and the 60 FPS pass criterion;
  - D: quit;
  - E: threads, i.e. `__syscall_thread_detach` and the reaper;
  - F: the carried defects;
  - G: the soak design.
- `docs/NX_NOTES.md` (M2 sections): how the exit path, the thread registry, the logs and the SD
  layout are built.
- `/Volumes/Overflow/ff7-recomp-nx/archive/sdd-m2/progress.md`: the M2 rulings (R1–R40) and the
  final review's triage.

## Global Constraints

- **M0–M2 constraints still hold:**
  - nothing from the game is committed or published (a test mod made from game files is built at
    staging time from the player's own install, never committed);
  - toolkit fixes go through `patches/`:
    - pcrecomp: `nx-0006…` onwards;
    - FFNx: `patches/ffnx/nx-0010…` onwards, regenerated through `tools/setup.sh`, never
      hand-edited;
  - stay cherry-pickable;
  - every behaviour change has a toggle and a log line; no silent fallbacks;
  - flat mode keeps working;
  - work on branch `nx`;
  - commit trailer `Claude-Session: https://claude.ai/code/session_01HF4uAWuUpRc57zLMxZF2pT`.
- **`FFNX_ANDROID` stays 1** on Mac and NX. NX-only code tests `__SWITCH__`. Companion code is
  built only with `FF7_COMPANION` ON (never on NX).
- **Back-burner resources (M2-R35):**
  - every build and test runs through `tools/env.sh`/`tools/caps.sh` (3 jobs, background QoS);
  - one heavy job at a time;
  - any new parallel pool reads `FF7NX_JOBS`, never the CPU count;
  - each task runs `bash tools/nx_check.sh --fast` and targeted builds;
  - `--full` runs only at milestone gates (Task 13).
- **Console checks are queued, never awaited.** Each task that needs the console adds an entry to
  `docs/NX_CONSOLE_QUEUE.md` under **Open**, giving:
  - the build (version string);
  - what to set in `env.txt`;
  - Zak's exact steps;
  - what he should see;
  - the log lines Claude reads.

  The NRO is staged to `build/nx-stage`. Nothing is sent by FTP unless FTP is known to be up.
- **SD layout as built (ruling M3-R1; the spec is updated to match in Task 2):**
  - `sdmc:/ff7-recomp-nx/` holds `game/` (with `game/save/` for FF7's own saves), `savestates/`,
    `mods/`, `achievements/`, `logs/` and `config/`;
  - `boosters.txt`, `quickboot.txt` and `modcache.txt` sit beside `game/`;
  - the NRO is at `sdmc:/switch/ff7-recomp-nx/ff7-recomp-nx.nro`.
- **Paths never rely on `..`.** No `..` path has been checked on Horizon's sdmc. A file beside
  `game/` is found by `ff7_paths_parent(buf, n, name)` (Task 2).
- **The main thread stays the only applet pump and the only process exit (M2-R25/R30).**
  - In-game Quit is `exit(0)` from the game thread, which goes through `ff7_teardown` and the
    handoff.
  - A normal exit shows no dialog.
- **"60 FPS" for M3 (ruling M3-R2):**
  - `nwindowSetFrameRates(60,60,true)`;
  - pass criterion over a field walk, a battle and a menu, from the frame log (Task 4): p99 frame
    time ≤ 20 ms and fewer than 1% of frames above 25 ms;
  - a shortfall that a setting can fix (resolution scale) is fixed in M3; anything else is
    recorded and carried to M5.
  - The 120 FPS mode is not in M3.
- **Switch 2 tick is 31.25 MHz:** use `armGetSystemTickFreq()`.
- **Static link only.** Never link `dl` or `pthread` explicitly on NX.

## Review Focus

1. **Many save states in one session.** Fifty save/load cycles must not leak threads or fill the
   256-entry registry, and the game must still exit cleanly to hbmenu. Pinned by
   `test_nx_detach_reaper` (Task 1) and the soak (Task 12).
2. **A save state from an older build or another NRO.** It is refused with a message, and nothing
   is written to guest memory before the refusal. Pinned by `savestate_refuse_commits_nothing`
   and `savestate_cross_build_refused` (Task 6).
3. **A mod profile with a mistake in it** (a path that doesn't exist, an absolute `sdmc:/` path, a
   hext line that doesn't parse). It is logged and the mod is skipped; the game still boots.
   Pinned by `mods_profile_bad_entries` (Task 7).
4. **The quick menu opened mid-battle or during a field script, and closed again.** The game's
   input is masked while the menu is open, and no button press leaks through on close. Pinned by
   `quickmenu_masks_pad` (Task 11).
5. **A movie that loops (field backgrounds) or the boot logos without FFmpeg.** The game never
   hangs waiting on a frame. Pinned by `movies_stub_frame_clock` (Task 8).

---

### Task 1: Detached threads work, and are reaped

**Files:**
- Create: `src/nx/nx_thread_detach.c` (the `__syscall_thread_detach` hook).
- Modify:
  - `src/nx/nx_thread_reg.h` and `nx_thread_reg.c` (add the `detached` flag and the reap query);
  - `src/nx/nx_main.c` (the reaper in the 10 ms pump);
  - `src/nx/nx_exit.c` (comments that wrongly say static destructors run; see the platform map
    E.5);
  - `src/host/ff7_savestate.c:685-688` (log the detach result).
- Test: `tests/nx/test_nx_pure.c` (the Mac pure tests) and the bring-up NRO's thread section.

**Interfaces:**
- Produces:
  - `int __syscall_thread_detach(pthread_t t)`: returns 0, and marks the registry entry for the
    `Thread*` that `t` points to as detached. libsysbase's weak reference binds to it, so
    `pthread_detach` and `std::thread::detach()` work.
  - `int nx_thread_reg_mark_detached(nx_thread_reg *r, const void *thread)`.
  - `int nx_thread_reg_reapable(nx_thread_reg *r, void **out, int max, int (*ended)(const nx_thread_rec*))`:
    copies the detached entries whose thread has ended.
  - `nx_thread_rec.detached` (int).
- Consumes: the M2 registry wraps (`nx_exit.c`), `nx_exit_decision`.

- [ ] **Step 1: Write the failing tests** in `test_nx_pure.c`:
  - `test_nx_detach_marks`: add 3 records, mark the second detached. A snapshot shows
    `detached == 1` on it only.
  - `test_nx_detach_reaper`: add 300 records one after another. Mark each detached, call
    `reapable` with an `ended` stub returning 1, and remove what it returns. The registry never
    overflows (`overflow == 0`), and `n == 0` at the end.
  - `test_nx_detach_not_ended`: a detached record whose `ended` returns 0 is not reaped.
- [ ] **Step 2:** Run `bash tools/test_nx_pure.sh`. Expected: FAIL (missing symbols).
- [ ] **Step 3: Implement.**
  - The hook marks the entry detached and touches nothing else. It must not call `threadClose`
    or free: the thread still runs on that struct.
  - The pump reaper in `nx_main.c` runs every 100 ms, before the exit checks. For each reapable
    thread it calls `__real_pthread_join` on it, which returns at once for an ended thread, closes
    it and frees it. The wrapped `threadClose` then removes the entry.
  - Log `nx: reaped N detached thread(s)` at most once a second, and only when N > 0.
- [ ] **Step 4:** Add a bring-up check: `std::thread([]{}).detach()` returns without throwing,
  and after 300 ms the inventory shows it reaped (`[check] PASS detach`). Build
  `build_switch2.sh --bringup`.
- [ ] **Step 5:** Run `nx_check --fast`. Queue console check **Q-M3-1**: run the bring-up NRO.
  Expect `[check] PASS detach`, and `pthread_detach rc 0` in nx.log. This verifies the
  hook-signature assumption (platform map E.3).
- [ ] **Step 6:** Commit with the message "nx: pthread_detach works (libsysbase hook) and the pump reaps detached threads".

### Task 2: The per-frame hook, paths beside game/, and the SD layout

**Files:**
- Modify:
  - `src/ffnx_port/companion_off.cpp:17`: `ff7_companion_frame()` calls `ff7_boosters_frame()`
    and `ff7_achievements_frame()`, and nothing else; the companion's `ff7_bm_tick` stays out.
  - `src/host/ff7_paths.c` and `.h`: add `ff7_paths_parent`.
  - the `..` sites listed in the engine map's F3: `boosters.cpp:91`, `quickboot.cpp:68-91`,
    `achievements.cpp:243`, `ff7_hext.cpp:266`, `mods.cpp:998,1253`.
  - `tools/nx/stage_sd.py`: create `mods/`, `savestates/` and `achievements/`, and write
    `boosters.txt` only if it is absent.
  - the spec's §6.3 SD layout, to match ruling M3-R1.
- Test: `tests/host/test_paths.c` and `tools/test_stage_sd.py`.

**Interfaces:**
- Produces:
  - `int ff7_paths_parent(char *out, size_t n, const char *name)`: writes `<parent of cwd>/<name>`
    using `getcwd` and the last path component, never `..`. Returns 0, or -1 if the result
    doesn't fit.

- [ ] **Step 1: Write the failing tests:**
  - `paths_parent_basic`: cwd `/a/b/game` and name `boosters.txt` give `/a/b/boosters.txt`.
  - `paths_parent_sdmc`: cwd `sdmc:/ff7-recomp-nx/game` gives `sdmc:/ff7-recomp-nx/boosters.txt`.
    Test it through an injected cwd: `ff7_paths_parent_from(cwd, …)`, which `ff7_paths_parent`
    wraps.
  - `paths_parent_too_long` returns -1.
  - `test_stage_sd.py::test_m3_dirs_created`.
  - `test_stage_sd.py::test_boosters_not_overwritten`.
- [ ] **Step 2:** Run them. Expected: FAIL.
- [ ] **Step 3:** Implement. Replace every `..` site with `ff7_paths_parent`.
- [ ] **Step 4:** Mac check: `run_headless_mac.sh --ffnx`, with a `boosters.txt` beside `run/`.
  The log must show `[boosters] defaults:` and an `[achievements]` line. Paste both lines into the
  report.
- [ ] **Step 5:** Run `nx_check --fast`, then commit with the message "nx: per-frame engine hook (boosters, achievements), files beside game/ without '..', M3 SD folders".

### Task 3: Log and exit hardening (M2 carries)

**Files:**
- Modify:
  - `src/nx/nx_log.c`: each line is written with one `write` from a single buffer; the race with
    `nx_log_close` is closed (the platform map F.4); the dup2 result is logged; crash reports are
    appended to `logs/crash.txt` with a timestamp header instead of overwriting it.
  - `src/nx/nx_startup.c`: a log line when `FF7_GUEST_BASE` or `FF7_GUEST_GUARD` appears in
    env.txt, saying that it is read too late and ignored (F.5).
  - `src/ffnx_port/ffnx_guest_static.cpp` and `src/nx/nx_launch.c`: a `static_fatal` after main
    goes through `nx_fatal` from the main thread, using the exit handoff the way I2 does. Its
    message is "ff7-recomp-nx stopped: <reason>", not "could not start" (M2-R39).
  - `src/nx/nx_heap.c`: the atexit restore is skipped after a failed window release, so it
    follows the same rule as `nx_exit_finish` (M2-R40).
  - `src/ffnx_port/test_title.cpp`: log which press moved the cursor, and fail with exit 3 if the
    cursor changed and came back between presses (M2-R37).
  - `src/nx/nx_main.c`: shorten the boot-failure dialog texts to two sentences each. Zak found
    them verbose.
- Test: `tests/nx/test_nx_pure.c` (the restore rule, the static_fatal routing decision, the boot
  texts).

- [ ] **Step 1: Write the failing tests:**
  - `heap_restore_skipped_after_failed_release`;
  - `static_fatal_after_main_routes_to_main`: a pure decision function
    `nx_static_fatal_route(int main_started, int on_main)` returning `DIALOG_NOW`, `HANDOFF` or
    `BEFORE_MAIN`;
  - `boot_texts_two_sentences`: every 66/70/71/72 text has at most 2 sentence ends and is at most
    200 characters.
- [ ] **Step 2:** Run them. Expected: FAIL.
- [ ] **Step 3:** Implement. Then run `nx_check --fast` and `build_switch2.sh --game`.
- [ ] **Step 4:** Commit with the message "nx: one-write log lines, crash.txt history, env.txt guest-base warning, runtime static_fatal via main, restore rule, shorter boot texts".

### Task 4: Frame-time log (the 60 FPS evidence)

**Files:**
- Create: `src/nx/nx_frames.c` and `.h` (a pure histogram plus a logger).
- Modify:
  - `src/nx/nx_platform.c`: `ff7_platform_frame_window()` calls `nx_frames_tick(mode)`. At start,
    log the `nwindowGetPresentInterval` read-back and the refresh rate from
    `vi2QueryDisplayRefreshRate`, where the header declares it.
- Test: `tests/nx/test_nx_pure.c`.

**Interfaces:**
- Produces:
  - `void nx_frames_add(nx_frames *f, uint64_t dt_us, int mode)`;
  - `int nx_frames_line(const nx_frames *f, char *buf, size_t n)`. It formats
    `nx: frames: mode M n N p50 X.Xms p99 Y.Yms max Z.Zms >25ms K (B buckets)`, one line per mode
    seen.
  - `void nx_frames_tick(int mode)`: on the game thread, it logs every 5 s and resets.
  - Bucket edges, in ms: 8.4, 16.8, 25, 33.4, 50.
- Also logs one line from `ouncevk_profile_read(&p, true)`: count, total and max for PRESENT,
  ACQUIRE and SUBMIT. Use the header at `$DEVKITPRO/portlibs/switch2/include/ouncevk/profile.h`;
  if that header isn't there, skip the line.

- [ ] **Step 1: Write the failing tests:**
  - `frames_p99`: 99 frames of 16.6 ms and 1 of 40 ms give p99 ≤ 16.8 and max 40.
  - `frames_modes_separate`: frames for modes 1 and 2 give two lines.
  - `frames_line_format`: the exact text above.
- [ ] **Step 2:** Run them. Expected: FAIL. **Step 3:** implement. **Step 4:** run them.
  Expected: PASS.
- [ ] **Step 5:** Build `--game`, then queue console check **Q-M3-2**:
  - handheld: a field walk, one battle and the menu for about 2 minutes;
  - docked: the same, if Zak is at his dock;
  - Claude reads the `nx: frames:` and `ouncevk:` lines and judges them against M3-R2;
  - if the criterion fails, the result also sets Task 13's resolution-scale decision.
- [ ] **Step 6:** Commit with the message "nx: per-mode frame-time histogram and OunceVK present stats in nx.log".

### Task 5: Headless field fixture (the regression harness for Tasks 6–12)

**Files:**
- Create: `src/ffnx_port/test_m3.cpp`, ticked from `step_code` (`patch_recomp.cpp:270`) the way
  `test_title.cpp` is, when `FF7_TEST_M3=<script>`.
- Modify:
  - `tools/run_headless_mac.sh`: add `--m3 <script>`;
  - `tools/nx_check.sh`: add the fast step `m3_field`;
  - `cmake/ffnx.cmake`: build the new file.

**Interfaces:**
- Produces: a step-script runner. `FF7_TEST_M3` names a built-in script, chosen from:
  - `field`: new game to the first field (quickboot `newgame`), then exit 0 once the mode is field
    and the savemap location is set;
  - `savestate`;
  - `mods`;
  - `quickmenu`;
  - `soak`.

  Later tasks add their scripts to one table. Each script step is one of:
  - `{wait_mode M, timeout_ms}`;
  - `{press buttons, hold_ms}`;
  - `{call fn}`;
  - `{expect_log substring}`;
  - `{exit code}`.

  Each step logs `[m3-test] step i: …`.
- Consumes: `ff7_platform_pad_inject(unsigned short)` and the quickboot `newgame` flow
  (`quickboot.cpp`).

- [ ] **Step 1:** Add the `field` script. Run `run_headless_mac.sh --ffnx --m3 field` at one base.
  Expected: FAIL (no runner yet).
- [ ] **Step 2:** Implement the runner and the `field` script. Run it at all three bases (`--all-bases`).
  Expected: PASS, with the log showing the field mode and the map id. The `field` script also
  asserts that widescreen is active, because `stage_sd.py` already sets `aspect_ratio=2` and
  `enable_uncrop=true`: FFNx's log shows the 16:9/uncrop setup in effect. If FFNx logs nothing
  for it, add one line through an FFNx patch. The console look is checked in Q-M3-10.
- [ ] **Step 3:** Add `m3_field` to `nx_check --fast` (one base). Commit with the message "test: M3 headless field fixture (scripted steps)".

### Task 6: Save states on Horizon

**Files:**
- Modify:
  - `src/host/ff7_savestate.c`:
    - split `check()` into `validate()`, which commits nothing, and `apply()`;
    - on Horizon, the stack top comes from the game thread's recorded frame (`host_depth_at`
      stops returning 0);
    - the worker is joined, not detached;
    - a build-identity guard is written into the header: the `FF7NX_VERSION` string plus the
      NRO's text hash.
  - `src/ffnx_port/shim_ids.cpp`: built on Horizon. The shim keys are offsets from `__start__`,
    behind the macro seam the engine map §2.3 describes.
  - `cmake/ffnx.cmake`: compile `shim_ids.cpp` on NX.
  - `src/ffnx_port/quickboot.cpp`: `FF7_QUICKBOOT=resume` with a slot loads across launches.
- Test:
  - `tools/test_savestate.sh`: extend `FF7_SAVESTATE_TEST`;
  - `test_m3.cpp`: the `savestate` script.

**Interfaces:**
- Consumes:
  - `ff7_savestate_request(int load, const char *slot)` (existing);
  - the Task 5 runner;
  - Task 1's detach and reaper (no longer needed by the worker, but the join must not regress).
- Produces:
  - `int ff7_savestate_slot_info(int slot, ff7_slot_info *out)`, where `ff7_slot_info` holds
    `int exists; int64_t mtime; char label[32];` (the quick menu uses it in Task 11);
  - `int ff7_savestate_current_slot(void)`;
  - `void ff7_savestate_set_slot(int slot)`.

- [ ] **Step 1: Write the failing tests:**
  - `savestate_refuse_commits_nothing`: corrupt a state's tail and load it. It is refused, and the
    guest-commit count is unchanged.
  - `savestate_cross_build_refused`: a header with another build id is refused with
    `[savestate] refused: made by build …`.
  - `savestate` script: new game to the field, save to slot 0, walk for 2 s, load. The savemap
    checksum equals the one at save time, and the log has `[savestate] ... texture sets rebuilt`.
  - A cross-launch pair: run 1 saves; run 2 starts with `FF7_QUICKBOOT=resume` and slot 0, and
    reaches the field with the same checksum. Run this pair on the Mac at one base.
- [ ] **Step 2:** Run them. Expected: FAIL. **Step 3:** implement. **Step 4:** run them at all
  three bases. Expected: PASS.
- [ ] **Step 5:** Run `nx_check --fast` and build `--game`. Queue console check **Q-M3-3**:
  - start a new game;
  - at the first field, save a state from the quick menu (or, before Task 11 exists, with
    `FF7_TEST_M3=savestate`);
  - load it;
  - relaunch with `FF7_QUICKBOOT=resume`;
  - expect the same position, and `host stack depth` logged and equal on both launches.
- [ ] **Step 6:** Commit with the message "savestate: validate before commit, Horizon stack depth and shim keys, build guard, cross-launch resume".

### Task 7: Mods through a hand-written profile

**Files:**
- Modify:
  - `src/mods/mods.cpp`:
    - line 1028: a device prefix such as `sdmc:` counts as an absolute path, using the test
      already in `ff7_paths.c:86-90`;
    - the mod-cache scan, evict and prune threads now detach normally through Task 1; add a log
      line for each;
  - `src/mods/runtimevar.cpp:17-21`: `read_in_place` checks `guest_mem_committed` first (F10);
  - `src/host/ff7_hext.cpp:221-232`: the delayed worker logs `[hext] delayed N write(s) after M ms`;
  - `tools/nx/stage_sd.py`:
    - `stage --test-mods` builds `mods/DataTest` and `mods/HextTest` from the player's install,
      plus `mods/profile.xml`, using exactly the engine map §6.5's contents;
    - the files are generated at staging time and never committed;
  - `tools/test_mods.sh`.
- Test:
  - `tools/test_mods.sh` (new cases);
  - `test_m3.cpp`: the `mods` script;
  - `tools/test_stage_sd.py::test_test_mods_generated`.

- [ ] **Step 1: Write the failing tests:**
  - `mods_device_prefix_absolute`: `sdmc:/x` counts as absolute.
  - `mods_profile_bad_entries`: a profile with a missing folder, an `sdmc:/` path and a hext line
    that doesn't parse. Each problem logs one `[mods] skipped …` line, the others load, and the
    boot continues.
  - The `mods` script: boot with the test profile. Expect:
    - `[path] … (mod)` for the DataTest file;
    - the `hext_status.txt` written;
    - `[hext] delayed 1 write(s)`;
    - the patched byte at `0x6CA3F9 == 0xF9` after the delay;
    - no abort.
- [ ] **Step 2:** Run them. Expected: FAIL. **Step 3:** implement. **Step 4:** run them.
  Expected: PASS.
- [ ] **Step 5:** Queue console check **Q-M3-4**: `stage --test-mods`, then boot. Expect the same
  log lines, no abort in 5 minutes, and a clean exit.
- [ ] **Step 6:** Commit with the message "mods: device-prefix paths, committed-only runtime vars, hext delayed log; staged DataTest/HextTest profile".

### Task 8: Movies (FFmpeg for libounce) and the no-FFmpeg frame clock

**Files:**
- Create: `tools/build_ffmpeg_switch2.sh`, following the recipe in the platform map A.2/A.7:
  - n9.0.2;
  - `--target-os=none`;
  - `-mcpu=cortex-a78c+crypto -mtp=soft -ftls-model=local-exec -fPIE`;
  - libounce include paths;
  - `--disable-everything` plus the Android component list, with swscale enabled;
  - the demuxer and decoders needed for **Matroska, VP8 and Vorbis**;
  - output to `build/ffmpeg-switch2/`;
  - runs under `tools/caps.sh`, at `FF7NX_JOBS`.
- Modify:
  - `cmake/ffnx.cmake:70`: widen the FFmpeg gate to Switch 2 when that output exists;
  - `src/nx/CMakeLists.txt`: put the av* libraries inside the existing link group;
  - `src/ffnx_port/movies_no_ffmpeg.cpp:88`: a synthetic frame clock, so the frame number advances
    at the movie's nominal rate and a looping movie never stalls a script (the A.6 hang);
  - `tools/nx_check.sh`: a `--full` step that builds the FFmpeg kit if it is missing.
- Test:
  - `tests/ffnx/test_movies_stub.cpp`: `movies_stub_frame_clock`;
  - the Mac `--ffnx` run with FFmpeg: Homebrew's, or a Mac build of n9.0.2 from the same script.

- [ ] **Step 1: Write the failing test** `movies_stub_frame_clock`: after 1 s of simulated time at
  15 fps, `ffmpeg_get_movie_frame()` is between 14 and 16, and a looping movie wraps.
- [ ] **Step 2:** Run it. Expected: FAIL. **Step 3:** implement the clock. **Step 4:** run it.
  Expected: PASS. Commit with the message "movies: no-FFmpeg build advances a frame clock (no stall on looping movies)".
- [ ] **Step 5:** Write and run `build_ffmpeg_switch2.sh`. It runs alone, with no other build
  going. Expected: `build/ffmpeg-switch2/lib/libavcodec.a` and the others exist, and
  `aarch64-none-elf-nm` shows `ff_vp8_decoder`, `ff_vorbis_decoder` and `ff_matroska_demuxer`.
- [ ] **Step 6:** Widen the gate. Then:
  - prove the player on the Mac (Noop renderer): the `eidoslogo` movie and the first field movie
    log `[ffnx] movie … playing` with frames advancing;
  - build `--game`, and check the NRO links with FFmpeg;
  - queue console check **Q-M3-5**: watch the logos and the opening FMV with sound; Claude reads
    the frame-time lines during the movies.
- [ ] **Step 7:** Commit with the message "movies: FFmpeg n9.0.2 cross-built for libounce; FFNx movies on Switch 2".

### Task 9: Audio and the winmm carries

**Files:**
- Modify:
  - `src/hle/ff7_audio_out_audren.c`: `audrenWaitFrame` gets a 100 ms timeout loop that checks
    for shutdown (F.3c), and the output opens at startup instead of at the guest's
    `DirectSoundCreate` (F.3a);
  - `src/hle/ff7_audio_out.c` (the summing): a soft limiter on the sum, tanh-shaped above 0.8,
    and a log line whenever it engages, at most once a second (F.3b);
  - `src/ffnx_port/win32_compat.cpp`: `timeKillEvent` with an id it doesn't own is forwarded to
    `ff7_winmm.c` (F.2);
  - `patch.h`'s `guest_va_of(void*)`: refuses a host pointer outside the window, through `H2G`'s
    assert (F.1).
- Test:
  - `tests/hle/test_audio_mix.c`: `limiter_soft`;
  - `tests/ffnx/test_winmm_forward.cpp`;
  - the `--ffnx` run's `timeKillEvent` line.

- [ ] **Step 1: Write the failing tests:**
  - `limiter_soft`: two sources at 0.7 give an output below 1.0 and above 0.9, and no sample
    clips.
  - `winmm_kill_forwards`: a guest timer made through `ff7_winmm` is killed by `timeKillEvent`
    through win32_compat.
- [ ] **Step 2:** Run them. Expected: FAIL. **Step 3:** implement. **Step 4:** run them, then
  `nx_check --fast`.
- [ ] **Step 5:** Queue console check **Q-M3-6**:
  - title music plus cursor SFX at once, with no crackle;
  - HOME and back, and sleep and wake: the audio resumes;
  - nx.log shows no `audren` timeout loop at rest.
- [ ] **Step 6:** Commit with the message "audio: output opens at start, soft limiter, audren wait timeout; winmm kill forwarding; guest_va_of range check".

### Task 10: Rumble

**Files:**
- Modify:
  - `src/nx/nx_platform.c:150-168`: an HD rumble back end per the platform map B.3:
    - `hidInitializeVibrationDevices` for the active style's handles;
    - amplitude 0–255 maps to low and high band amplitudes, with the frequencies 160 and 320 Hz;
    - a deadline stop from the frame tick;
    - neutral output on focus park and in `ff7_teardown`;
    - device info logged once.
- Create: `src/nx/nx_rumble.c` and `.h` (the pure mapping and deadline logic).
- Test: `tests/nx/test_nx_pure.c`.

**Interfaces:**
- Implements `void ff7_platform_rumble(int amplitude, int ms)` (declared in `src/host/ff7_boot.h:68`).
- Produces:
  - `void nx_rumble_map(int amplitude, HidVibrationValue *out)` (pure; a local struct on the Mac);
  - `int nx_rumble_due(uint64_t now_us, uint64_t deadline_us)`.

- [ ] **Step 1: Write the failing tests:**
  - `rumble_map_zero_is_neutral`;
  - `rumble_map_full`: amplitude 255 gives a low-band amplitude of 1.0;
  - `rumble_deadline`.
- [ ] **Step 2:** Run them. Expected: FAIL. **Step 3:** implement. **Step 4:** run them.
  Expected: PASS. Build `--game`.
- [ ] **Step 5:** Queue console check **Q-M3-7**:
  - with the Pro Controller and handheld, trigger rumble (a battle hit, with the rumble booster
    on);
  - nx.log shows the vibration device count and mount state;
  - Zak reports whether he felt it.
- [ ] **Step 6:** Commit with the message "nx: HD rumble back end".

### Task 11: The quick menu, booster icons, achievement banner, Quit

**Files:**
- Create:
  - `patches/ffnx/nx-0010-overlay-gamepad.patch`: FFNx's `Overlay` runs when the quick menu asks
    for it, regardless of `enable_devtools`, takes gamepad navigation, and draws a caller-supplied
    window;
  - `src/ffnx_port/quickmenu.cpp` and `.h`: the menu, its state machine, the icons and the banner.
- Modify:
  - `src/hle/ff7_pad_common.c`: `ff7_pad_capture(int on)` masks the game's buttons while the menu
    is open, and holds them masked until every button is released after it closes;
  - `src/nx/nx_platform.c`: the open combo is hold Minus, then press Plus (spec §6.8);
  - `boosters.cpp` and `achievements.cpp`: expose their state for the icons and the banner.
- Test:
  - `tests/nx/test_nx_pure.c` and `tests/ffnx/test_quickmenu.cpp` (the state machine);
  - `test_m3.cpp`: the `quickmenu` script.

**Interfaces:**
- Consumes:
  - `ff7_savestate_slot_info`, `ff7_savestate_current_slot` and `ff7_savestate_set_slot` (Task 6);
  - `ff7_savestate_request` and `ff7_boosters_command(int)`.
- Produces:
  - `void ff7_quickmenu_frame(void)`, called from `ff7_companion_frame()` on NX after the boosters;
  - `int ff7_quickmenu_open(void)`.
- Menu items, in this order (spec §6.8):
  1. Save state (slot picker, 1–10);
  2. Load state;
  3. Speed 1x/2x/3x;
  4. Random battles on/off;
  5. Battle enhancement on/off;
  6. Game menu;
  7. Quit (`exit(0)`, which goes through teardown; a clean return to hbmenu, ruling M3-R3).

  Each action logs `[quickmenu] <item> …`.

- [ ] **Step 1: Write the failing tests:**
  - `quickmenu_combo`: Minus held then Plus opens the menu; Plus alone does not.
  - `quickmenu_masks_pad`: while the menu is open, the game's pad reads 0. After it closes, the
    game still reads 0 until every button is released.
  - `quickmenu_actions`: each item calls its target exactly once (stubbed).
  - The `quickmenu` script: open the menu, save slot 1, close it, open it, load slot 1, then Quit.
    Expect exit 0 through teardown, and the logs in order.
- [ ] **Step 2:** Run them. Expected: FAIL. **Step 3:** implement, including the overlay patch
  regenerated through setup.sh. **Step 4:** run them with the Noop renderer. Expected: PASS.
- [ ] **Step 5:** Build `--game`. Queue console check **Q-M3-8**:
  - open the menu in the field and in battle;
  - check legibility at handheld and docked;
  - save and load a state, change the speed;
  - Quit: a clean return to hbmenu;
  - booster icons are visible while a booster is on.
- [ ] **Step 6:** Commit with the message "nx: in-game quick menu (FFNx overlay), booster icons, achievement banner, Quit".

### Task 12: Soak harness

**Files:**
- Modify:
  - `src/ffnx_port/test_m3.cpp`: the `soak` script, following the platform map G.2:
    - start from a resumed state (or a new game);
    - loop: walk patterns, open and close the menu, battle autofire when a battle starts, and a
      state save and load every 3 minutes;
    - log the heap, the thread count and the frame lines every minute;
    - exit 0 at `FF7_SOAK_MIN` minutes (default 30);
    - exit 4 if the game-over mode shows. Confirm the mode value from FFNx's mode enum before
      relying on it.
- Test: a Mac run of `--m3 soak` with `FF7_SOAK_MIN=3` in `nx_check --full` only. Run the full
  30-minute Mac soak once, alone.

- [ ] **Step 1:** Implement. Run a 3-minute Mac soak. Expected: exit 0, with flat heap and thread
  counts.
- [ ] **Step 2:** Run the 30-minute Mac soak once (one heavy job, nothing else running). Record
  the trends in the report.
- [ ] **Step 3:** Queue console check **Q-M3-9**: `FF7_TEST_M3=soak`, 30 minutes, the console left
  alone. Claude reads the per-minute lines and the exit.
- [ ] **Step 4:** Commit with the message "test: M3 soak script (30 min, state cycling, heap/thread/frame trends)".

### Task 13: M3 exit test (milestone gate)

**Files:**
- Modify:
  - `docs/NX_NOTES.md`: an "M3" section with the Mac results and the queued console results as
    they arrive;
  - `docs/NX_CONSOLE_QUEUE.md`: **Q-M3-10**, the exit test itself, for Zak:
    - a new game played by hand to the Sector 7 slums;
    - a game save at a save point, then a load from the title;
    - a state save and load;
    - widescreen check: 16:9, no stretching;
    - the frame lines meet M3-R2;
    - the speed booster;
    - the quick menu;
    - the two test mods active;
    - 30 minutes with no crash.

- [ ] **Step 1:** Run `bash tools/nx_check.sh --full`, alone. Expected: every step passes. Build
  `--game` and stage it, with `--test-mods`.
- [ ] **Step 2:** Write up the M3 notes, then commit with the message "nx: M3 ready for the console exit test".
- [ ] **Step 3:** When Zak runs Q-M3-10, read the logs, fix what fails (each fix gets its own
  review), and commit "nx: M3 exit test passed on Switch 2" once it passes.
