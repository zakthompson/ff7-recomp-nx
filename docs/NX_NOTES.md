# Switch notes

What the console has shown us, newest first. Each entry names where it came from: a log, a run,
a header. `docs/NOTES.md` keeps the Windows/Android history.

Commit hashes and kit names of the Switch 1 work quoted in notes from before 2026-12-23 are from before its branch was rebased onto `nx`.
That work's FFNx patch `nx-0019` (the renderer per console) is `nx-0043` since then: `nx` has a published `nx-0019` of its own (the trail's probes).

## Console setup

- **FTP** (2026-12-02, `tools/nx/ftp.py` against the console): the Switch 2 runs an ftpd at
  `<console-ip>:1337` that takes an anonymous login. FEAT lists MDTM, MLST
  (`Type*;Size*;Modify*;Perm*;UNIX.mode;`), PASV, SIZE, TVFS and UTF8, but not MFMT. It reports
  mtimes in UTC but can't set them, so `ftp.py sync` counts a file as unchanged when its size
  matches and the remote copy is no older than the local one. A missing file gives
  `450 failed to open file` on RETR. The console's clock was about 7 s ahead of the Mac's.
- **Test loop**: Claude builds the program, uploads it with `tools/nx/ftp.py`, and says what to
  test. Zak launches it from the homebrew menu (in title takeover) and says when FTP is back
  up. Claude then reads the logs from `/ff7-recomp-nx/logs/`, and FFNx.log from
  `/ff7-recomp-nx/game/`.
- **Where the logs are on the SD card:** `sdmc:/ff7-recomp-nx/logs/` holds `nx.log` (the
  platform's lines, synced per line, on Switch 1 in play every 5 s; at a start, one over 4 MB becomes `nx.prev.log`), `ff7.log` (the game's stdout and stderr; the previous
  run's is `ff7.prev.log`), `crash.txt` (the previous run's error report, when there was one),
  `ff7.crash.log` (the last crashed game run's ff7.log, below), `ff7.closed.log` (the last game run that ended
  uncleanly without crashing) and the `running` marker while the program runs. **FFNx.log is in
  `sdmc:/ff7-recomp-nx/game/`**, not in `logs/`: FFNx opens it in its working folder (the game
  folder), as upstream does. The M2 plan's SD layout lists it under `logs/`; the plan is wrong
  there.
- **The crashed run's ff7.log (`ff7.crash.log`, 2026-12-16):** ff7.log rotates at each game start and keeps one run
  back, so a crash's log was gone after two starts. The game's redirect (`nx_log_redirect_stdio`) adds an `ff7.log`
  line to the `running` marker; a start that finds the marker (an unclean end) with that line copies ff7.log before
  anything rotates it, replacing the copy before, and says so in nx.log and in crash.txt's header (`the crashed run's
  ff7.log kept as ff7.crash.log (N bytes; a crash report of this program)`). Which file depends on the error reports
  it reads back (`nx_erpt_fields_say_crash`): a report with `CrashReportFlag=true` and this process's ProgramId goes to
  `ff7.crash.log`; an unclean end without one (the game closed from HOME, a hang the player closed, the power cut) to
  `ff7.closed.log`, so it never replaces a real crash's log (Q-DBG-1: a HOME then Close replaced the 20:53 crash's copy
  before this); erpt:r not answering, to `ff7.crash.log`. **Switch 1:** the system has no error report of our crashes there (Q-S1c-1:
  `no error report since then` right after one), but the exception handler runs, so its `nx: EXCEPTION` line at the end of nx.log
  decides (`nx_log_tail_exception`; so does an `abort()` line of the main thread; the line then says `its crash is in nx.log or nx.prev.log`), and the handler writes what ff7.log still held.
  A run closed from HOME in play can miss its last 5 s there ("The logs and the card"). Without the marker line (the launcher crashed, or the game
  before its log opened) ff7.log is an older run's: no copy, and both kept files stay.
- **Debug mode (`FF7_DEBUG=1`, 2026-12-16).** One switch for the crash diagnostics: the launcher's Settings >
  Troubleshooting > Debug mode writes `FF7_DEBUG=1` (or `0`) to `config/env.txt` at Play, beside FF7_BATTLE30 and
  FF7NX_PAD_LAYOUT. In the game (`ff7_debug_mode`, ff7_trail.c) it turns on the watchdog (`FF7_WATCHDOG`, 1 s) and the
  trail (`FF7_TRAIL`, 200 ms); either switch set in env.txt on its own, `0` included, decides for itself. ff7.log says
  `[ff7] debug mode on (FF7_DEBUG=1): watchdog on, trail on`. FF7_MEMDIFF and FF7_WATCH (research aids) stay separate.
- **FF7_TRAIL, the crash flight recorder (2026-12-16).** A Switch 2 data abort's report has no pc and the fault never
  reaches a handler, so which thread faulted, and in what, was lost (Q-M4b-1: two load-window aborts, a battle abort;
  the game thread's watchdog samples looked ordinary). With `FF7_TRAIL=1` in `config/env.txt` (or `FF7_TRAIL=<ms>`,
  at least 20; 1 means 200), every thread that passes a probe gets a slot (`src/host/ff7_trail.c`, 64 slots, static):
  the scopes it is in with their ages, its last 8 events, its last note (a file name's last 63 bytes; it stays after
  the scope ends) and an event count. A watcher thread
  (`ff7_crash.c`, stopped at the teardown with the others) rewrites `logs/trail.txt` with every slot each period, and
  removes it at the teardown (one that a skipped teardown left, after an abort off the main thread, is kept by the next start as
  `trail.abort.txt`, with a line in nx.log). A start that finds the marker and a `trail.txt` keeps it as `trail.crash.txt` or
  `trail.closed.txt` (the same choice as ff7.log), named in nx.log and crash.txt's header. Probes: bgfx's profiler
  scopes (`BGFX_CONFIG_PROFILER=1`, cmake/bgfx.cmake; FFNx's bgfx callback feeds them, patches/ffnx/nx-0019): on the
  render thread `vkQueueSubmit`, `vkAcquireNextImageKHR`, `vkWaitForFences`, `TextureVK::create`/`update`,
  `vkAllocateMemory`, present, and the API side's on the game thread; FFNx's texture-file loads
  (`ffnx:texture file`, `ffnx:png file`, the file as the note); the mod archive reads (`mods:iro read`, the entry)
  and `mods:materialize`; the audren feeder (`audio:feed`, `audio:fill`, `audio:wait`); FFNx's multimedia timer
  callbacks (none run today); the game thread is named `game`, its lifted function and import in the header line.
  Mesa's own threads have no probe: a crash with every probed thread idle points at them. A trail is at most one
  period old; a scope still open in it was entered before the crash and not left.
  **On Switch 1** the render thread's scopes are bgfx's own (`bgfx/flip`, `CreateTexture`, ...) and one `bgfx:scope` per view;
  OpenGL ES calls have none. (bgfx makes its two debug-group calls per view with the profiler off too, so it adds none to the driver.) The
  trail's writer is the one log that goes to the card in play between the 5 s syncs: five small writes a second, never synced,
  each a turn at the card that a file or a piece of music may wait for. It runs only with Debug mode or `FF7_TRAIL` on. The freeze
  watcher writes nothing itself (nx_main's pump does), is there only with `FF7_PERF=1`, and ends before the trail at the teardown.
  Reading one: `[n] <name> live|ended ... ev <count> idle <ms>; in: <outer> <ms> > <inner> <ms>; last note "..."; last:
  <newest event first>` (`>` enter, `<` leave, `.` mark). An unnamed thread is shown as `first:<its first scope>`
  (bgfx's render thread: `first:bgfx::renderFrame`). First Mac run (Zak's save, Continue into the field, every
  50 ms): the game thread in `ffnx:texture file`/`ffnx:png file` with the file, the render thread in
  `bgfx::renderFrame > bgfx/API thread wait`; both watchers stopped at the teardown in 8 ms and the file was removed.
- **What the guest window's reservation said (2026-12-16).** guest_mem_horizon.c gives its reasons on stderr, which
  nothing reads before main on the Switch, so a "cannot reserve the guest window" start (Q-DBG-1: twice in one hbmenu
  process, after the game was closed from HOME; a new hbmenu process started fine) logged no cause. FFNx's guest
  static block now points stderr at a memory buffer around `guest_mem_init`; a failure puts that text in nx.log
  (`[ffnx] guest_mem said: ...`) with the state of the region the window goes into (`[ffnx] at the failure: ...`,
  `nx_window_region_summary`: SystemResourceSize, the process's memory, the region, its blocks, the largest free range), and every
  start logs it after the mode line (`nx: guest window reservation (static initialisation): [guest_mem/nx] reserved [...]`). With the
  heap backend (Switch 1) the region is the stack region, and the text also has each host hole. What the block's commit said has a line
  of its own (`[ffnx] its commit said: ...`, at a start `nx: guest static block commit: ...`), which two host holes cannot cut off:
  the kernel heap grows there for the first time, so a console short of memory fails at that step.

## Testing

One entry point, `bash tools/nx_check.sh [--fast | --full]`. It runs every step of its tier
(it doesn't stop at the first failure), writes each step's output to
`logs/nx_check-<time>/<step>.log`, prints a pass/fail table and exits nonzero if any step
failed.

- **fast** (the default; a few minutes): the guest-cast lint
  (`tools/lint_guest_casts.py` over `external/pcrecomp/runtime/{win32hle,recomp32}` and
  `src/{hle,host,mods,interp,ffnx_bridge}`; it must report 0 findings, so the tree is held to
  it, not only the tool), pytest on `tests/lint` and `tests/nx`, `tools/test_guest_mem.sh`,
  `tools/run_pcrecomp_selftests.sh`, `tools/test_mods.sh` and `tests/nx/test_setup_guard.sh`
  (`tools/setup.sh`'s unexported-work guard, on scratch repos). Then it builds the FFNx headless runner
  (`tools/build_headless_mac.sh --ffnx`, only what changed) and runs on it what depends on it: the native functions
  against the lifted ones, the first field, the day/night clock. If that build fails, those steps do not run. Until
  2026-12-23 they ran on whatever build was there, so a change in `src/host/` could pass on the binary from before it.
- **full** (every engine change and every upstream pick; long): fast, then
  `tools/build_headless_mac.sh`, `tools/run_headless_mac.sh --all-bases` (window bases
  0x10000000000, 0x18000000000 and 0x10080000000, plus the save-state cycle),
  `tools/interp_difftest.sh 6000 4`, `tools/nx/build_switch2.sh --core`, `--bringup` and `--game`
  (the game NRO), the engine kit (`tools/nx/build_kit.sh --allow-dirty`, logged: the tree may hold
  uncommitted work) and the builder end to end (`tools/nx/builder_e2e.sh`, see "Builder v1"),
  `tools/run_headless_mac.sh --ffnx --all-bases` (boot
  to the title through FFNx at the three bases; see "M2 Mac bring-up"), the `--m3` scripts of the first field (save states, the quick
  menu to its Quit, boosters, hotkeys, `getdir`, `movie_disc`), and the world map scripts (the map, battles, a battle's clock and camera,
  auto battle), stock and with a mod's external mesh, when `FF7_WORLDMAP_SAVE` names a save that starts on the map and `FF7_WORLDMAP_PROFILE` such a mod's profile. Its first step builds
  `build/shaders` (`tools/compile_shaders.sh`, after `tools/build_shaderc.sh` if shaderc isn't
  built yet) and checks it with `tests/nx/test_shaders.sh`, so the FFNx runs and the stage step
  read this build's shaders. The Android NDK flat link of the whole runtime
  (`build_headless_android_flat`) left with Android in M4a Task 7, so no tier checks it now.

Prerequisites, checked before anything runs (a missing one is listed and the check exits 2):
the repo venv's python (`$FF7_NX_STORE/venv/bin/python3`, which `tools/env.sh` sets as
`$PY`; a system-python fallback doesn't count) with pytest, and Docker running (the flat-memory
runs use the `gcc:14` image), cmake and ninja, `game/ff7_en.exe` (no Android NDK since M4a
Task 7) and the in-tree lift `generated/recomp` (the headless build compiles it, `builder_e2e` compares
with it; `bash tools/lift_local.sh "$FF7_INSTALL"` makes it). `--full` also needs devkitPro at `$DEVKITPRO` (default
`/opt/devkitpro`) with devkitA64, libounce and libnx, and the FF7 Steam install at `$FF7_INSTALL` (no default:
`tools/env.local.sh` or the environment; `builder_e2e` builds from it).

A step that cannot run because something is not on this machine (FFmpeg for the Mac, a world map save) is `SKIPPED` with the
reason. It is no failure, but the last line counts it apart from the passed ones, and the tests that pytest skipped are
listed under its step.

The scripts are bash: run them as `bash tools/<name>.sh`, not from zsh. `tools/env.sh` can be
sourced from zsh as well (to get `$PY` and `$HOST_CC` in an interactive shell).
`tools/test_guest_mem.sh --no-docker` skips its Docker runs explicitly (logged); without the
flag, a missing Docker is a failure.

### FFNx patch manifests (M4a Task 4)

The Mac is the source of record for `config/ffnx_manifests/ffnx_manifest_l<mode>[_ar2].json`, which the
lift reads. The Android device is retired, and the NX build has no manifest writer (`src/host/ff7_crash.c`).
`bash tools/refresh_manifests_mac.sh` collects them in ten sequential headless FFNx title runs (about
11 minutes). `tools/manifest_compare.py` compares manifests as the lift sees them:
- at a stepped site, the bytes count as equal when they are one of its declared variants;
- live dword operands and call rel32s are masked;
- `--exact` compares every byte.

Mac collections are deterministic. A collection with `--keep`, then `--against <that folder>`, gives
"10 of 10 equal". The committed set was collected on the Mac in M4a Task 5 (the upstream sync to 2.0.21),
replacing the device's set of 2026-11-09 (e8bd49a), which predated 67 FFNx-edit commits: every hook target
(the fixed shim VAs, 3c927fc), one more hook (0.1.20's `_beginthread` at 0x0068944F), two more data writes,
and 8 world-map stepped sites in modes 4/4b that no longer step (0.1.23 runs the world map at 60 in the
120 FPS mode, so their x2 quotients are exact). `--check` against it gives 10 of 10 equal. Hook targets outside game .text (host shim VAs, which move with
every rebuild) are masked in that compare and counted in its "equal" line; kind, site, order and in-.text
targets stay exact, and `--exact` compares every target. A refresh is needed only when the masked compare differs.
A title run declares only the stepped sites FFNx patches at start-up; a site stepped first in a later mode
would be missed (none is today: every stepped site in the device's set is in the Mac's or is explained above).

## Switch 1 (S1a)

S1a (plan `docs/superpowers/plans/2026-12-16-nx-s1a-switch1-foundations.md`) built a developer game NRO for
Switch 1: libnx, A57 code, FFNx on bgfx OpenGL ES 3.1 through switch-mesa, the heap-backed guest window and the stub
launcher. Zak ran it on a Switch OLED under Atmosphère, unmodded, at stock clocks, in FFNx's 60 FPS mode. The logs
are untracked, and commit hashes and kit names of Switch 1 builds quoted here up to 2026-12-23 (`0.1.0-93-g31029be`)
are from before the branch was rebased onto `nx`: the published history does not have them. The logs: `logs/q-s1-run3/` (Q-S1-3 attempt 3), `logs/q-s1-4a/` and `logs/q-s1-4b/` (Q-S1-4), `logs/card3/` (Q-S1-2
run 4 and the time-leak re-check). This section is the 60 FPS checkpoint's data (design §6.2).

### Memory

**The probe (Q-S1-1, six donor titles).** The details are in "Memory spike", "Switch 1", below.

| Item | Retail titles | Forwarders |
|---|---|---|
| TotalMemorySize | 3189 MB | 3285 MB |
| The heap the loader hands over | 3183 MB | 3279 MB |
| SystemResourceSizeTotal | 0 | 0 |
| Probe A (`svcMapPhysicalMemory`) | refused (2001-0125) | refused |
| Probe B (heap grown, `svcMapMemory` into the stack region) | 1 GB, 0 bad pages, ~6 ms per 32 MB | the same |

**The game runs.** All three ran with the provisional limits (host 2048 MB, guest keep 640 MB). The donor handed
over 2977 MB, and the kernel heap was 2256 MB after the shrink.

| Run | Host heap in use, highest (`nx: heap total 2049 MB, free N MB (newlib mallinfo)`, every 10 s) | Guest window committed at exit | Process memory used at exit |
|---|---|---|---|
| Q-S1-3, handheld, scale 2 | 444 MB (free 1605) | 48 MB | 2305 of 3189 MB |
| Q-S1-4 A, docked then handheld, scale 2 | **449 MB** (free 1600) | **48 MB** | 2305 of 3189 MB |
| Q-S1-4 B, docked, scale 1 | 408 MB (free 1641) | 48 MB | 2305 of 3189 MB |

- **The host heap in use** is newlib's `mallinfo().uordblks`. It includes the GPU's memory (switch-mesa allocates it
  from the heap) and the thread stacks: 64 MB for the game thread and 8 MB for bgfx's render thread. Scale 2 costs
  about 40 MB more than scale 1.
- **The guest window** committed 48 MB in every run (`heap backend release: 24 granule(s) of 2 MB unmapped (48 MB)`).
  Commits are never given back before exit, so this is also the peak.
- **The process.** 3189 MB in all. At exit it held 2305 MB: the NRO image below the heap (about 206 MB), the 2048 MB
  host heap and the 48 MB guest. About 880 MB was never used.
- **The final Switch 1 limits** (`nx_heap_limits_for(0)`, `src/nx/nx_pure.c`; the S1a checkpoint's ruling):
  - **host 2048 MB:** the size every Switch 1 game run used. Heavy mods are part of parity: Echo-S and texture packs
    are over 1 GB, and Mesa's GPU memory comes from this heap.
  - **guest keep 256 MB** = max(4 × the 48 MB guest peak, 256 MB);
  - **min host 674 MB** = the measured 449 MB peak + 50%. Below it a launch is refused.

  On the 2977 MB handed heap, the split is host 2048 MB and 929 MB given back. That gives the guest about 19 times its
  48 MB peak. Heavy mods are not measured yet: that is Q-S1-6. If they need more than 2048 MB, the host can grow
  toward the handed heap minus the keep (about 2720 MB).

**The guest's memory on Switch 1: one layout in every session.** A save state names guest addresses, so the game's memory must lie at the
same ones when it is loaded. The main thread's 1 MB stack lies in the guest window at another place in each new process, and for over
a quarter of the places the game's memory used to move out of its way, to `0x01000000`: a state from a session of the other kind was
refused. Now the usual layout (arena `[0x33000000,0x5B000000)`, VirtualAlloc `[0x5B000000,0x6B000000)`) stays, and the stack is put where the
game does not get to:
- **The window's place** (`gm_pick_heap_window` in pcrecomp's `guest_mem_pick.c`): a base whose host hole keeps off the exe, FFNx's block, the
  arena's first 300 MB and VirtualAlloc's first 32 MB. For one block of up to 2 MB in the 2 GB region there always is one (every place in
  steps of 0.5 MB: `tests/nx/test_guest_mem_pick.c`; up to 318 MB could be kept clear). Without one (another region, more blocks) the game's memory
  moves as before, with a line, and its states are refused in the usual layout and the other way round (at once: the settings are compared before the guest stack's place).
- **Around the hole** (`guest_alloc_hold`, `ff7_virtual_hold`): it is never handed out and never committed; the arena beyond it stays usable, so
  the game has its 640 MB less the hole. `tests/nx/test_guest_hold.c` compares both allocators with plain models.
- **A state** does not show the hole: its free list counts it as free. It is refused only when the state's memory in use lies over this
  session's hole, which takes more than 300 MB: `it needs memory that is taken in this session; close the software, start it again and load
  it`. A state of a moved layout: `it was made with another memory layout`. States made before this on Switch 1 (test builds) are refused as any other
  build's.
- **What the game takes.** ff7.log says it at the end of each run: `[ff7] game memory: the arena was used up to <n> of 640 MB, largest block <n>
  MB; VirtualAlloc up to <n> MB`. Highest so far: without character models 32 MB on both consoles; with the tester's 15 mods on Switch 2 between 96
  and 128 MB (2026-12-23); on the Mac with four of them, 47 fields with up to 16 models each, 134 MB. The models take it. Mod DDS files are read into
  host memory since `patches/ffnx/nx-0038`; before, each went through the arena, which keeps what it once took.
- With the arena full the game gets no memory, as before; now a line says so, with the size asked for.

### The GL stack

- **Strings:** `GL_VENDOR 'nouveau', GL_RENDERER 'NV120', GL_VERSION 'OpenGL ES 3.2 Mesa 20.1.0-rc3'`.
- **EGL:** `Mesa Project`, EGL 1.4.
- **bgfx:** OpenGL ES 3.1, no fallback, maxTextureSize 16384, `bgfx::init` in 551–569 ms.
- **FFNx:** `textures: sRGB BGRA8 is not supported by this GPU, using RGBA8`.

### Frame times

`tools/nx/frame_report.py` was run per run and display segment. The bar is under 1% of frames over 25 ms, with whole
15 fps movie windows left out. The modes are FFNx's driver modes: 0 field, 1 battle, 3 menu (which includes the
battle's spoils screen), 12 the battle swirl, 15/16/20 the credits, intro and main menu. The menu rows leave out the
boot's first window: its driver mode reads 3 before the game runs.

The p50 and p99 columns are medians of the 5 s windows' values. Two more columns are estimates:
- "Without movie edges": the partial movie windows left out too. The tool leaves out only whole movie windows.
- "And without the hitch": also without the periodic hitch's frames (below).

| Run (clocks cpu/gpu/emc MHz) | Mode | Frames | p50 | p99 | Max | Over 25 ms | Bar | Without movie edges | And without the hitch |
|---|---|---|---|---|---|---|---|---|---|
| Q-S1-3, handheld 1280x720, scale 2 (1020/307/1331) | field | 5312 | 16.7 | 17.50 | 1127 | 1.56% | FAIL | 0.68% | 0.43% |
| | battle | 1686 | 16.7 | 23.45 | 733 | 0.71% | PASS | 0.71% | 0.53% |
| | menu | 345 | 16.7 | 27.60 | 152 | 1.16% | FAIL | | |
| Q-S1-4 A, docked 1920x1080, scale 2 (1020/768/1600) | field | 9617 | 16.7 | 19.00 | 1144 | 1.49% | FAIL | 0.78% | 0.44% |
| | battle | 2777 | 16.7 | 17.20 | 727 | 0.43% | PASS | 0.43% | 0.25% |
| | menu | 579 | 16.7 | 129.8 | 155 | 1.38% | FAIL | | |
| Q-S1-4 A, handheld after undocking, scale 2, 1x | field | 462 | 16.7 | 55.45 | 330 | 1.73% | FAIL (2 windows, both with a load) | | |
| | battle | 873 | 16.7 | 20.40 | 732 | 0.80% | PASS | 0.80% | 0.57% |
| Q-S1-4 B, docked 1920x1080, scale 1 (1020/768/1600) | field | 5498 | 16.7 | 17.35 | 1157 | 0.75% | PASS | 0.45% | 0.09% |
| | battle | 1214 | 16.7 | 18.20 | 733 | 0.49% | PASS | 0.49% | 0.25% |
| | menu | 128 | 16.7 | 27.90 | 144 | 1.56% | FAIL (one window) | | |

- **Launch A's 3x section** is not a bar measurement: field 9.28% and battle 20.74% over 25 ms, at 3x speed after the
  undock. The clocks after undocking were not logged again (`nx: clocks` is read once, at the first window).
- **The world map is not covered:** there was no save there. It stays queued (Q-S1-4).
- **Menu and other FAILs** come from 1–2 frame transitions (a menu opening, a load) in small samples.

### What limits the frame time

- **Steady play holds 60.** p50 is 16.7 ms in every gameplay mode and configuration.
- **The frame log costs nothing measurable.** The game thread's share is `window took 0.13–0.24 ms` per 5 s window.
- **GL and present waits can't be seen on Switch 1.** libnx has no present-interval or OunceVK stats, and the log
  says so.
- **Docked, scale 2 showed no consistent cost against scale 1.** Docked field p99 17.35 (scale 1) against 19.0 ms
  (scale 2), battle 18.2 against 17.2 ms.
- **The thinnest margin is handheld battle at scale 2** (GPU 307 MHz, 1708x960 rendered for a 1280x720 screen):
  p99 23.45 ms, and 12.9% of battle frames take 16.8–25 ms (3.6–3.9% docked). It still passes.
- **The over-25 ms frames have three sources:**
  1. **A periodic hitch:** one frame of 70–90 ms every 10 s (40–46 ms in the first minute), in field and battle, at
     both scales.
  2. **Loads and transitions:** field and battle loads of 0.6–1.2 s, the swirl, menus opening.
  3. **Movie edges:** windows that hold the end of a 15 fps movie. The frame report counts them as field.

**The 10 s hitch.** Verdict: **confirmed in the catch-up path** (the `catchup=off` run, 2026-12-17); the print, not the
skip, by code reading; fixed, the console check pending.
- **It has a 10 s period** and lands in every other 5 s window, the same way in all three runs. Its phase holds
  across loads, battles and music changes, so it follows a clock that runs from the game's start.
- **The cause is the game thread's stderr writes.** `src/ffnx_port/boosters.cpp`'s two 10 s report lines (`frame
  work (no waits)` and `keeping speed: N of 600 frames not drawn`) are printed on the game thread with
  `fprintf(stderr)`. stderr was unbuffered (`src/nx/nx_log.c`, `setvbuf(stderr, NULL, _IONBF, 0)`) and dup2'd onto
  `ff7.log` on the SD card, so each line is a write to the SD card from the game thread. No other code runs on a 10 s
  clock from the game's start.
- **It keeps itself going.** The lines print only when frames were skipped, and the stall itself makes the catch-up
  skip 2–3 frames, so the next lines print, and so on. The `keeping speed: 3 of 600 frames` lines run through all
  steady play.
- **Two of the 10 s clocks were ruled out.**
  - **The main thread's heap line** (`mallinfo`, every 10 s): the stalled window is always written before the next
    heap line, and the main loop drains the frame queue every 100 ms (`nx_frames_drain`, every 10th pump pass), so
    a window is written at most 100 ms after the game thread queues it. So that read comes after the stall, and the
    window after it is clean.
  - **The frame log's own window:** 5 s, not 10 s, and it takes 0.2 ms.
- **Other suspects were ruled out:**
  - the 1 s log sync on the main thread;
  - FFNx's own log lines (aperiodic: footstep ambience checks);
  - audio feeder underruns (none at 1x);
  - autosave (FF7 has none);
  - texture or mod streaming (none: unmodded);
  - GL present (no periodic work known).
- **Confirmed by `catchup=off`** (`sdmc:/ff7-recomp-nx/boosters.txt`; logs `logs/hitch-off/` against launch B's
  `logs/q-s1-4b/`, both docked). With catch-up off, no frame is skipped, so neither line prints.
  - **Catch-up off:** 18 steady windows (mode 0/1, n ≥ 295), worst frame 17.1–29.1 ms; none reached 30 ms.
  - **Catch-up on (launch B):** 20 steady windows, 11 with a 43.8–80.4 ms frame (8 of them 71–80 ms).
  - **The print, not the skip.** Catch-up off also stops the skips and the limiter's banking, so the run alone does
    not separate them. The code does: a skipped frame (`Renderer::show`, `tools/ffnx_edit_android.py`) only discards
    bgfx's state and returns, with no `bgfx::frame`, present or GL sync, and banking only shortens waits. The skips
    come right after the stall, and nothing else follows them 10 s later. The only work on the 10 s boundary is
    `catch_up_skip`'s and `frame_work_sample`'s `fprintf(stderr)`.
  - **Still unexplained:** why one unbuffered line costs 40–90 ms when FFNx's per-line `fflush(app_log)` to
    `FFNx.log` on the same thread does not stall, and why the stall grows over the first minutes.
- **The fix (applied, 2026-12-17).** `nx_log_redirect_stdio` makes stdout and stderr fully buffered (`_IOFBF`, a
  64 KB static buffer each). A print on the game thread is now a memory copy; the SD card is written only by the main
  thread.
  - **Who writes:** the pump's sync (stderr's buffer, then stdout's, then one fsync; every second then, on Switch 1 every 5 s in play
    since S1c Task 27: "The logs and the card");
    `nx_log_close` (the last atexit handler, and every svcExitProcess path except `__wrap__exit`'s,
    `src/nx/nx_exit.c:556`); `nx_fatal` before its dialog; the
    teardown, the exit hand-off and `abort` (they already called `nx_log_sync_game`).
  - **The exception handler** (`src/nx/nx_initheap.c`, reached on Switch 1) writes them with
    `nx_log_flush_stdio_nowait` after its nx.log line. It skips a stream another thread is inside, so it never waits.
  - **Line order:** the two streams share one fd but not one buffer. Between two syncs, stderr's lines come before
    stdout's. Nearly all of `ff7.log` is stderr, so in practice the order holds.
  - **What can be lost:** what `ff7.log` got since the last sync (up to 1 s; on Switch 1 up to 5 s in play) on a hard crash that the exception handler
    doesn't reach, or on a direct `_exit` on the main thread (no atexit, and nothing runs after it by rule).
  - **The residual wait:** the main thread holds a stream's lock while it writes the buffer. A game-thread print in
    that moment waits for the write. That write happens only in the second after a print, so with boosters' lines
    10 s apart, it is rare. `FFNx.log` has had the same exposure all along.
  - **Not changed:** the launcher's `launcher.log` (`src/launcher/nx_launcher_brls.cpp`, no game thread), and the
    explicit `fflush(stderr)` calls (save states, quick menu quit, teardown). Those still write from their thread.
  - **Tests:** `tests/nx/test_nx_log_stdio.c` (nx_log.c built on the host, `tools/test_nx_pure.sh`) and
    `tests/nx/test_nx_log_flush_guard.py`.
- **The next card checks** (catch-up on, the default): no frame of 60 ms or more in steady mode 0/1 windows
  (n ≥ 295), and ff7.log's other stderr lines (`[boosters] defaults`, `[quickmenu]`, the teardown) still arrive, in
  order, up to the exit. The `keeping speed` lines are optional: without the stall, the skips that print them may
  stop.
- **Expected effect:** the 10 s frame and its catch-up skips go away, so the lines stop too. Field over 25 ms falls to
  about 0.1–0.45%, and battle to about 0.25–0.6%. With movie edges left out, that passes the bar in every field and
  battle segment measured. The exception is launch A's 462 handheld field frames: both of their windows held a load.

### Findings from the bring-up and the console runs

- **The time-service leak.** `user_clock()` (`src/nx/nx_log.c`) called `timeInitialize()` without `timeExit()`.
  - So every NRO start left time sessions open in hbloader's process. The 4th start in one hbloader session failed in
    libnx's `__appInit` with 2345-0038 (`LibnxError_InitFail_Time`), during Q-S1-4.
  - Fixed: the clock read closes what it opens.
  - Re-check (card 3): 7 boots in one session, all "previous run exited cleanly", no new crash report.
  - The nx line has the same leak. The fix ships in 0.2.0 (Zak).
- **The bring-up's threads.** A detached `std::thread`'s stack stayed borrowed, and hbmenu faulted on it after the
  bring-up returned (Q-S1-2 runs 2 and 3).
  - Why: libnx leaves a thread's stack locked until `threadClose`, and the bring-up's `pthread_detach` did nothing.
  - Fixed: every bring-up thread is closed, and a `still locked at exit` check walks the heap.
  - Run 4: 66 PASS, 0 FAIL, 0 blocks still locked, hbmenu fine.
- **bgfx's GLES render thread stack** went from 128 KB (libnx's default) to 8 MB (`patches/bgfx/nx-0004`). Mesa
  compiles GLSL on that thread, and FFNx's shaders overflowed 128 KB (Q-S1-3 attempt 2).
- **A constant 1 MB host hole in the stack region.** It is present from the first boot of an hbloader session, at
  the same address in every boot, type 0xb (stack).
  - It is pre-existing in hbloader's process and not ours. Its size and type match the process's main-thread stack,
    which design §6.6 expects. It does not grow.
  - The window layout skips it.

### Checkpoint decisions

Zak answered on 2026-12-17 ("All your recommendations sound good to me"); the design's §10 has them:
- **The target is kept:** 60 FPS, with under 1% of frames over 25 ms.
- **No S1c now.** Fix the 10 s hitch, measure the world map, then revisit. If S1c comes, raising clocks within the
  official limits is one of its levers, used only where a measurement shows a shortfall.
- **The Switch 1 default render scale stays 2.** No code change: `FF7L_SWITCH1_SCALE_CAP` stays 2.

## Switch 1 (S1b)

S1b (plan `docs/superpowers/plans/2026-12-17-nx-s1b-switch1-parity.md`) makes S1a's developer build release-ready.
Branch `switch1`, local until the release rebase onto `nx`.

### D1: the launcher draws through deko3d (Task 3)

The Switch 1 game NRO runs the same borealis launcher as Switch 2 (the same pages and look), drawn through deko3d
(`BOREALIS_USE_DEKO3D`), not GL through EGL. `bash tools/nx/build_switch1.sh --game` builds it by default;
`FF7NX_LAUNCHER=stub` stays a control on both consoles. Why deko3d:
- **Least new code.** It is borealis' own Switch 1 configuration: `PLATFORM_SWITCH` without `PLATFORM_SWITCH2` builds
  `switch_video.cpp` and nanovg's deko3d renderer, and borealis links `deko3d nx m` itself. The GL routes would need a
  new borealis CMake branch (borealis knows SDL2 and GLFW on Switch, not SDL3), and `sdl_video.cpp`'s Switch resize
  code is marked "TODO: Not work", so docking would break. deko3d follows a dock change itself
  (`appletGetDefaultDisplayResolutionChangeEvent`, and the OperationMode hook as a fallback).
- **The nx patches keep working unchanged.** `nx-0001`, `-0002`, `-0004` and `-0006` patch borealis' core and
  `switch_platform.cpp`; `nx-0003` and `nx-0005` patch `switch_input.cpp`, which both consoles compile.
- **One borealis patch for Switch 1:** `nx-0007-deko3d-view-without-glm.patch`. nanovg's `dk_renderer.cpp` included
  glm for one `glm::vec2` (the view size it pushes to the vertex shader's std140 `uniform View { vec2 size; }`), and
  devkitPro's header-only `switch-glm` is not installed with `switch-dev`. The patch puts a two-float struct of the
  same bytes in its place (8 bytes, 8-aligned, x then y; a `static_assert` pins it), so the Switch 1 build needs no
  extra package. Only the deko3d build compiles that file; Switch 2 is unchanged.
- **No SDL3 on Switch 1.** The launcher host's SDL3 work is behind `#ifdef __SWITCH2__`: the `SDL3/SDL.h` include,
  `converge_before_exit`'s `SDL_Quit` and its "120 Hz request withdrawn" wording, and the `FF7NX_L_FOCUSMODE=sdl` arm
  (SDL's SuspendHomeSleepNotify mode, the focus-loss source Q-M4b-3 traced into SDL3). On Switch 1 the exit line is
  `nx: launcher exit: focus handling mode SuspendHomeSleep (rc ..), wireless priority Default (rc ..), swap interval 1
  (rc ..)`, and `FF7NX_L_FOCUSMODE=sdl` logs `nx: launcher: FF7NX_L_FOCUSMODE=sdl has no SDL on Switch 1: default`.
- **No Mesa in the launcher.** The game's Mesa starts in a fresh process launch (Play relaunches the NRO with
  `--play`), as on Switch 2, so Mesa's teardown is never on the launcher → Play path.
- **Memory doesn't decide it.** The launcher has its own process launch (spec §6.3.1). deko3d costs about 30 MB: three
  1080p RGBA8 framebuffers, a 4 MB image pool, a 1 MB data pool and a 128 KB code pool.
- **The cost.** nanovg's three shaders are compiled at configure time with devkitPro's `uam`
  (`$DEVKITPRO/tools/bin/uam`, as borealis' `gen_dksh` runs it) into `romfs:/shaders/{fill_vsh,fill_fsh,fill_aa_fsh}.dksh`
  (`cmake/borealis.cmake`, `ff7nx_deko3d_shaders`); the Switch 1 kit links `libdeko3d.a` (Task 6).
  `tests/nx/test_launcher_video.sh` checks each build: deko3d and the three `.dksh` files, no `SDL_Init` (Switch 1);
  `SDL_Init`, no deko3d and no `shaders/` (Switch 2).

What else Task 3 added:
- **The launcher's GPU teardown (pre-flight P1).** deko3d's device holds libnx's nv service, with its 8 MB transfer
  memory, until borealis' exit deletes it. `finish()` calls `nx_gpu_teardown("launcher")` after the services close and
  before the lease wait, on every way out: it logs `nx: gpu teardown (launcher): ... nv service closed` on a normal exit,
  and closes nv if a failed borealis exit left the device alive (the crash hbmenu had after switch-mesa, Q-S1-2 run 2).
  Switch 2 logs one line.
- **Known and left:** borealis' `SwitchVideoContext` never closes its `appletGetDefaultDisplayResolutionChangeEvent`
  handle (`switch_video.cpp`), so each launcher start leaks one event handle in hbloader's process. It is a kernel
  handle, not an IPC session; a fix would be a borealis patch.
- **The window size in nx.log (P4).** `nx: launcher: window WxH (handheld|docked) at the start`, then one line per
  change (a dock or an undock), from the main loop. borealis itself logs a dock change only as `resetFramebuffer` in
  `launcher.log`. The three launcher logs before it are kept (S1c Task 17; one before it): `launcher.prev.log` (the
  last), `launcher.prev2.log` and `launcher.prev3.log` (the oldest), rotated oldest first at each launcher start, each
  target removed before the rename onto it (Horizon's rename does not overwrite). `ff7.log` keeps one, `ff7.prev.log`.
- **One A57 scanner (P2).** `tools/nx/a57_scan.py <elf|.o>` reads objdump's mnemonic column only and knows the whole
  ARMv8.1+ set (LSE with its `st*` aliases, RCpc's `ldapr`/`ldapur`, RDMA, dot product, pointer authentication outside
  the hint space, SVE, ...). The plan's grep counted `<swprintf>` in operands (18 hits on a clean ELF) and missed most of
  LSE. `build_nx.sh` scans every Switch 1 ELF (the bring-up, and the game with either launcher); the kit gate and
  `builder_e2e.sh` take it in Tasks 6 and 7.
- **`build_nx.sh --out DIR`** builds into a console check's own folder, beside a card another check still uses (Q-S1-5's
  `build/nx1-game-q5`, beside S1a's `build/nx1-game`).
- `nx_check.sh --full` gains `ffmpeg_switch1`, `switch1_ffmpeg_flags` and `switch1_game` after `switch1_core`.

### Console results: Q-S1-5, Q-S1-6 and the heavy-mod table (Task 10)

**Q-S1-5 (the borealis launcher on deko3d) passed**, handheld on 2026-12-18 and the dock step on 2026-12-18 evening:
- borealis came up at 1280x720 handheld; the window followed dock and undock (1920x1080, 1280x720, 1920x1080), with the
  operation-mode hook firing each time;
- Play went through the gate (`go`) to `envSetNextLoad --play` (rc 0x0), the game started, Quit to launcher and Quit to hbmenu
  ended cleanly (all threads ended, the guest window released), and every later boot read "previous run exited cleanly";
- no `crash.txt`, no new crash report;
- **HOME:** the launcher carries on after HOME and back. No focus line is logged: the launcher runs focus mode
  `SuspendHomeSleep` (no Notify), so the OS suspends the process outright and no message arrives (as on Switch 2; see
  "HOME (focus)");
- the 10 s hitch is gone on the console: steady windows (n >= 295) of modes 0 and 1 all have a worst frame under 60 ms.

**Q-S1-6 (parity pass) results:**
- rumble, save states (also loaded after a relaunch), the quick menu, both exits, the opening movies with sound and
  applet mode (the heap-too-small message, shown and dismissed) all passed;
- **Quick Launch:** a start from hbmenu plays at once, and a return from the game stays in the launcher. The hold-B
  gesture could not be made to work (Horizon does not report a button already held when the program sets up its
  controllers), so it was dropped (2026-12-19). In its place: if the last game run ended uncleanly, Quick Launch
  skips once and a toast says why; quitting to the launcher turns Quick Launch off;
- **Mods over 4 GB:** the SD card was FAT32, which stops a file at 4 GiB. The mod download and the installed `.iro` are now
  created as Horizon concatenation files, and an Echo-S download past 4 GB installed;
- **Echo-S with Day Night on** crashed at the first frame in `Time::update()` (FFNx cast the time-cycle config's guest
  addresses straight to host pointers). Fixed by `nx-0020-time-config-guest-addresses.patch`; the rerun (sitting 4) passed;
- not run then: the world-map walk (measured since, Q-S1c-13 to Q-S1c-21: "Loading stops (S1c)" below) and a full 15-mod play set
  (Part G: the last test before release 0.2.0 has it).

**The heavy-mod table.** All runs are on Switch 1 at scale 2, 60 FPS target. "Heap low free" is the lowest
`nx: heap total 2048 MB, free N MB` line of the game's run; "guest" is the guest window mapped at exit (of 1728 MB);
"process" is `process memory used` just before the guest window's release (of 3189 MB). Frame figures are the share of
frames over 25 ms from `nx: frames:` lines (`tools/nx/frame_report.py`), field and battle.

| Run | Mods | Heap low free | Guest | Process | GPU / textures | Out of memory | Over 25 ms: field / battle | Clocks |
|---|---|---|---|---|---|---|---|---|
| Unmodded (baseline) | Gameplay Tweaks only, 0 paths | 1634 MB (about 414 MB used) | 48 MB | 2285 MB | not logged | no | 0.86% / 5.84% | docked, cpu 1020 gpu 768 emc 1600 |
| Echo-S (handheld) | Echo-S alone, Day Night on | 1629 MB (about 419 MB used) | 48 MB | 2285 MB | not logged | no | 6.81% / 11.01% | handheld, cpu 1020 gpu 307 emc 1331 |
| The second pack (textures) | Cosmos Limit Break, SYW Unified Battle Textures, SYW Unified Spell Textures, Avalanche Arisen Battle Scenes (22938 paths, about 9.4 min) | 1551 MB (about 497 MB used) | 48 MB | 2285 MB | not logged | no | 1.62% / 5.59% | docked, cpu 1020 gpu 768 emc 1600 |
| Both (S1c, 2026-12-21, kit 0.1.0-144) | Echo-S, the texture pack and Gameplay Tweaks: S1c's "heavy six-mod set", all prepared, 21 GB unpacked | 1500 MB (about 548 MB used) | 48 MB | 2287 MB | not logged | no | 0.91% / 1.45%, loads counted | handheld, cpu 1020 gpu 307 (battles 384, up to 460.8) emc 1331 |

The first three rows are from before S1c's work on loads and battles, the last one from after most of it. A full 15-mod play
set has not run on Switch 1 yet; on Switch 2 it has (Q-S2-1).

What the table says:
- **Every heavy run fit.** None ran out of memory, and the lowest free heap was 1500 MB, with Echo-S and the texture pack
  together, so the run-time rail is the only guard (spec 6.6). No launcher warning is built on these numbers.
- The texture pack cost about 83 MB of host heap over the baseline; Echo-S shows about 5 MB more than the baseline by the
  low-free figure (a different session, so within noise). The guest window did not grow in any run.
- The Echo-S run was handheld and the baseline and texture runs docked, so the frame shares compare only roughly. The
  Echo-S field and battle shares are the worst of the three. Echo-S's `hext` rewrites in the battle and calendar code run
  interpreted, a lead for S1c.
- Spikes of 100 to 330 ms sit at field loads, battle starts and the first use of an effect (likely shader compiles, with
  no shader cache, and texture uploads). The performance pass (S1c, before release 0.2.0) takes this up.
- "Not logged": none of the runs' logs has a GPU or texture memory figure.

**The checkpoint's ruling (S1a Task 7, section 10) stands:** Switch 1 keeps the 60 FPS target and the default render scale 2,
so `FFNX_OVERRIDES_SWITCH1` is unchanged and `FF7L_SWITCH1_SCALE_CAP` keeps its value.

## Loading stops (S1c)

The Switch 1 performance pass for the stops at loading boundaries (field changes, battle entry, first use of a mod's
files). Each knob is an environment variable read from the card's `env.txt`; the defaults below are what runs with
none set. Measurements: `docs/NX_CONSOLE_QUEUE.md`, Q-S1c-1 to Q-S1c-21.

| Knob | Default | What it does |
|---|---|---|
| `FF7_READ_BUF_KB` | 64 | stdio buffer, in KB, for each read-only game file, so thousands of small reads become a few card reads. `0` is stdio's own buffer; 1..1024; anything else is the default with one `[ff7] files: ... ignored` line. 64 beat 16 on hitch read time (304 vs 418 ms; Q-S1c-4). Source: `src/hle/ff7_files.c`. |
| `FF7_PROBE_SKIP` | 1 | FFNx probes for loose replacement files in folders the card does not have (`direct/<lgp>`, `mods/Textures`, `hext`, sound folders); each failed open cost about 0.5 ms. With 1, a folder neither the card nor an active mod has is answered "missing" without the card; a write under the folder turns skipping off for the run. `0`: every probe goes to the card. `src/hle/ff7_probe_skip.c`. |
| `FF7_PATH_INDEX` | 1 | An in-memory listing of the game folder and mod cache, so a missing path is answered without a card access. `0` turns it off. `src/hle/ff7_path_index.c`, `src/host/ff7_boot.c`. |
| `FF7_PATH_INDEX_MAX_KB` | 8192 | Memory the index may hold (1 to 4194304); over it, folders not listed yet stay unlisted and are looked up on the card, with one `[paths] index cap reached` line. |
| `FF7_MODS_DIRECT` | 1 | A mod file stored uncompressed in its `.iro` is read from the `.iro` in place, not from a copy in the mod cache ("Files read in place" below). `0`: every file is unpacked, as in 0.2.1. Only where the `iro:` device exists (the consoles). Read by the game and by Play's Prepare. `src/mods/mods.cpp`, `src/mods/iro_device.cpp`. |
| `FF7_GL_BUFRING` | 1 (Switch 1) | bgfx writes each dynamic buffer update through a ring of 3 GL buffers (`patches/bgfx/nx-0007`), so an update never waits for the GPU. `0`: stock. Ignored on Switch 2 (Vulkan). |
| `FF7_GL_TRANSIENT_RING` | 1 (Switch 1) | bgfx's transient vertex and index buffers (the frame's overlay draws: quick menu, banners, booster icons, the `alt` label; the instance data too) are written through a ring of 3 GL buffers sized to the bytes used (`patches/bgfx/nx-0008`), not deleted and made again at the full 6 MB + 2 MB in every frame that uses one. A GL buffer is written at least 3 render frames after the frame it was drawn from in (the bound nx-0007 uses: the GPU at most 2 frames behind), in fact 6 (each of bgfx's two Frame objects has its own pair). Memory: the 3 GL buffers of each of the 4 transient buffers start small (a 256 KB step, up to the full size) in place of 16 MB held at once, and grow with the biggest frame; nothing is copied on the CPU. `FF7_PERF`'s `res` line gets `\| tbuf+ N MB ms` (the GL buffers made). `0`: bgfx's own. One line at start-up. Ignored on Switch 2 (Vulkan). The Mac build does not compile the OpenGL ES path: only the console shows the time saved. |
| `FF7_GL_LOAD_DRAIN` | 1 (Switch 1) | After a load frame that made many textures the game waits for their uploads at once, while the old picture still shows, not in the two frames after it (`src/host/ff7_load_drain.h`, `patches/bgfx/nx-0009`, `patches/ffnx/nx-0032`; "Texture uploads after a load", below). `0`: it never waits there. Anything else: the default, with a note. One line at start-up; one more, once, if the limit is reached. Ignored on Switch 2 (Vulkan). |
| `FF7_GL_BOCACHE` | 1 (Switch 1) | The OpenGL driver's deleted buffers are kept and used again, so a texture upload no longer makes and destroys one (`src/nx/libdrm_nouveau`, `src/nx/nx_gl_bocache.h`; `patches/bgfx/nx-0010`; "The driver's buffers", below). `0`: the library's own ways. Anything else: the default, with a note. One line at start-up, one when the driver closes; one more, once each, for a full pool, too little memory, a refusal, a GPU counter that cannot be read or believed, or a second GPU channel. Ignored on Switch 2 (Vulkan). |
| `FF7_GL_NOFINISH` | 1 (Switch 1) | bgfx's `flip()` skips its `glFinish` after the swap. `0` stock, `alt` every second battle (an experiment). Only useful with the ring on; skipping alone just moves the stall to the buffer update. Ignored on Switch 2. |
| `FF7_BATTLE_CLOCK` | 2 (Switch 1) | Handheld battles run the GPU at 384 MHz (apm `0x00020004`, 1020/384/1331.2) and boost to 460.8 MHz (`0x92220008`, 1020/460.8/1331.2) while frames run late: 3 of the last 30 drawn frames late (below); back to 384 after 5 s without a late frame; at most one change per 500 ms; leaving the battle sets stock at once. `1`: 384 MHz, no boost. `0`: battles at stock (the map has its own knob). Anything else: the default, with one line. Fields and menus stay at the stock configuration read at start-up, which every exit path sets back; the world map has `FF7_MAP_CLOCK`, below. Docked, nothing is set. Off when `FF7_PERF_APM_ALT` is set (the experiment wins, one line). Each battle logs `nx: battle clock: battle <k>: 384 MHz, boosted <n> time(s), <s> s at 460.8 MHz, <j> frame(s) judged`; with `FF7_PERF=1` each change is logged too, and `tools/nx/perf_report.py` sums the battles. Ignored on Switch 2. `src/nx/nx_perf.c` (the rules), `src/nx/nx_perf_sys.c` (the apm calls). |
| `FF7_MAP_CLOCK` | 2 (Switch 1) | The same rule on the handheld world map while Advanced lighting draws it ("The battle clock on the lit world map", below): 384 MHz, 460.8 while frames run late, 3 of the last 120 drawn frames. `1`: no boost. `0`: stock. Anything else: the default, with one line. Advanced lighting off: stock. Each visit logs `nx: battle clock: map visit <k>: 384 MHz, boosted <n> time(s), <s> s at 460.8 MHz, <j> frame(s) judged`. Off with `FF7_PERF_APM_ALT`; ignored on Switch 2. `ff7_map_lit` (`src/ffnx_port/mode_hook.cpp`) says whether the map is lit. |
| `FF7_TEXKEEP_MB` | 64 | Mod replacement textures kept on the GPU after the game frees them, so a return to a field does not decode them again (`patches/ffnx/nx-0024`). 0 off, up to 2048. They go when the heap is short, before the kept world mesh does. |
| `FF7_SWIRL_KEEP` | 1 | The battle swirl's framebuffer capture textures are kept between captures (`patches/ffnx/nx-0023`). `0`: stock. |
| `FF7_PFILES_RAM` | 1 | The files the game makes and reads straight back (the 16 polygon-type `.P` files of every battle's 3D-data init and of the boot) are kept in memory, not on the card (`patches/ffnx/nx-0025`, `src/host/ff7_pfile_mem.h`). `0`: stock (made on the card, and stat'ed first). One line at start-up names the state. |
| `FF7_WORLDMESH_CULL` | 1 | A mod's external world mesh: only the copies of its shapes that the camera can see are drawn, and only those the light's box can hold go into the shadow map (`patches/ffnx/nx-0026`, `src/host/ff7_world_cull.h`). `0`: FFNx's own tests only. One line when the first mesh is loaded names the state. Both consoles. |
| `FF7_WORLDMESH_HORIZON` | 1 | A mod's external world mesh: pieces wholly hidden behind the world's bend are not drawn into the picture (`patches/ffnx/nx-0029`, `src/host/ff7_world_horizon.h`). `0`: they are. Anything else: the default, with a note. One line names the state; one more per load says whether the mesh's ground covers the map, which the test needs. Both consoles. |
| `FF7_WORLDMESH_MERGE` | 1 | A mod's external world mesh: neighbouring pieces with the same texture are drawn as one (`patches/ffnx/nx-0030`, `src/host/ff7_world_merge.h`). `0`: every piece is a draw of its own, in the files' order. Anything else: the default, with a note. One line names the state; one more per load counts the pieces that may be joined. Both consoles. |
| `FF7_WORLDMESH_KEEP` | 1 | A mod's external world mesh stays loaded when the world map is left, and is used again at the next visit if that asks for the same files (`patches/ffnx/nx-0031`, `src/host/ff7_world_keep.h`). `0`: it is unloaded, and loaded again at every return. Anything else: the default, with a note. One line names the state; each load, stay, use, refusal and drop is one more. Both consoles. |
| `FF7_WORLD_NATIVE` | 1 | The world map's terrain transform (`0x751EFC`'s inner functions) runs in native code instead of the lifted x87 code, with the same results to the bit (`src/host/ff7_world_native.c`). `0`: the lifted functions. Anything else: the default, with one line. Code it does not know (a mod's hext) runs as before, with one line. One line at start-up names the state. Both consoles. |
| `FF7_FIELD_NATIVE` | 1 | A field's background tiles are taken and made into vertices, and the engine's matrix functions run (in every mode: models in fields, battles and on the map), in native code instead of the lifted functions, with the same results to the bit (`src/host/ff7_field_native.c`, `patches/ffnx/nx-0034`, `src/host/ff7_matrix_native.c`; "A field's background tiles in native code" and "The engine's matrix functions in native code", below). `0`: the lifted functions. `alt` (test builds): both, in turns of 10 s, the one in use named top left (the quick menu's overlay). Anything else: the default, with a note. Code it does not know (a mod's hext) runs as before, with one line. One line at start-up names the state. Both consoles. |
| `FF7_PACE` | 1 (Switch 1) | Switch 1. `1`: the frame limiter holds the frames so that the GPU is done with them 6 ms after a refresh of the display ("The frame limiter and the display's refreshes", below; `src/host/ff7_pace.h`, `patches/ffnx/nx-0036`, `patches/bgfx/nx-0011` and `nx-0012`). `0`: where in a refresh that is is left to chance. `alt` (test builds): `LOCK` (as `1`) and `EDGE` (the GPU done right at a refresh, on purpose) in turns of 10 s, the one in use named top left (the quick menu's overlay). Anything else: the default, with a note. One line at start-up names the state. Needs catch-up ("Skip frames to keep normal speed"); without it, one line and nothing is held. Ignored on Switch 2, with a line when it is set. The default since Q-S1c-21 (2026-12-23). |
| `FF7_FREEZE_WATCH` | 1 | Only with `FF7_PERF=1`: the freeze watcher ("The freeze watcher", below). `0`: no watcher thread, so no thread is ever paused and there are no pictures; the timer on the card's calls stays. Anything else is the default, and one line says so. `src/nx/nx_freeze.c`. |
| `FF7_LIGHT_LEAN` | 1 (Switch 1), 0 (Switch 2) | With Advanced lighting on: the lean lit programs with their own shadow map (1024x1024, or the size chosen in "Shadow detail"; 16 bit depth), below. `0`: FFNx's lit programs and shadow map. `alt` (test builds): both, in turns of 10 s of play, the one in use named top left (the quick menu's overlay). Anything else: the default, with a note. One line at start-up names the state, one more per reason a draw needs FFNx's program. With Advanced lighting off nothing of it is made. |
| `FF7_GPU_PASSES` | 0 | Switch 1, a measuring setting, only with `FF7_PERF=1`. `1`: the GPU's time in each render pass on every window's frame line ("The GPU's time in each pass", below; `patches/bgfx/nx-0013`, `patches/ffnx/nx-0047`). The renderer waits for the GPU between two passes, so frames take a little longer: not a setting to play with. Handheld, set `FF7_BATTLE_CLOCK=1` with it (and `FF7_MAP_CLOCK=1` for the lit world map): pass times compare only at one GPU clock, and the longer frames can bring the boost by themselves. Unset or `0`: no wait, no query, no word in the log. Anything else: `0`, with a line. One line at start-up when it is on; without `FF7_PERF=1`, and on Switch 2, one line says that nothing is measured. |
| `FF7_SCENE_FORMAT` | `rgb10a2` (Switch 1) | Switch 1: the colour format of the target the scene is drawn into ("The scene target's format", below; `src/host/ff7_scene_format.h`, `patches/ffnx/nx-0047`). `rgb10a2`: 4 bytes a pixel, 10 bits a colour and 2 of alpha. `rgba16`: 8 bytes, FFNx's own choice and the default up to 0.2.1: the way back. `alt` (for measuring): both, in turns of 10 s of play, the one in use named top left (the quick menu's overlay) and in the log at each change. Anything else: the default, with a note. One line at start-up names the format. A GPU that cannot draw into RGB10A2 gets FFNx's own choice, which that line names. Switch 2 and the Mac keep FFNx's own choice, with nothing in the log; on Switch 2 one line says so when it is set. Use one `alt` setting at a time: their turns are equally long. Handheld, set `FF7_BATTLE_CLOCK=1` with it (and `FF7_MAP_CLOCK=1` for the lit world map): the slower format is late more often, so with the default it gets the faster clock more often. |
| `FF7_BATTLE_RES` | `screen` (Switch 1) | Switch 1, in the hand, Resolution on Automatic: the size a battle is drawn at ("The size a battle is drawn at", below; `src/host/ff7_battle_res.h`, `patches/ffnx/nx-0048`). `screen`: the size of the picture on the console's own screen, 1280x720 (960x720 in 4:3). `full`: 1708x960 as everything else, as up to 0.2.1: the way back; a player's is Resolution 2× in the launcher. `alt` (for measuring): both, in turns of 10 s of battle, the one in use named top left (the quick menu's overlay) and in the log at each change; `FF7_SCENE_FORMAT=alt` is then left out, with a line. Anything else: the default, with a note. One line at start-up, and at each dock and undock, names the battle's size, or why it is the usual one. Ignored on Switch 2 and docked, with a line when it is set. Handheld, set `FF7_BATTLE_CLOCK=1` with `alt`. |

Q-S1c-6 (Guard Scorpion, no mods): with ring and no-finish on, on-time battle presents went from 37% to 90% and frames
over 25 ms from 5.1% to 1.9%.

The battle clock (`FF7_BATTLE_CLOCK`, S1c Task 14). Q-S1c-9 (heavy mods, 7 battles, handheld) had battles alternate
between stock 307.2 MHz and 384 MHz: frames over 25 ms were about 3.4% at stock and about 1.2% at 384 MHz. The slow
frames come in mid-battle bursts during big effects and on the victory screen; the battle's first frame (0.45-0.7 s)
is CPU and file work that no GPU clock helps. So battles get 384 MHz, and 460.8 MHz only while frames are late for the
GPU's sake, not for whole battles.

A drawn frame is late when the game thread's interval from the previous drawn frame is over 17.5 ms, its own work is
under 16 ms, and FFNx's frame limiter waited under 0.5 ms (it had no time left). The work is the interval less the
limiter's wait and `bgfx::frame`, as FF7_PERF's work column counts it. This leaves out:
- CPU loads, such as the battle's first frame (about 500 ms of work), which a clock cannot help;
- frames paced at 30 or 15 FPS by the limiter, or slowed by the slow-motion booster (the limiter still waits);
- a battle's first 60 judged frames (`NX_BCLK_ENTRY_GRACE`): the entry's uploads are render-thread work, not effects;
- a battle's last 30 drawn frames, when the results screen, the field or the map runs already (Task 36);
- stops of 250 ms or more (`NX_BCLK_LATE_STOP_US`, Task 36): a load's uploads, or the time in the HOME menu;
- frames with no limiter wait or `bgfx::frame` end seen since the previous one (the "Original" rate, movies, the quick
  menu's held frames): not judged.

The battle line's "frame(s) judged" shows the rule saw the frames. A battle of 300 frames or more with none judged
logs a second line saying so (the stamps in `ff7_platform_window` or the limiter are no longer reached), so the policy
cannot silently do nothing. The game thread decides once per drawn frame and publishes one atomic word; the main
thread's pump makes the apm calls. A failed call turns the policy off for the run (stock, one line).

The battle clock on the lit world map (`FF7_MAP_CLOCK`, S1c Task 36). With Advanced lighting on and a mod's world mesh the
map holds 60 looking at the horizon, but the GPU is at its limit at 307.2 MHz: 1.6% of the map's frames took over 25 ms
(Q-S1c-17, loads counted), most of them with the camera on the horizon; 0.4% with lighting off. So the lit map gets
the battle's clocks by the battle's rule. It asks for lighting only, not for a mesh mod. What differs:
- **The window.** 3 late frames of the last 120, not of 30 (`NX_BCLK_MAP_WINDOW`). In a slow camera turn the GPU is a
  little over a refresh for seconds. It then misses one refresh in 12 to 45 frames. 30 frames often hold one or two late
  ones, and the boost might never come.
- **Loads.** The first 60 judged frames of a visit do not count, as in a battle. FFNx's wait for a load's uploads
  (`FF7_GL_LOAD_DRAIN`) counts as the game's work, so such a frame is never late.
- **Undrawn frames.** When the catch-up skips a frame, its work lies in the next drawn frame's interval. That frame is not
  late then (two frames' work). The missed refresh before it was, so the boost does not wait for it. After a stop on the CPU
  the frames that catch up do not wait for the GPU, and none of them is late.
- **Entry and exit.** A visit starts at the map's first frame and ends at the first frame of anything else: the field, the
  menu, a movie, or lighting switched off. Stock is set at once.
- **A battle on the way.** The swirl keeps the map's clock, the battle takes it over at 384 MHz, its results screen keeps 384
  for up to 10 s (`NX_BCLK_RESULTS_US`), and the map goes on from there. Without a boost that is no apm call at all. The battle
  and the two visits each have their own line.
- **Docked.** Nothing is set. A visit that began docked starts its clock when the console is undocked (a battle does not: it
  is short). Docking during a visit changes nothing, as in a battle.
On the console (Q-S1c-18, 2026-12-22): 0.15% of the frames over 25 ms in the windows of map only, 0.48% with the mixed ones (loads counted).
No boost in 7 visits: 384 MHz is enough. HOME and sleep on the map leave the clock as it was set.

The CPU boost while a frame is stalled (`FF7_LOAD_BOOST`, S1c Task 21) is gone (Task 26). Q-S1c-14 measured it at 10-15 ms
a battle entry and about 60 ms a field load, and its meter had a fault; steady frames are worth more here than shorter
loads. Q-S1c-14 stays in the queue as history.

The battle's generated `.P` files (S1c Task 18). Q-S1c-9's battle-entry frame 1 was about 480 ms warm. About 190-270
ms of it came from the game itself: at every battle (and once at boot) 0x670DA4 builds the 16 polygon-type files
(`TF2D.P` ... `SGT3D.P`), writes each to the card in `w+b`, closes it and reads it straight back (`load_p_file`). FFNx
stat'ed each name first (the 2026 rerelease's Steam path check in `redirect.cpp`). That is 32 opens, 32 stats and 16
writes and closes on the card per battle. With `FF7_PFILES_RAM` on (the default):
- A non-LGP create (CREATE mode) of a name FFNx calls a cache file (a name with `.p` in it, its own rule, judged on
  the path under the game folder, never on the folder's own path such as `.../ff7.pc`) gets a
  `FILE` over a growable memory buffer (`funopen`: devkitA64's newlib and macOS both have it). Its close keeps the
  bytes under the name's normalised path, replacing the copy before; a read takes a copy. Nothing reaches the card.
- A name a mod replaces (`ff7_paths_source`), a read with no copy made this run, another writing mode, or no memory:
  the card (or the mod) exactly as stock, each said once (`FF7_PFILES_RAM: ...`). A write that does not come here
  drops the copy, so a read never sees a stale one.
- The stat in `attempt_redirection` is skipped for such names when its answer cannot change what is opened (no
  `data` and no backslash in the name, not a save, not the Steam edition); the comment there walks through why.
- With FF7_PERF=1, after the first battle's regeneration one line gives the files kept and their bytes (expected: 16
  files, tens of KB). The table's nodes are never freed and its lock is a constant-initialised mutex (the exit-path rules).

Two more fixes from the same analysis:
- The path index collapses empty components, as its `normalise` does. FFNx's fourth direct-mode form spells
  `<game>/direct/char//AACD.P` when `lgp_current_dir` is empty. The index used to refuse it (UNKNOWN), so each such
  probe was a real failing open: 53 per field return in Q-S1c-9, 53-191 per field entry with upscaled textures. They
  are now answered from memory (`absent`). `.` and `..` stay refused.
- FF7_PERF's hitch files line gains `write n/ms close n/ms seek n` (FFNx `write_file`, a `close_file` that fcloses a
  file, `seek_file` and `lgp_seek_file`; seeks counted only) and `pgen n/ms pmem c/r`: one span around the call at
  `graphics_render_sub_68A638 + 0xD3` (the battle's regeneration, its CPU included, so that CPU is now timed rather
  than unattributed), and the files created in and read from memory. The span is a call-site shim installed only
  with FF7_PERF=1 (one `FF7_PERF: the battle's .p regeneration ...` line says whether): a player's battles call
  0x670DA4 directly. Its signature (cdecl, five dwords, a dword in eax, no `this`) is from the game's code; the
  evidence is in the shim's comment (`patches/ffnx/nx-0025`). The HLE's WriteFile and CloseHandle are not
  counted: pcrecomp has probes for CreateFileA and ReadFile only, and the game's file functions that write (open,
  write, close) are FFNx's replacements.
Console check: Q-S1c-12.

External world meshes (S1c Task 19). A mod with an external world mesh replaces the world map's terrain with a mesh of
its own, which FFNx draws shape by shape: every shape nine times (the world repeats every 294,912 x 229,376 units), each
copy once for the picture and, with Advanced lighting, once more into the shadow map. FFNx's own tests drop only copies
over 275,000 units away, behind the camera, or over 175,000 to a side. `patches/ffnx/nx-0026` adds two tests behind them
(`src/host/ff7_world_cull.h`, whose header gives the arithmetic and the proof):
- The picture: a copy is drawn only when its bounding box, bent as the vertex shader bends the world (a sphere of
  250,000 units around the camera), can reach into the camera's view. The bent box is bounded, not sampled, with room
  for a GPU's rounding; in doubt the copy is drawn.
- The shadow map: only when the box can touch the light's box (20,000 units each way around the player; the lean lit programs' own box, below). The shadow
  map's shader does not bend the world, so this test is exact. A copy out of the picture can still cast a shadow into it
  and is then drawn into the shadow map alone. The first copy drawn always goes to both: it carries the uniforms the
  others share.
- Both only drop what FFNx's tests kept and what is then clipped, so the picture is FFNx's. FFNx's 275,000 draw distance
  stays: past it the bend brings far ground back into view behind the near ground, hundreds of copies nobody sees.
- The bounds come from the vertices the shape's indices name, not from the file's own min and max. A shape with a broken
  index or position is always drawn (FFNx.log counts those once per load).
- The mesh's buffers are uploaded once per load, not after each of its files (five for the overworld).
- A frame the catch-up leaves undrawn ends after the texture animations' step.

Draw counts in the Mac headless run (`--m3 worldmap` with a mod whose mesh has 2,187 shapes, 19,683 copies; averages
per 5 s window; the Mac has no GPU, so these are counts, not times):

| Camera | `FF7_WORLDMESH_CULL=0` (FFNx's tests): picture + shadow map | `=1`: picture + shadow map |
|---|---|---|
| walking, and a full turn, at the usual 45 degrees down | 2,911-3,576 + the same | 168-242 + 185-199 |
| a full turn looking further ahead, 20 degrees down | 2,885-3,506 + the same | 1,159-1,546 + 167-188 |
| both turns with Advanced lighting off | 2,902-3,563 + 0 | 167-274, then 1,137-1,487 + 0 |

With FF7_PERF=1 the world map windows' frame line ends in `| wmesh kept <n> shadow <n> of <shapes x 9>`, and each load
says `External world mesh: loaded <n> shapes, <n> vertices, <n> textures (<n> files): parse <n> ms, textures <n> ms,
vertices <n> ms, upload <n> ms` in FFNx.log. The menu and back does not load the mesh again. Console check: Q-S1c-13.

Behind the world's bend (S1c Task 29, `FF7_WORLDMESH_HORIZON`, `patches/ffnx/nx-0029`). Looking far ahead, the two tests above
still kept 1,150 to 1,560 pieces, of which about 45 reach a pixel: the shader bends the world, and most of the far ground
lies behind the nearer. A piece is now left out of the picture when every sight line to it has gone under the lowest ground
on its way. Once a frame a table is made (64 headings of the picture by 160 distances: how high a thing may stand there and
still be hidden), and each piece looks up its nearest distance, its top and the headings it spans. The proof for a whole
piece, with the rooms for flat triangles and for a GPU's sine, is in `src/host/ff7_world_horizon.h`; the test follows random
sight lines back through the shader's own formula. The shadow map is not bent and keeps its own test.
- **It needs closed ground.** At each load of the overworld the mesh is looked at from above and from four sides at 45 degrees
  (258,048 samples each, so a cliff without its wall is found too). Only shapes with an opaque texture count (all mip levels,
  alpha 250 or more of 255: `src/host/ff7_tex_alpha.h`). Ground missing somewhere: off for that mesh, with one line. A
  shape that lets light through and has no ground under it is a hole: nothing is left out in its direction as long as it is
  nearer than the horizon (up to 32 of them). The underwater and snow maps cover only a part of the world: off, one line.
- **What changes in the picture.** Nothing while the camera is above the ground. When it is inside a hill, whose far side is
  not drawn from inside, scraps of far land used to show through the ground; they go.
- In the headless run (the table above): 43-77 instead of 168-247 at the usual camera, 158-489 instead of 1,156-1,558
  looking 20 degrees down.
- FFNx.log per load: `FF7_WORLDMESH_HORIZON: the ground covers the map (<n> of <n> shapes are opaque ground, holes in it: <n>,
  heights from <y> to <y>)`, or `... off for this mesh`; with FF7_PERF=1 also `its ground looked at in <n> ms`.
- That line is about the ground only. The first frame that uses the test says `FF7_WORLDMESH_HORIZON: in use: <n> pieces behind
  the bend left out of its first frame`, and each reason why a frame goes without it `FF7_WORLDMESH_HORIZON: not used while
  <reason>: every piece is drawn then`, each once per load. The reasons (`ff7_wh_reason`): the ground drawn with an alpha test or a
  changed alpha, another bend, a view matrix that is no plain turn, a camera looking straight down or not above the lowest ground, a
  mesh too tall, a picture whose sides are not the camera's own, no ground near enough. A camera's reason may last a few frames only.
  The map's very first frame, drawn before the game has set the map's mode and camera, goes without the test and without a line.
- The projection is now set before the light's box is chosen, which used the last mode's for one frame.

Joined pieces (S1c Task 30, `FF7_WORLDMESH_MERGE`, `patches/ffnx/nx-0030`). A draw costs the render thread about 23 us, and a
mod's ground comes in thousands of small pieces.
- **At load** the index buffer is written by texture, sides drawn, then place (a Morton curve over 8,192-unit cells), with
  indices that count from the first vertex of the whole mesh. So any run of neighbours in it is one draw.
- **Each frame** every copy of every piece is tested as before; then, copy by copy, the list is walked and pieces that are wanted
  are drawn as one run while texture and sides stay the same. A run may go over a gap of up to 128 triangles nobody asked for, if
  FFNx's own tests keep them: they are out of the picture or behind the ground.
- **The shadow map's draws first, then the picture's.** bgfx runs the two views one after the other and a uniform keeps its
  value, so the first draw of each pass brings all uniforms, and after that only a new copy of the world brings its place.
  Between two runs nothing is set again but the range (and the texture when it differs), so bgfx does not send the program's
  uniforms or the vertex layout again.
- **On their own**, after the others and in the files' order: pieces whose texture has holes or is part transparent (what is
  behind them must be drawn first), without a texture of their own, or with broken indices. Textures are looked up when a run is
  drawn, so animated ones work as before; pieces with normal or PBR maps join too, as a run has one material.
- Textures come in the order the files first use them (`patches/ffnx/nx-0040`; by name before): of two surfaces at the same depth the later one
  in the file wins, as in FFNx, unless its texture was used before. The draw order still changes, so another one may win then: in 108 recorded frames of the tested mod no
  pixel did (drawn without blending, both orders give the same picture). Its textures have texels of alpha 254, through which
  1/255 of whatever was drawn there before shows, as before; that trace differs with the order.
- Draws in both passes in the headless run (5 s averages): 84-123 at the usual camera (243-354 with both knobs at 0), 204-269
  looking 20 degrees down (1,514-1,619), 280 in the worst recorded frame. Over 9,216 rebuilt cameras 150 on average, 345 at
  worst. The rest of the picture (models, sky, menus) is about 50 more. The Mac says nothing about time.
- With FF7_PERF=1 the frame line's `wmesh` part ends in `draws <picture>+<shadow map>`: the draws those pieces took.
- `FF7_WORLDMESH_MERGE: <n> of <n> shapes may be drawn together, <n> on their own (...)` in FFNx.log, once per load.
On the console (Q-S1c-17, 2026-12-22, lit, 7,642 map frames): 230-280 draws in all looking at the horizon (1,000-1,760 before),
`rt submit` 5-6 ms (28-46), 60 FPS there instead of 20-30; the look at the ground 331-337 ms a load. What is left is GPU time: `gpu`
9.3-10.1 in the windows with late frames. With lighting off 0.43% of the frames were over 25 ms.

Texture uploads after a load (S1c Task 33, `FF7_GL_LOAD_DRAIN`). bgfx makes textures on its render thread, one frame behind the
game. After a field's first visit that took 52-55 ms, and freeing what the driver had copied from made the next frame's submit
36-43 ms long. The game waited for both: 56-58 ms, then 52-60 ms, each a slow frame in play. Now it waits in the load frame.
- **Which frame.** 8 textures or 2 MB made since the last frame, and 50 ms or more since that frame was sent, so it was a stop already. The
  frame limiter's pause does not count, so slow motion and 15 FPS are no stops. (At the "Original" rate no limiter says how long
  it paused: 66.7 ms are taken off there, a battle's frame.) Play never waits: a texture animation or a battle effect makes its
  textures in far shorter frames. In Switch 1's logs each of the 102 load frames with 8 or more textures took over 50 ms without
  the pause. Never in the quick menu's held frame, in a movie, or in the first
  frame after a save state was loaded.
- **What happens.** That frame is sent with a flag of its own: the render thread makes the textures and calls `glFinish`, which
  also frees the driver's copies. Then the game sends an empty `BGFX_FRAME_FLUSH` frame. `bgfx::frame` returns when the render thread is
  done with the frame before, so the game waits there. The empty frame draws nothing and is not presented.
- **Counted on the game thread**, where the textures are asked for, not on the render thread: there the answer would come a frame
  late, when the slow frame has begun. bgfx puts each creation into the batch of the next `bgfx::frame`, so the count is exact.
- **The limit.** A mod that makes that much in every frame, all of them slow, gets 8 waits. Then there are none until 60 frames in a
  row made little. One line says so.
- **In the logs.** With FF7_PERF the load's hitch line ends in `| drain <textures>/<MB>/<ms> finish <ms>` (the wait on the game thread,
  then the `glFinish` on the render thread), and its `frame` holds the wait. `perf_report.py` counts them. The `nx: perf: mode` lines do not
  hold it. `nx: frames:`, which is always on, counts it to the load's frame too, with one exception: when the load's frame ends a 5 s
  window, that window's line is out before the wait begins. The wait is then in the next window, as a part of its first frame, under
  that frame's mode. The longer the load, the more often: every load of 5 s, about every tenth of 0.5 s. No wait is missing.
- Mac: the build has no OpenGL ES and its renderer draws nothing. `FF7_GL_LOAD_DRAIN=1` runs the FFNx half there, with
  `FF7_TEST_DRAIN_STOP_MS` in place of the 50 ms, and a line in FFNx.log for each wait.
On the console (Q-S1c-18, 2026-12-22, with the buffer pool below): changes of place in Midgar take 153-227 ms in one frame, and the frames of
56-60 ms after them are gone.

The driver's buffers (S1c Task 32, `FF7_GL_BOCACHE`). switch-mesa makes a buffer for every texture level it uploads, copies from it
and destroys it: 7 calls to the nv service and 2 to the kernel, about 1.25 ms a level with the external world mesh (3.9 s for its
3,050 levels, whatever the GPU's clock). Now deleted buffers go into a pool and are handed out again.
- **Where.** `src/nx/libdrm_nouveau/source/nouveau.c` is our changed copy of one file of libdrm_nouveau 1.0.1, each change marked. It is linked
  as an object file and defines all that the archive's `nouveau.o` does, so the linker leaves that one out, in our build and in the
  kit's runtime block (`tests/nx/test_gl_driver_object.py` reads the link maps). The archive's other objects share its structures: CMake
  stops when the installed `libdrm_nouveau.a` is another version. The rules are in `src/nx/nx_gl_bocache.h`. The launcher draws through
  deko3d and never comes here; Switch 2 does not link it.
- **Which buffers.** The staging buffers of uploads and reads, and the storage of textures in the GPU's plain kind. Not the window's
  surfaces nor anything else whose name or fence was given out, no imported buffer, no texture the CPU mapped, nothing of the
  driver's own. Not the compressible kinds either, which Mesa picks for depth and for 64 and 128 bits a pixel or block (BC1 to BC7):
  the kernel resets their state per tile when it maps a buffer, and clearing with the CPU would not. So for a BC7 texture the staging
  buffers come from the pool and the storage does not.
- **When one goes out again.** When the submission *after* the one that used it last has passed. The copy itself is over one earlier,
  but the GPU's level 2 cache is written back and emptied at the head of the next submission, and nothing in it may land on what the
  CPU has written since. What has passed is read off the channel's counter (`nvioctlNvhostCtrl_SyncptRead`: one call, the hardware's
  value of that moment), and nothing else says it: libnx's `nvFenceWait` answers over an event that waits share, and one left signalled
  would call a submission over too early. The last reading is remembered. One that fails, or is past the last submission, frees nothing
  and is logged once. A texture is cleared, as a new one is; a staging buffer is not (nobody can see its old pixels).
- **bgfx sends its commands** after every 32 uploads or 2 MB of them (`patches/bgfx/nx-0010`): the driver lets a staging buffer go only when
  it sends again and finds the copy done. With `FF7_GL_LOAD_DRAIN` this does not clash: nx-0010 works during the load's batch, nx-0009's
  `glFinish` comes once at its end, waits for the rest and starts nx-0010's count again. The pool makes that `glFinish` shorter, as the
  buffers it lets go are kept, not destroyed.
- **Memory.** Up to 16 MB of staging buffers and 32 MB of textures, 256 of each at most (each is a handle in the nv service too), from the
  heap the game and the mods use; over that the oldest go. With less than 640 MB free the pool is emptied and stays empty until 704 MB
  are free: before the kept world mesh gives way (512 MB). It looks every 64 submissions and every 16 MB of new buffers. When a buffer
  cannot be made, the pool is emptied and it is tried once more.
- **The exit.** The pool is emptied in the driver's own `nouveau_device_del` (in `eglTerminate`, on the render thread, before the atexit
  handlers): every buffer is unmapped and its pages made plain memory again before the address space closes. If that is never reached (a
  crash, the watchdog, a system exit request) the process ends, and the kernel takes all of its memory back: pooled buffers are then
  what the live ones always were. `nx: gpu teardown (game): heap walk` would show pages left behind as `uncached`.
- **Counted** with `FF7_PERF`, with the knob at 0 too: the `res:` line ends in `| bo hit <n> <MB>MB <ms>ms made <n> <MB>MB <ms>ms del <n> <ms>ms`.
  `perf_report.py` prints the time of each.
- Mac: neither its build nor its headless run has this driver. `tests/nx/test_gl_bocache.c` runs the file against stand-ins for the nv
  calls and a small GPU that writes back as late as a real one may.
On the console (Q-S1c-18, 2026-12-22): the first entry of the world map with the tested mesh is one stop of 5.6 s (two of 5.1 and 5.8 s
before); the uploads are about 0.5 s of it on the render thread. Five exits, all clean, no `uncached` page.

Between visits (S1c Task 28, `FF7_WORLDMESH_KEEP`, `patches/ffnx/nx-0031`). The game leaves the world map for every battle and
every town (not for its menu), and FFNx unloaded the mesh then and loaded all of it again at the return: 2.7 s on the game
thread and 3.9 s on the render thread on Switch 1. Now it stays, with everything the load worked out (textures, buffers, bounds, joined
order, what the look at the ground found). The clouds and the meteor stay with it.
- **When it is used again.** Two things decide what a load makes. The files asked for: the map (0 overworld, 2 underwater, 3 snow) and
  on the overworld one file of two for each of four story steps. And what each name opens: a mod's Conditional folder can
  change that during the run, so the load notes every name it asks for (382 for the tested mod) with the mod's file behind it, and
  the return asks again. All the same: used again, nothing is read. Otherwise the old one is unloaded and the new one loaded.
- **After a save state** the map may be there without the game having entered it. So the first frame of the map after a load
  does what an entry does. Before, a state made on the map and loaded elsewhere showed a map without ground, and one of another
  story step kept the wrong pieces; with the knob at 0 that is still so.
- **Memory.** On both consoles textures and buffers come from the host heap (on Switch 1 the 2,048 MB of newlib's; the rest of
  the process's memory is the guest window's, which the mesh never touches). The CPU's copies of vertices and indices are freed right
  after the upload, also while the map is played. They go into buffers of their own that never change: FFNx's dynamic buffer lies
  in one that bgfx shares with every frame's vertices, which on Switch 1 exists up to four times (`patches/bgfx/nx-0007`) and stays
  when a mesh goes. What stays of the tested mod is 38 MB (21 of textures, 17 of buffers). It stays only while 512 MB of the heap are
  free beside it, with room for a second one on top (when another mesh is loaded, both exist for one frame), and while bgfx has 1,024
  texture numbers left the same way. Heaps so far: 1,413 MB free at the least, 134 MB taken at the most in 10 s, 497 MB used by the
  heaviest texture pack.
- **It gives way.** The room is looked at when the map is left, and while the mesh is kept every 30 frames and before each 16 MB of
  new textures (where FFNx makes a texture from a file or from the game's data). The mod textures that `FF7_TEXKEEP_MB` keeps and nobody
  uses go first, by the same rule (`patches/ffnx/nx-0039`; one line in FFNx.log), and the mesh is looked at again 30 frames later. Too little: the mesh is unloaded there and then, with
  one line, and the next visit loads it. The figure is cheap: on Switch 1 the part of the heap that was never used, and only when that
  is not enough newlib's free chunks, at most 400 of them (`nx_newlib_look`): the one malloc last cut from (bin 1: often the biggest), then from the
  largest down. That is 0.12 ms by estimate, on the game thread (every 30 frames) and the render thread (the driver's pool, every 64 submissions).
  Malloc's lock is held from the reading of the heap's end on: `sbrk(0)` writes the end back, and without the lock it can undo another thread's
  malloc, after which malloc returns NULL. The figure can only be too low, by the chunks beyond the 400: little while the holes are few, more if there are many
  large ones. In a run with four of the tester's mods, traced on the Mac
  and laid out by newlib's rules, there were up to 6,500 free chunks (more on the console, whose GPU driver uses the same heap); 401 of 4 KB and more held 75
  of 76 MB. `mallinfo()` looks at every chunk with malloc locked: 16,000 take about 5 ms there by the same estimate (2 ms on the Mac). So the
  `nx: heap total` line every 10 s uses the short look in play too (`free at least <n> MB`); outside play and with `FF7_PERF=1` it asks `mallinfo()`, and says
  how many free chunks there were, how long that took, and what the short look says beside it: near the exact figure, 400 are enough.
- **Not kept** either: a load in which a mod's mesh file did not open although the mod has it (the card was full, say), or a texture of
  a mod's failed (it did not open, or could not be read or made). Such a mesh has a hole, which may be gone at the next load. A file no
  mod has is no reason; it is missing at every visit.
- FFNx.log: `FF7_WORLDMESH_KEEP: loaded: ...`, `kept: ...`, `used again: ...`, `not used again: <why>: unloaded, then loaded`,
  `not kept: ...`, `dropped: ...`, `unloaded with the renderer`.
- Mac test: `tools/run_headless_mac.sh --m3 worldmap_return` (17 visits through the game's own ways out and in; `FF7_TEST_HEAP_MB` plays a
  short heap).
On the console (Q-S1c-18, 2026-12-22): the return from a battle or a town is one frame of 0.40 s (7 s before). Lowest free heap 1,549 MB, no
trend over the visits.

The models' lights on such a map (S1c Task 23, `patches/ffnx/nx-0027`). FFNx dropped the game's own lights for every model
on a map with an external mesh, also with Advanced lighting off, so the player was drawn flat. They are now dropped only
while Advanced lighting lights the models itself. The game gives these lights in the picture's axes (the stock map's view
matrix is the identity), but a mesh has a real view matrix, which the shader takes back out of the normals: unturned, the
brightest light came from below. `ff7_light_view_dir` (`src/host/ff7_light.h`) turns them with it; in the headless run all
three then meet the shader exactly as on the stock map. The ground, the clouds and the meteor are drawn with no game
lights (they used the last model's). The round shadow under the player stays out: FFNx removes it with any external mesh.

Advanced lighting on Switch 1 (S1c Task 24, `FF7_LIGHT_LEAN`, `patches/ffnx/nx-0028`). FFNx's lit pixel shader ran 873
instructions and 17 texture reads a pixel on the world map, on a 4096x4096 shadow map redrawn every frame: about 63 ms of
GPU time there and 50 in battles. The lean set replaces both:
- **The programs** (`FFNx.lighting.lite` smooth, flat and skinned, `FFNx.field.shadow.lite`): FFNx's formula, with
  everything that is the same for a whole draw worked out on the CPU (`src/host/ff7_light.h`), one bounds test, and a
  3x3 shadow filter in 4 reads. 183 instructions and 5 reads on the map, 216 with the game's own lights (counted with
  devkitPro's `uam` on the OpenGL ES text). Made only with Advanced lighting on, the skinned one only with external field
  meshes: 3 or 4 more programs at the start.
- **Which draws.** Every lit draw but those with a framebuffer texture, debug output, the fields' PSX-style faces, a
  colour offset after the light, or a rare alpha test (`ff7_lite_why_full`). Those use FFNx's program on the same shadow
  map, one line per reason. When a mod supplies lighting shaders, those light all the models, on the lean shadow map; the
  start-up line says so. A missing lean shader file gives FFNx's set, with one line.
- **Normal, PBR and image based lighting maps are left out** (`ff7_lite_left_out`), so a mod that brings them costs no
  more than one that does not; one line per kind, the first time. FFNx does not load their files, unless the run also
  has FFNx's turns (`alt`) or a mod's lighting shaders, which get them (an `.iro`'s are still unpacked into the mod cache with the rest). Such a surface then looks as FFNx draws one
  without maps: the mesh's own normals, the lighting table's material (roughness 0.7, metallic 0.5, specular 0.1) and its
  flat ambient light. With FFNx's formula that is a little darker than a cloth or skin map would give, a little brighter
  than bare metal, never black or a mirror. FFNx needs no tangents for its normal maps, so meshes are laid out the same.
- A mod's `FFNx.field.shadow.*` shaders were never used on any console (GitHub #96: the PC's Vulkan copies lack the fade
  that keeps a shadow off the floors below). The mod loader now says so once, with the mod's name.
- **The shadow map.** Its axes are fixed to the world and it moves in whole texels, so edges on standing ground do not
  crawl. On a world map with an external mesh its box is 12,000 units each way, centred 2,500 ahead of the player, and
  grows to 16,000 and 20,000 when the camera sees further (`ff7_lite_box_step`; the shadow map's culling follows it).
  Battles and fields keep FFNx's boxes. At 1024 FFNx's bias lets the ground shadow itself, so the lookup is also moved
  along the normal, by 1.5 texels on the map and 0.75 elsewhere (more lets light onto thin limbs); FFNx's programs on
  this map get 3 and 2 times their bias instead.
- **"Shadow detail".** With nothing chosen the Switch 1 launcher shows "Default (Low)" and the game uses 1024. A chosen
  size, High included, also goes to FFNx.toml (`ff7r_shadowmap_resolution`) and wins; `lighting/config.toml` alone cannot
  tell it from FFNx's own 4096, which it still holds for `FF7_LIGHT_LEAN=0`. A mod's own `shadowmap_resolution` there is not used by
  the lean set: one line says so (`patches/ffnx/nx-0042`), and one names a chosen size outside 256 to 16384.
- **Switch 2** keeps FFNx's set: the lean picture is close, not the same (softer shadow edges).
- With FF7_PERF=1 a lit mode's frame line has `| lit lean|ffnx|both: lean <n> full <n> box <units>`: the set in use, the lit
  draws a frame through each program, half the side of the light's box. `perf_report.py` puts the two sets side by side
  after an `alt` run ("lit sets").

Pictures: frames recorded from the headless game run (every draw, uniform and texture) and drawn on the Mac's GPU with both
sets, against a 16,384 shadow map. Mean difference in 8-bit steps, FFNx at 4096 / lean / FFNx's shader on a 1024 map: the
map at the usual camera 0.36-0.55 / 0.10-0.17 / 2.7-3.0 (FFNx shadows its own slopes), battles 0.05-0.09 / 0.10-0.16 /
1.1-1.3, fields 0.002-0.05 / 0.005-0.11 / 0.01-0.17. In battles and fields the lean shadows are softer and follow moving
limbs in coarser steps; a 2048 map ("Medium") about halves that. The frames also showed that some of the game's models
have normals that are not numbers, which the lean vertex shader handles. 
On the console (Q-S1c-16 boot 1, `alt`, an external world mesh with lighting on; the `gpu` column, times 1.63 for real ms):

| Scene | Lean | FFNx's set |
|---|---|---|
| world map, usual camera (about 300 draws) | 6.4-6.9 | 34-41, more ground in view |
| battles (boosted to 460.8 MHz when late) | 7.0-8.0 | 30-32 |
| a town (Kalm) | 8.2-8.3 | 15.1 |

At the usual map camera 95% of the frames came at 60 FPS. Looking far, 1,000 to 1,760 draws take 28-46 ms of the render
thread with either set: there the number of draws is the limit, not the light.

The world map's terrain in native code (`FF7_WORLD_NATIVE`, S1c Task 22, `src/host/ff7_world_native.c`). The PC game
transforms, bends, projects and culls the ground on the CPU, every frame: 16 to 25 blocks of 122 vertices, in tiny x87
functions. Lifted, that was 85 to 90% of the map's instructions, and the open map took 22-28 ms of the game thread on
Switch 1. Four functions now run natively, with the lift's own arithmetic (operations in double, a float where the game
stores one):
- `0x75F0AD` (camera space and the bend), `0x75F263` (projection, on-screen flags), the loop of `0x75F68C` that throws out
  triangles off the screen or facing away (one that stays runs the lifted function), and `0x68DAE1` (a vertex's light).
- They leave everything the lifted functions leave: memory, registers, flags and the x87 stack. `0x75F090` (float to int)
  has a bug that belongs to that: its `fistp qword` lands on the `esi` and `ebx` it had saved, so each call leaves the
  result's halves in those registers. They keep no state between calls, so save states are not affected.
- They are in place only while `0x751EFC` runs (its one call, at `0x750998`, is hooked). The rest of the engine calls the
  lifted `0x68DAE1` as before.
- Before each frame's terrain the guest's code of every function replaced or inlined is compared, by hash, with the code
  known: the game's own, and FFNx's external world mesh option in `0x75F0AD` (its three blanked stores: no bend). The five
  operands of FFNx's wide screen are read, not assumed. Other code, a hooked call inside or a function replaced by
  someone else runs as before, with one `[world] ... is not native` line. So do two rare cases, one line each: a triangle
  marked by the game (`0xE36110`), and a bend start below 0.
- With an external world mesh the game's own triangles are not built: FFNx makes the game's three draw functions jump
  over the loops that are the only readers of those polygon sets, and FFNx draws the mesh instead. The jumps are part of
  the comparison. What the game still reads is still made: the vertices (the ground's height under the models) and
  `0xE37520` (ground in the middle of the screen).

Instructions per frame, with the console's own compile of the guest code run on the Mac (`--m3 worldmap` at 60 FPS; 5 s
windows). On the console (Q-S1c-15), game work a frame in the open: 21-27 ms lifted, 8.4-9.8 native:

| Scene | Frame, lifted | Frame, native | `0x751EFC`, lifted | `0x751EFC`, native |
|---|---|---|---|---|
| no mod, at the start (16 blocks) | 13.0 M | 5.3 M | 11.1 M | 3.4 M |
| no mod, in the open (25 blocks) | 16.1-17.6 M | 4.9-6.4 M | 14.2-15.6 M | 2.9-4.3 M |
| external mesh, lighting off, at the start | 15.6 M | 4.9 M | 11.9 M | 1.2 M |
| external mesh, lighting off, in the open | 17.5-29.2 M | 4.8-7.8 M | 14.0-23.0 M | 1.3-1.9 M |

With FF7_PERF=1 the world map windows' frame line ends in `| terrain <avg>/<max ms> blocks <avg>`: the time in `0x751EFC`
and the blocks it went through, with `FF7_WORLD_NATIVE=0` too. Tests: `ff7_world_native_test` (`tests/headless/`, a step
of `tools/nx_check.sh`) runs each function lifted and native on the blocks of the install's three maps (overworld,
underwater, snow) and on random ones, with every variant of the code; `FF7_WORLD_NATIVE_CHECK=25` does the same inside
the headless world map run, with all of the guest's memory compared at every 25th call.

Where a field's frame goes (FF7_PERF=1, S1c Task 34, `patches/ffnx/nx-0033`). `work` is one figure for scripts, models, tiles and
FFNx's drawing, and it adds up every game frame between two drawn ones. So mode 0's frame line now also says
`| field tiles <n> <ms> models <n>/<parts> <ms> draw <ms> undrawn <ms>`:
- `tiles`: the background tiles taken, on the screen or not, and the time of the game's function that takes them and makes
  their vertices (`0x640F22`, with FFNx's four layer functions in it; `src/host/ff7_field_native.c` hooks its call).
- `models`: the calls that draw one model, the parts FFNx drew in them, and the calls' time without FFNx's.
- `draw`: FFNx's time in those parts (`ff7gl_field_78`). With Advanced lighting its shadow pass runs later, in the flip,
  and is in none of these.
- `undrawn`: the average work of a frame the catch-up did not draw; `-` when every frame was drawn.
The first three are averages per game frame, drawn or not. `tools/nx/perf_report.py` sums them per mode. With
`FF7_FIELD_NATIVE=alt` every mode's line ends in `| native on|off|part|none|mixed`: `off` is the lifted code's turn, and in the
native code's turn `on` says that all of it was in place, `part` and `none` that a mod's patch or a hook kept some or all of it
lifted (the `... is not native` lines say which; the label on the screen says the same). The report sets native, partly native and
lifted windows side by side; those with `none` are counted and left out, since they would compare lifted code with lifted code.

The GPU's time in each pass (`FF7_GPU_PASSES=1` with `FF7_PERF=1`, Switch 1). Every mode's frame line ends in
`| pass n <frames measured> shadow <avg>/<max> scene .. menu .. post .. over .. other .. sum <avg> prims <avg>`, times in real ms:
- `shadow`: the shadow map. `scene`: what the game draws. `menu`: the same after a battle has cleared the depth for its windows. `post`: the pass that
  puts the scene on the screen, a CRT look included. `over`: the overlay (the quick menu, the label of an `alt` setting). `other`: the copies of a
  capture (the battle's swirl), a supersampled picture made smaller, and the clear of a frame that was not drawn (the catch-up), which goes to the
  GPU with the next drawn one (when two or more in a row are not drawn, `menu` can hold such a clear too).
- **Only at one GPU clock.** The same pass takes a sixth less time at 460.8 MHz than at 384 (8 ms become 6.7), more than what is looked for.
  Handheld, `FF7_BATTLE_CLOCK` unset or `2` boosts a battle to 460.8 MHz while frames run late, and back after 5 s without a late one: the waits of this
  setting can bring that about, and a boost can last into the next turn of an `alt` setting. So measure with `FF7_BATTLE_CLOCK=1`: battles at 384 MHz
  throughout (`0`: throughout at stock, 307.2). It does not hold the lit world map's clock: that is `FF7_MAP_CLOCK=1`, 384 MHz too. Fields and
  menus are at stock with either, and docked nothing is changed. Leave `FF7_PERF_APM_ALT` unset, which changes the clock from battle to battle.
- `perf_report.py` keeps the clocks apart: the passes and the formats have a line per clock (the sys line's), and the windows in which it changed one
  of their own, `changed`, which is not to be compared. It knows them by the `apm` tags of the window's modes (`mixed`, or two different ones: also a
  battle's first and last window, part of which is the field) and by a sys line that does not fit the tag: its clock is one reading, up to 5 s old.
  A line with `n 0` holds only results that came late: its frames count for their own mode and format, at the window's clock, and it does not make the window `changed`.
- **Only in one boot.** nx.log goes on from boot to boot, and another CRT look is another boot, as it is a launcher setting. So `perf_report.py` keeps the
  passes and the formats apart by boot too, each part headed by its boot and the CRT settings in force: the last `launcher: setting crt_...` lines before it. The launcher
  logs a setting only when it is changed, and nx.log begins anew at 4 MB, so the heading can say "style not in the log": then change the style once
  before such a run. Everything else the report says of a mode, the `gpu` column too, is over all the boots in the log.
- A run with TV against one with Classic gives what the styled filter costs, not what leaving out its wasted reads saved: for that the old shader would have to
  run too. And TV turns `Curvature` on unless it was set by hand, so the two runs differ in that as well.
- The averages are over all the frames measured, and a frame without a pass counts as 0 in it, so the passes add up to `sum`; the longest is a
  single frame's. `-/-`: no frame had that pass. All `-/-` and `sum -`: no result came (no timer queries, or no memory barrier in the driver).
  `prims`: the primitives bgfx drew, all passes together, copies of instanced draws included.
- How: bgfx's own timer query for each view (`BGFX_DEBUG_PROFILER`), with a `glMemoryBarrier` before each stamp. In Mesa 20.1.0 that is one word to
  the GPU, "wait for idle" (`nvc0_memory_barrier`). Without it a stamp is taken when the shapes of a pass have gone through, while its pixels are still being
  drawn, and the time lands in the next pass. A pass runs from the end of the one before it to its own.
- The roles are kept for the last 8 frames, and a result is booked to its own frame, mode and format, though it comes some frames later. Not counted: a
  frame with a result missing, and one longer than 250 ms (HOME, sleep).
- It is not the `gpu` column. That one is in the GPU's counter as if it were ns: times 1.63 for real ms. It runs from the frame's first command to a last
  stamp that waits for nothing, so without this setting it leaves out part of the last pass. With the setting it has the waits in it and what lies outside the
  passes (the uploads of the frame's vertices). To trust the numbers: `sum` should be a little under `gpu` times 1.63, `post` should
  change between the CRT looks and `scene` should not.
- A wait costs what the GPU could have done in parallel, so `sum` is more than a frame takes in play, and the GPU's end, which `FF7_PACE` holds the
  frames by, comes later. Compare such runs with each other, not with runs without it. No other `shown` or `gpu` numbers should be taken from them.
- With antialiasing on, a target's resolve falls into the pass after it.
- `post` may hold a wait for a display buffer: the screen's own buffer is bound between the end of the scene and the start of `post`. Not confirmed.
- The quick menu's held frames count too, and have only `post` and `over`: an open menu lowers the average of `scene`. Leave it closed while measuring.

What the post pass reads (`FFNx.post.frag`, `FFNx.post.ntscj.frag`, made by `tools/ffnx_edit_android.py`). CRT off and the classic look read
the scene once a pixel, Sharpen adds four, the classic look's curvature one. The styled looks (TV, sharp monitor, soft TV) read six: two lines of three
cells of a 240-line grid, and nothing else, whatever Sharpen is set to (it never showed in them). Until 0.2.2 they made the plain read, Sharpen's four and the
NTSC-J table's eight too, and threw them away. They read at level 0: a cell's place jumps from one pixel to the next, which the sampler's
anisotropic filtering took for a steep slope, so the GPU could take many taps where one is meant, in some of the pixels at a cell's edge.
`tests/nx/test_post_shader.py` draws the old and the new shaders on the Mac with every setting, counts the reads and compares the pictures. A change
of the look on purpose goes into `tests/nx/data/post_before` too.

The scene target's format (`FF7_SCENE_FORMAT`). RGB10A2 is Switch 1's default since 0.2.2. Measured on the console, handheld, battles held at 384 MHz
(`FF7_BATTLE_CLOCK=1`), `alt` with `FF7_GPU_PASSES=1`, real ms, RGB10A2 minus RGBA16 between neighbouring turns: the `scene` pass -0.55 +- 0.11 with the
classic CRT look (35 pairs) and -0.51 +- 0.15 with TV (19 pairs). The tester saw no difference in fields, menus, the swirl and battles. The passes with RGB10A2
(two different battles, so only `post` says something about the look):

| CRT look | shadow | scene | menu | post | sum |
|---|---|---|---|---|---|
| Classic | 1.22 | 9.41 | 1.80 | 1.78 | 14.24 |
| TV | 1.35 | 7.87 | 1.78 | 3.36 | 14.42 |

Why the smaller format is enough: both are fixed-point, so both cut a colour to 0..1 before it is blended; the picture is stored gamma-encoded, and every
8 bit value comes back out of 10 bits as itself (an additive layer under 1/2046, an eighth of an 8 bit step, is lost); no blend reads the target's alpha, what
draws a capture takes its alpha as 1, and the zoom copies the alpha with blending off. Captures (the swirl, the
widescreen zoom) are made in the target's format, which the GPU's copy needs. Anything new that reads the target's alpha has only four levels of it.

When the setting is given (not by the default), the frame lines have `| scene rgba16` or `| scene rgb10a2`, before `pass`, and with `alt` a mode's
windows are kept apart by it: a window in which the turn changed has two lines for the mode. `perf_report.py` sets the two side by side, per boot and GPU clock
("scene formats in turns"), and says so when they never ran at the same one: `FF7_BATTLE_CLOCK=1` (above) holds it. It works without `FF7_GPU_PASSES` too, by the `gpu` column and `shown`. With `alt` the target changes at the first clear of
the picture in a frame, before anything is drawn: until then the old one holds the last frame, for the quick menu and for a capture. A
screen that never clears keeps its target until the next one that does. Both targets are made at the start (8 bytes a pixel more memory
than unset), on one depth buffer. At a change up to a few frames' `gpu`, `rt`, and `shown` numbers land in the turn that begins; the passes do not. A
battle's swirl after a change makes its capture textures again, a hitch that `FF7_SWIRL_KEEP` otherwise saves.
- **How to measure.** A battle left standing for three minutes or more with nothing moving: ATB on "Wait" and an item window open, the quick menu closed,
  `FF7_BATTLE_CLOCK=1`. Every turn then has the same picture, and three minutes are some 18 turns. In a battle that is fought the picture can change more from
  turn to turn than what is looked for: with no change of format at all, made-up turns gave averages 0.4 and 0.8 ms apart.
- **What to read.** Not the two averages, but the line `rgb10a2 minus rgba16` under them: the difference between neighbouring turns, as the mean over all pairs, with its
  standard error (a turn is in two pairs, which the error allows for). Only an unbroken stretch has neighbours: not two battles, nor turns with a window of another
  clock or another mode between them. "not resolved": under twice the standard error, no more than the log's last digit, or fewer than 4 pairs. That means
  "not known", not "no difference". And the least that counts is weak: of made-up runs without any effect one in six passes with 4 pairs, one in sixteen with 17
  (three minutes). So take the long run, and a difference near twice its error not as proof.

The size a battle is drawn at (`FF7_BATTLE_RES`, `src/host/ff7_battle_res.h`, `patches/ffnx/nx-0048`). Switch 1's default since 0.2.2. Measured on the console, handheld, battles held
at 384 MHz, `alt` with `FF7_GPU_PASSES=1`, 39 pairs of neighbouring 10 s turns in one boot, with whatever CRT look was on (the log does not name it), real
ms, 1280x720 minus 1708x960: the sum of the passes -2.91 +- 0.07 (12.18 on average at 1708x960, 9.25 at 1280x720), `scene` -2.49 +- 0.06, `menu`
-0.64 +- 0.03, `shadow` +0.21 +- 0.02, `post` no difference. Frames later than 25 ms: 0.30% and 0.35%. These battles were light: the run shows more room,
not fewer late frames. The tester said it looked exactly the same and did not notice the switching points, and saw nothing odd in summons and battles,
handheld and docked. Docked and undocked in one battle: the usual size docked, 1280x720 again from the next clear. HOME and fleeing without trouble,
a clean exit, no crash. Not seen: a movie with the RGB10A2 scene format (only the opening logos), game over, scripted battles, the arena, shapes other
than the one used. That run had `FF7_BATTLE_RES=alt`. The default (unset, so `screen`) has only run headless so far.
- **Why 2x was more than the screen.** FFNx draws the scene at a whole multiple of the game's 640x480 (854x480 wide) and shrinks it to the display in the last
  pass. For the console's own 1280x720 Automatic takes the nearest one, 1.5 rounded up: 2x, 1708x960, which is 1.78 times the pixels the screen has. The
  surplus is seen as smoothing only.
- **Rule.** Switch 1, in the hand, "Resolution" on Automatic, in a battle: 720 lines high, as wide as the picture is on the screen, and even: 1280 in
  16:9 and stretched, 1152 in 16:10, 960 in 4:3. The last pass then puts one pixel on one. In 16:10 nearly:
  FFNx keeps the picture's place on the screen in whole units (691 wide at 38, for 691.2 at 38.4), so it is under a pixel off. Never more than the
  usual size. Stretched, the game's 640x480 is drawn 2 times as wide and 1.5 times as high (usually 1280x960): the scales across and down differ there,
  so no code may take one for both.
  Everything else is as before: docked, fields, the map, menus outside battle, the results, movies, a Resolution set to a number (2x too), a mod's
  1x, Switch 2, the Mac. The launcher says whether it is Automatic (`ff7r_resolution_auto` in FFNx.toml, written on Switch 1 only), since both write
  2 for the scale.
- **The way back for a player.** Resolution 2× in the launcher: battles are then drawn at 1708x960 like everything else, as up to 0.2.1. For a test,
  `FF7_BATTLE_RES=full` does the same.
- **When it changes.** At the battle's first clear of the picture, after its load, with the swirl's black last frame on the screen; and back at the first
  clear after the battle, as a rule the results screen's. Never in the middle of a fight, but for `alt` and a dock. The second target is made with the
  first (start, dock, undock), not in the battle. It has its own depth buffer. Memory: 7.4 MB (1280x720, 4 bytes of colour and 4 of depth); 11.1 MB
  with `FF7_SCENE_FORMAT=rgba16`, 14.7 with that one's `alt`. Antialiasing multiplies it, as it does the usual target (4x: 33 MB).
- **Too little memory.** The driver takes the GPU's memory from the host heap (`memalign` in `src/nx/libdrm_nouveau`, `ff7_bo_make`). When there is none, it
  writes a line in its log, bgfx goes on as if nothing were wrong, and battles would probably be black. So the heap's free part is asked first (`ff7_platform_mem_free`, which may say too little,
  never too much): the target is made only with its own bytes and 512 MB free. That is the reserve of the kept textures and the kept world mesh
  (`FF7_WK_RESERVE`, `src/host/ff7_world_keep.h`), more than a whole game with a texture pack has used. Else battles keep the usual size, and the start
  line says so with the free MB; the same when bgfx has no number left for the target. Asked again at each dock and undock. The free memory need not be
  in one piece; with 512 MB of it, that is taken as good enough. On the Mac: `FF7_TEST_HEAP_MB=1`.
- **How to measure.** `FF7_BATTLE_RES=alt` with `FF7_PERF=1`, `FF7_GPU_PASSES=1` and `FF7_BATTLE_CLOCK=1`: both sizes in turns of 10 s of battle, the one in
  use named top left ("Scene: 1280x720"), the usual one first. The frame lines have `| scene full` or `| scene screen`, and `perf_report.py` sets the two side
  by side ("battle sizes in turns") with the difference between neighbouring turns, `screen minus full`, by the same code as the formats': stand still and
  read it as "How to measure" above says. To judge the picture by itself, `screen` in one boot against `full` in the next.
- **What a player can see.** The game's own letters and menu pictures are drawn unfiltered (`enable_bilinear` off), one texel to 1.5 pixels: some strokes
  are one pixel wide and some two, crisp but uneven, where the shrunk picture was even and softer. Edges of models are not smoothed by the shrinking any
  more. Lines of one unit are one or two pixels wide, never none. Cut-outs (the lists' scroll areas, the letterbox) are rounded outwards, so that no
  last line is missing.
- **CRT looks.** TV, sharp monitor and soft TV read a grid of 427x240 cells whatever the scene's size (320x240 in 4:3 and stretched; the shader takes that
  from the target's shape, so for a stretched battle the renderer tells it, `FSHDRFlags.w` 64), and Classic's scanlines and mask go by the game's 240
  lines and the display's pixels. A cell is read with one tap in its middle: of 720 lines that is one pixel, of 960 the mean of four, so the three cell
  looks can be a little crisper, and shimmer a little more, in such a battle. Sharpen alone goes by the scene's pixels: its four neighbours are one screen pixel away in such a battle and 0.75 outside it, so
  it works a little wider there.
- **On the Mac.** `FF7_WORLDMAP_SAVE=<a save that starts on the map> tools/nx/check_battle_res.py`: two headless runs into a battle and out of it, one
  in the hand, one docked and undocked (`FF7_TEST_DOCK_FRAMES=N`: every N frames), about a minute and a half; it checks the lines in which FFNx.log says each
  change with the game's mode. `--long`, in the full tier: two battles fought to their end. The headless renderer takes the setting (unset: nothing
  changes) but draws no picture: how it looks is for a console.

At which refresh a picture is seen (FF7_PERF=1 on Switch 1, S1c Tasks 37 and 38). The time between two frames does not show a picture that
stayed on the screen for one refresh too long: 16.9 ms can hide one, 24 ms need not. Nor does the moment a frame is handed over: in Q-S1c-20 the
tester saw skips where the log counted none, because the display takes a picture when the GPU has drawn it, and that is 8 to 13 ms after
the hand-over. So the frame line says, after `present`,
`| shown ok <n> repeat <n> lost <n> room <avg>/<min> early <avg>/<min> queue <avg> start <avg> two <n> gpu late <n>`, times in ms:
- A picture is seen at the first refresh after both its queue call (`eglSwapBuffers`) and the GPU's end; with two waiting in the display's queue
  at the queue call, one refresh after the picture before it at the earliest. `ok`: that is one frame's refreshes after the last one (1 at 60
  FPS, up to 2 at 30, up to 4 at 15). `repeat`: later, so the old picture stayed. A frame the catch-up did not draw makes one too. `lost`: at the
  same refresh, so the old one was never seen.
- `room`: from the GPU's end to that refresh: a frame longer by more misses it. `early`: from the refresh before that end to it. `queue`: the queue call
  after a refresh. `start`: the GPU's begin after the queue call (about -0.3; larger when it still had the frame before). `two`: queue calls
  with two waiting: the picture has a refresh more. `gpu late`: queue calls before the GPU was done with the frame before.
- ff7.log says for each repeat (60 in a run, at most 20 of `EDGE` turns) where it was: `[pace] repeat: mode 2 43.2 s, log window 23: queue call 4.0 ms after a
  refresh, GPU done 18.0 after the same one (14.3 ms of work), none waiting before it`. The seconds are since the mode began, the log window is
  the 23rd `nx: perf: sys` line of nx.log, and with `FF7_PACE=alt` the turn and the seconds into it come first.
- What this cannot see: at which moment of a refresh the system takes a picture out of the queue. The logs fit 10 to 16 ms after it [a model]. A repeat
  whose queue call came later than that may not have been one: the picture had a refresh more than the count knows of.
- The display's refreshes are known from the system's own signal (`vi`'s `GetDisplayVsyncEvent`). `nx_main`'s pump waits for one now and
  then: three samples a round, of which the earliest counts, 0.25 s, 1 s and then every 5 s after the start; under 0.1 s of
  waiting in 5 s, never on the game's or the render thread. In between the refreshes are computed.
- The GPU's end is the time stamp of the timer query bgfx issues for each frame in any case (`patches/bgfx/nx-0012`), read some frames later. It
  counts at 614.4 MHz, the CPU's counter at 19.2 MHz, 32 to 1: both from the console's one crystal. The GPU's clock settings (384 or 460.8 MHz) are its
  cores' and do not touch it. So one reading of both counters at a time relates them: `nvGpuGetTimestamp`, on the main thread after
  each round, the best of three. nx.log: `nx: refresh: the GPU's counter: read in <n> ms` once (0.021 ms in Q-S1c-21); one line when it fails, takes over 0.1 ms,
  or is over 0.2 ms off the reading before. Without a reading the end is worked out from the queue call (the GPU gets a frame 0.3 ms before it, or when
  it is done with the one before) and the GPU's time, to about 0.5 ms.
  The device file is the OpenGL driver's (`src/nx/libdrm_nouveau`): nothing is opened or closed for it, and it is not read before the first
  queue call or once the teardown has begun.
- Only frames that the limiter paces at 60, 30 or 15 FPS count: no movie, no other speed, no credits (39 FPS), not the quick menu's held
  picture, no stop of 8 periods or more, and not the first two after a result that never came.
- After HOME, sleep, a dock change or a second without the pump it is all measured anew. nx.log: `nx: refresh: 60.0000 Hz (16.6667 ms,
  +0.0000% from 60 Hz) over 1.3 s; the last 3 samples within 0.05 ms` at the start and again after 31 s; one line for each new
  start, and one when there is no signal, when the rate is more than 0.3% from 60 Hz, or when the samples disagree by over 0.5 ms: then
  nothing is counted.
- `src/host/ff7_refresh.h` (the rules), `src/host/ff7_shown.c` (the count and its lines), `src/nx/nx_refresh.c` (the console's side), `tests/nx/test_refresh.c`,
  `tests/nx/test_nx_refresh.c`. `tools/nx/perf_report.py` sums them per mode ("refreshes") and still reads Task 37's `| refresh ok ...`, which went by
  the queue call alone. Without FF7_PERF=1 nothing is counted; the two clocks run for `FF7_PACE`, and with that at 0 neither. Switch 2 has no such count.
- Where the event comes from: libnx's vi session has "Default" open for the game's window, and the console refused a second open there
  (0x1272, 2114-0009). What works instead was not known, so `nx_refresh.c` walks once a run through a list until a way gives an event that signals: a vi
  session of its own (`vi:u`, or `vi:s` when that is refused) with the display opened on it, which stays open while the event is used; the
  window's session, where nothing is opened or closed, with the display id learnt before; the same with ids 0 to 4. Four waits of
  20 ms without a signal end a way, and the budget allows about one such way in 5 s, so a walk through silent ones takes up to half a
  minute. nx.log says what worked (`the display's event through a vi session of its own (vi:u), display id <n>`, or `through the window's
  session, display id <n>`, with `(OpenDisplay's)` or `(a guess: not proven to be this display's)` after it), one line for each way that did not, with the step and the result or `the event did not signal`, and
  `no way left: ...` at the end of the list. Once an event has signalled the walk is over: silence later (sleep, a dock change) or a rate that is
  not 60 Hz changes nothing about the way. Event, display and session are closed, in that
  order, at the game's teardown, and at the latest before any way out of `main` (`tests/nx/test_refresh_session_guard.py`): no IPC session
  is held across `__appExit`.

The frame limiter and the display's refreshes (`FF7_PACE`, S1c Tasks 37 and 38, `src/host/ff7_pace.h`). Limiter and display both run at 60.00 Hz
(no drift within 0.2 ms over 35 s in the console's logs), but nothing ties them together: a long stop sets by chance where in a
refresh the GPU is done with the frames, and there it stays. Right before a refresh, a frame a little slower than the others misses it. Task 37's
lock held the queue call 4 ms after a refresh, and the tester saw skips in `LOCK` alone (Q-S1c-20): with 11 to 13 ms of GPU time the frames were done
0.1 to 1.6 ms before a refresh. The lock now goes by the GPU's end:
- Each frame's deadline is moved by up to 0.05 ms for each refresh its picture is shown (0.05 at 60 FPS, 0.1 at 30, 0.2 at 15) until the GPU is done 6 ms after a refresh: 10.7 ms of room for a longer frame, 6 for a
  shorter one. It steers by the queue call, whose place is 6 ms less the average time from it to the GPU's end (the first 8 frames plainly, then a
  sixtieth of each; over 33 ms not counted). When a scene's GPU time changes by 5 ms the end moves at once, stays before the same refresh, and is back in
  2 to 3 s. From the worst place the way takes 2.8 s (0.3% of the speed).
- Right after a stop of 8 periods or more (a load) and at a turn it moves all at once, always later: one frame longer by less than a refresh. When the
  place is found only later (the start, HOME: the clocks come back while the picture moves), it does so only from more than 5 ms off, and walks otherwise. The
  battle clock, the map clock, the load drain and the catch-up bank see a longer pause of the limiter, not a late frame.
- Only while the limiter banks: normal speed, no movie, catch-up on; at 60, 30 or 15 FPS; and while the refreshes and the GPU's
  times are known (above; none for 3 s: one line, `no GPU times`, each time they are lost); and while the GPU needs no longer for a picture, on
  average, than it is shown. A frame that is catching up moves nothing, but for the TV below.
- **A picture in reserve.** After a hitch the display's queue can stay full: the render thread waits for a free buffer, and the queue call comes when the display
  takes a picture, about 0.5 ms after a refresh, frame after frame, wherever the limiter is. In the logs: 0.4 to 0.7 ms over 60 calls in one turn of start-22, about the same as the
  average of thirteen 5 s windows of start-23, and the two `NOT HELD` turns of Q-S1c-21 (start-24), one of them with 0.8 ms from the first to the last. Single calls were never logged.
  A late picture is mostly not seen then, as another one waits: better than any place in the refresh. The lock leaves it alone: before a jump it looks for 16 calls standing still
  there within 0.2 ms, and in play it notices when moving by 3 ms twice in a row did not move the call. It goes back to work when the calls come from more than 1 ms elsewhere
  for 30 frames, or have not stood still for 3 s.
- Calls of a full queue that scatter by 0.3 ms or more do not stand still either. The lock then finds the same reserve again, by moving the deadline earlier in vain once more, and gives
  that way back. (Without that the picture came 6 ms later every 5 s, up to the ceiling of three buffers.) Of the first time's way it gives back half: the rest is room for a hitch. Never more than 9 ms.
  In the model, calls that scatter by 0 to 0.8 ms: 3 to 4 ms more from the limiter to the screen than without the lock on average, 12 at most in a run of 10 minutes.
- The first version emptied the queue instead, which carried the GPU's end through a refresh: 7 of the 8 repeats of one turn. The display's own flag for two waiting pictures (`two` in the
  log) said 0 in such a window and is no help. A reserve that does not hold up the queue call cannot be seen, and the lock uses it up. A free queue whose calls hardly scatter (half as
  much as in the logs, or less) and come right after a refresh can be taken for a full one: hence "probably" in the log. At 30 and 15 pictures a second no queue stays full, and none is looked for.
- **A display at 59.94 Hz** (some TVs) is within the 0.3%: the game then runs 0.1% slower, at the display's pace. After a hitch the queue is full and the
  display sets the pace, but the limiter still counts at 60: what it owes grows by 0.02 ms a frame, until a frame is not drawn to make up for it, about 3.5 times a
  minute. So once it has owed something for 60 frames in a row, under one period, the grid goes later by 0.05 ms a frame until it owes nothing:
  about 1 a minute in the model. Only on a display slower than 60 Hz by more than 0.03%; at 60 Hz nothing changes. All of this from the model: no such TV was tried.
- Whether the frames are held is measured, not assumed: they are not once most of about half a second's queue calls, each with the average time to
  the GPU's end, came more than 3 ms from the place, and are again once under a quarter do. A single slow frame changes nothing. Then the label of `alt` says `Frame timing: NOT HELD`
  (`RESERVE`: a picture is in reserve; `OFF`: nothing can be held at all), and the windows' tag is `none`.
- ff7.log: `[pace] FF7_PACE=alt: from here LOCK` (or `EDGE ...`) at each turn; for each turn or new start `[pace] in place: LOCK: GPU done 6.0 ms
  after a refresh (5.7 to 6.3, by the last 60 queue calls and the 12.3 ms it takes from there)`, or after 3 s `[pace] LOCK is not held: GPU done 11.0 ms after a refresh
  (10.8 to 11.2, by ...), not 6.0; 0 of them within 3.0 ms of it`; and with FF7_PERF=1, when a turn is over, `[pace] LOCK over: 540 pictures, 0 repeats, 0 lost; GPU done
  6.2 ms after a refresh (2.9 to 12.1)`, from the pictures' own times (below 0: before a refresh). Repeats whose queue call came more than 10 ms after a refresh are
  counted apart there: `7 repeats (4 of them with a late queue call: may not have been seen)`. 60 lines of each kind in a run.
  With a picture in reserve: `[pace] probably a picture is in reserve (the display's queue looks full: its calls come 0.5 ms after a refresh): only the search for it is taken back`. One line for each, also when it is lost and
  found again because its calls scatter.
- **What to read in the next console run with FF7_PERF=1** (120 lines in all): every 60 s of play `[pace] 60 s: a picture is seen 52.1 ms after its frame began; 2310 calls -6.02 to 4.18 ms after a
  refresh, middle -3.05, 8 of 10 from -4.60 to -1.32; of a full queue 1290 calls 0.35 to 0.85 ms after a refresh, middle 0.55, 8 of 10 from 0.40 to 0.70; lost and found again 3 times`, and
  `[pace] the reserve is over: a picture was seen ...; <its calls>; lost and found again ... times`. "Its frame began": the end of the limiter's wait. "Lost and found again": the lock took the reserve for
  gone because its calls scattered, looked for it and found it.
  - **Does what was moved in vain come back?** The number to read is the first one, in the 60 s lines, where the GPU takes under 12 ms. In the model (72 runs of 10 minutes for each kind of play and scatter):

    | | 60 s lines over 62 ms | of a run's ten lines |
    |---|---|---|
    | as it is now, any scatter up to 0.8 ms | 0 to 3% | mostly none, 4 at most |
    | as it was, never given back, scatter 0.3 ms or more: hitches only | 12 to 59% | 1 to 6 mostly, 9 at most |
    | the same, with loads | 6 to 16% | none or 1 mostly, 5 at most |

    So one such line in ten says nothing (nine runs of ten have no more than that now); three or more point to the old fault. (66 ms is the ceiling: three buffers.) At 8 to 12 ms of GPU time it is about 31 to 45 ms without a reserve, 48 to 61 with one.
    A line of 66 ms with `of a full queue no calls` is what is left of the fault: the search went as far as the ceiling, the limiter owes under 1 ms in every frame, and the lock does not look then.
    With the GPU at 12 to 15 ms it settles nothing: 2 to 13% now, 4 to 31% before. A line can be some ms too low, as a queue call over 10 ms after a refresh may be seen a refresh
    later than counted: with a GPU of 5 to 8 ms up to a whole refresh.
  - **How far do the calls of a full queue scatter?** That is what the numbers 0.2, 1 and 16 above rest on. Steps of 0.05 ms: `8 of 10` covers 80% of it. "Lost and found again" says the same: hardly ever
    without any scatter, up to 7 times a minute with 0.3 ms, about 8 to 11 with 0.5 and more while there is a reserve all the time. Many times is no fault: each time what was moved comes back.
  - How far the deadline was moved is not in the lines any more. The moves add up over many refreshes: 11 to 18 ms, and up to 87, with a real delay of 3.
- At the frame rate "Original" FFNx's limiter is not installed: `[pace] the frame rate is "Original" ...: off`, once, and the label says `OFF`. The start line in
  nx.log is written before that is known: it says what the setting asks for.
- In nx.log the windows' frame line ends in `| pace lock|edge|none|mixed`. A turn's first second is neither counted nor tagged, and the frame that a
  jump makes longer is no repeat: it is left out of the count. `tools/nx/perf_report.py` sets the two turns side by side and leaves out the
  windows with `none` and `mixed`, with their number.
- Tests: `tests/nx/test_pace.c` (every start, slow frames, stops, other rates, 30 and 15 FPS, a queue call that does not follow, also in turns), and in a model of
  the way to the screen (`tests/nx/screen_model.h`: the compositor takes one picture a refresh, 10 to 14 ms after it; a late one is replaced). With Q-S1c-20's GPU
  times Task 37's lock repeats 3 to 5 pictures in 5 s of `LOCK` there and none in the first `LOCK` after HOME, as the tester saw; this one repeats none at the usual
  view, in fields, in battles whose clock changes and after steps of 5 ms, and about one per run of GPU frames over 16.7 ms at the horizon.
  `tests/nx/test_pace_scenes.c`: 5 minutes of play with loads, hitches and a full queue, `1` against `0`; `1` is not worse on average in any scene but one (GPU 14 to 15 ms
  with runs of 18, and a queue that was full from the start); the jump at a start can cost one repeat that chance would not have had.
  On the Mac nothing sets the knob.
- **The result** (Q-S1c-21, 2026-12-23, `alt` with FF7_PERF=1): the tester saw `LOCK` smooth. Counted in the windows whose turn was held: `LOCK` 0 repeats in 1,213
  pictures on the map, 2 in 1,653 in battles, 0 in 301 in the town; `EDGE` 15%, 17% and 26%. `nvGpuGetTimestamp` works (0.021 ms, no reading off the one
  before). So `1` is Switch 1's default, with and without FF7_PERF. Two of the 11 `LOCK` turns were `NOT HELD` for most of their time: the second after the
  first map load (7 repeats as the camera went to the horizon) and one with the GPU's end at 12.3 ms (none): the display's queue was full (above).
- **In a player's run** (no FF7_PERF) the two clocks and the lock run; nothing is counted. ff7.log gets at most 10 lines when the frames are in place, 10 when they
  are not held, 10 for a picture in reserve, 10 for lost GPU times, and one for each reason below; nx.log the start line, at most 40 `nx: refresh:` lines (three or so for each HOME, sleep or dock
  change) and the closing one. The last of a kind says that it is. A change of place or mode writes none by itself.
- **Where there is nothing to hold**, by the code and the tests, not yet on the console:
  | | What happens | Line |
  |---|---|---|
  | Docked, 60 Hz | both clocks are measured anew, then held again: slowly, or at once after a stop | nx.log: `docked: measured anew`, the rate |
  | Docked, 59.94 Hz | the same: it is within 0.3%, so the frames are held to the TV and the game runs 0.1% slower | the same |
  | Docked, 50 Hz | off, as long as it stays | nx.log: `about 50.00 Hz, more than 0.3% from 60 Hz: ...` |
  | Sleep, HOME | both clocks are dropped; back, they are measured anew; it jumps when it is far off its place, and walks otherwise | nx.log: `back in focus` or `the program stood still` |
  | 30 FPS, and 15 in battle ("Original, fixed") | held, one picture in two or four refreshes | - |
  | Sped up, slow motion | off until the speed is normal, then held again without a jump | ff7.log, once: `[pace] another speed than normal ...` |
  | A movie | off until it ends | ff7.log, once: `[pace] a movie plays ...` |
  | The credits (39 FPS), the submarine | off there | ff7.log, once: `[pace] a pace that is not 60, 30 or 15 ...` (the logos at the start, at the same pace, do not count) |
  | Catch-up off | off | ff7.log, once: `[pace] catch-up is off ...` |
  | Frame rate "Original" | off, FFNx's limiter is not there | ff7.log, once: `[pace] the frame rate is "Original" ...` |

A field's background tiles in native code (`FF7_FIELD_NATIVE`, S1c Task 34, `src/host/ff7_field_native.c`). Each frame the PC
game takes every tile of the field's picture, on the screen or not (1,464 in Kalm, up to about 2,500), into 42 page lists, then makes
four vertices of each. Both functions work out a tile's address again for every value they copy: lifted, 1,500 to 1,900
instructions a tile. Now native, with the lift's arithmetic:
- `0x6464BA`, one tile into its list, for the picture's two main layers: FFNx's own layer functions call it directly
  (`patches/ffnx/nx-0034`), without the bridge to the guest. Layers 3 and 4 still go through the bridge.
- `0x6465FB`, the lists into vertices. What it calls of the game (`0x676578`, `0x66E272`: room for the vertices) runs as it is.
- They leave what the lifted functions leave: memory, registers, flags, the x87 stack, and the dead stack below `esp`. Of two
  different not-a-numbers in one sum either may be kept: that is up to the compiler of the lift, too.
- They are in place only while `0x640F22` runs (its one call, at `0x63A6D4`, is hooked). Before each run the guest's code of the
  three functions is compared, by hash, with the game's own. Other code, a hooked call inside, or a function replaced by
  someone else: it runs as before, with one `[field] ... is not native` line.
- No size is assumed. A 257th tile for a page, or a page the game does not have, goes through the game's function, and vertices laid
  over what they are made from are made in the game's own order; one line each.
- Tests: `ff7_field_native_test` (`tests/headless/`, a step of `tools/nx_check.sh`) runs both ways the tiles of every field in the
  install's `flevel.lgp`, and random ones; `FF7_FIELD_NATIVE_CHECK=<n>` does it inside a headless run, every n-th call, with all
  of the guest's memory compared.

In the console's compile a tile now takes 59 or 63 instructions for its vertices (by the kind of page; 1,181 and 1,546 lifted) and
about 57 to go into its list (314 lifted, and the bridge's call around them). Instructions per frame of the Mac's headless run
at 60 FPS, the whole process:

| Field | Tiles | Lifted | Native |
|---|---|---|---|
| Kalm | 1,445 | 9.26 M | 5.87 M |
| Kalm, Advanced lighting | 1,445 | 10.95 M | 7.57 M |
| a house in Kalm | 400 | 3.76 M | 2.84 M |

On the console (Q-S1c-19, 2026-12-22) Kalm's 1,445 tiles take 0.5 ms a frame, 3.7 as lifted code. A tile's
record in memory is 4 KB long, so walking through them all costs cache misses too, which these counts do not show.

The engine's matrix functions in native code (`FF7_FIELD_NATIVE` too, S1c Task 35, `src/host/ff7_matrix_native.c`). A model's
bones and parts go through four small functions of the engine, all x87 code, hundreds of times a frame:
- `0x66CC3B`, a 4x3 product; `0x66C56E`, a 3x3 one; `0x67A5AF`, a part's light matrix; `0x683B33`, a bone's matrix from its three
  angles (with the products, the unit matrix and the turns about x, y and z inside it; sine and cosine are the same C library's).
- The lift's arithmetic, in its order, with no fused multiply-add; memory, registers, flags, the x87 stack and each function's own dead
  stack are left as the lifted functions leave them. A product laid exactly over an input is made in the game's order; one over a part of an
  input, any overlap in `0x67A5AF`, or a result in the stack in use goes to the lifted function, with one line. Of two different not-a-numbers in one sum either may be kept.
- `0x66C56E` read the clock twice a call, for a profile nobody reads: the readings stay in its own frame, the difference comes back in
  `edx:eax`, and no caller, nor any caller of theirs that gets the registers unchanged, reads `eax` or `edx` before writing it
  (followed through all 65 calls in the lifted code). These reads are left out; `eax` and `edx` are 0. FFNx's own clock function also
  notes its last reading, for the "Timer" line of its debug overlay, which its other callers keep up to date.
- They are entry overrides, in place in every mode. Once a game frame `ff7_field_native_frame()` compares the guest's code of the
  four, and of what is inlined in them, with the game's own (one hash each, 2,720 bytes). Other code, a hooked call inside, or a function
  replaced by someone else: it runs as before, with one `[engine] ... is not native` line. A mod's delayed patch takes such a function
  over at once (`ff7_interp_mark`: a native stand-in gives way, FFNx's own replacement does not); a patch in an inlined one counts
  from the next frame.
- `0x683DC4`, the bone function the engine takes instead when the graphics object has its field `+0xA4` set, stays lifted; its products are native.
- Tests: `ff7_matrix_native_test` (`tests/headless/`, a step of `tools/nx_check.sh`) runs both ways 100,000 random cases of each,
  aliased results, not-a-numbers and FFNx's clock included. `FF7_FIELD_NATIVE_CHECK=<n>` does it inside a headless run in every mode, and
  `tools/run_headless_mac.sh --m3 worldmap_battle` fights two random battles to their end for it.

Instructions a call:

| | Lifted, console | Native, console | Lifted, Mac | Native, Mac |
|---|---|---|---|---|
| `0x66CC3B` | 2,003 | 171 | 2,039 | 246 |
| `0x66C56E` | 1,715, and the clock | 180 | 1,868 | 264 |
| `0x67A5AF` | 1,418 | 133 | 1,448 | 188 |
| `0x683B33`, 0 / 1 / 2 / 3 turns | | | 803 / 1,883 / 5,205 / 8,382 | 313 / 432 / 649 / 837 |

Console: the function's own code in the console's compile; the way through the override adds about 50. Mac: counted, everything
in (the push of the arguments, the override, what they call). The check of the code is about 8,000 a frame.

Calls a frame: Kalm at the entrance 147 / 14 / 105 / 147 (in the table's order, the products inside a bone not counted); a
battle on the map 205-240 / 180-205 / 0 / 100-115 (with the products inside the bones). Instructions per game frame of the Mac's headless
run, the whole process (fields at 60 FPS):

| | All lifted | Tiles native | Tiles and matrices native |
|---|---|---|---|
| Kalm | 9.24 M | 5.87 M | 4.56 M |
| Kalm, Advanced lighting | 11.06 M | 7.57 M | 6.39 M |
| a house in Kalm | 3.77 M | 2.84 M | 2.48 M |
| two battles, in turns | 7.2 M | - | 6.0 M |

On the console (Q-S1c-19, 2026-12-22) the models of Kalm take 0.9 ms a frame, 2.9 as lifted code; with the tiles the game's work there
is 7.9 ms a frame, not 13.2. A reactor field 3.9 (6.2), battles about 9.6 (11.4), the lit map 7.5 (8.1).

The headless world map run: `FF7_WORLDMAP_SAVE=<save file, slot 1 on the world map> bash tools/run_headless_mac.sh --m3
worldmap`, with `FF7_WORLDMAP_PROFILE=<profile.xml>` and the mod's FFNx options in `FF7_FFNX_TOML_SET` for a mod. It
is skipped with one line when no save is given. Quickboot's Continue now ends when the world map is reached; it used to
hold the pad's injected buttons at none for its whole 40 s there.

### The logs and the card (Task 27)

On Switch 1 two of ten runs froze for 0.3 to 1.7 s, several threads one after the other, with the cores idle. The wait is below the
program and its cause is not proven. These changes make the program's own waits on the card fewer and shorter, on both consoles, in
every build, but for the 5 s rule and FFNx.log's lines in memory: those are Switch 1's only (below).
- **Music.** vgmstream opens a sound file again for each stream it reads from it, and the audio mixer reads it 32 KB at a time. That
  stream now has the buffer of `FF7_READ_BUF_KB`: about one request to the card for each 64 KB, where a refill of 32 KB was 2 or 3. It is
  opened by its path (`src/ffnx_port/include/ffnx_file_paths.h`), not by `dup`: descriptors made by `dup` share one offset, which newlib's
  buffered streams do not expect, and a sound with one stream per channel then read wrong bytes (`.ogg` never did). The cost is one
  more open for each sound file of 32 KB or more.
- **Syncs.** A log is synced to the card (`fsync`) only when it has something new. In play on Switch 1 that is every 5 s, right after a
  window of the frame log; it was every second for `ff7.log` and `FFNx.log`, new lines or not, and once per line for `nx.log`. Play begins at the
  first drawn frame (`nx: logs: in play: ...`) and ends first thing on every way out: the teardown, an exit from any thread, a fatal
  line, `abort`, the exception handler (`nx_log_play(0)`). Before and after, the teardown included, everything is synced as it was: `nx.log` per line, the others every second.
- **Switch 2 has no 5 s rule.** Its exception handler is never reached, so nobody would write in a crash what waits. There play changes nothing: `nx.log`
  is synced per line, `ff7.log` and `FFNx.log` every second (each only with something new), and FFNx flushes each line.
- **No sync under `nx.log`'s lock.** A line is written under it, the sync comes after it, so other threads' lines go on during a slow
  sync. The close waits for a sync in progress, 500 ms at most.
- **Closes.** newlib's `fclose` writes what is left while it holds the lock of its list of open files, so one slow write stops every
  `fopen` and `fclose`. A written file is flushed first (`src/host/ff7_fclose.h`; pcrecomp `nx-0014`; FFNx `nx-0037`).
- **FFNx.log.** `debug_print` flushed each line on the thread that logged it. In play on Switch 1 the line stays in a 64 KB buffer (`nx-0037`); the sync
  and the exception handler write it.
- **Gaps in the sound** are counted by time (`src/hle/ff7_audio_gap.h`): new blocks came after the last queued one had ended. It was "all 4 buffers
  played at one look", which a single mix of 1.4 s never is. `underruns` in the sys line counts them, and `ff7.log` says how long the output was dry
  at least.

What can be lost now:

| End | nx.log | ff7.log, FFNx.log |
|---|---|---|
| Normal end, Quit, fatal line, `abort`; a crash on Switch 1 | nothing | nothing (a crash inside one of these streams can lose that one's last 5 s) |
| Switch 1: power off, or the whole console frozen, in play | the last 5 s | the last 5 s |
| Switch 2: a crash | nothing | up to the last second of ff7.log; with Debug mode (the trail) on, about the last 200 ms; nothing of FFNx.log |
| Switch 2: power off, or the whole console frozen | nothing | the last second, as before |

On Switch 2 no handler writes ff7.log's buffers at a crash, so without Debug mode `ff7.crash.log` can lack the last second before it, and
nothing in it says so. With the trail on the main thread's pump writes them every 200 ms (`nx_log_flush_debug`, no sync): on that
thread and not the trail's writer, which could hold a stream's lock in a slow write while the way out waits for it. Not on Switch 1:
its handler writes what waits, and it would be one more card write in play.

Tests: `tests/nx/test_nx_log_stdio.c` (every sync counted, a slow one held up), `tests/hle/test_vgm_reopen.c`,
`tests/hle/test_audio_mix.c` (`audio_gap_*`), `tests/nx/test_written_close_guard.py`. The headless FFNx runs check that `FFNx.log` holds every byte
logged, after a normal exit and after a forced crash: `FF7_TEST_ABORT=segv:8 bash tools/run_headless_mac.sh --m3 field`.

### The freeze watcher (Task 27)

With `FF7_PERF=1` a thread of its own looks every 50 ms whether the game (its frames, drawn or not), the renderer (its presents) and
the mixer (its rounds, every 5 ms) still move. When one stands still for 300 ms, and again at 800 ms, it takes a picture: every
thread of the program and the main thread is paused in turn for some microseconds, its registers and up to 12 return addresses are
noted, and it runs again. `src/nx/nx_freeze.c`, the rules in `src/nx/nx_freeze_rules.h`. Without `FF7_PERF=1` there is no such thread, and
`FF7_FREEZE_WATCH=0` leaves it out of a run with it (the card's calls are timed all the same).
- **When:** not before the first drawn frame, not with HOME open. When the watcher itself was 250 ms late the whole program was held from
  outside: that is counted (`nx: perf: freeze: the whole program stood still ...`), and no picture is taken.
- **How many:** 20 a run. A load is a real stop and gets pictures too, but from 6 of its own: a stop in which the game or the render thread
  finished 16 or more files, textures or programs since the counter last moved is a load. One with few, long steps (a
  large archive's unpacking) counts as play. The watcher's last line counts the stops that had no picture because the number was used up.
- **The lines** come from the main thread, with the next window of the frame log or 5 s later:
  `nx: perf: freeze play 3 of 20 at 123.5 s: mode 3, stood still: game 312 ms, render 300 ms, mixer 0 ms; load steps 2; 11 thread(s) in 210 us`,
  then one `nx: perf: freeze thread <game|render|main|mixer|other> id <n> entry +0x...: pc ... lr ... sp ... fp ... from ...` for each thread.
- **The card's calls:** with each window `nx: perf: card: game 120 calls, longest read 3.2 ms game/data/field/flevel.lgp |
  mixer ...`: open, read, write, close, stat and fsync on every thread (`src/nx/nx_cardtime.c`: newlib's table of devices
  holds a timed copy of the card's entry while it runs). A call is counted when it ends. Last comes `mods in place, not among
  the calls: 531 opens, 540 reads 1.5 MB 12.3 ms` (all threads together): mod files read from their archives, with the
  requests of the `iro:` device itself, which newlib's table does not see ("Files read in place", "The numbers").
- **Never left paused:** between a pause and its resume there is no lock, no allocation and no text. A call that fails turns the watcher off
  with one line. If that was a resume, it is asked for again until it works, and no other thread is paused after it. If the loader does not permit the two calls, the watcher does not
  start (one line). Every way out stops it first and waits for its end (`nx_freeze_stop`: `nx: perf: freeze watcher: ended (...)`), and puts libnx's
  own entry back into the table: before the teardown, an exit from any thread, a fatal message, `abort`, and in the exception handler. (Its thread is then closed by the exit
  with the others that have ended.)
  A picture that waits to be written is lost in a crash.

**How to read a picture.** Give the log and the ELF of the very NRO that wrote it (the builder leaves it in `<out>/.work/`, `build_switch1.sh --game` in
`build/nx1-game/`) to the script:

    python3 tools/nx/freeze_names.py nx.log build/q-switch1/.work/ff7-recomp-nx.elf

It prints each thread's calls with names, the innermost first. The kernel does not always give `lr` for a thread inside a system call; the
callers are right all the same. Look at the top few of the thread that stood still, then at what the others did:

| Picture | Meaning |
|---|---|
| Main in `fsFileFlush` or `fsFileWrite`, others in `fs...` calls | The card stalls. The `card` line of that window has the call and its file |
| Render in `nvFenceWait`, `nvGpuChannel...` or `nwindowDequeueBuffer`, no card call waiting | The GPU or the display's side: another problem |
| Threads in unrelated services at once (`fs...`, `nv...`, `audren...`, others) | The whole system: look at what else runs on the console |
| Several in `mutexLock` or `__syscall_lock_acquire`, one in a card call | A lock of ours spreads one stall. That one thread's callers say which |
| The thread that stood still is in game or renderer code, not in a system call | It worked: no freeze, a slow frame. The hitch line says on what |
| `stood still` names the mixer alone | The sound had a gap, the picture went on (`underruns` in the sys line) |

Tests: `tests/nx/test_freeze.c` (the rules, the stack walk), `tests/nx/test_nx_freeze.c` (against a made-up kernel that refuses each call in turn),
`tests/nx/test_nx_cardtime.c`, `tests/nx/test_freeze_guard.py` (the ways out), `tests/nx/test_freeze_names.py`.

### Mod cache markers and Prepare

Each archive's folder in the mod cache holds up to three marker files, never served to the game, never counted by the size
limit or evicted to make room, and never counted as a file Prepare extracted (`.ff7r-prepared` goes when the limit deletes a
file it vouches for, below):

- `.ff7r-stamp`: one line `ff7r-modcache 1 <archive size> <archive mtime>`, written when the folder is made. A
  folder whose stamp matches the archive is trusted: with the path index on its files are found in memory, not with a
  stat per open. A folder with no stamp, or another archive's, is checked on the card, and Prepare empties it. The load
  tells two cases apart by the size in the stamp. Another size is another copy: the folder is moved aside at once (below)
  and made anew, so no file of it is served, however new it is. The same size with another date can be the same copy (a
  card's files copied to another card): the folder is kept and each file checked by its date, as before stamps; the stamp
  is deleted, since files of both dates are in the folder from then on.
- `.ff7r-prepared`: one line `ff7r-prepared 2 <plan hash> <bytes> <files> <too big> <over budget> <unreadable> <run hash>`,
  written when every file of the folder's plan is there (`<unreadable>` counts the entries that cannot be read and the
  names the card refuses, such as one with a `?`: left to first use); Prepare skips such a mod with one small read. It is removed
  when the mod cache size limit deletes one of the folder's files. The run hash (the 8th field) covers the run's inputs:
  the format, the budget, the reserve, FFNx's post shaders, and each archive mod in the profile's order with its
  archive's stamp line and its plan's rows. When every archive mod with a plan has a marker carrying this run's hash,
  nothing changed since: the fast path reads no LZMA head and lists no folder, and logs one line ending "unchanged
  since the last run".
- `.ff7r-sizes` (S1c Task 17): the unpacked size of each LZMA entry Prepare's plan has read from the archive (the 4
  bytes at the head of the entry's data), keyed by the entry's offset in the archive. Binary: a 32-byte header
  (`ff7rsize`, the format version 1, the entry count, the FNV-1a hash of the folder's stamp line, the FNV-1a hash of
  the body), then 12 bytes per entry (offset, size), in offset order. When a plan runs (anything changed since the last
  run), an unchanged archive's sizes come from this file, not from its heads: Q-S1c-8c's plans took 39-40 s on Switch 1,
  most of it 16,474 heads in 10,314 reads, though only 3 of the 6 mods had changed. Read only for the copy of the
  archive its stamp hash names; a file that is missing, short, corrupt, of another version or count, of another copy,
  or without one of the plan's entries is not used: the heads are read as before, one line says why (`[mods] prepare:
  <archive>: .ff7r-sizes not used (<why>): its <n> compressed size(s) read from the archive`), and the file is written
  again (as `.part`, then renamed; what it held for this copy is kept, so another option's or budget's entries stay).
  Written only when every head was read: an unreadable head is never kept, so the next plan tries it again (and says
  `.ff7r-sizes not written (<n> compressed size(s) could not be read)`). A changed archive empties the folder, this file
  with the rest. The plan line splits its sizes and its time: `[mods] prepare: plan <ms> ms (<n> compressed size(s): <c>
  from .ff7r-sizes, <r> read in <k> read(s) taking <ms> ms, <f> folder(s) listed taking <ms> ms), paused <ms> ms` (the
  head reads' and the listings' times are wall time, the pace's waits in them).

Names in an archive: Prepare writes every entry it plans, so an entry whose name leaves the mod's own folder or cannot be
a file's is left out when the mods load (`leaves_folder` in mods.cpp: a `..` part with either slash, a `:`, a NUL, an empty
name, a folder's name): never served, planned or unpacked, with one line per archive (`[mods] <archive>: <n> archive
file(s) left out: ... (the first: <name>)`). A leading slash is only dropped. A `mod.xml` folder that climbs out of the mod
is left out too, with its line.

Prepare ("Prepare mods before playing" under Settings > Mod cache) unpacks the files the game would otherwise unpack at
first use, before the game starts, so no frame pays for an extraction. The budget is the setting, capped at 0.8 x the
cache's size limit when one is set; the run stops when the card has less than 1 GB free (the card is asked after the
stale folders are gone, then every 256 files or 256 MB: a file takes whole clusters, up to 128 KB each on exFAT, so
43,000 files take 1 to 3 GB more than their bytes). The mods share the budget
fairly: the merged queue walks the mods' lists as one, each step taking the next entry of the mod with the fewest stored
bytes taken so far (ties: the profile's order), each list keeping its own order, so one huge mod cannot use up the
budget before the others get theirs. The entries can be unpacked on worker threads: `FF7_PREPARE_THREADS` (default 1
since Task 16, range 1..4, the caller's thread included; 1 is one entry at a time) in `config/env.txt` sets how many, and
the log says which cores the extra ones run on (`[mods] prepare: cores: ...`). The summary line ends with the timers: extraction ms, read,
unpack and write ms, then the file operations one by one (Task 15): `create` (the copy's fopen), `close` (its fclose,
and a removal after a failure), `rename` (the `.part`'s rename) and `mkdir` (the folders made), `paused` (Task 16: the
time the pace held file work back) and MB/s written (extracted MB over the extraction's time); the per-mod lines before
it give each mod's files, MB and ms.

`FF7_PREPARE_RENAME` (Task 15) is a measurement knob, for an A/B of the rename's cost on the card: 1 (the default)
writes each copy as `.part` and renames it once whole; 0 writes it straight to its final name, with no rename (a
cancel or a failed write still removes the file being written). 1 stays the default because a power loss (or a crash
of the console) in the middle of a write with 0 leaves a truncated file under the final name, in a folder the stamp
says is trusted: the game would then serve that truncated file, and nothing checks it again. With 1 such a write
leaves only a `.part`, which is never served. Each knob set in `config/env.txt` logs one line.

Defaults: Switch 1 defaults to "Everything that fits" (the stored value 2147483647; the run always leaves 1 GB of the
SD card free), and Switch 2 is Off. The run is skipped when no mod is on, or when the mod cache is cleared when the
game closes. B skips it and the game unpacks the rest at first use. While Play's dialog (or a long delete's) works, the console
does not fall asleep by itself: a first Prepare of heavy mods takes up to an hour with nothing pressed, and handheld
auto-sleep comes after 10 minutes. `appletSetMediaPlaybackState` through borealis, given back when the dialog closes and in
the exit event; the log says `the console stays awake while this runs` and `the console may fall asleep again`.

The Play dialog (Task 15) shows every slow step: "Removing old files of <mod>…" while a changed mod's folder is
deleted, "Preparing mods…" while the mods are read, "Checking mods: n of m" during Prepare's plan (each archive mod's
stamp, LZMA heads, marker and listings), then "Unpacking mods: 1,840 of 14,015 files (0.4 of 3.6 GB)", where the totals
count only what is being unpacked (files already there are not in them; a file that failed counts as done). The time left
follows (`Play::PrepareTimeLeft`): the work still to do over the rate of the last 60 s of unpacking, from 10 s of unpacking
and 1% of its work. Work is the bytes and 128 KiB for each file: on a Switch 1 a file costs 25 to 37 ms whatever its size and a
MB 0.18 to 0.33 s, so with bytes alone 10,000 files of 500 bytes were five minutes of "0.0 of 3.6 GB" with no time left, and
then a figure that jumped. The estimate is smoothed (20 s), shown in steps of 5 minutes from 20 up and of 1 below, and
goes up only when it is 15% and a step higher. The clock is the time that the program ran
(`Play::RunClock`): HOME and sleep stop the workers too, so a step of over 2 s between two of the dialog's looks at it (each
B poll, 16 ms, and each report) is left out. The line is
16 px, which keeps it on one line up to five-digit file counts. The dialog's text wraps inside the dialog (Task 16; see "Prepare yields to the console" for why Task 15's width did not do it). Q-S1c-8's first figure (over 800 minutes, then falling fast) came from the old estimate:
the time since the dialog opened (the 22 GB delete and the plan included) over all the planned bytes (the files
already there included).

App updates keep the mod cache (Task 15). A new kit clears only the menu caches (`cache/modfiles/`, `cache/sfx/`), with
the line `launcher: kit updated: menu caches cleared (<size>); the mod cache is kept (each mod's folder is stamped)`.
A mod that changed still loses its own folder (`modcache.stamps`, and its `.ff7r-stamp`). The mod cache's format is
`CacheRefresh::kModCacheFormat` (1), stored as `modcache_format` in `launcher.json`; a build that unpacks differently
bumps it, and its first Play clears the whole mod cache once, with its own line (an install from before the key has its
cache taken as format 1 and kept). Q-S1c-8 boot 1 showed why: the kit update's 22.4 GB clear ran before Prepare's first
report, the dialog said only "Preparing" for many minutes, and the launcher's clock and the console's network services
(sys-ftpd) stood still until it ended. The UI thread waits on nothing the refresh holds (it runs on the pool and takes no
lock the frame loop takes; the UI thread's only file calls then were a few nx.log lines at the dialog's opening, each
written and synced on the thread that logs it), and another process stalled with it, so
the likeliest cause is the console's file system service itself, kept busy by about 42,000 files' worth of stat, unlink
and stat requests back to back with no gap (not measured: no timestamps in that log). That delete is gone from updates.
The deletes left that can be gigabytes are paced: a 5 ms pause after each 20 ms of deleting. In the launcher
(`cache_refresh.cpp`, `kDeleteBurstMs`/`kDeletePauseMs`: a changed mod's folder, a format change, Settings' "Clear the
mod cache", the clear at start, a removed mod's files, a trimmed mod's old unpacked files, a folder mod's old copy after an
update) each file costs one stat and one
unlink, no stat after. In src/mods (`RemovePace` in
mods.cpp, the same numbers) the two deletes the launcher does not make: Prepare's removal of a stale cache folder's files
(no stamp, or another copy's), shown in the dialog as "Removing old files of <mod>…" (the progress phase
`FF7_MODS_PREPARE_REMOVING`), and the prune of unused cache folders (a deleted mod's), at Play and in the game. Each
paced delete logs its start, a line every 5,000 entries and its end, with the steady clock ("at <ms> ms"), the entries,
the time paused and the slowest single entry: `launcher: removing|removed <folder>: ...` in nx.log, `[mods] removing|
removed <folder>: ...` in launcher.log (or ff7.log in the game). So the next stall is measured, not inferred.

Paced but without a stop, since they come up only when a folder cannot be renamed (fsutil.cpp `remove_tree`): a removed folder
mod itself (uninstall.cpp, on the UI thread), and in a placement the old copy and the unpack folder (mod_downloader.cpp
`clear_away`: on the download thread, or on the UI thread for what a power cut left). The size limit's evictions are not
paced; they and its scan do stop.

None of the paced ones runs on the UI thread, and each stops at its next file for the exit (HOME > Close joins the pool) and, behind a
dialog, for the player: B in Play's dialog (also while "Removing old files of ..." shows; the mods are then not even read),
"Finish later" in the others, Cancel in a trim's. The log then says `stopped removing <folder>`. What is left goes on later.
A mod's folder with another copy's files is moved out of the way first, in one rename, as `modcache/.ff7r-removed-<n>@<folder>`
(`CacheRefresh::set_aside`, `move_aside` in mods.cpp), and deleted from there; Prepare and the load make the mod's own
folder anew, with this copy's stamp, in the same step. So whatever stops the delete, nothing old can be served. The load
itself deletes nothing; the next Play deletes what is left of these. Removing a mod is therefore done at once for the player: the mod
itself (a folder mod can be tens of thousands of files) and its cache folder are renamed, the list saved, the files deleted
on the pool behind "Removing the files of ...".

A folder that cannot be renamed is emptied in its place. B does not stop that, only the exit: the game would run with what is
left. Its stamp is first made nobody's (`ff7r-modcache 0`) and goes last, so a load after such an exit knows: it tries the
rename again, and as long as that fails it serves only files unpacked in the same run. A clear of the whole cache and the
prune work in place too; of each folder `.ff7r-prepared` goes first and `.ff7r-stamp` last, so what a stop leaves is never
taken for whole and still says whose it is.

Updating a folder mod works the same way: once the new copy is in and the journal says so, the old one (`<name>.old`) and the
unpack folder are renamed into the mod cache, the journal goes, the install is recorded, and only then does the download
thread delete them, paced; it stops at its next file for the exit, for Play and for the next download. What a power cut left
of a placement is moved there at the next start too, not deleted before the first picture. An `.iro` is one file and is
deleted at once.

"Clear it when the game closes" is done at the launcher's next start (M4b-R21), behind "Clearing the mod cache..." once the
launcher's first picture is up: a prepared cache of 43,000 files takes about 9 minutes. Play and the menu sounds' load wait
for it, and so does Quick Launch, which then goes on by itself. Whether the
pacing keeps the clock ticking is Q-S1c-8's to show: its boot 0 deletes Echo-S's folder (about 22,500 files) and boot 1
Avalanche Arisen's, each through a changed line in `modcache.stamps`, with the tester watching the clock.

#### The player's saves (0.2.2)

Up to 0.2.1 a mod that brought its own `saveNN.ff7` took the place of the player's file of that number, for reading and for
writing. The progress went into the mod's copy in `modcache/<mod>/` (or into a folder mod's own file): out of sight with the
mod off, and deleted with the mod cache. Three rules, for files named `saveNN.ff7` (two digits, any letter case); the
interface and the details are in `mods.h`, "The player's saves":

- **The player's own file wins** (`redirect` in mods.cpp, asked by ff7_paths.c with the path of the player's own file). If
  `game/save/saveNN.ff7` is there, or the card cannot say that it is not, no mod's is served. If it is not there, a read gets
  the mod's. An open for writing first copies the mod's file to `game/save/` (as `.part`, synced, closed, read back, renamed),
  and opens that one; when the copy fails, the own path is opened all the same. The game never writes a mod's save. The card is
  only asked about the player's file when a mod that is on brings one of that number.
- **Progress in old copies comes back.** One rule (`rescue_save` in mods.cpp) for a `saveNN.ff7` in an archive's cache folder,
  whoever meets it: the load, which looks at each such entry of the archives that are on, also of an option that is off
  (`bring_saves_back`, before a folder is trusted, renewed or emptied), and every delete (`ff7_mods_rescue_save`).
  - Its bytes are the archive's own entry's: no progress. A delete deletes it.
  - One of the player's 00 to 09 has its bytes: it is deleted.
  - Else, also when it cannot be compared (the archive is gone, changed, cannot be read, or has no such entry): it is moved to
    `game/save/`, under its own number if that is free, else the lowest free one of 00 to 09 (the game lists no others). None free:
    to `save-trash/` as `mod-saveNN.ff7`, `mod-saveNN-2.ff7` and so on. (`save-trash/saveNN.ff7` is the last save deleted in the
    Saves tab, and the next one replaces it.)
  - The card cannot say which numbers are free, or the move fails: it stays, with the folders it is in, and the next load or
    delete tries again. While a copy is there no unpacking writes over it (`extract_entry`).
  - `game/save/swap.tmp`, left by a swap in the Saves tab that was cut, is one of the ten: one number stays free for it.
- **Deleting mod files deletes no progress.** The paced removals here and in `cache_refresh.cpp` go through that rule: a clear, a
  clear at start, a changed mod, another format, a removed or trimmed mod, what was set aside. A set-aside folder has its mod's
  name for that (`.ff7r-removed-<n>@<folder>`; `@` alone: a folder mod). Before the launcher removes, updates or trims an archive it
  asks for the rule itself (`ff7_mods_rescue_archive`), while the mod's untouched saves can still be told from progress. The
  size limit does not delete saves. The prune beside the running game leaves them for the next Play: the game may have shown
  that number as empty, and would save over it. That Play finishes such a folder in its refresh (`remove_pruned` in
  `cache_refresh.cpp`), also with no mod on, Prepare off or "Clear it after updates" off: a folder in `modcache/` without a stamp (the prune
  deletes that last) whose mod is neither in the library nor in `mods/`. When `mods/` cannot be read to its end, nothing is deleted there.

A move is a rename, or else a whole copy, read back before the source is deleted; so a cut leaves a save in one place or in two,
and the next load deletes the second. A cut while a copy is written can leave a `saveNN.ff7.part`, which nothing reads. One
`[mods]` line for each file copied, moved, deleted or left.

A save can come back while the player uses "Import saves". The import writes `game/save/import.tmp` and gives it the first free number with a
plain rename. Horizon's fails where a file is, so what came to that number meanwhile stays, and the import tries the next one. An
`import.tmp` that a cut left is in no list; the next import replaces or deletes it. An interrupted swap's `swap.tmp` takes its number in
the same way (`recover_swap`).

What it costs at a load: nothing for a mod whose archive has no `saveNN.ff7`. For each such entry one look on the card for its
copy; where there is one, it and the entry are read, and only if they differ the save folder is too. A copy whose entry the
archive has lost is not looked for, since that would be a listing of every cache folder: the archive has changed then, so its
folder is deleted, by the refresh before the load or by Prepare after it, and that delete finds the save.

Not covered:

- **A mod that is a folder keeps its file as it is**: whether the game wrote into it cannot be told. While the player has no
  file of that number it is read as before, and the first save makes it the player's own. When the player has one, that is what
  the game shows, and progress that 0.2.1 wrote is still in the mod's folder: each load names both files in one line if they
  differ. When such a mod is removed or replaced, its save goes to `save-trash/`; a trim leaves it.
- The copies of a mod that is off are looked at when it is on again, or when they are deleted.
- With "Clear it after updates" off and Prepare off or stopped, progress whose entry a changed archive has lost comes back at the
  Play after, when the old folder is deleted.
- An archive replaced outside the launcher by one with another save inside: the untouched old copy cannot be told from
  progress, and comes to the player's saves too. So does one in a folder that 0.2.1 set aside, whose name does not say which mod
  it is from.
- `ff7input.cfg` and `ff7sound.cfg`: a mod may mean to replace those.

Tests: `test_save_*` in `tests/mods/test_mods.cpp` (with Horizon's rule that a rename replaces nothing),
`tests/launcher/test_mod_saves.cpp`, `*_beside_a_rescue` in `tests/launcher/test_saves.cpp`, `check_save` in `tests/hle/test_paths.c`.

#### Files read in place (0.2.2)

A small file costs several times less in one read from its archive than as a file of its own in a big folder of the card
(chibi field models on the Switch 1: 1.5 ms and 10.5 ms). So where the `iro:` device exists (`src/mods/iro_device.hpp`), a mod's
stored entry opens as `iro:/<its cache folder>/<entry>`, and nothing of it is in the mod cache. The mod overlay decides per
entry (`start_in_place`, `entry_path`), and these are still unpacked:

- compressed entries;
- what the game may write. An open for writing, a delete or a rename asks through `hle_host_path_write`
  (`patches/pcrecomp/nx-0016` for the game's own `CreateFileA`) and gets the copy; every later open in that run gets it too, so the game
  reads back what it wrote. Saves and the game's settings (`*.ff7`, `*.cfg`, and everything below `save/`) are always copies: what is
  written into those stays over the runs (into a mod's save file nothing is, see "The player's saves"). What is written into any other file of a mod is read back in that run only: from the
  next start the archive's file is read again, and the next Play deletes the changed copy ("The old copies" below);
- names the device refuses, an archive that cannot be opened a second time, and the launcher's own small cache.

One line at load says how many archives and files (`[mods] read in place: ...`), and one more for each archive that is not,
or that has stored files the device refuses (their number and the first name), with the reason. Prepare plans only what is
unpacked and says how many are not (`(<n> more read in place)`); with nothing to unpack its line ends in `nothing to unpack:
no size read, no folder listed`. Copies an earlier version made are not used any more (`ff7_mods_copy_unused`), and Play
deletes them; an earlier version put back unpacks them again.

**The old copies** (`CacheRefresh::remove_unused_copies`). Up to 0.2.1 every file of an `.iro` was unpacked, so after the update most of the mod
cache is dead weight (about 12 GB and 48,000 files for 15 mods). Play deletes it after Prepare, with the mods still loaded, paced and at the
background file priority as the other deletes. The dialog says "Removing old mod files: 12,000 of 48,000"; B or the exit stops it
at the next file, the game starts, and the next Play goes on. It also runs with "Prepare mods before playing" off (the mods are then loaded for it,
only while a folder is not done). Not with `FF7_MODS_DIRECT=0`, no mod on, "Clear it when the game closes", or after Skip.

- What goes: files that `ff7_mods_copy_unused` names, in the cache folders of the mods that are on, and the subfolders left empty. Compressed files' copies,
  `*.ff7`, `*.cfg`, files that are no entry's, links and other mods' folders stay. A folder's `.ff7r-prepared` goes before its first copy: 0.2.1, put back,
  would take the folder for whole and unpack during play.
- A folder that is done is written to `modcache/.ff7r-cleared` (a line with the archive's size and date, and the folder's name) and not listed again while the
  archive is the same. The overlay deletes that file before a copy can come back: at a load with `FF7_MODS_DIRECT=0`, without the device, or with an
  archive the device does not take, and at an open for writing of a file read in place. 0.2.1 deletes it too: its load removes every name in `modcache/` that is
  no mod's (in the game on a thread of its own, so a run closed within its first moments can leave it). Then every folder is looked at again.
- A folder without a stamp ("not trusted" at every load) is deleted when nothing but its `.ff7r-*` files is left in it; the next load makes and stamps it. With a file left it
  stays as it is, not trusted.
- Log: `launcher: old mod files: <n> folder(s) looked at, <n> of <n> file(s) removed (<n> bytes) in <ms> ms[, stopped: the next Play goes on]`, after the
  paced delete's own lines.
- `env.txt` is read at each start, by the launcher and by the game. Play reads `FF7_MODS_DIRECT` from it again, so a line changed while the launcher is open
  counts for Prepare and this delete as it does for the game.

**Save states** (`files_ok` and `apply` in `src/host/ff7_savestate.c`; docs/SAVESTATES.md, "Loading"). A state names the
files that the game's own `CreateFileA` has open by their host path, so one saved with a mod's file open holds `iro:/...` or
a path in `modcache/`. The load asks `ff7_mods_path_now` for what opens that file now: a state loads with `FF7_MODS_DIRECT`
changed since, and with its copies deleted. The check asks first, so a missing copy is unpacked before anything of the
running game is touched. An `iro:` file whose mod is off, removed or without that file refuses the state: "it uses a file of
the mod "<archive>", which is off, gone or changed (or the SD card is full)"; with "..., whose path is too long as a copy on
the SD card" when that is why (a state holds a path in 512 bytes; only where the file has to be a copy now, as with
`FF7_MODS_DIRECT=0`). A state that names a copy is not refused for that: it opens the copy if it is still there, as in 0.2.1.
In an archive replaced by another version the place in the file stays as saved; past the file's end the game reads nothing.
FFNx's list of its open files has the game's names, not the mods', so it needed no change. Tests: `ff7_savestate_files_test`
(`tests/headless/`, the `savestate_files` step of `nx_check --full`): it saves and loads over new processes, with the
device's operations behind the Mac's `fopen`.

A file read in place has the archive's date less its place in the archive's list, in seconds: FFNx keeps decoded pictures by
name, size and date, and a Conditional folder can put another file of the same size under one name.

**The numbers.** Measured before the change by a test program on the tester's Switch 1 and card (14 archives, 34 s, up to
some hundred files of each; no file differed from its archive's entry). Average for one small file, opened, read and closed:

| Mod | Size | Its copy, as the game reads it | From the archive, one read | From the archive, 64 KB a read |
|---|---|---|---|---|
| NinoStyle Chibi Field Models (20,450 files) | 12-17 KB | 10.5 ms | 1.5 ms | 1.6 ms |
| NinoStyle Battle Models | 9-20 KB | 5.4 ms | 1.5 ms | 1.6 ms |
| Cosmos Gaia | 61 KB | 4.5 ms | 2.5 ms | 2.7 ms |
| Echo-S (4.3 GB) | 130-143 KB | 7.3 ms | 4.8 ms | 5.4 ms |
| SYW Unified Spells | 330 KB | 9.3 ms | 6.1 ms | 10.2 ms |
| Avalanche Arisen Battle Scenes | 350-370 KB | 9.8 ms | 6.1 ms | 10.1 ms |

For the smallest files the gain is mostly the open, which takes 7.5 of the copy's 10.5 ms in the folder with thousands of
files. In 64 KB pieces a file of some hundred KB gains nothing, so the device fetches an entry of up to 1 MB whole at its
first read. The columns are different samples of a mod's files: small differences between them mean nothing.

On the tester's Switch 1 with 15 mods (2026-12-27, `FF7_PERF=1`, the longest frame of a load; "before" is one visit each, on
earlier builds): entering Kalm 8.1 s before, 3.0 to 3.3 s now (five visits); loading a save on the map 6.9 s, now 4.3 s;
Kalm to the map 1.5 s, now 1.1 s. The index of 13 archives with 58,298 files took 0.5 s at the start of the game. Deleting the
old copies once took 6.5 minutes (41,140 files, 11.6 GB). Other fields and the Switch 2 have not been measured. To measure:
`FF7_PERF=1` and two runs of the same places, `FF7_MODS_DIRECT=0` and `1`. (The run with `0` unpacks the mods again; the next
Play with `1` deletes those copies.) What to compare:

- `io open ... reads ...` in the frame log's window lines and `fopen`, `reads` in the hitch lines: the game thread's own
  calls, with the wait for the card, for a copy and a file in place alike. This is the fair comparison.
- The card line: a copy's calls are among a thread's calls. A file in place is only in `mods in place`: its opens (none asks
  the card), and the device's requests, bytes and time, added up over the threads. So no read is in the card line twice, but
  the two parts are not the same measure: one counts calls, the other requests. What the game thread waited for of the time
  in `mods in place` is in its `reads` too: do not add them.
- The files named in the hitch lines: `iro:/<mod>/<file>` in place, `modcache/<mod>/<file>` a copy.

#### The mod cache's size in Settings, and the other walks (final review, fix E)

With seven large mods unpacked, moving down the launcher's Settings froze a Switch 1 for over 10 seconds, HOME and the lock
button too. The likely cause, by the code and the two stops above (not proven on a console yet): the page counted the mod
cache's size with one `lstat` per file, tens of thousands with no gap and at the normal file priority, and each time the page
was opened again one more count started beside the first. Now:

- **No lookup per file.** `list_entries` (fsutil.cpp) gives each entry's type and size from the folder's listing: on the
  Switch `fsDirRead`, 32 entries a request, whose entries have both; elsewhere one `lstat` each.
- **Paced, at the background file priority,** with Prepare's own `PaceGate` and `BackgroundFsPriority` (`src/mods/fs_priority.hpp`).
- **One count at a time** (`cache_count.hpp`). It goes on when the page is left, and the next page takes its result. It stops
  at its next file for the exit, for Play (which never waits for it) and for a clear or a removed mod's delete.
- **The total is kept** and shown at once until something changes the cache (`CacheRefresh::changes`: every delete and move,
  and each load of the menu sounds; Play drops it). Pressing the row counts again.
- One line per count in nx.log: `launcher: mod cache counted: N files, N folders, N bytes in N ms (N ms of it paused)`, with
  ` in part, stopped` after `counted` when it was, and the number of folders that could not be read, if any.

The other walks that can meet thousands of files work the same way: the trimmer's list of a folder mod (and its deletes are
paced), the search of an unpacked download for its `.iro` or `mod.xml`, the SD browser, `remove_tree`. The size limit's scan
(`scan_cache_tree`, only with a limit set) needs each file's time, which a listing does not have: still one lookup per file,
now paced and at the background priority, in the game as well. In Play it stops at its next file for B and the exit, and then deletes
nothing (its count is a part). A folder that cannot be read to its end is logged, at most one line every 10 s; a count with one is
shown but not kept, so the next visit counts again.

#### Prepare yields to the console (Task 16)

Q-S1c-8 boot 0 ran Prepare's 3 worker threads on a console for the first time (Switch 1, card v7). As "Unpacking mods:
0 of 4.2 GB" came up the launcher's clock stopped, and HOME, ping and FTP stopped with it; after 15 minutes the tester
powered off. It had not hung: the card's file times show the workers kept writing all along (Echo-S's battle voices,
then its movies, until a minute before the power-off), so three streams of file requests with no gap between them
starved the whole console's file system service, as the unpaced 22 GB delete of boot 1 had. What a thread could gain was
small anyway: one thread's extraction in boot 1 was 84% file work (read 7%, write 45%, file operations 31%) and 16%
unpacking (of 3468 s), and the card answers one request at a time, so more threads save at most the 16%. So:

- **One thread by default** on both consoles (`kPrepareThreadsDefault`, mods.cpp; the Switch 2 never ran the pool on
  hardware either). `FF7_PREPARE_THREADS` (1..4) stays for the console's A/B.
- **Background file priority.** On the console every thread that extracts sends its file requests at
  `FsPriority_Background` (libnx `fsSetPriority`): the caller's thread from its first file operation (the fast path's
  marker reads) to Prepare's return, each worker for its life. libnx keeps the priority per thread (a thread-local, `g_fsPriority` in fs.o, sent with every fsp-srv command
  of that thread), so the launcher's other threads (its screen, its logging) keep the normal priority. libnx has no
  getter; Prepare restores `FsPriority_Normal`, libnx's initial value, on every way out (nothing else sets it). One
  line per run: `[mods] prepare: file priority: background` (or, before system 5.0.0, why it is not set).
- **Paced file work.** One gate for the whole run (`PaceGate`, `src/mods/pace_gate.hpp`, the same 20 ms on / 5 ms off as
  the paced deletes; the constants have one definition there): once file operations have been in flight (any thread's)
  for 20 ms of wall time, none starts until 5 ms have passed with none in flight. A gap of 5 ms that comes by itself
  (an entry's unpacking) counts as the pause, and unpacking itself is never held back; the gate's lock is never held
  across a file operation, and a stop or a cancel releases every waiter. It covers the fast path's marker reads, the
  plan (the stamps, each 64 KB block of LZMA heads, the markers, each step of each folder's listing: Q-S1c-8 boot 0b's
  plan took 32 s, 16,474 heads in 10,314 reads and 1,752 folders listed, and the clock hitched several times during
  "Checking mods"), and the extraction (each archive handle's open and close, each read, create, write, flush, close,
  removal, rename, folder made, free-space check). The plan line ends `, paused <ms> ms` (the plan's pauses), the
  summary's `paused <ms> ms` is the extraction's. `FF7_PREPARE_PACE` is a measurement knob: 1 (the default) paced, 0 not
  (both the plan and the extraction); one line per run that is not the fast path.
- Not paced: a stale folder's removal keeps its own pace (`RemovePace`, the same numbers); the size limit's evictions
  during a run (only with a limit set).

Whether more threads come back as a default is the console's to say (Q-S1c-8): only if 3 threads with the priority and
the pace keep the clock and ping alive and beat 1 thread by over 10%.

Q-S1c-8c (card v8, 0.1.0-132-g2baa93a, Switch 1 handheld; each boot set aside Avalanche, SYW Battle and Echo-S's
battle voices, so each unpacked the same 1,806 files, 365.7 MB, of 43,013 planned). The clock kept ticking and the
console kept answering ping in every boot (longest silence 6 s, boot 5; 3-4 s otherwise), the text wrapped, and a last
Play took the fast path (287 ms, "unchanged since the last run"):

| Boot | Knob | Plan | Prepare | Extraction | write / create / close / rename | paused |
|---|---|---|---|---|---|---|
| 1 | defaults | 39.7 s | 163.5 s | 123.2 s | 70.5 / 8.7 / 8.1 / 12.3 s | 14.2 s |
| 2 | THREADS=3 | 39.2 s | 190.8 s | 151.1 s | 147.2 / 82.9 / 9.6 / 64.0 s (thread sums) | 10.8 s |
| 3 | PACE=0 | 31.1 s | 161.2 s | 129.6 s | 83.7 / 9.8 / 11.1 / 14.9 s | 0 |
| 4 | RENAME=0 | 39.2 s | 168.2 s | 128.5 s | 78.5 / 12.2 / 14.2 / 0 s | 14.0 s |
| 5 | defaults | - | 236.4 s | - | (detail lost: the last Play rotated the log out) | - |

So the defaults stay. Three threads are 17% slower than one (the card serves one request at a time, and the threads'
creates and renames wait on each other), and no longer freeze the console. The pace costs about 9 s of the plan and
nothing measurable in the extraction (boot 3's was slower, within run-to-run spread). Writing straight to the name
saves nothing (create and close absorb the rename's time) and gives up the safety. Echo-S's 1,221 small voice files take
48 s for 60 MB against Avalanche's 302 MB in 74 s: the cost per file, not per byte. Boot 5 ran 45% slower than boot 1
with the same knobs (its estimate climbed from 5 to 10 minutes before falling); the card had taken five 366 MB copies
by then and minutes of steady writes, and without the detail lines the cause is open. The estimate falls faster than
real time while the small files are behind it (their rate fills the 30 s window); the tester found that acceptable.

The Play dialog's text (Task 15's `setWidth(DIALOG_WIDTH)` did not make it wrap on the console). The box did give the
labels the dialog's width (yoga lays them out at 660 px, and borealis' Label measure then wraps them); what cut them off
was borealis' marquee. A Label's `autoAnimate` is on by default, and when a focusable box takes the focus its labels are
told to animate (`Box::onFocusGained` -> `Label::onParentFocusGained` -> `setAnimated(true)`), which a label refuses
only when it already wraps. Play's dialog box takes the focus (so the page under it keeps none) while its lines are
still "Preparing" and "", so both were marked animated; once a long text was set, each layout restarted the label's
scroll (`startScrollTimer`), which marks it animating at once, and `draw()` takes its animating branch before the
wrapping one: one line, cut at the label's edge, from the text's first layout. The scroll timer (1.5 s) only delays the
sideways scrolling, which a line left with no new layout for 1.5 s would then start (a run that froze the UI hid it).
`text_dialog`'s labels never got there: they already wrapped when their frame took the focus. Now the progress
dialogs (Play's, the trim's) build their lines with `ui::dialog_line` (autoAnimate off before the dialog opens, set left)
in `ui::dialog_lines_box` (the dialog's width, the launcher's 30-px dialog sides). Neither a fixed width per label nor an
`invalidate()` after `setText` was needed: both were there already. File and line references are in ui_util.hpp.

Installs from before stamps (every nx-v0.1.x release): their mod cache has no `.ff7r-stamp` in any folder. Before Task
15 the first Play after the update cleared it whole; now the update keeps it, the load trusts none of its folders, and
Prepare (Switch 1's default, Everything that fits) empties each folder, paced and shown, and unpacks it again: the same
work as before, once, in Prepare's dialog. Adopting such a folder instead (stamping it when its files match the archive
by size) was considered and not done: a mod updated under the same file name can change a texture without changing its
size (a DDS of the same size and format), so a size match does not prove the files are this copy's, and the trusted
folder would then serve the old texture for good. Reading every file to compare would cost about what unpacking does.

Heavy-mod result (Q-S1c-5, six mods, 21 GB, 54 minutes the first time): extracts in the game 0, field hitches 58 to 22,
battle hitches 72 to 32 compared with a 2 GB budget. Field transitions are still about 0.5-0.65 s with heavy mods.
Tasks 12 and 13 have landed since (Prepare's speed and fair order across mods, and "Everything that fits" as Switch 1's
default; Q-S1c-8 measures them), and Task 14 added the battle clock above for slow frames inside battles. The levers
still open for the stops themselves:
- the failed opens into `direct/menu` and `direct/char` on field entry (about 80-160 ms), which `FF7_PROBE_SKIP` keeps
  because a mod may supply files there;
- mod texture loads on field entry (about 270-365 ms);
- battle entry's time that no timer accounts for yet.

## The builder's window (0.3.0)

The design, what the player sees and why: `docs/superpowers/specs/2026-12-29-nx-setup-gui-design.md`. What a later
change must not lose:

- **Two programs, one Python.** `ff7-recomp-nx` (the window, `builder/ff7nx_window.py`) starts `ff7nx-builder` as its own
  process (`frozen.builder_cmd`), so there is one build path. On Windows and Linux the zip's folder holds the window's
  program, `README.md` and `files/` (the builder's program, what both load, `llvm/`, `kit/`, licences); on macOS both
  programs are in `ff7-recomp-nx.app/Contents/MacOS` and `llvm/`, `kit/` and the texts in `Contents/Resources`.
  `frozen.app_dir()` is `files/` or `Contents/Resources` for both, and nothing is written there. The app is signed as a
  whole, so `make_package.py` takes `--assemble`, then the signing, then `--zip-app`.
- **Qt is filtered** (`tools/release/qt_parts.py`): PyInstaller takes every plugin of a kind, and with them QtPdf,
  QtNetwork, QtSvg and QtQuick. Linux's system libraries (GTK, glib, X11, fontconfig) stay the player's own: an older
  copy in the package would break them. A new Qt version needs the lists made again (`docs/RELEASING.md`).
- **Other programs get their environment back** (`frozen.system_env`, frozen on Linux): PyInstaller puts the app's
  libraries in `LD_LIBRARY_PATH` and its Qt in `QT_PLUGIN_PATH` and `QML2_IMPORT_PATH`, which would break `xdg-open` and
  what it starts. The two for Qt go on every system once the QApplication stands (`frozen.forget_qt_paths`). The
  builder is started with `PYINSTALLER_RESET_ENVIRONMENT`: it is a program of its own, not a worker of the window.
- **The window reads only `--progress`'s event lines** (`ff7nx/events.py`, `docs/BUILDER.md`), never the log's wording.
  The end event is always last, whichever way the builder ends.
- **Stopping** (`ff7nx/runner.py`, `events.py`): the builder's stdin stays open, and its end stops the build, so a window
  that dies takes the build with it. Stop sends SIGINT to the build's process group (Windows has none without a console:
  stdin is closed), and after 5 s the group, or on Windows the job object, is killed. Without a window a builder that
  hangs kills its own group after 15 s (`events.HUNG`), but only when it leads its session: a command line's group is
  not the builder's to kill. The builder's own children get no part of that pipe: on Windows one started while it is
  being read can hang.
- **The window has no console on Windows,** so its `--self-test FILE` writes its PASS and FAIL lines to a file;
  `tools/release/window_check.sh` gives it a time limit, since a message box would wait for a click.

## Release 0.3.1 (2026-12-30)

- **Published** 2026-12-30 as `nx-v0.3.1` (annotated, on 000b696), no candidate: story movies at normal speed with the speed booster on (issue 2), and very large mod archives (issue 1).
- `nx_check.sh --full`: 66 of 68 steps passed; `worldmap_mesh` and `worldmap_return_mesh` were skipped, as for 0.3.0.
- **Not run on a console before publishing.** The release notes say so for the large mods. What only a console can show there: the free memory that `ff7_un7z_free_memory` reports, which decides whether an archive
  is refused, and a big archive's speed on the card.
- **The release workflow's first run ended without the macOS package:** GitHub had no Mac free and gave the job up after 15 minutes. `gh run rerun <run> --failed` ran only what was missing.

## Release 0.3.0 (2026-12-30)

- **Published** 2026-12-30 as `nx-v0.3.0` (annotated, on 6f06308, the commit of `nx-v0.3.0-rc1`): the builder's window (above), safer and shorter transfers over Wi-Fi. The tests: `docs/NX_CONSOLE_QUEUE.md`.
- The kits hold the same files as the candidate's but for the version's own (`VERSION`, `NACP_VERSION`, `nacp.json`, the `.nacp`, the manifest) and `link/runtime.o`, which holds the version text.
- `nx_check.sh --full`: 65 of 67 steps passed. `worldmap_mesh` and `worldmap_return_mesh` were skipped: the mod with a world mesh that they need was no longer on the Mac.
- **What the console test found** (Q-GUI-1), both there since before the window: the FTP app on Switch 1 stopped answering after some quick listings (the `ftp:` lines), and every update since 0.1.0 replaced the
  game's own button settings, `ff7input.cfg`.

## Release 0.2.2 (2026-12-29)

- **Published** 2026-12-29 as `nx-v0.2.2` (annotated, on 9193b07), no candidate: mod files read in place, the player's saves kept apart from the mods', handheld battles on Switch 1 at 1280x720 in RGB10A2.
  The console tests: `docs/NX_CONSOLE_QUEUE.md`.
- **What went wrong on the way:**
  - The last test failed: an `.iro` mod that was on could not be updated, nor removed or trimmed, in any release since 0.1.0. **Horizon neither renames nor deletes a file that is open anywhere in the
    program** (fs result 0xE02), where a Mac does both without a word. Two places in the launcher (the menu sounds' load and the conflict check) loaded the mod overlay and never unloaded it, so every
    enabled archive stayed open. Whoever loads the overlay now unloads it before letting go of its mutex (`ModOverlay`, `src/launcher/core/mod_info.hpp`), and an update waits for a reader. The tag was
    moved to the fix and the draft's files replaced: possible only because nothing was published yet.
  - Two of the full check's steps failed on a busy Mac and passed when repeated. Both were the checks' own, fixed after the release. `m3_hotkeys`: the Mac stopped the program for 77 ms while the test
    imitated a worn stick's bounce, so the bounce came late enough to be a click of its own. `movie_files`: quickboot said "in the field" 6 s into it, with the opening open but not yet started; it now
    waits for the opening and skips it.
  - GitHub had no free Mac again: the package job started on the second run, the signing job on the fifth.

## Release 0.2.1 (2026-12-26)

- **Published** 2026-12-26 as `nx-v0.2.1` (annotated, on 9d54698), no candidate: upstream's changes 2.0.40 to 2.0.74 (`docs/UPSTREAM_SYNC.md`). The console test: `docs/NX_CONSOLE_QUEUE.md`.
- **What went wrong on the way:**
  - The first console build crashed at Play on both tries. The launcher (`TOML_EXCEPTIONS 0`) and FFNx (exceptions on) both
    compile toml++, its class `utf8_reader` has another vtable in each, and the linker kept one for both. `game_install.cpp`
    now gives its copy a namespace of its own. Any header-only library built with two sets of options in one program can do
    this. Since 0.2.2 no kit is made of such a program: `tools/nx/make_runtime_block.py` compares the sizes of each class's
    vtable over the objects of its link (`tools/nx/vtable_sizes.py`; a class whose data members alone differ is not found).
  - `test_mods` failed once in `nx_check.sh --full`: on a Mac whose 1 ms sleeps last 70 to 110 ms, 300 ms held only two of the pause test's three pauses. The test now waits for the third.
  - GitHub had no free Mac again: six reruns (`gh run rerun <run> --failed`), five for the package job and one for the signing job.

## Release 0.2.0 (2026-12-25)

- **Published** 2026-12-25 as `nx-v0.2.0` (annotated, on 99e74aa, rc1's commit): the first release with Switch 1. 0.1.1 was tagged and never published; its fixes are in 0.2.0. The console tests: Q-REL-6.
- **Assets:** as for 0.1.0, with a kit for each console in every package.
- **What went wrong on the way:** a job for macOS that fails after exactly 15 minutes ("not acquired by Runner") never started: GitHub had no free machine. `gh run rerun <run> --failed` cures it (twice needed).
  The first CI run on `nx` failed on Windows only: a test wrote a file that it still held open.

## Release 0.1.0 (2026-12-16)

- **Published** 2026-12-16 as `nx-v0.1.0` (annotated, on dc2d06e, rc2's commit), the repository made public the same
  day. Candidates: rc1 (9c31866: console checks Q-REL-2/3 and Zak's Windows run Q-REL-4) and rc2 (dc2d06e: the five
  late fixes B11-B13, E3 (nx-0018), L14, Q-REL-5). Their draft releases were deleted after the release; their tags
  stay.
- **Assets:** the Windows, macOS and Linux packages, `kit-switch2-0.1.0.zip`, the third-party sources archive
  (FFNx 0adf0b32, Highly Experimental 8a045a86, borealis 6bd27895, FFmpeg n9.0.2) and `SHA256SUMS.txt`. Release run
  49822508122: self-test 6/6 on all three, macOS minos 14.0.
- **The macOS package is signed and notarized** (`release.yml`'s macos-sign job, the maintainer's Developer ID;
  `docs/RELEASING.md` lists the secrets). Found on Zak's Mac: a notarized bare command-line tool is accepted when
  started from Terminal (Gatekeeper's primary-signature check), but a Finder double-click goes through the app check,
  which rejects any non-`.app` ("does not seem to be an app") with "Apple could not verify…", until Open Anyway in
  Privacy & Security. Unsigned, the bundled Python.framework was refused outright ("is damaged"). README step 5 starts
  it from Terminal. A double-click with no prompt would need a signed `.app` (or a signed installer package).
- **Tracked after the release:** GitHub issues #1 (large-mod install limits) and #2 (movies choppy with the speed
  booster); every other minor in `docs/release/minors-to-track.md` was dropped unless someone reports it. The README's
  known issues stand, including the rare 2168-0002 crash at start (Q-M4b-1). Roadmap: Switch 1 support, then a setup
  GUI.

## Music under a music mod's other option (release, nx-0017)

Found on the console (2026-12-15): "[Tsunamods] Arranged Soundtrack" with its option on **Original** gave no music at all.
Its mod.xml turns its `Music` folder on only for `TSM Arranged = 1`, but its `<FFNxConfig>` (`use_external_music = true`,
`external_music_path = music/vgmstream`) is written to FFNx.toml whatever the option says (the launcher's
`write_ffnx_toml`: the block has no condition). On PC, `music/vgmstream` in the game folder holds the 1998 soundtrack; the 2026 rerelease has no such folder,
so every track was missing.

How the game's own music plays: on the rerelease (af3dn.p) FFNx forces `use_external_music = true` whatever FFNx.toml
says, and an empty `external_music_path` becomes `data/music_ogg` (common.cpp), the game's 94 tracks, played through
vgmstream. A mod's Music folder reaches FFNx through the mod overlay: `fileExists` is `stat`, which goes through the
game's path mapping and the active mods (`ffnx_stat`, ffnx_prelude.h), so `<game>/music/vgmstream/aseri.ogg` is the
mod's `Music/vgmstream/aseri.ogg` while that folder is active.

Fix (`patches/ffnx/nx-0017-music-game-copy-fallback`, logic in `src/ffnx_port/include/ff7r_music.h`, tested by
`tests/ffnx_port/test_music.cpp` in `tools/test_ffnx_abi.sh`): `NxAudioEngine::getFilenameFullPath` for music looks under
`external_music_path` as before (each `external_music_ext`, first found wins: nothing changes when the file is
there), then tries the same name in `data/music_ogg` (the same extensions, then `ogg`). That also covers music mods that
replace only some tracks. No second try when `external_music_path` is `data/music_ogg` already. Log lines, once per
track (a fixed table at namespace scope, constant-initialised and trivially destructible), in FFNx.log (INFO) and
ff7.log (`[ffnx] ` prefix):
- `music: <name> not in music/vgmstream, playing the game's data/music_ogg copy`;
- `music: <name> is in neither music/vgmstream nor the game's data/music_ogg: no music for it`, only for the name the
  game asked for (play_music's last try; FFNx's own variants, `field_<map>`, `bat_<id>` and the like, are expected to
  be missing and are not logged).
Console check: Q-REL-3.

## M4a: engine kit, builder v1, relaunch (milestone notes)

Plan `docs/superpowers/plans/2026-12-03-nx-m4a-kit-builder.md` (rulings M4a-R1..R17).

**Delivered, by task** (`git log --oneline 2f10c8f..HEAD`):

1. Spec edits: §6.4 revised (one NRO, a new process for each), §6.5 builder v1, the M4a/M4b rows (`518584d`,
   `56fabf8`).
2. One NRO, two modes: `--launcher`/`--play` relaunch through `envSetNextLoad`, the stub launcher, Quit to launcher
   and Quit to hbmenu, `FF7NX_RELAUNCH` (`86817c1`; "Modes and relaunch" below).
3. TLS spike: route 1 (PL1 switch-curl over libnx `ssl`) chosen, route 2 removed (`63d7709`..`0043fce`; "TLS (M4a)").
4. The FFNx manifest refresh on the Mac headless runner, variant-aware compare (`440ba96`, `513960f`; "FFNx patch
   manifests").
5. Upstream sync `617385b..5e7234a` (2.0.11-2.0.21): engine picked, launcher items listed for M4b, librashader
   skipped; manifests refreshed and the game re-lifted (`3d55745`..`f35953b`; `docs/UPSTREAM_SYNC.md`).
6. The engine kit: packer and the no-game-bytes gate (`8a074c3`); the repo root mapped out of the kit's objects and
   the gate's machine-path check (`819049d`; "Engine kit" below).
7. Android removal: the repo is Switch-only (`1313392`).
8. Builder inputs: the FF7 folder check (Steam 1.02 only) and the toolchain check (`a9b174e`).
9. Staging and FTP shared by the builder and the dev tools; seed-only files in `sd-seed/`; `--copy` (`0954e01`,
   `b7213e7`).
10. Builder v1 CLI and its end-to-end check (`799444f`, `aca023d`; "Builder v1").
11. This gate: the deferred minors of Tasks 2-10 (`0edec95`, `6e270ba`), these notes and Q-M4a-4.

**Modes and relaunch (Task 2, M4a-R1..R3).** One NRO, two processes; `nx_main.c` picks the mode from argv
(`nx_mode_from_args`, `nx_pure.c`, Mac-tested):
- `--play`: the game (M3's flow: stdio to `ff7.log`, the game files check, the game thread).
- `--launcher`, or no argument: the launcher, `nx_launcher_run()` on the main thread. Until M4b it is the stub
  (`nx_stub_launcher.c`): a libnx console screen with the kit's version, "A Play" and "+ Exit". Play is refused while
  a game file is missing, so the game's fatal and the launcher can't loop into each other.
- An unknown argument counts as none, and the mode line names it.
- The next load is set on the main thread at the way out (`nx_exit.c`): `logs/nextload.txt` first (the tick and the
  target), then `envSetNextLoad(self, "\"<self>\" --play|--launcher")`. Play asks for `--play`; the game's exit
  with no request, and the quick menu's Quit to launcher, ask for `--launcher`; Quit to hbmenu and the stub's Exit set
  none. A next load that can't be set removes the file again and the exit goes to hbmenu (logged).
- `self` is `argv[0]` when it is an `sdmc:/` `.nro` path that fits the loader's buffer, else `NX_NRO_PATH`
  (`sdmc:/switch/ff7-recomp-nx/ff7-recomp-nx.nro`); the log says which, and why.
- Every start reads and deletes `logs/nextload.txt`, in either mode, and logs the relaunch's time.
- **`FF7NX_RELAUNCH=0`** (env.txt) restores M3: a start with no argument runs the game, and no next load is ever
  set. Default on. Logged: `nx: relaunch off (FF7NX_RELAUNCH=0): no next load; a start with no arguments runs the
  game`.
- nx.log, each launch: `nx: argv: [0] <path> [1] --play`, `nx: mode game|launcher (<why>)`, `nx: self path for a
  next load: <path> (<why>)`, `nx: relaunched in N ms (next load: play|launcher)`; at the exit `nx: exit target
  requested: <name>` and `nx: next load: envSetNextLoad("<self>", "<argv>") rc 0x0`, or `nx: exit to hbmenu: ...`.
- Console: Q-M4a-1 (2026-12-03) relaunched in about 3.7 s both ways; spec §9 risk 5 is retired.

**Engine kit (Task 6, M4a-R7/R8/R12).** `bash tools/nx/build_kit.sh [--allow-dirty]` builds the game NRO's engine
without the lift (`-DFF7NX_KIT=ON`) in `build/nx-kit` and packs `build/kit/kit-switch2-<VERSION>.zip`
(`tools/nx/make_kit.py`; the layout is `builder/ff7nx/kitformat.py`'s). `tools/nx/kit_gate.py` checks the tree
before the zip is written:
- no game bytes: no `recomp_*` member, no defined `sub_XXXXXXXX` symbol, no `ff7_en*` file;
- **no build-machine paths** (`819049d`): a file holding the packer's repo root or `$HOME` (as given and resolved;
  a `.gz` is read unpacked) is refused. The kit build maps the repo root to `ff7recomp` with
  `-ffile-prefix-map`/`-fmacro-prefix-map` (`tools/env.sh` `FF7_PREFIX_MAP`, passed as `FF7NX_PREFIX_MAP` to every
  target of the configure; empty = off, logged). The 54 paths the first kit held were all `__FILE__` strings under
  the repo root (libffnx 30, libbgfx 10, libbx 9, libbimg_decode 3, libbimg 2); none named devkitPro, FFmpeg or
  another folder, so nothing else needs a map. `make_kit.py` drops the map from `compile.args` (logged: the guest
  compile is the player's).
- The NRO icon is `docs/images/icon.svg` made a JPEG by `sips` (`tools/nx/kit_icon.sh`). Without it the kit build
  stops; `FF7NX_KIT_DEFAULT_ICON=1` ships libounce's default icon instead (logged).
- `make_kit.py`'s errors are one line, exit 1, and the half-made `<name>.tmp.d` and `.tmp` zip are removed.

**Mac results** (before the gate's 11b run):
- `tools/nx/builder_e2e.sh`: PASS (Task 10). Run 1 2357 s (lift, 836-source compile, link), run 2 26 s (everything
  reused), the same `.text sha256` both runs, and the lift equal to the in-tree `generated/recomp`.
- `tools/lift_local.sh` now passes the manifests in byte (C) order, as the builder does; en_US collation had put
  `l1_ar2` before `l1` (7 lift files reordered, re-lifted in tree).
- `nx_check --fast`: all steps pass on `6e270ba` (the commits after it, to `c26be7e`, are docs only).

**Mac results, the gate's run** (Task 11 Step 3, 2026-12-04, on `c26be7e` with a clean tree):
- `bash tools/nx_check.sh --full`: **all 28 steps passed** in 3 h 27 min (12451 s; caps.sh's 3 jobs at background
  QoS). The long steps: switch2_game 2649 s, switch2_core 2504 s, builder_e2e 2306 s, build_headless_mac 1504 s,
  build_headless_mac_ffnx 1500 s, kit 1033 s; everything else under 4 minutes.
- builder_e2e on the clean kit: run 1 2234 s (836 compiled), run 2 29 s (836 reused), the same `.text sha256`, the
  lift equal to the in-tree lift (837 files).
- **The exit-test kit:** `build/kit/kit-switch2-v2.0.10-174-gc26be7e.zip`, VERSION `v2.0.10-174-gc26be7e` (NACP
  `c26be7e`, no `-dirty`), 18380870 bytes (17.5 MB; 87.2 MB unpacked, 33 rt files), sha256
  `d9b954f6c91218310b368c9b450956429d1460e56f44c2b90f2e51da8253e94b`. It is the zip `--full`'s kit step made: the
  tree was clean, so its `--allow-dirty` was never used (make_kit reads it only for a `-dirty` VERSION) and the
  build is the one `bash tools/nx/build_kit.sh` makes; it was not rebuilt.
- **Gate:** `gate: PASS (28 archives, 0 recomp_ members, 0 sub_ symbols)`, with the repo root and `$HOME` as the
  refused paths: the first real proof of the home-path strip (11a).
- **Privacy scan** (`strings -a` over all 164 unpacked files, `catalog.json.gz` unpacked too): `/Volumes/` 0,
  `/Users/` 0, `$HOME` (as text and as its value) 0, the user name 0 case-sensitive. One case-insensitive match, in
  `rt/libbimg_decode.a` (`image_decode.o`): the bytes `5a 61 6b 25 38` are aarch64 code across two instructions
  (the end of a `cneg`, then `strb w1, [x27, x5]`), not text. No build-store (`<store>`) paths. The mapped
  `ff7recomp/` paths are where the strip puts them (libffnx 30, libbgfx 10, libbx 9, libbimg_decode 3, libbimg 2).

**Console results:**
- Q-M4a-1 (2026-12-03, `v2.0.10-137-g86817c1`): passed; relaunches 3690-4184 ms, both quits clean, the boot-error
  path relaunches to the stub. HOME → Close on the stub is not seen by the stub (open item below).
- Q-M4a-2 (2026-12-03, `v2.0.10-142-g89e72c3`): route 1 chosen ("TLS (M4a)").
- **Q-M4a-3 (2026-12-04, `v2.0.10-161-gf35953b`): passed.** The synced engine with the Curved TV CRT filter on;
  Zak played the reactor escape at 1x: "smooth 60fps throughout". From nx.log:
  - field (mode 0): 9391 frames, 2.91% over 25 ms raw. 251 of those 273 are 66.7 ms frames, five consecutive 5 s
    windows with p50 66.7 ms: the escape's field movies at their source 15 fps. Leaving them out, about 0.25%;
    per-window p99 typically 16.9 ms, with isolated single hitches of 190-367 ms at transitions;
  - battle: 4730 frames, 0.17%, p99 median 16.9 ms;
  - menu: 777 frames, 0.77%, p99 median 19.2 ms.
  M3-R2 passes. Claude restored the card's `FFNx.toml` afterwards (CRT off again).
- **Ruling (M3-R2, 2026-12-04):** field movie frames (content rate, 66.7 ms at a movie's 15 fps) are left out of
  M3-R2's over-25 ms count: they are the movie's rate, not frame pacing.
- Q-M4a-4 (the exit test): **passed** 2026-12-04 on the re-run (kit `v2.0.10-180-g6c69616`). The first run (v2.0.10-174-gc26be7e)
  failed at Quit to hbmenu (below). Builder run 1b: lift and compile from the kit, 2017 files pushed, 0 seed files kept;
  run 2 (DEVKITPRO unset): 0 compiled, 0 uploaded, 3 seed files kept, and Zak saw 2x speed and the FPS counter (the
  player's edits survived). Relaunches 3721/3744/3728 ms. On the re-run: ff7.log `[savestate] load: the open movie
  (...opening.avi) was released first`, and a Quit to hbmenu during a movie `[ffnx] teardown: a movie was still open
  (...opening.avi): released`; both Quit to hbmenu exits `teardown done ...: 0 still running`, `all 14 thread(s) made
  have ended`, no `svcExitProcess`. The card's test edits were reverted afterwards.
- **Seen on the Q-M4a-4 re-run, not an M4a blocker (ruling 2026-12-04):** one launch of 7 ended in a system data abort
  (error 2168-0002) about 5 s in, during the first logo movie, just after its FFmpeg frame threads were made; the
  next launches were fine. Faults never reach `__libnx_exception_handler` on Switch 2, so there is no pc; `crash.txt`
  has only the error code. Queued as Q-M4b-1.

**The movie leak at a load (Q-M4a-4's failure, 2026-12-04).** Zak loaded a state during the opening FMV, played on and
chose Quit to hbmenu: the teardown found 3 threads still running (entry FFmpeg `frame_worker_thread`, made by
`ff_frame_thread_init` from `ff7_prepare_movie`), and the exit ended in `svcExitProcess` and the system's error
dialog.
- Cause: the movie player (FFNx `video/movies.cpp`: FFmpeg's demuxer and decoders, `thread_count` 3) is host state;
  the game knows of the movie only through its movie object in guest memory. States are saved with no movie playing,
  so a load during a movie leaves the loaded game with no movie (`global_movie_flag` 0) and a host decoder nobody
  releases. The teardown did not release movies either.
- Fix: `patches/ffnx/nx-0014-movie-open-query.patch` adds `ff7r_movie_open()` (the open movie's file, or none; the
  no-FFmpeg stub has the same). A save-state hook, `ffnx-movie` (`src/ffnx_port/savestate_ffnx.cpp`), releases the
  open movie before the load with the game's own release (`ff7_release_movie_objects`: `avcodec_free_context` joins
  the frame threads), logging `[savestate] load: the open movie (<file>) was released first (...)`. A state saved
  between a movie's prepare and its start loads with none open (logged; the movie ends when the game starts it).
  `ff7_ffnx_teardown` (`win32_compat.cpp`) releases any movie still open before FFNx's cleanup, logging
  `[ffnx] teardown: a movie was still open (<file>): released (...)`. That also covers Quit during a movie, which
  would have failed the same way.
- Mac tests (FFmpeg build only; the stub's movies end at their first frame): `bash tools/run_headless_mac.sh
  --ffmpeg --m3 savestate_movie` (a pair: run 1 saves in the field, run 2 presses New Game itself and loads during
  the opening) and `--ffmpeg --m3 movie_quit` (the teardown during the opening). Before the fix both failed with
  the movie still open (task threads 7 before and after the load); after it they pass (7 -> 4 after the load, 2
  after the teardown).
- No toggle: the release of an open movie at a load and at the teardown has no setting. It is a pure leak fix:
  what it releases is a host decoder that nothing owns once the load or the exit has left the game with no
  movie, so there is no behaviour of the old path a player could want back.

**A mod's movie never played (final test before 0.2.0, 2026-12-24).** On both consoles, since the first release:
`prepare_movie: couldn't open movie file: sdmc:/.../movies/OPENING.AVI`. FFmpeg takes what is before a path's first `:`
for a protocol, and knows none called `sdmc`; the game's own movies have a relative path and played. Fix
(`patches/ffnx/nx-0044`): the player hands FFmpeg `file:` and the host path; the log lines keep the plain path. Test:
`bash tools/run_headless_mac.sh --ffmpeg --m3 movie_files` (a folder called `sdmc:` in the run directory; a file named
in `FF7_TEST_MOVIES` can be any mod's). No other library here reads a scheme from a file path: vgmstream is built without
its FFmpeg decoder, SoLoud, openpsf and libpng open through stdio, and the launcher's curl gets web addresses only.

**A movie that cannot be opened costs only itself (the same test).** The screen stayed black after the missing opening:
its field's script waits for the movie's frame 20 before it takes the black away (`view`: MVIEF, IFSW, NFADE), and a movie
that has ended reads as frame 0, so it waited for good. Now such a movie reads as a skipped one
(upstream's #107: 30 polls that say "past the end"; only once the game has stopped it, since until then the game's
movie camera takes the frame, unchecked, as its place in the `.cam` file), and a looping one ends (the loop went round
for good, or crashed on the sound stream of the movie before): `patches/ffnx/nx-0045`, FFNx.log `movie: it could not be opened, so it counts as ended`.
Nothing changes for a movie that opens. Test: `--ffmpeg --m3 movie_damaged`. Not covered: a file that opens and then breaks
off early leaves a script waiting as before; and after a failed opening its music does not start (the game starts it at
the movie's frame 1760).

**Interfaces for M4b:**
- `nx_next nx_launcher_run(void)` (`src/nx/nx_launcher.h`): M4b's borealis launcher replaces
  `nx_stub_launcher.c` and keeps the contract: on the main thread (it pumps `appletMainLoop`), after
  `nx_startup_ex`; it returns `NX_NEXT_PLAY` (Play) or `NX_NEXT_NONE` (Exit, or the system asked the program to
  exit). `nx_main` hands the result to `nx_exit_request_next` and calls `exit(0)`.
- `void nx_exit_request_next(nx_next)` (atomic, logged) and `void ff7_platform_exit_to(int target)` (`ff7_boot.h`:
  `FF7_EXIT_TO_LAUNCHER` 1, `FF7_EXIT_TO_HBMENU` 2; the quick menu's two Quit rows). The arguments are `--launcher`
  and `--play`; `FF7NX_RELAUNCH=0` turns relaunching off.
- The kit's templates: `compile.args` may use `@KIT@`, `@GEN@`, `@DEVKITPRO@`; `link.args` `@KIT@`, `@DEVKITPRO@`,
  `@GUEST_RSP@`, `@OUT@` (`builder/ff7nx/kitformat.py`; any other token is refused when the kit opens, exit 3).
  M4b adds borealis, SDL3, curl and a romfs to the kit's link (`link.args` harvested from the `--game` link, and the
  `TOOLCHAIN` pins).
- `game/FFNx.template.toml` (FFNx's pristine template, builder-owned: the launcher resets `FFNx.toml` from it) and
  the seed-only class (`builder/ff7nx/stage.py` `SEED_PATHS`: `game/FFNx.toml`, `boosters.txt`,
  `game/ff7input.cfg` (since 0.3.0: the game writes it when the player changes the buttons in its own menu),
  `game/lighting/config.toml`, and `mods/profile.xml` with test mods). They are staged to `sd-seed/`, and FTP writes
  them only where the card has none (`--reseed` overwrites), so the launcher's and the game's edits survive a rebuild
  (M4a-R6).
- The TLS route: PL1 switch-curl 7.69.1 over libnx `ssl` and the system CA store; `TOOLCHAIN` pins its `libcurl.a`
  ("TLS (M4a)", which lists what to check in curl 7.69.1).
- `docs/UPSTREAM_SYNC.md`'s "port in M4b" rows: the cache refresh keyed on the kit version (`562e903`), the Mod
  Trimmer (`c5209b6`, native part to `src/launcher/`), Save files on the Save states page (`7d44826`) and the CRT
  Display settings (`1c4d5bc`, `15bc9d8`). `src/launcher/un7z.c` is kept for the launcher.

**Open items (M4b or later):**
- Q-M4b-1 is deferred indefinitely (Zak, 2026-12-14: not investigated; reopen if it shows up again). Earlier, deferred to a polish round (Zak, 2026-12-04: it looks like a fluke; investigate only if it repeats, and
  round 1 boots through the logos five times, which is enough to notice): the intermittent data abort during a logo movie (above). The movie fix's only boot-time code is the
  name record in prepare; this NRO is also the first from the refreshed manifests (stepped-phase bytes changed). With
  no pc, the leads are a race or an uninitialised read at movie start (FFmpeg frame threads, the Vulkan upload) and a
  repro on the Mac (`--ffmpeg` logo playback in a loop, ASan/TSan).
- Movies at game speed 2x/3x play at a lower frame rate than at 1x, very stuttery (Zak, 2026-12-04; low priority).
  `ffnx_frame_skip_next` never skips during a movie, but the speed hack still scales FFNx's clock. Upstream
  (ff7-recomp-android `src/ffnx_port/boosters.cpp`) has the same code, so it likely has the same stutter: confirm there
  before fixing (Q-M4b-2 gathers the frame lines). **Fixed for 0.3.1** (GitHub #2, `patches/ffnx/nx-0049`): the skip did
  run in movies. FFNx sets `internalState.bIsMovie` only while it draws the movie's picture, so `Renderer::show()` always
  passed false, and at 2x half of the pictures were left out, at 3x two thirds (15.3, 7.7 and 5.0 a second in the
  opening). `GameHacks::getCurrentSpeedhack()` is now 1x while a story movie plays (not one the game loops: those are a field's background), so
  nothing is skipped and what the game draws over the movie keeps its time; `companionSpeedSet()` is the speed the
  player chose. Check: `--m3 movie_speed`. Upstream 2.0.78 still has the same code.
- M1: `RECOMP_ICALL_AT(site, target_va)` (`src/host/portable_guest.h:84-87`) embeds Mac-collected shim VAs at 5 sites:
  0x00634342, 0x006E6913, 0x006E69E3, 0x006E6AAD, 0x0074BF6B. Harmless as shipped, because `FF7_CALLSITE_HOOKED`
  routes through `g_cs`. It is reached with `FF7_FFNX_HOOKS=0` (STOP: ICALL to unlifted VA, exit 90), with a full
  call-site table, or after an unreplace. Fix: the lifter reads a masked call target live, as
  `site+5+MEM32(site+1)`.
- M2: `config/ffnx_manifests/ffnx_manifest_worldmesh.json` is stale: it is from upstream c02a415 with sequential
  shim VAs 0x7F0011xx, and `refresh_manifests_mac.sh` and `--check` do not cover it. It adds dead duplicate
  variants at the 5 sites above.
- Task 11a minors: `kit_gate` with a corrupt-deflate `.gz` gives a `zlib.error` traceback
  (`kit_gate.py:54,103`; catch `zlib.error`); the gate does not check the `FF7_NX_STORE` path (the `build/` symlink,
  FFmpeg unmapped; 11b runs `strings -a` for `/Volumes/` and `/Users/`); the refusal hint always says "repo root
  mapped" (`kit_gate.py:107`); NX_NOTES:145 says the `.tmp.d` cleanup is total (a gate refusal keeps it); NX_NOTES:174
  states the launcher exit contract against the Q-M4a-1 step 9 open item; NX_NOTES:152 says "this commit" (it ran on
  6e270ba); `make_kit`'s `PACK_ERRORS` swallows `ValueError`/`KeyError` tracebacks (add a debug toggle); brittle
  tests (the `BadGzipFile` text pin, `test_lift_local` needs `$PY`, `test_cache:208` two changes).
- Task 11 fix minors: (3) a state saved between a movie's prepare (PMVIE) and its start (MOVIE) loads with the
  movie skipped (logged); fix: re-prepare in `after_load`, or refuse saves while `global_movie_flag` is set and no
  movie is playing. (4) The stub build's log says "its decoder threads are joined" though the stub has no decoder.
- Commit `6c69616`'s message says only hook targets moved. Shim-VA dwords and rel32s and per-collection
  stepped-phase captures moved too: 61 `patch_divide_code` lines, and 4 `step_alternate` lines in `l4b_ar2`.
- Q-M4a-1 step 9: HOME → Close on the stub launcher is not seen by the stub (the system ends the process; the next
  boot says the previous run did not exit cleanly). The M4b launcher must handle the exit request as game mode does
  (M2-R22).
- `consume_nextload` doesn't flag a stale `nextload.txt` whose target differs from this start's argument (it could
  log a misleading "relaunched" line if the loader ever ignored `envSetNextLoad`).
- The frame log could tag movie frames, so that leaving them out of M3-R2's count is mechanical, not a reading.
- The flat runtime link is unchecked: `tools/test_guest_mem.sh` still tests the guest_mem layer flat, but the
  whole-runtime flat link (`build_headless_android_flat`) left with Android.
- Android leftovers outside M4a-R14: `tools/ffnx_link_stubs.py` and `tools/ffnx_missing_headers.py` NDK default
  paths, `fetch_deps.sh`'s python-android fetch, the `FFNX_LINK_PROBE` target with no driver, `ffnx_deps.cmake`'s
  "NDK's" zlib comment.
- Task 3 (TLS bring-up): `curl_easy_getinfo`'s return codes are ignored in `tls_check.c`, and its first-bytes
  formatting duplicates `nx_pure.c`'s.
- Task 4 (manifest refresh; (1)-(4) closed in `513960f`): (5) `FF7_FFNX_TOML_SET` is ignored without `--ffnx`/`--m3`
  or after a newline, silently; (6) `hext_manifest.sh`'s pointer wording; (7) a docstring note on non-operand dwords
  inside variant regions.
- Task 5: the refresh's "wrote config/ffnx_manifests/..." message ignores the `FF7_REFRESH_MANIFESTS` seam.
- Task 8 (FF7 folder check): `_scan` follows symlinks with no breadth cap and an unguarded `listdir`;
  `FF7_Launcher.exe` anywhere (not only under the root) is read as the 2013 release (message only); test gaps
  (several candidate exes, the missing-data-folder message, the `listdir` branch on macOS).
- Task 9 (staging): a Windows exFAT/FAT link failure (EINVAL) would crash instead of copying (builder v1 is
  Mac-only; M7); `COPY_NOTE` fires on any source's link failure and can mislead; an interrupted seed upload is kept
  forever (upload to a temporary name, then rename); the seed-only refusal path is untested.

## M4b: the launcher (milestone notes)

The M4b launcher replaces M4a's stub: a borealis (Moonlight's fork, `6bd27895`) + SDL3 UI in the same NRO, with the
Android launcher's core ported to `src/launcher/core` (plain C++, tested on the Mac by `tools/test_launcher.sh`) and the
pages in `src/launcher/ui`. Design: `docs/superpowers/specs/2026-12-04-nx-m4b-launcher-design.md`; plan:
`docs/superpowers/plans/2026-12-04-nx-m4b-launcher.md`. **The console exit test (Q-M4b-4) passed on the Switch 2: run 1
(2026-12-11) with nine follow-ups (F1-F9, below), and its follow-up runs 2-6 (2026-12-13 to 2026-12-14) closed them; see "Q-M4b-4
runs 1-6" below. The records are in `docs/NX_CONSOLE_QUEUE.md`.**

### Delivered, task by task

| Task | What | Commits |
|---|---|---|
| 1 | FFmpeg movie scripts in `nx_check --full` (I3); Q-M4b-1 deferred (M4b-R18) | `fbc5aba` |
| 2 | Borealis + SDL3 spike in launcher mode, launcher-only services, clean exit, FFNx's SDL stubs renamed, the launcher to Play handover (rounds 1-9: see below) | `cf03078`..`717f8f3` (first `cf03078`, `2f05ea3`; keyboard `178250b`, `9827282`) |
| 3 | Core scaffolding: `Paths`, atomic writes, `launcher.json`, cancel token | `b6450e3` |
| 4 | Engine-file writers (FFNx.toml, boosters, quickboot, modcache, profile.xml, env.txt) | `2d5cd05` |
| 5 | `ModLibrary`, mod info, `ConflictChecker` | `8f56a36`, `b0779b8` |
| 6 | `ModCatalog` (subscriptions, 24 h cache, merge, search), preview cache | `efbed4f`, `b54d51d` |
| 7 | `ModDownloader` (curl, resume, GDrive confirm) and `DownloadQueue` | `7a8f7dc`, `a5cf9c3` |
| 8 | Sniff, place and unpack (.iro, zip via minizip, 7z via un7z), uninstall | `6a4ab3b`, `966b83f` |
| 9 | Save states, save files, PSX/PC save import | `384b40f`, `7aee116` |
| 10 | Menu sounds (FF7's own audio, mods' `sfx/<id>.ogg`, audren) | `7abd456`, `28e56b6`, `c65bc0c` |
| 11 | Mod Trimmer, mod cache refresh keyed on the kit version | `b488114`, `71efe51`, `bbdcd07` |
| 12 | 120 FPS request, full button map | `d3cc8e9`, `e74b72c` |
| 13 | Kit: borealis, SDL3, curl, minizip and the launcher romfs | `5071066` |
| 14 | UI part 1: Home, Game files, Settings; Play writes every engine file and relaunches | `7cd4dba`, `80828b8` |
| 15 | UI part 2: Get mods, Downloads, Mods | `8573d4f`, `23d8d0c` |
| 16 | UI part 3: Save states and saves, menu sounds through the UI | `51a8690`, `830fac0` |
| 17 | Upstream 2.0.22-2.0.39: 8 engine picks, 2 launcher ports (catch-up skipping's switch, Sharpen), 10 skipped | `9f3f5da`..`7639b70` |
| 18 | These notes, the spec line, the Q-M4b-4 entry, the exit-test kit | the commit "nx: M4b ready for the console exit test" |
| Q-M4b-4 follow-ups | F1 (one sound per tap), F8 (previews), F4 + F6 (notes under rows), F5 + F7 (sidebar, page sides, Downloads rows), F3 (in-game shortcuts once per press, patches/ffnx/nx-0015) | `db11c88`, `d0bbf84`, `e3ddcd2`, `74f5c7e`, `3c52a7d`, `f0c6aeb` |
| Final review fixes | I1 Play records a just-finished install first; M1 `on_exit` before the worker; M2 an unreadable env.txt is kept; M5 the Saves page's buttons; M6 play()'s dropped steps stated; M3 R3's SDL check in `nx_check`; M4 the synthetic-ELF guard test; I2 #133 and #115 adapted (M4b-R33) and UPSTREAM_SYNC; I3 the queue and these notes | `7a86dad`, `0d12cac`, `3552745`, `93b1f9f`, `ea1ffb4`, `ba908d4`, `12ae7af`, `44705fb`, `d76fc7e`, `597031c`, and the docs commit after them |

### Mac results

- `bash tools/test_launcher.sh`: 272 passed (Task 17). `bash tools/nx_check.sh --fast`: 15/15 after every Task 14-17 commit
  that changed code.
- `bash tools/nx_check.sh --full`, once and alone at Task 17 (`logs/t17/full.log`, on code identical to the "M4b ready"
  commit, which changes only `docs/`): 33/33, including `test_launcher`, `movie_savestate`, `movie_quit`, `kit` and
  `builder_e2e`. M4b-R37: it was not run again for the docs-only commit.
- The Mac desktop build of the pages (M4b-R28) failed its one attempt; see "M4b launcher: the Mac desktop build" below.
- Round 1 (Q-M4b-3, the borealis spike) on the Switch 2: borealis up at 1920x1080, scroll, toggles, dialog, 222 MB of heap
  for borealis, a clean launcher exit (all threads ended, heap restored). The game-to-launcher return is clean (try 3).
- **Q-M4b-4 run 1 (the exit test, 2026-12-11, kit v2.0.10-269-gdb83bee) on the Switch 2: passed.** 25 boots, each after
  a clean exit; every exit `all N thread(s) made have ended`, no `svcExitProcess`. Install, resume across a relaunch
  (HTTP 206), HOME → Close during a 7z unpack, the in-app keyboard (no library applet), 120 FPS (`rc 0x0`, the counter
  near 120, the withdrawal), the button map and layouts, the save import and menu sounds all passed. Follow-ups: F1
  (touch played the cursor sound twice), F3 (L3 then R stepped the speed several times), F4-F7 (layouts), F8 (preview
  edges) were fixed (commits in the table above); F2 (battles at 60 in 120 FPS mode) is a known limitation, as upstream
  (M4b-R41, `FF7_BATTLE120=1` opts in); F9 (cut text boxes with the Jessie Mod) is the mod's own windows (M4b-R43). The
  record is under "Closed and superseded" in `docs/NX_CONSOLE_QUEUE.md`; run 2 re-checks every follow-up, plus #133 and
  #115, catch-up and Sharpen.
- **Q-M4b-4 runs 2-6 (the follow-up passes), all on the Switch 2.** Run 2 (2026-12-13, kit v2.0.10-287-g2df6ed4): F1, F3-F9
  held; found R2-1 (an English state loaded under French crashed at the next field transition: now refused, M4b-R45, `cc3b486`)
  and R2-2/R2-3 (launcher layout and glyphs, `71b667e`); step 11 skipped. Run 3 (kit -292-g6ca06e1): R2-1 confirmed both ways;
  found R3-1 (the trim confirm's long text ran on one line outside the dialog: long plain-text dialogs scroll in a frame,
  `32a3bc0`). Run 4 (kit -296-g3ca2653): the text wrapped, but was centred (R4-2), and a crash after "Trim for good" (R4-1, the
  Mods page had rebuilt away), R4-3: fixed in `b15c919`. Run 5 (kit -300-g763bfc6): R4-1 confirmed fixed; R5-1 (text narrower
  than the box) and R5-2 (the D-pad could not leave the options in a scrolling dialog) fixed in `bee7e46`; R5-3, a data abort
  after Trim… and heavy D-pad use, was not located, so `bee7e46` added UI breadcrumbs to nx.log and `ba6fcc3` completed the mod
  page's focus move and added borealis nx-0006 (a freed focused view clears the focus and is named in nx.log). Run 6 (kit
  v2.0.10-306-ga09cea9): **passed.** R5-1 and R5-2 confirmed; about 20 options dialogs, three Trim… confirms and a trim for
  good, no crash and no `freed the focused view` line (R5-3 not reproduced, never located); a clean exit to hbmenu (all 168
  threads ended, no crash.txt, no `running` marker). Q-M4b-4 is complete. Q-M4b-1 and Q-M4b-2 stay open for a repeat, and
  HOME then the next NRO load stays a known issue (M4b-R21).
- Q-M4b-1 (the logo-movie data abort): round 1's logo boots did not settle it. Q-M4b-3 try 5's run C saw it once more
  (erpt 2168-0002, report encrypted), so it is no longer a "fluke" and stays queued as its own game-side item (ledger
  L-18; M4b-R18 deferred it only until it repeated). Not investigated in M4b.

### Q-M4b-3: closed as worked around, not passed

Round 1 passed its page and exit checks, but launcher to Play crashed intermittently in the NEXT NRO, before its log
header, after any focus loss: the system keyboard (swkbd) or HOME. Nine fix and investigation rounds followed (borealis'
global pool threads made lazily, a Play fail-safe, boot-stage diagnostics that made it worse and were reverted, the focus
handling mode set back to `SuspendHomeSleep`, the settle gate). None removed it: the leading mechanism is in the
borealis/SDL3 stack (SDL3's `SDL_switchvideo.c` sets `AppletFocusHandlingMode_SuspendHomeSleepNotify`), and LunaNX (Zak's
borealis + SDL3 fork, none of our code) reproduces it with a HOME round trip or a keyboard search, then exit to hbmenu.
Zak's decision (2026-12-10, M4b-R32): replace swkbd with the in-app keyboard (`ff7l::open_text_keyboard`, adapted from
Moonlight-Switch's KeyboardView, GPL-3.0). With it there is no library applet and no focus loss: 16 of 16 and 8 of 8
launcher to game loads reached `main`. **Known issue, left for later: HOME (press, then Close or return) and then the next
NRO load can crash before the next NRO's log header.** swkbd stays behind `FF7NX_L_KBD=system`. The in-app keyboard's own
console check is a step of Q-M4b-4 (M4b-R38, folded in from Q-M4b-5).

### Save states and the game's language (M4b-R45)

Q-M4b-4 run 2's R2-1: an English save state loaded with the game in French loaded and played its next sound (#133), but
the next field transition crashed (a data abort on the Switch 2; on the Mac a SIGSEGV in `fread` < `lgp_read_file` <
`ff7_read_field_file`). A state holds the LGP archives' tables of contents, which live in the guest heap, but not the
archives: those are host files FFNx opened at boot for the running language (`fflevel.lgp`, `menu_fr.lgp`, ... in
French), behind the same handles in every language, so the English offsets were read from the French archives. Making
such a load work would mean redoing FFNx's language set-up (code patches, heap tables, archives) for the state's language,
in effect a relaunch. So `validate()` refuses it instead (`cc3b486`): right after the build check and before any record's
own check, it compares the menu archive's name in the state's `.data` (0x7BAA84: `menu/menu_us.lgp`, or `menu_fr`,
`menu_gm`, `menu_sp` as FFNx's language patches write it) with the running game's. A French state in English therefore no
longer fails on "unknown shim key" first. The popup names the launcher's language: "Cannot load the state: This save
state was made with the game in English. Set the language back to English to load it." ff7.log says `[savestate]
refused: made in English (menu_us.lgp), the game runs in Français (menu_fr.lgp)`. There is no new record and no format
change, so states already on a card load in their own language and are refused in another. The popup is bgfx's code page
437 debug text, so `ff7_ss_notify` maps "ç" and "ñ" to that font's own letters. Upstream records no language either and
would crash the same way (its #133 check stopped at the first sound). Tests: `test_language` in the `--all-bases` load
runs, and `--m3 savestate_lang` (both directions, then a field transition) in `nx_check --full`. Console check: Q-M4b-4
run 3.

### Save states and mods added later; the battle camera (after upstream 2.0.48, 2.0.64)

- **A setting or a mod at a hooked call** (`hook_for_states`, `src/ffnx_port/boosters.cpp`). A state is refused when it names a host function
  the run has not made. Three hooks were made only where they were installed: the battle set-up's (0x429B90), the field movies'
  (0x40B308) and the battle rewards' (0x431688, only with a multiplier). So a state saved with doubled EXP was refused at the usual rate, and
  one from before a mod that changed such a call too. Their addresses are now made at every start.
- **Still refused:** a state from before a mod that sends such a call to *code of its own*. That code lies in the exe's data section (hext files
  use its unused bytes), and a state replaces that whole section: the state loads, the mod's code is zeros again, and the next battle runs
  them (a crash in the set-up, seen in the headless run). One line at the start says so: `[savestate] a mod sends the call at 0x... to code of its own: ...`.
  A call that a mod took out (five nops) loses nothing, and such a state loads. Any other code in the call's place may lead to the mod's
  (`mov eax, address; call eax`): refused, "a mod changed the call at ...".
  The same holds for a mod with code of its own at any *other* call: nothing refuses those states, now as before. A cure for all of them
  would write the mods' bytes again after a load where the state holds the exe's original ones, and needs a record of what the state was
  saved with (a mod's data the game has since changed must stay). Not done.
- **The battle camera's record** ("ffnx-battle-camera") holds the formation's own view and how far the player has turned the camera and moved it
  closer. Upstream takes the view from the state's formation camera after the load; FFNx writes the turned view back there each frame, so R3
  and the reset after an action returned to the turned view. A record that is cut short, or in which a value is not a number, refuses the state.
  **"Analog stick" (enable_analogue_controls) between the save and the load:** FFNx notes the view only with it. Saved without it, the record
  holds the 16 flags alone (what FFNx holds then is zeros), and a load takes the view from the formation camera, which nobody has turned, with
  the setting or without. Saved with it, a state is refused without it, as before: it names FFNx functions that are made only with the
  setting ("it calls a host function this run does not know").
- Tests: `tools/run_headless_mac.sh --m3 savestate_mod`, `--m3 savestate` (crafted camera records), `--m3 worldmap_camera [--all-bases]`
  (the setting on in both runs), `--m3 worldmap_camera_setting` (the other three pairs).

### The launcher's file layout (M4b-R7)

Under `sdmc:/ff7-recomp-nx` (Android's `files`): `game/` (the install; `game/save/`), `savestates/`, `mods/`
(`profile.xml`, `catalog_installed.json`, the mods), `modcache/`, `config/` (`launcher.json`, `env.txt`, `buttons.txt`),
`logs/` (`nx.log`, `launcher.log`), `boosters.txt`, `quickboot.txt`, `modcache.txt`. New in M4b: `catalogs/`
(`subscriptions.json`, `<name>.xml`, `previews/`), `downloads/` (with `queue.txt`, `queue.paused`), `profiles/`
(`<name>.xml`, `active.txt`), `cache/modfiles/`, `cache/sfx/`, `modcache.stamps` and `save-trash/`. Every file the launcher
writes goes through `write_atomic` (`<path>.part`, fsync, `ff7_rename_replace`; M4b-R19). Engine files are written only
at Play (M4b-R20); a setting change goes to `launcher.json` at once.

### `config/launcher.json` (M4b-R8)

One flat JSON object. The keys are Android's pref keys with their defaults (`src/launcher/core/settings.cpp`
`kSettingDefaults`, 31 rows, each with its Java line): `menu_sounds`, `game_language`, `fps`, `speed10`, `speed_steps`,
`no_encounters`, `battle_plus`, `save_anywhere`, `gil`/`exp`/`ap`, `aspect`, `show_fps`, `resolution`, `crt_filter`,
`crt_style`, `crt_curvature`/`crt_vignette` (derived when absent), `analog_controls`, `always_run`, `autofire`, `rumble`,
`quickboot`, `modcache_limit_mb`, `cache_refresh`, `cache_app_version`, `modcache_clear_on_close`, `button_map`; and
`catch_up` (true) and `sharpen` (0) from Task 17. NX adds `frameskip` (true), `pad_layout` (`nintendo`|`xbox`),
`catalog_view` (`all`), and `ffnx_extra` (an object of FFNx keys applied last, for console tests); FfnxOptions keys keep
their `ffnx.` prefix. Unknown keys survive a save; a missing file gives the defaults; a corrupt one is renamed
`launcher.json.bad` and logged; a key of the wrong type reads as its default.

### Rulings that changed a default

- **M4b-R9, FFNx.toml on NX:** `GameInstall.writeFfnxToml` line for line, with four departures: `scaleCap` 2 (1080-line
  screen), Steam achievements off (M6), the NX platform keys set again after the options (`renderer_backend = 5`,
  `fullscreen = true`, `external_audio_sample_rate = 48000`), and `ffnx_extra` last.
- **M4b-R10, aspect:** `{0 "4:3, original", 2 "16:9 widescreen", 1 "Everything stretched to fill"}`; a stored 3 reads as 2.
- **M4b-R12, button map:** an engine file `config/buttons.txt` (`map=i0,...,i9`, ButtonMap's order on the HID bits),
  applied to the HID word before the layout swap; the quick-menu and booster combos stay unmapped so a map cannot lock the
  player out. No file means M4a behaviour.
- **M4b-R13, 120 FPS:** the game asks `nwindowSetFrameRates(120,60,vrr)` when FFNx's limiter is mode 4, and withdraws it at
  its own shutdown; `FF7NX_120HZ=0` turns it off. The Settings row is always shown (Switch 2 only; M5 hides it on
  Switch 1).
- Also: M4b-R32 (the in-app keyboard), M4b-R11 (`env.txt` keeps every foreign line), M4b-R14 (a folder mod is placed
  through `.old`), M4b-R22 (cache refresh keyed on the kit version).

### Open items for M5 and M6

- **M5 (Switch 1, polish), the four S1b items:** "120 FPS (experimental)" hidden on Switch 1 (S1b); Quick Launch (#118), done
  (S1b Task 4); `ff7r_display_hz` fed the 60/120 request (M4b-R35, S1b Task 5: `nx_catch_up_hz`, logged as `nx: display rate N Hz for
  catch-up`; on Switch 2 at 120 FPS in handheld, catch-up now banks at 120 Hz in place of 60; docked it stays 60); the dead `battle_menu.cpp` `move_only` code, deleted
  (S1b Task 5). (#133 and #115, M4b-R33, are adapted: `44705fb`, `d76fc7e`; their
  console check is in Q-M4b-4 run 2.)
- **Goal (Zak, 2026-12-14):** a public MVP release soon.
- **Launcher ff7-menu styling** (the FF7-menu look for the launcher) is deferred (Zak, 2026-12-14): purely cosmetic.
- **M6:** RetroAchievements online (`60fdab2` and the launcher side were skipped here).
- **Known issue:** HOME then the next NRO load (above). Q-M4b-1 is deferred indefinitely (2026-12-14); reopen it if it repeats.
- **From Q-M4b-4 run 1's logs:** no `utime` failure. The audren teardown closed 15 times, and 5 of them logged
  `audio: mempool 0 not removed (Remove refused): its memory stays until audrenExit`, which step 15 expected never to see
  (the memory is freed at `audrenExit` either way; not one of F1-F9, not investigated in M4b; run 2 reads it again).
- **Unverified on the console, from the Mac work (run 1 did not reach them):** `std::timed_mutex` on Horizon (two overlapping 7z installs
  and a cancel while waiting; fallback `try_lock` + `sleep_for(50ms)`); an `.iro` trim
  (Horizon unlink of an open file / `replace_keep_bak`); the DNS lookup and a filter/BCJ2 7z block cannot be cancelled mid-way
  (exit latency only); a stored 7z over 256 MB is refused. **0.3.1** (GitHub #1): `un7z.c` decodes every kind of block as
  a stream of pieces of at most 1 MB, straight into the files. No size limit, no block file beside them, a cancel between
  two pieces, and free space and memory held against the archive's own sizes before anything is written (a `.zip` too).
- **Task 13's Minor 1:** done (`12ae7af`, `tests/nx/test_exit_path_guard.py`: a synthetic ELF with a stray `__wrap_`).
- **Docs:** `9fb02f9`'s message cites a dangling `7548ff9`; the upstream commit it means is `6218a39` (picked as `9f3f5da`).
  Not reworded (M4b-R36); the note is on `6218a39`'s row in `docs/UPSTREAM_SYNC.md`.

## M4b launcher: the Mac desktop build (Task 14)

`tools/build_launcher_mac.sh` builds the launcher's pages for the Mac (M4b-R28): borealis' desktop platform with
PLATFORM_DESKTOP, USE_SDL3 and OpenGL, our SDL3 pin, the core and its libraries as `tools/test_launcher.sh` builds them,
and `src/launcher/ui/desktop_main.cpp` as the host. `FF7L_SMOKE=1` makes each tab's page, runs its refresh and prints
`smoke: <tab> ok` or `FAIL: <error>`.

**The one attempt (2026-12-11) failed at compile.** SDL3, borealis, the core and the third-party libraries compiled
(428 of 434 steps). Then three UI files (`app.cpp`, `home_tab.cpp`, `game_files_tab.cpp`) stopped on borealis' own
header under Apple clang 21 with `-Werror`:

    external/borealis/library/include/borealis/core/i18n.hpp:95:28: error: identifier '_i18n' preceded by whitespace in
    a literal operator declaration is deprecated [-Werror,-Wdeprecated-literal-operator]
        std::string operator"" _i18n(const char* str, size_t len);

GCC (the Switch build) does not warn on this. Ninja stopped there, so nothing was linked and no smoke ran. The script
now adds `-Wno-deprecated-literal-operator` to the desktop target. With it everything compiles; the link then lacked
`CWWiFiClient`, which borealis asks for only when `CMAKE_OSX_DEPLOYMENT_TARGET` is set. The script links CoreWLAN itself, and
**since 2026-12-23 it builds and links.**

## TLS (M4a)

**Route 1 is chosen** (Q-M4a-2, 2026-12-03, build `v2.0.10-142-g89e72c3`, ruling M4a-R4): devkitPro's
switch-curl 7.69.1 from the Switch 1 portlibs (`$DEVKITPRO/portlibs/switch/lib/libcurl.a` + `libz.a`), whose TLS
back end is the system's `ssl` service (`Curl_ssl_libnx`), verified against the system's CA store. It links
against libounce as it is: every `ssl*`, `csrng*`, `nifm*` and `socket*` symbol it imports is in `libounce.a`, and
`ssl.h`, `csrng.h` and `socket.h` are byte-identical to libnx's. Its `curl_global_init` opens `ssl`, csrng and
nifm itself. No CA bundle ships and nothing is built from source. The M4b launcher uses this curl.

- **The check** is in the bring-up NRO (`--bringup`, `-DFF7NX_TLS=libnx`, `tests/nx/bringup/tls_check.c`). It
  makes five GETs with `VERIFYPEER 1`, `VERIFYHOST 2`, `NOSIGNAL 1`, up to 8 redirects and 30 s each, after
  `socketInitializeDefault` and `nifmInitialize(User)`:
  - `catalog`: the 7th Heaven canary `qhimm.xml` on github.com, one redirect to release-assets;
  - `setups`: `setups.json` on raw.githubusercontent.com;
  - three badssl.com hosts that must be refused, one per `SslVerifyOption` bit: `expired` (DateCheck),
    `untrusted` (PeerCa, untrusted-root) and `wronghost` (HostName, wrong.host).
  With no network (nifm's status not 4) the GETs are skipped, one FAIL line each.
- **Results, run 2** (both routes, Wi-Fi):
  - route 1: 5/5 PASS, `[check] summary: 53 PASS, 0 FAIL`. `catalog`: curl 0, http 200, 119709 bytes. `setups`:
    curl 0, http 200, 3776 bytes. `expired`, `untrusted` and `wronghost`: each curl 60 ("SSL peer certificate
    or SSH remote key was not OK"), so the system's `ssl` service checks the date, the chain and the host name.
  - route 2 (curl 8.14.1 + mbedTLS 2.28.10 + curl.se's `cacert-2026-12-03.pem` in romfs): also 5/5 PASS
    (55/0). mbedTLS named each refusal: validity expired, not correctly signed by the trusted CA, and CN
    mismatch. As the rule says, route 1 wins when it passes. Route 2's build pieces (`tools/build_curl_switch2.sh`,
    `--bringup-tls2`, the `FF7NX_TLS=mbedtls` branch, the romfs CA bundle) are deleted; its recipe is in
    `63d7709` if it is ever needed. It was Moonlight-Switch's deps with SHA-256 pins and explicit mbedTLS/zlib
    paths: libounce's toolchain also searches PL1, which has its own mbedTLS and zlib.
- **Run 1** was 4/5 on each route. Route 1's `expired` and route 2's `untrusted` hit curl 28, a 30 s connect
  timeout to badssl.com, which answered slowly from the Mac too (4.1 s to connect to untrusted-root). The queue
  rule treats a network-coded FAIL as "rerun", not as a route failure.
- **The kit:** the builder links this `libcurl.a` from the player's devkitPro. Ruling M4a-R12's `TOOLCHAIN`
  pins must therefore include the SHA-256 of PL1 `libcurl.a` beside `libz.a`. The plan's R12 and Task 6's
  `TOOLCHAIN` line now say so.
- **For M4b:** curl 7.69.1 dates from 2020, so check that an option is in its headers
  (`$DEVKITPRO/portlibs/switch/include/curl/`) before relying on it. The name lookup is synchronous (no threaded
  resolver) and bounded only by the system resolver; keep downloads off the UI thread.

## Builder v1 (M4a Task 10)

`builder/ff7nx_build.py` builds the game NRO on the player's Mac from their own FF7 (Steam) and the engine kit
(`tools/nx/build_kit.sh`; it holds no game bytes), then stages the SD card's files:

```
"$PY" builder/ff7nx_build.py --kit kit-switch2-<VERSION>.zip --ff7 "<FINAL FANTASY VII Steam folder>" \
    [--out DIR] [--work DIR] [--ftp HOST:PORT] [--jobs N] [--guest-debug] [--languages en,fr,de,es] [--reseed] \
    [--allow-toolchain-mismatch] [--copy]
"$PY" builder/ff7nx_build.py --push-only --out DIR --ftp HOST:PORT [--reseed]
```

`--push-only` runs only the push, of an `--out` folder a build finished staging: a card built at queue time goes to the
console when FTP is up, and a failed push is retried without a rebuild. It needs `--ftp`; `--kit` and `--ff7` are not
needed, and the build-only options (`--kit --ff7 --work --jobs --guest-debug --languages --copy
--allow-toolchain-mismatch`) are ignored with it, one log line naming them (ruled 2026-12-14: a failed build command is
re-run with `--push-only` added and must just work). `stage_sd` writes the marker `<out>/.staged` (`kit:` version, `staged:` time) at
its very end and removes it at its start, outside `sd/` and `sd-seed/` so it never reaches the card; `--push-only` with no
marker refuses (exit 1, nothing sent, the message names the fix) and logs the marker's kit version before pushing. Its
log lines are the `ftp:` ones below, appended to `<out>/builder.log` (the build's log stays).

- **Steps**, in order, each logging `[builder] <step>: ...` to the terminal and to `<out>/builder.log`:
  - `check`: the FF7 folder (`ff7nx/check.py`: only the Steam 1.02 exe, its data folder, and `ff7input.cfg`
    beside it);
  - `kit: version V`: the kit opened, every file in `MANIFEST.sha256` checked on every open;
  - `toolchain`: this machine's devkitPro (`$DEVKITPRO`, else `/opt/devkitpro`, said in the log; every tool the
    builder runs gets it as `DEVKITPRO`, which libounce's `switch.specs` reads) against the kit's
    `TOOLCHAIN`. A GCC other than the kit's is refused (exit 3) unless `--allow-toolchain-mismatch` (a warning line);
    a pinned library whose hash differs is a warning line (M4a-R12);
  - `lift: cached|done in Ns`: the kit's lifter (`<kit>/lift/tools/run_lift.py lift ... --chunk-bytes 600000
    --manifests <all the kit's>`, `gen_retn_table.py`, `gen_extents.py`, with `PCRECOMP=<kit>/lift/pcrecomp`) on
    the player's exe. The exe is seen as `ff7_en.exe` (a link in the lift's folder), the name on the card, so the
    lift is the in-tree `generated/recomp` byte for byte. The manifests go in byte (C) order, as
    `tools/lift_local.sh` now passes them too: their order is the order of the patched-code variants in the lift,
    and en_US collation (`l1_ar2` before `l1`) reordered 7 files. It needs `capstone` and `pefile` in the Python that runs
    the builder; without them it stops with the `pip install` line (exit 3) before lifting anything;
  - `compile: C compiled, R reused in Ns (without -g; --guest-debug keeps it)`: every `recomp_*.c` (the set
    `cmake/ff7core.cmake` globs) with the kit's `compile.args`, in `--jobs` threads (default `$FF7NX_JOBS`, else
    3: M4a-R15). `-g` is dropped from the guest compile unless `--guest-debug` (M4a-R11: it changes no instructions; clang may reorder them); the
    first failure stops new compiles and shows the compiler's last 20 lines. The frozen app (a player's package)
    leaves out the `--guest-debug` hint, and its `lift:` lines and errors name the lift's three steps in words, not
    their scripts;
  - `link: Ns, .text sha256 H` and `nro: path (bytes)`: the kit's `link.args` with the objects in a response file
    (`<work>/guest.rsp`, one double-quoted path per line, GCC's quoting) in the `@GUEST_RSP@` slot, never an
    archive (M4a-R11); then `nacptool --create` and `elf2nro` with the kit's icon. The `.text` hash is the linked
    code's (`objcopy -O binary --only-section=.text`): the same lift and kit give the same hash, so save states
    survive a rebuild. A relink that gives the same NRO bytes keeps the old file, so staging and FTP see no change;
  - `stage`: `ff7nx/stage.py` into `<out>/sd/` and `<out>/sd-seed/` (the Staging notes below), from the kit's
    `sd/` (shaders, FFNx's tables, `7thHeaven.var`) and the install. Hard links when the install is on the same
    volume, copies otherwise (said once), and copies always with `--copy` (M4a-R17);
  - `ftp: U uploaded, S unchanged, K seed files kept`: with `--ftp HOST:PORT`, `ff7nx/ftp.py`'s `push` (`sd/`,
    then `sd-seed/` only where the card has none; `--reseed` overwrites them and needs `--ftp`).
    Listings and reads (MLSD, LIST, NLST, RETR) end with a reset of the data connection (`ConsoleFTP`): the server
    closes those first, and after 7 quick ones the Switch 1's sys-ftpd stood still for 6 to 10 s with its sockets in
    TIME_WAIT (2026-12-29; with the reset 120 in a row went through). Uploads close normally. A server that answers
    the reset with an error (426) is asked again, without resets for the rest of that connection.
  Until check, kit and toolchain have all passed nothing is lifted, compiled or staged: the only writes are a zip
  kit's unpack and `builder.log` (when `--out` exists already).
- **Exit codes:** 0 done; 1 a build step failed (lift, compile, link, stage, FTP); 2 the FF7 folder was refused
  (also an unreadable exe); 3 the kit (damaged, truncated, unknown token) or the toolchain (GCC mismatch, a gcc that
  can't run, an unreadable pinned library, the lift's Python packages missing) was refused; 64 usage (`--ftp`
  without a port, `--reseed` or `--push-only` without `--ftp`, a bad `--jobs`/`FF7NX_JOBS` or `--languages`). Errors are one line
  (plus a tool's last lines), never a traceback.
- **Paths and caches:** `--out` defaults to `./ff7nx-out`, `--work` to `<out>/.work` (M4a-R17):
  - `<work>/kit/<VERSION>/`: a zip kit, unpacked once (again only when the folder holds another kit's manifest,
    or no longer matches its own: both logged). A kit folder is used in place;
  - `<work>/lift/<sha1[:12]>-<LIFTVERSION>/recomp/`: the lift, written to `<key>.tmp` and renamed when whole; a
    leftover `<key>.tmp` is deleted first (`lift: removed an unfinished lift (<key>.tmp)`);
  - `<work>/obj/<lift key>-<COMPILEVERSION>-gcc<this GCC's version>-<g|nog>/`: one object per source, compiled to
    `x.o.tmp` and renamed, so an existing `x.o` is whole and reused. This machine's GCC is in the name, so objects
    an `--allow-toolchain-mismatch` build made with another GCC are never reused;
  - `<work>/guest.rsp`, `ff7-recomp-nx.elf`, `.map` (kept for crash addresses), `.nacp`, `.nro`;
  - `<out>/builder.log`, `<out>/sd/`, `<out>/sd-seed/`.
  - (2026-12-15, B11) a build that succeeds removes the `<work>/kit/<VERSION>/` and `<work>/obj/.../` folders it
    did not use (only folders the builder made, by name and content: a kit whose VERSION names its folder, objects
    folders holding only `.o`/`.o.tmp` files; never through a link; logged `work: removed ...`, and a folder that
    cannot be removed is logged and left). A failed or stopped build removes nothing.
- **End to end:** `tools/nx/builder_e2e.sh` (in `nx_check --full`, after `kit`) runs the builder twice on the real
  install (`FF7_INSTALL`) and the newest kit in `build/builder-e2e/`: run 1 lifts and compiles everything, the lift
  equals the in-tree `generated/recomp` (`lift_stats.json` aside: it holds the lift's time), `-g` changes none of
  `recomp_0100.c`'s allocated sections or relocations, run 2 reuses everything with the same `.text sha256`, and
  `FFNx.toml` is under `sd-seed/` only.

## M2 Mac bring-up

`bash tools/run_headless_mac.sh --ffnx --all-bases` (M2 Task 9): the lifted game with FFNx in
base-offset mode and bgfx's Noop renderer, from boot to the title screen, at the window bases
0x10000000000, 0x18000000000 and 0x10080000000. `FF7_TEST_TITLE=1`
(`src/ffnx_port/test_title.cpp`) waits for `MODE_MAIN_MENU` (FFNx's driver mode) to hold for
1500 ms, presses Down for 100 ms and reads the title cursor 500 ms later. The cursor is the byte
at guest 0x00DD6F24 (0 New Game, 1 Continue), the address `quickboot.cpp` already used
(`TITLE_CURSOR`, found with FF7_MEMDIFF). Passing at all three bases (2026-12-02): `[nx-test]
title reached after ~13000 ms, cursor 1`, `[nx-test] cursor 1 -> 0`, exit 0, and FFNx.log's
`NxAudioEngine::playMusic: credits_PRE (95) on channel #0` (the Prelude, at the credits' start).
FFNx patch numbers: nx-0006 and nx-0007 (nx-0005 stays reserved for Task 13's SoLoud null mix,
ruling M2-R13/M2-R17). Each cause found and fixed on the way:

- **Noop rejected at renderer start.** The Android check after `bgfx::init` treats any renderer
  but Vulkan/GLES as a failed start and exits. Fix (`patches/ffnx/nx-0006-noop-renderer-headless`): Noop, when it is
  the renderer asked for (`renderer_backend = 2`), is logged and accepted.
- **Noop has no shader set.** `updateRendererShaderPaths` gives Noop no suffix, so FFNx looked
  for `shaders/FFNx.post.smooth.vert` and stopped. bgfx's front end still parses each shader
  binary (its uniforms) under Noop. Fix (nx-0006): Noop reads the Vulkan set (`.vk`, the
  Switch's); the run directory links `shaders/` to `build/shaders` (Task 8).
- **A guest pointer through `...` faulted in `common_flip`** (SIGSEGV in `snprintf`, at
  0x334027c0: below 4 GB, a guest VA used as a host pointer). `strcpy_s(title, 1024,
  VREF(game_object, window_title))` expands to `snprintf("%s", gptr<char>)`: a `gptr<T>` passed
  through a variadic call arrives as its 4-byte VA, not the host pointer (no conversion runs
  for `...`). The census and the lint don't see it (no cast). Clang does: `-Wclass-varargs`,
  or `-Wformat` where the callee has a format attribute (snprintf; FFNx builds with
  `-Wno-format`). A syntax-only pass over every FFNx and port TU without `_FORTIFY_SOURCE`
  found 21 such arguments (window title, texture names in `_snprintf` and traces, `file->name`
  in 10 file traces, two `0x%X` of `image_data`/`palette_entry`). Fix
  (`patches/ffnx/nx-0007-gptr-through-varargs`): `.get()` for
  `%s`, `.va()` for the `0x%X` traces (the guest address, as on Windows). Enforced:
  `cmake/ffnx.cmake` adds `-Werror=class-varargs -Werror=format` (Clang, base mode) to the
  FFNx and port sources, `-Wno-error=format-truncation` for FFNx's 16-byte version buffer.
- **Movies (ruling M2-R16).** The boot plays `eidoslogo.avi` and `sqlogo.avi` before the
  credits; the FFmpeg stub stopped the run there. Fix (`src/ffnx_port/movies_no_ffmpeg.cpp`):
  `ffmpeg_prepare_movie` logs `[ffnx] movie <name> skipped: built without FFmpeg` and returns 0
  frames, the first update reports the end (FFNx sets the game's `movie_end`), and a looping
  movie "plays" until the game stops it.
- **The credits take ~5 minutes, not under 120 s.** After the logos the game is in
  `MODE_CREDITS` (the staff names over the Prelude) at FFNx's 39 FPS. Measured: the name counter
  (guest 0xF4F324) steps every ~400 frames (~10 s) and the credits wait for it to reach 0x1D, so
  the title comes ~5 minutes after the start, past the 120 s limit (the run ended with exit 4,
  last mode 15). Not a port fault: the frames, the game's state machine and the music all ran.
  Fix (`test_title.cpp`): once the credits' music is playing (FFNx channel 0) the test presses
  Start once a second until the credits end, as a player and `quickboot.cpp` do (logged as
  `[nx-test] credits: music 95 playing after <ms> ms; pressing Start to go to the title`; with no
  music 40 s into the credits it presses anyway and the runner fails the music check). The title
  comes ~13 s after the start.
- **Load-sensitive runs (final review).** On a loaded Mac the logos (part of `MODE_CREDITS`)
  took over 20 s; the old 20 s no-music fallback then pressed Start through them, the credits'
  Prelude started only as the presses skipped it, and three runs in a row ended `cursor 1 -> 1`
  (exit 3), though FFNx.log had the Prelude's `playMusic`. Fixes (`test_title.cpp`): music is
  sampled on both channels from the first frame and remembered (a track that played only
  briefly counts); the fallback waits 40 s; and a Down press that leaves the cursor where it was
  is tried again, logged (`[nx-test] the cursor is still 1 500 ms after Down press 1 of 5:
  pressing Down again`), up to 5 presses. On the console a passing run makes one press
  (`cursor 1 -> 0`). On the back-burner Mac (background QoS, low frame rate) the first press is
  often dropped and the retry line appears; that still passes. The retry can also hide a
  1 -> 0 -> 1 double move (M2-R37, M3 test polish).
- **The title opens on Continue, and a 250 ms Down moved the cursor twice.** The cursor is 1
  when the title appears (no save files), and the menu repeats a held direction after ~150 ms
  (9 frames at 60 FPS) and wraps: Down held 250 ms went 1 -> 0 -> 1 (`cursor 1 -> 1`, exit 3).
  Fix: Down is held 100 ms (one move at any frame rate down to 10 FPS), so the check reads
  `cursor 1 -> 0`, not the plan's `0 -> 1`.
- **Headless pad and window** (`src/host/ff7_headless_main.c`): pad 0 is connected and carries
  only injected presses, through `ff7_pad_finish` (`src/host/ff7_pad_common.c`, the game's
  button mapping), as on Android and the Switch; `ff7_platform_pad_buttons` (the player's own
  buttons) stays 0, since `quickboot.cpp` stops at a real press. The window is NULL at 1280x720.
- **Left as is:** `could not open file C:\FF7\ff7input.cfg` (a fresh install has none; the
  pad works without it, as on Android), `COULD NOT CHANGE TO DIRECTORY C:\FF7\save` (no saves
  in the run directory), and one `GLITCH: Non-uniform scaling: 0.000000` as the credits start
  (frame 361, every base; not followed up).

## M2 game NRO and SD staging (Task 15)

- **Build:** `bash tools/nx/build_switch2.sh --game` makes `build/nx-game/ff7-recomp-nx.nro`
  (with `ff7-recomp-nx.elf` and the link map `ff7-recomp-nx.map`). It links `nx_main.c`'s main,
  `nx_entry`, `nx_game_platform`, the engine core with the lift (`ff7_core`, the guest at -O1),
  FFNx, and bgfx on OunceVK. `ff7_core`, `ffnx` and `nx_game_platform` call each other, so they
  are one `--start-group`/`--end-group`. The audio suspend hooks are named with
  `--require-defined`, so their objects are always linked.
- **Sizes (79f24b4 + Task 15, GCC 16.1 at -O1 for the guest):** `.text` 149.4 MB, `.bss` 38.4 MB,
  NRO 161.2 MB. The link takes about 33 s on the Mac.
- **Branch range:** `.text` is past the 128 MB reach of `BL`. GNU ld adds the long-branch veneers
  by itself (758 of them, `*_veneer` in the map), so the link needed no `-mcmodel=large` and no
  section splitting.
- **Compiler for FFNx: GCC (devkitA64), not clang.** GCC builds FFNx's and the port's sources
  with `-fms-extensions`, plus a few macros in `ffnx_prelude.h` for MSVC keywords that clang
  knows and GCC doesn't (`__int8/16/32/64`, `_inline`, `_ReturnAddress`).
- **`-fpermissive` is dropped:** all 95 FFNx and port sources compile without it. GCC therefore
  rejects a truncating `(uint32_t)pointer` cast in C++, as the Mac's clang `-Werror` does.
- **Other Switch-only build fixes:**
  - `_GNU_SOURCE` for `win32_compat.cpp`, for newlib's `strcasestr` and `FNM_CASEFOLD`.
  - `ffnx_guest_static.cpp` includes `<sys/mman.h>` only in flat mode.
  - imgui is built without its default shell functions (fork/execvp).
  - `link_stubs_switch.cpp` holds the FF8 stop whose name libstdc++ mangles with `[abi:cxx11]`.
- **Version:** `git describe --tags --always --dirty` is `FF7NX_VERSION`, the pipeline cache's
  key (`pipeline_cache.cpp` refuses to build on the Switch without it). The NACP holds at most
  15 characters, so it gets the abbreviated hash alone when the describe is longer. The NACP
  says "FF7 Recomp NX", by "ff7-recomp-nx". The icon is `docs/images/icon.svg` (the picture from
  `tools/make_icon.py`) converted by `sips` to a 256x256 JPEG, or libounce's default icon if
  that fails.
- **Renderer (FFNx nx-0008):** on the Switch, `bgfx::Init.fallback` is false. A failed init, or
  any renderer other than Vulkan, logs `ff7_bgfx_vk_trace()` to nx.log and ends through
  `nx_fatal`. The renderer type is also checked after every `bgfx::frame`: when the device is
  lost, bgfx's `flip()` swaps in its Noop renderer, and that ends the same way (M2-R31).
- **Exits run on the main thread (M2-R30):** the game NRO links with
  `--wrap=exit,--wrap=_exit,--wrap=abort`, so every call to them reaches `nx_exit.c` first.
  - On the main thread, they pass straight through.
  - On any other thread, the call is logged with its code and the caller's NRO offset (nm's
    addresses), the logs are synced, and the code is handed to the main thread
    (`nx_exit_handoff.c`, tested on the Mac). The thread then parks. `abort` hands over 134.
  - `nx_main`'s pump takes the code and calls `exit` on the main thread, so atexit runs in
    the order below.
  - Watchdog: if the main thread hasn't taken the code within 3 s, or the exit hasn't
    finished 10 s after it took it, the parked thread syncs and closes the logs and calls
    `svcExitProcess`.
  - `nx_fatal` off the main thread shows the error applet (in Application mode) or logs only,
    then takes the same route.
- **Back to hbmenu with no thread left running (M2-R32, M2-R34):** after exit's handlers run,
  any thread still alive would crash on its next wakeup once the loader reuses the memory, and
  under title takeover `svcExitProcess` shows the system error dialog. `svcGetThreadList` is
  not hinted for NROs on the Switch 2 (console run 1), so the NRO tracks its threads itself.
  - The game NRO links with `--wrap=threadCreate,--wrap=threadClose,--wrap=pthread_create`.
    libounce's pthread runs on `threadCreate`, so std::thread, `bx::Thread` and Mesa's threads
    are seen too. `nx_thread_reg.c` (tested on the Mac) keeps every thread not yet closed, and an
    inventory by creator (entry point and calling chain, as NRO offsets for `addr2line`).
  - Threads the NRO makes: the game thread (`nx_main`), the audren feeder, bgfx's render thread
    (`bx::Thread`), std::thread (mods, hext, FFNx's BC decode pool, DirectXTex), save-state jobs,
    Mesa's (`mesa_c11_thrd_create`), and the crash watchers (only with FF7_WATCH, FF7_MEMDIFF
    or FF7_WATCHDOG). The watchers are detached and loop forever, so they stop at the teardown's first step
    (`ff7_stop_watchdog`, ff7_crash.c: a stop flag, awaited at most 500 ms, logged as `[ff7] teardown: N watcher
    thread(s) stopped after M ms`); before 2026-12-16 one left running sent every exit to svcExitProcess (the HOME
    menu, no relaunch). The Mac runs check that line (`run_headless_mac.sh`, the watchdog is on in every run). win32_compat's multimedia timers are not linked: FFNx never sets one, and
    the game's `timeSetEvent` (ff7_winmm.c) is polled, with no thread. FFNx's `timeKillEvent` of an id
    its own table does not own (sfx.cpp kills the game's sfx timer) is forwarded to ff7_winmm.c and
    logs `[winmm] timeKillEvent(N): not an FFNx timer, forwarded ...`.
  - **Teardown, on the game thread:** an `exit` or `_exit` there, and the game's return, run
    `nx_exit_teardown` first. It calls `ff7_teardown` (ff7_boot.c), which:
    - closes the audio output, joining the feeder;
    - stops FFNx's timers;
    - runs FFNx's `common_cleanup` once (nx-0009): ff7sound.cfg, the audio engine, then
      `bgfx::shutdown`, which joins the render thread.

    Then every other registered thread is awaited, 1 s each. `test_title` calls `ff7_teardown`
    itself, so the Mac runs it too. `abort` skips the teardown.
  - **Teardown watchdog:** a teardown still running after 15 s ends the process from the pump.
    The clock starts in `ff7_teardown` itself (`ff7_teardown_set_watch`, which `nx_main`
    registers), so every path into the teardown is watched, test_title's direct call included.
  - The registry drops a thread only after its `threadClose` succeeded. Its lock is a libnx
    `Mutex` on the Switch: waiters sleep, and the holder inherits their priority.
  - **The way out:** the threads are counted BEFORE anything is given back (final review M-a).
    The guest window's atexit handler (and the heap restore's, should it run first) calls
    `nx_exit_before_release` first, right after the audio close. The parked threads see a
    "leaving" flag (polled every 10 ms) and call `threadExit`. Main waits for each (300 ms) and
    closes it, which unmaps its stack (the game thread's handle is `nx_main`'s `th`). Main then
    checks every remaining thread's handle and logs the inventory and the decision:
    `nx: exit: all N thread(s) made have ended ... -> return to hbloader`, or each thread still
    running and `-> svcExitProcess (HOME menu)`. With a thread still running (a handed-off
    `abort`, which skips the teardown, or an exit from a thread other than the game thread,
    which leaves the game thread running lifted code), the process ends right there with
    `svcExitProcess`: the window is not unmapped under a running thread and the heap is not
    restored, so the log ends with the decision instead of a crash report. So in nx.log the
    inventory and the decision now come before `atexit: guest window release begins`.
  - Going back to the loader, ended but unclosed threads (detached pthreads) are closed too, so
    no stack stays mapped. This takes the registry's `Thread` pointers, assuming each owner keeps
    its `Thread` until it closes it (`nx_exit.c`, final review M-b).
  - **`__wrap__exit` gives everything back first (final review I1).** Whichever path reaches it
    (exit's handlers already ran, or `_exit`/`abort` straight on main, which decide there
    without logging the inventory, including one during static initialisation), it follows the
    decision and, going back to the loader, runs `nx_exit_finish` (`nx_thread_reg.c`, tested on
    the Mac): the guest window's release, then the heap restore. Both are idempotent (after
    exit's handlers they are done already). If either fails, the process ends with
    `svcExitProcess` instead of handing the loader a shrunk heap.
  - `nx_log_close` is idempotent across threads (atomic exchange). audren's close waits at most
    1 s for its feeder.
- **Save folder:** `game/save` (the game's `C:\FF7\save`) is made by `stage_sd.py stage` and,
  when missing, by the NRO at start (logged): an FTP sync sends files only.
- **A refused launch says so before static initialisation (final review I1).** FFNx's
  file-scope statics map the guest window during static initialisation, before main. A launch
  that can't work (applet mode, `SystemResourceSizeTotal` 0, a failed heap split) used to fail
  there, in `guest_mem_init`, with no message, and return to hbmenu with the loader's heap still
  short by ~5.9 GB. Now `nx_main.c`'s `refuse_early`, a constructor at priority 200 (after
  libounce's malloc set-up at 101, before every default-priority constructor: libounce's
  `switch.ld` sorts `.init_array` by priority), asks `nx_launch_refusal_now`. On a refusal it
  runs `nx_startup`, which logs and shows the launch-problem text (hold R while starting a game)
  through `nx_fatal`; the exit gives the heap back. A fine launch leaves it at once.
- **Logs before main and FFNx.log:**
  - A failure in FFNx's guest static block (static initialisation, before `nx_startup` opens
    nx.log) appends one fsynced line with its rc to `nx.log`. The next boot's header follows
    that line. Then `nx_fatal_before_main` (`nx_launch.c`) shows a message the same way as
    `nx_fatal` (the launch refusal's text when there is one, else `ff7-recomp-nx could not
    start: <what> (rc N)`) and calls `_exit(1)`: no static destructor runs, and
    `__wrap__exit` releases the window and restores the heap before going back to the loader.
  - FFNx.log is in the game folder (`sdmc:/ff7-recomp-nx/game/FFNx.log`), not in `logs/`.
    `nx_log_sync_game` fsyncs it too, from the pump.
- **Exit order:** atexit is last-in, first-out. The handlers are registered in this order:
  1. `nx_startup` registers `nx_log_close`, the heap restore, then the guest window's release
     (right after the heap restore, so every fatal from there on releases the window first;
     FFNx's guest static block mapped it before main). `ff7_platform_guest_window_ready` and
     the bring-up's own call find it registered and do nothing more.
  2. The audio output opens audren, which registers its close. Since M3 Task 9 that is at startup
     (`ff7_dsound_open_output`, `ff7_boot.c`), before the game's `DirectSoundCreate` (which then finds it open).

  So exit runs: audio close, the threads counted (the decision), window release, heap restore,
  logs closed.
- **A boot failure says what failed (final review I2).** `ff7_boot_and_run` returns a host
  code when the boot fails before the game's entry runs (`ff7_boot.h`: 66 the game folder, 70
  the game's memory, 71 `ff7_en.exe` could not be mapped, 72 FFNx refused the exe);
  `ff7_boot_game_started` tells that apart from the game's own exit code. The game thread's
  teardown runs as usual; then main logs `nx: the game did not start: boot error N (<what>)`
  and shows `nx_boot_failure_message`'s text (`nx_pure.c`, tested on the Mac) through
  `nx_fatal`: what failed, the code, and what to do (for 72: not the Steam edition's 1.02 US
  `ff7_en.exe`; run the builder again to copy it; details in `game/FFNx.log`). A wrong exe
  passes `nx_first_missing`, which only checks that the file exists. A game exit shows no
  dialog.
- **Game files check:** before the game thread starts, `nx_first_missing` (`nx_files.c`) checks
  for `ff7_en.exe`, `data/lang-en/kernel/KERNEL.BIN`, `data/menu`, `data/sound/audio.dat`,
  `shaders/FFNx.flat.vk.vert` and `FFNx.toml`, in any case. A missing one gives
  `Missing game file: <path>. Run the builder again.` (M4a Task 10: the player's texts name the builder.)
- **Staging:**
  - `"$PY" tools/nx/stage_sd.py stage "<FF7 Steam install>" build/nx-stage` writes
    `build/nx-stage/sd/` as the SD card's root. That holds the NRO under
    `switch/ff7-recomp-nx/`, and `ff7-recomp-nx/game/` in the Android layout: `ff7_en.exe`,
    `data/` without lang-de/es/fr/ja, `shaders/*.vk.*`, FFNx's tables and
    `FFNx.template.toml`. Since M4a Task 9 the seed-only files (`game/FFNx.toml`, `boosters.txt`,
    `game/ff7input.cfg` since 0.3.0, `game/lighting/config.toml`, and `mods/profile.xml` with `--test-mods`) go to
    `build/nx-stage/sd-seed/` instead, with the same layout (M4a-R6).
  - `FFNx.toml` is FFNx's template with the Android launcher's settings at their defaults, plus
    `renderer_backend = 5`, `external_audio_sample_rate = 48000`, and, for the developer stager only,
    `trace_music` and `trace_sfx` (the builder leaves those out).
    `internal_resolution_scale` is 2, the launcher's cap for a 1080-line screen.
  - The game folder is about 2.9 GB. Staging copies only new or changed files.
  - `stage_sd.py push build/nx-stage [--host --port] [--reseed]` goes through the builder's `push`
    (`builder/ff7nx/ftp.py`, M4a Task 9): `ftp.py sync` of `sd/` to the card's root, then `sd-seed/` (the
    files that the launcher or the game edits: `FFNx.toml`, `boosters.txt`, `ff7input.cfg`,
    `lighting/config.toml`) only where the card has none.
    `--reseed` overwrites the card's seed files.

## M2 console bring-up (game NRO, Task 16)

The game NRO ran on the Switch 2 under KaiHEN, launched in title takeover, in two automatic runs
(`FF7_TEST_TITLE=1` in `sdmc:/ff7-recomp-nx/config/env.txt`) and one manual run. **M2's exit
test passed:** the title screen came up with its music, and the cursor moved. Round 2's build is
v2.0.10-76-g78d3822. The final review's fixes were confirmed on the console with
v2.0.10-85-gba9ce19 (rounds 3 and 4, below).

- **Boot time (round 2; round 1 matched within 0.1 s):**
  - first frame (screen 15): 2989 ms after start;
  - credits music (PRE, id 95) playing: 10717 ms, when the test presses Start to skip them;
  - title reached: 14173 ms, cursor 1 → 0.
- **Manual run (Zak):** the FFNx logo, the opening and the title, with music, cursor on the
  D-pad and the stick, HOME and back, and HOME → Close. All worked. Docked play is untested so far
  (Zak was away from his dock), and goes with a later build.
- **Exit, round 1: system error dialog.** The test's `std::exit` ran on the game thread.
  The exit wraps (`-Wl,--wrap=exit,_exit,abort`, `nx_exit.c`) handed it to the main thread,
  which found live threads (bgfx's render thread, Mesa's) and fell back to `svcExitProcess`.
  Under title takeover that shows the system's error dialog. `svcGetThreadList` can't help:
  on Switch 2 it is not hinted for an NRO.
- **Exit, round 2: a clean return to hbmenu in about 1 s.** Two fixes made the difference:
  - `ff7_teardown` (`src/host/ff7_boot.c`) runs on the game thread before the exit. It closes
    audio out, kills FFNx's timers, then runs FFNx's cleanup once (nx-0009). That cleanup's
    `bgfx::shutdown` joins the render thread, and `vkDestroyDevice`/`vkDestroyInstance` join
    Mesa's threads. It took 277 ms.
  - The NRO keeps its own thread registry (`nx_thread_reg.c`, wrapping `threadCreate`,
    `threadClose` and `pthread_create`). At the last atexit the main thread returns to hbloader
    only if every tracked thread has ended. In round 2: 6 made, 6 ended, and the parked game
    thread left and was closed. `svcExitProcess` (and its dialog) stays as the last resort, also
    used when the 15 s teardown watchdog fires.
- **Round 3 (v2.0.10-85-gba9ce19, final confirmation):** three launches, all clean returns to
  hbmenu. The last one started docked at 3840x2160 and was undocked to 1920x1080 mid-run
  (`bgfx::reset` handled it; the host heap stayed at about 2.1 GB free of 3 GB), with HOME and
  back. First frame 2817 ms; credits music at 10.6 s; title at 31.3 s, later than usual because
  of the dock and HOME pauses; cursor 1 -> 0 on one press. The exit log now counts the threads
  ("all 9 thread(s) made have ended") before "guest window release begins", then releases the
  window and restores the heap.
- **Round 4 (boot-failure dialog):** a 64-byte junk file put over `ff7_en.exe`. The game thread
  returned 71; main showed the error applet ("ff7_en.exe could not be loaded (boot error 71)
  …"); after OK, 1 thread made and ended, window released, heap restored, clean return to
  hbmenu. Zak: the wording is a bit verbose but fine (trim in M3 polish). The real exe was put
  back and its checksum checked.
- **Not testable on KaiHEN:** the early launch refusal (a priority-200 constructor that runs
  before FFNx's statics) needs a non-takeover launch (M2-R29, Switch 1 work).
- **HOME → Close** still ends with `svcExitProcess` on the applet's exit request (M2-R22), with no
  dialog.
- **Save folder:** FFNx needs `game/save` to exist (`COULD NOT CHANGE TO DIRECTORY C:\FF7\save`
  otherwise). It is now made at startup and by `stage_sd.py`.
- **Detached threads (M3 task 1):** libsysbase's `pthread_detach` returned ENOSYS (libounce defines no
  `__syscall_thread_detach`), so `std::thread::detach()` aborted. `nx_thread_detach.c` defines the hook: it
  marks the registry entry `detached` and touches nothing else (the thread still runs on its `Thread`). The
  main thread's pump joins each detached thread that has ended, every 100 ms (`nx_exit_reap_detached`): the
  join closes the handle and frees the struct, the wrapped `threadClose` drops the entry, and `nx: reaped N
  detached thread(s)` is logged at most once a second. So detached threads never reach the registry's 256 cap
  (which would force `svcExitProcess`). The hook's signature is inferred from libsysbase's tail call
  (PROVISIONAL until Q-M3-1). Static destructors never run at exit: `__libc_fini_array` is discarded by
  `--gc-sections`; only atexit handlers do.
- **Save states (M3 task 6, PROVISIONAL until Q-M3-4):** the host stack depth a state must match is measured from
  `game_thread`'s frame (`ff7_savestate_set_stack_top`); FFNx's shim keys are offsets from `__start__` plus the build
  id (`src/ffnx_port/shim_ids.cpp`, `FF7_SHIM_BASE_SYMBOL`); the build id is FF7NX_VERSION and a 64-bit hash of
  `[__start__, __rodata_start)` (~150 MB, hashed once at the first shim registration); a state from another build is
  refused, and so is one naming a shim key this run has not made (M3-R19: keys are looked up, never turned into an
  address). The save/load thread is joined, not detached; `ff7_teardown` waits up to 8 s for a save still being written
  (inside the 15 s teardown watchdog) and never joins a thread still running after that.
- **Mac host caps:** builds and tests run back-burner by default (`tools/caps.sh`: 3 jobs at
  background QoS). For full speed, use `FF7NX_FOREGROUND=1 FF7NX_JOBS=10`.

## M3: Switch 2 playable (milestone notes)

**Delivered, by task** (`git log --oneline 4717863..HEAD`):

1. Detached threads: `pthread_detach` works through a libsysbase hook; the pump reaps detached threads, bounded and verified.
2. Paths and boot: per-frame engine hook (boosters, achievements); M3 SD folders; files beside `game/`; steam and mods share one path function.
3. Fatal handling: fatal dialog holds the park watchdog; runtime `static_fatal` through main; one-write log lines; `crash.txt` history; `FF7_TEST_FATAL`.
4. Frame timing: per-mode frame-time histogram and OunceVK present stats in nx.log (see "Frame log" below).
5. Mac M3 field fixture: scripted headless steps (`--m3 field`); null host pointers pass as guest 0.
6. Save states: validate before commit, shim keys, Horizon stack depth, build guard, cross-launch resume; the thread is joined.
7. Mods: device-prefix paths, committed-only runtime vars, hext delayed log; staged DataTest/HextTest profile.
8. Movies: FFmpeg n9.0.2 cross-built for libounce; FFNx movies on Switch 2; the no-FFmpeg build advances a frame clock.
9. Audio hardening: output opens at start, soft limiter, audren wait timeout; winmm kill forwarding.
10. HD rumble back end (keeps its deadline across a pad style change).
11. In-game quick menu (FFNx overlay), booster icons, achievement banner, Quit; overlay toggle `FF7_QUICKMENU_OVERLAY=0`.
12. Soak and fixes: 30-minute soak script; `nx_exit_thread_count`; rename-replace helper (Horizon rename does not overwrite), so saves past the 2nd work; built-in m/w/M/W width fix; overlay fix nx-0012 (ImGui 1.92.9 `CmdListsCount`).
13. This exit-test preparation.

**Mac results** (`bash tools/nx_check.sh --full`, 2026-12-03, run alone at background QoS): 25 of 26 steps passed
on the first run; `build_headless_android_flat` failed because `src/host/ff7_headless_main.c` included
`<mach/mach.h>` unguarded (the soak's Mac stats, 36d9d0e). Fixed by guarding the include and the stats body with
`__APPLE__`; that step then passed on its own (the Mac build and run steps had already passed). The other
steps: lint, pytest, guest_mem, paths, nx_pure, audio_mix, ffnx_abi, pcrecomp selftests, mods, setup_guard, cast
census, m3_field, shaders, headless Mac and all bases, interp_difftest, ffmpeg_switch2, switch2 core/bringup/game,
Mac FFNx build and all bases, m3_savestate, m3_savestate_resume, m3_soak: all PASS. The game NRO was rebuilt and
staged with `--test-mods`.

**Console results** (Switch 2, 2026-12-03; builds v2.0.10-110-g326b23e, -122-gb66bca1, -123-gc236667): Q-M3-1 to
Q-M3-11 passed (details in `docs/NX_CONSOLE_QUEUE.md` "Done"). Highlights: 60 FPS steady (p99 <= 18 ms) in field,
battle, menu; save states 27 MB in 0.6 s with equal checksums and refusal checks; 30-minute soak, exit 0, 10 saves
and 10 loads, heap flat, 9 threads, p99 ~20 ms; quick menu readable docked (scale 6) and handheld (scale 3) after
nx-0012 (build 2 drew nothing); rumble on the Pro Controller and Joy-Con; font fix and five saves in a row.
Q-M3-12 (b) observed: no music after Continue from an md1stin save until the first battle is the original game's
behaviour. Load times were slow only with `FF7_PATH_TRACE=1` (an fsync per line).

**Decisions:** no PRs or issues to upstream FFNx; upstream to ff7-recomp-android only for something big; md1stin
music left as vanilla; a state made by another build is refused by design (resume needs the same build).

**Exit test (2026-12-03, build v2.0.10-131-g1c978eb):** passed. Q-M3-12 (a), Q-M3-14 and Q-M3-15 passed on the
console. Zak ruled Q-M3-13 passed: about 12 minutes of play over 3 launches, all clean exits, with the other gate
items already passed that day and the 30-minute soak standing in for the long run. A by-hand new game to the Sector 7
slums was waived. `nx_check --full` on the final tree (5cb1ab0 plus these docs): all 26 steps passed, Docker steps included.

**Open (carried to later milestones):**
- Field frame pacing. On the exit-test build, field frames over 25 ms were 1.0% and 1.85% per launch, against the M3-R2
  bar of under 1%. Most of the 1.85% is five 5 s windows where every frame took exactly ~200 ms, which looks like a
  clamp or a wait rather than load. The cause is not found yet. Battle met the bar (0.4-0.6%). M4a (Q-M4a-3,
  2026-12-04) measured about 0.25% in the field with the field movies' 66.7 ms frames left out (M4a ruling: they are
  content rate, not pacing; see "M4a"). Whether M3's ~200 ms windows were movie or load windows is unconfirmed.
- Each soak minute's max frame was ~75-101 ms (build 2). The frame log now writes from the pump ("window took" <= 0.17 ms
  on the console). Whether that was the cause is still to be confirmed with a soak comparing `FF7_FRAME_LOG=0`.
- The savestate script runs during the train-arrival scene, before the player has control; add a wait-for-control step.
- Quick menu pause limits:
  - docking with the menu open can black the held picture;
  - a load asked for in the hold during a transition is refused after 10 s;
  - the game's own save and load messages show only after the close;
  - a rumble that was playing is not restarted.
- Android-specific code is to be removed now that the repo is Switch-only (Zak, 2026-12-03). Done in M4a Task 7
  (`1313392`); the leftovers outside its scope are listed in "M4a" open items.

**Quick menu pause (added after the final review):** the quick menu now pauses the game while it is open: battle ATB
(the enemies' too), field and world-map movement, scripts, animation, minigames and the game's clocks (play time,
countdowns) stop, the picture stays with the menu over it, and sound and rumble are off. `FF7_QUICKMENU_PAUSE=0`
(env.txt) restores the old behaviour, where the game ran on behind the menu. See "In-game quick menu" below; console
check Q-M3-15.

## Frame log (M3 Task 4; off the game thread since the final review's I1)

- Every 5 s, nx.log gets one line per game mode seen (`nx: frames: mode M n N p50 ... p99 ... max ... >25ms K
  (buckets)`), the OunceVK present/acquire/submit stats (`ouncevk: ...`) and `nx: frames: window took X.XXms on the
  game thread`; after the first window, the display read-backs (`nwindowGetPresentInterval`,
  `vi2QueryDisplayRefreshRate`) once. The M3-R2 evidence.
- The game thread only formats these lines, into one of 4 static slots (`nx_frames_queue`, `src/nx/nx_frames.c`); the
  main thread's pump writes the queued slots every 100 ms (`nx_frames_drain`; one `nx_log_lines` write per slot) and syncs the
  logs right after (`nx_log_sync_all`). FF7_PERF's hitch lines go through a 64 KB ring of
  their own (`nx_frames_hring`) and are written just before a window's lines, when the ring
  is half full, or at the end (`nx_frames_drain_all`): no SD write of their own during a load. Before I1
  the game thread wrote and fsynced them itself, a stall every 5 s that the histogram left out (M3-R15) but the player
  saw. The window's formatting is now counted in the next frame like any other work. If the pump falls 4 windows
  behind, a window is dropped and the next slot says `nx: frames: N window(s) not logged: the pump was behind`.
- `FF7_FRAME_LOG=0` (env.txt): no frame log at all (no frame, display or OunceVK lines). Default on. Logged once at
  the first frame: `nx: frames: FF7_FRAME_LOG=0: the frame log is off ...`, or `nx: frames: frame log on: ...`.
- Tests: `tests/nx/test_nx_pure.c` (`test_frames`: lines, window boundary; `test_frames_queue`: order, full queue,
  wrap-around; `test_frames_hring`: whole records, a 40-hitch cluster, the wrap); `tests/nx/test_nx_log_stdio.c`
  (`nx_log_lines`).

## In-game quick menu (M3 Task 11)

The quick menu replaces Android's touch deck (spec 6.8): an ImGui window drawn by FFNx's overlay through bgfx
(`src/ffnx_port/quickmenu.cpp`; `patches/ffnx/nx-0010-overlay-gamepad.patch` lets the overlay run for it without
`enable_devtools`, with gamepad navigation, and draw its windows). PROVISIONAL until console check Q-M3-9 (the pause:
Q-M3-15).

- **Open:** hold Minus, then press Plus. From that press the game reads nothing from the pad (buttons, triggers,
  sticks); after the menu closes it keeps reading nothing until every button is let go (`src/host/ff7_pad_capture.h`,
  run by `ff7_pad_finish` on every read of pad 0, so the headless runner's injected presses drive it too). Minus alone
  still reaches the game until Plus is pressed, as with the Minus+L/R/Left/Right save-state shortcuts, which keep
  working (they do not fire while the menu holds the pad).
- **Rows:** Save state and Load state (a slot picker, 1-10, starting on the current slot; the slot chosen becomes the
  current one, so Minus+L/R use it), Speed 1x/2x/3x, Random battles on/off, Battle enhancement on/off, Auto battle on/off (the
  boosters' commands 1, 4, 5, 7, as the touch deck sent them), Game menu (presses Triangle, the game's menu button, through the
  inject path for 6 frames once every button is up; field and world map only), Quit (`exit(0)` from the game thread:
  the teardown, then hbmenu; ruling M3-R3). Up/down move, A chooses, B goes back or closes, Plus closes. Save and load
  are requested and serviced at the next frame's safe point. Every action logs `[quickmenu] <item>: ...` (ff7.log).
- **Booster icons** (top right: speed, no random battles, Battle+, Auto) while a booster is on, and the **achievement
  banner** (top centre, 6 s) after an unlock, through the same overlay.
- **Legibility:** ImGui's 13 px font and the style are scaled by a whole number, the framebuffer height / 360 (720p 2,
  1080p 3, 4K 6); `[quickmenu] overlay: framebuffer WxH, font scale N` is logged once per size. With the slot picker open the lines
  stand closer together, so that all 19 fit (`ff7qm::window_height`, checked at compile time for one more row or slot).
- env.txt (or the environment on the Mac), each logged once at the first frame:
  - `FF7_QUICKMENU=0`: the quick menu is off: the combo does nothing (Minus and Plus reach the game) and FFNx's overlay
    is not used for it (no icons, no banner).
  - `FF7_QUICKMENU_OVERLAY=0`: FFNx's overlay is not used (no menu window, no booster icons, no achievement banner; the
    overlay is never started for them). The combo still opens the menu and its actions work, undrawn. The fallback if
    the overlay misbehaves on a console. Logs `[quickmenu] FF7_QUICKMENU_OVERLAY=0: ...`; on, `[quickmenu] overlay: on`.
  - `FF7_QUICKMENU_COMBO=<names>` changes the combo: button names joined by `+`, every one but the last held, the last
    pressed (default `minus+plus`; names `minus plus l r a b x y up down left right lstick rstick`; an unknown name is
    logged and the default kept). Startup logs `[quickmenu] on: open with ...`.
  - `FF7_QUICKMENU_PAUSE=0`: the menu does not pause the game (it runs on behind the menu, only the pad held from it:
    the behaviour before the pause). Logs `[quickmenu] FF7_QUICKMENU_PAUSE=0: ...`; on (the default),
    `[quickmenu] pause: on (...)`.
  The decision is `ff7qm::switches_from` and `ff7qm::pause_from` (quickmenu.h), tested in
  `tests/ffnx_port/test_quickmenu.cpp`.
- **Pause** (`ff7r_pause_hold` in quickmenu.cpp, the state machine `ff7qm::Pause` in quickmenu.h, FFNx
  `patches/ffnx/nx-0013-quickmenu-pause.patch`). FFNx's `common_flip` asks `ff7r_pause_hold` at the end of every
  presented frame whether the game is held; while the menu is open the flip does not return to the game. It loops:
  the save-state call at the top of `common_flip` (the same call as every frame's, so a state saved or loaded in the
  hold has every frame's host stack depth), then a round: wait for the next 1/60 s, read pad 0, run the M3 fixture's
  script and the menu, and present the held picture again (`Renderer::ff7rPresentHeld`: the last frame's picture,
  still in the frame buffer, through the final pass, with the overlay over it). No game code runs in the hold, so:
  - the game's frame (battle ATB and every battle timer, field and world-map movement, scripts and animation,
    minigames) does not advance: it advances only when the mode's loop runs;
  - its clocks stand still: the play time and the countdown are advanced by a multimedia timer callback (0x40AB81,
    set with `timeSetEvent` at 0x40AB37; 0x444/65536 s per tick), and `src/hle/ff7_winmm.c` runs guest timer callbacks
    only when the game polls `timeGetTime` or `Sleep`. After the hold the timer is more than 4 periods behind and
    resyncs to now (one tick, no burst), and FFNx's limiter (`ff7_limit_fps`) runs the next frame at once and paces
    from it, so nothing catches up. The movie clocks (wall time: FFNx's FFmpeg player, `src/video/movies.cpp`,
    and the no-FFmpeg stub) leave the held time out (`ff7_game_paused_ms`), so a movie the menu paused carries on
    instead of dropping frames to catch up.
  - Sound: the output's sources and FFNx's SoLoud are paused as the focus park pauses them (`ff7_dsound_suspend`,
    `ff7r_ffnx_audio_suspend`) and resumed at the close; a park that ends while the menu holds the game leaves them
    paused. Rumble is set neutral at the pause.
  - It holds only at the end of a frame that was drawn and presented: with the speed booster's frame skipping, a
    skipped frame leaves an older picture and queued clears, so the hold waits for the next drawn frame (at most 2 at
    3x).
  - Save and load in the hold run at that safe point. A load lets one game frame run so the loaded state is drawn,
    then the game is held again (the sound stays off): `[quickmenu] pause: a state was loaded ...`, then
    `[quickmenu] paused again ...`. Game menu closes the menu (the game resumes, then Triangle is pressed once every
    button is up); speed and random battles change in the hold and take effect at the resume; Quit's `exit(0)` runs
    from a round.
  - Logs: `[quickmenu] paused (mode M <name>): ...` and `[quickmenu] resumed (mode M <name>) after S s held (N
    rounds); sound on` (ff7.log).
  - Known limits: docking or undocking while the menu is open makes FFNx rebuild its frame buffer, so the held
    picture behind the menu is lost (black) until the menu closes. A load the save-state code defers (the game in a
    nested loop such as a transition) waits up to 10 s and is then refused, since the hold stops the game reaching its
    own loop; close the menu and load again.
- Tests: `tests/nx/test_nx_pure.c` (`quickmenu_combo`, `quickmenu_masks_pad`), `tests/ffnx_port/test_quickmenu.cpp`
  (`quickmenu_actions`: the state machine, targets stubbed; `test_pause`: the pause's states) and
  `tools/run_headless_mac.sh --m3 quickmenu` (presses: the pause holds for 3 s with the game's timer tick (0x9A070C),
  the savemap play time and the game frame count unchanged, save slot 1 in the hold, close (all three move again), load and save slot 1 with the game running, open, load slot 1 in the hold (held again after one
  frame), Quit; exit 0 through the teardown, the log lines in order, every save and load at one host stack depth).

## Mods' patches: returns, settings, the exe header (after upstream 2.0.40 and 2.0.46, #134, #138)

- **Which `ret` ends an interpreted function** (`do_ret`, `src/interp/x86_interp.c`). One activation interprets a marked function and the patch code it
  calls; a lifted caller pushes no address but the mark 0xDEAD0000. In this order:
  1. through the slot, or (below the activation's own return slot) to the address, of a call made in it: back after that call. Upstream's rule. One
     exception: that slot holds the activation's own return address, as its callee popped its own and never came back: the end.
  2. to the address the activation was entered with, or to the mark, through whatever slot: the end.
  3. through a slot above its own return slot (unwinding; a function's end that the lift made a function of): the end, as it always was.
  4. else it is a jump, as on a CPU: `push address; ret`, or a return address kept in a register while the record of its call went (a callee that
     pops it and an argument and then calls). It goes on at the address as a `jmp` does: a lifted or replaced function runs as such.
     The same for a call's slot that holds another address by now (data behind the call skipped; `mov [esp], address; ret`).
  Upstream ends the function in case 4 (half of a patch applied, no message). An address that can be no code (not in the exe's sections, no
  function) ends it as before; so does a `ret` of case 3 to an address in the exe that follows no call. Those two say so, once a run: `[interp] ... a return to ...`.
  **After a lifted function entered by `jmp` or `push; ret`** (`do_jump`), by what was on the stack at the jump: the nearest call whose return address
  still stood there; else the address on top, when the function popped it and patch code had put it there (a call by hand; also in the place of
  the activation's own address, but there only when nothing else was popped); else a call whose address had been popped before the jump,
  which the function pushed again; else the end. One shape is left: the own address replaced, then a `jmp` to a lifted function that pops
  arguments too. It looks like a frame being left, ends the function and says so, if the address is in the exe and follows no call.
  Cases: `return_rule` in `tests/interp/difftest_main.c`.
- **A mod's FFNx setting** (`GameInstall::toml_value`) is written as it stands only when FFNx's own parser (toml++) takes it. FFNx drops the
  whole FFNx.toml at one bad line. What looks like a quoted text or a number and is none is written as a text, with a line in the
  launcher's log. In a list, bare (`a, [b`) or in brackets (`[dds, png]`), only the bad items become texts. In brackets means: the value's first
  bracket is closed by its last character, so `[Team] Some Name` is a text. FFNx uses a text where the setting is a text or a list of
  them (a list of one), and its default where it is a number or a switch. A list for a text's setting (`[Something]`) gives FFNx's
  default: better than the text, as nearly all of these settings are folders and file endings, and one named "[Something]" is hardly there.
- **A hext write over the end of the exe header's page** has a line of its own: which bytes were skipped and which written.

## Auto battle (upstream 2.0.72, #161)

`src/ffnx_port/battle_menu.cpp`; what it does in a battle is upstream's (docs/NOTES.md, 2.0.72). `ff7_bm_tick` runs once a game frame
(`companion_off.cpp`), command 7 of `ff7_boosters_command` switches it. Off at every start, stored nowhere.

- **Its button reaches the game only.** Upstream sends it the way of every injected press, which here also goes to the quick menu. Instead
  `ff7_pad_finish` asks `ff7_bm_pressed()` at each read of the pad, after the quick menu's view of it, and only while the player presses
  nothing: no combination (quick menu, save states, FFNx's shortcuts) can be completed by it. Nothing else holds the press. The answer
  is 0 as soon as the player has pressed something, the quick menu holds the pad, the battle is left, auto
  battle is switched off or a save state was loaded, also where no frame of the port follows (the game over picture, the pause).
- **A press is for one window, one member and one place of the hand** (`Place`): once the game took it, one of them differs, and the button is
  let go for good, between two reads of the same frame if need be. Upstream holds it for four frames whatever happened. At the
  "Original" rate that is long enough for the game's button repeat: the OK that opened the Limit list chose its first Limit, and the next
  member's menu got the last one's OK.
- **The player first.** `ff7_bm_player_input()` is called by `ff7_pad_finish` on what the hardware says (buttons, ZL/ZR, the left stick beyond
  12000 of 32767), before anything injected. Auto battle then gives up the move it was making (upstream finishes it) and waits 3 s. What
  the player opens from the command menu in that time, or while auto battle is off, stays the player's, with its target, whatever its window
  (upstream leaves alone only the lists of windows 4 to 7, and not the target chosen from them). That holds too when the player's OK comes
  while auto battle moves the hand: the menu is gone before the next frame, and the game's cursor tells whose command opened the window
  (the first one is auto battle's, any other the player's).
- **Nobody to attack** (no enemy in 0x9A889A, such as between two forms of a boss): the game puts the target hand on the party then, and
  upstream attacks a friend. Here auto battle does nothing at the command menu until an enemy can be chosen, and goes back there from
  its own target window or Limit list. Not in those: with ATB on "Wait" the battle's time stands still in them (0x4324B6, windows 0, 4 to 8
  and 0x18), so an enemy that needs time to come back never would. At the command menu it runs. Only a Limit meant for the party
  (target flag 2 clear) whose target window is already open is finished. An enemy that dies while the hand is on its way: another one is chosen.
- **A loaded state** with a window open: the game's cursor on Attack or Limit means that auto battle goes on with it; on any other command
  it is the player's choice, and auto battle waits for it.
- **Mods.** The game's instructions that hold the menu's addresses are compared (`k_menu_code`: addresses only, so a menu that is drawn
  otherwise passes) when it is switched on and at each battle's start. If one is changed: `[battle] auto battle stays off: ...`.
- Tests: `tests/nx/test_battle_menu.py` (a small battle menu, the real pad code), `tools/run_headless_mac.sh --m3 worldmap_auto` (two battles of
  the game fought without input) and `--m3 boosters`.

## Hotkeys (upstream 2.0.57 to 2.0.70, #149)

One click of a stick for one line of the quick menu. Launcher: Settings > Hotkeys, right after Controller (the fork's name for upstream's
Controls): speed, slow motion, random battles, battle enhancement, auto battle, save state, load state, each off (the default), L3 or R3;
and "Hotkey notes". Upstream takes any button of a handheld or keyboard; a Switch controller has only the stick clicks to spare.

- **Files.** `src/host/ff7_hotkeys.h` (pure: the settings' text, the clicks; the launcher, the pad and the game share it),
  `src/ffnx_port/hotkeys.h` (pure: what a click does), the glue in `quickmenu.cpp`. launcher.json has a string per action
  (`hotkey_speed`, ... = `off`, `l3`, `r3`) and `hotkey_notes`; Play writes those that are on to boosters.txt, and nothing when none is, so the
  file is 0.2.0's then.
- **Damaged settings** are off, one line each: the launcher's at Play, the game's (`[hotkeys] ...`) at its first frame. Two actions with one
  button: the first in the list has it, on the page too. Choosing a button on the page takes it from the row that had it.
- **The click** is found in `ff7_pad_finish`, on what the hardware says, after the quick menu has seen the pad, and taken out of what the game and
  FFNx read (L3: no shortcut mode; R3: no camera reset). It counts on the read in which the button goes down, once, however often the pad
  is read in a frame; the game thread takes it in `ff7_quickmenu_frame`. No click: while the quick menu has the pad or waits for the
  buttons to be let go; what is down at the first read of the game, after a loaded state, after a park (sleep, HOME), and after a second
  without a read. So a click made during a long loading stop and held to its end does nothing. A stick bounces: a new click needs the
  button up in every read for 50 ms (from the first read that found it up to the last, so one read that catches a bounce proves nothing, also at
  15 frames a second). A click that waited over 0.5 s to be taken is dropped with a line: clicks are taken where the game calls its frame limiter,
  and the game over screen (loop 0x4064D7) and the change of discs (0x4047F6) never do; at a change of modes a frame or two pass without
  it. All these times are wall clock, whatever the speed. Without a hotkey `ff7_pad_finish` asks one flag.
- **The button map** (config/buttons.txt) has no stick clicks, so L3 is always the left stick, on every controller.
- **The quick menu's combo** (`FF7_QUICKMENU_COMBO`) keeps its buttons: a hotkey on one of them is off, one line says so.
- **What it does** is what the quick menu's line does, through the same functions (slow motion: `ff7_boosters_command(6)`, which the menu has no
  line for). States: the current slot, the one the menu's picker starts on. In the menu a load takes a row, a slot and an OK, so it cannot
  happen by accident; upstream's hotkey loads at once. Here the first click asks (with the slot's place and time) and a second one within
  3 s loads. A click in the first 0.4 s is no answer and changes nothing. The question goes by itself, with another hotkey, the quick menu,
  another slot or another note on that line. An empty slot
  is not asked about. A save goes at once, as Minus+L does; the state it replaces stays beside it as `slotNN.ff7s.bak`.
- **Notes** are the boosters' and the save states' own, on FFNx's popup line. "Hotkey notes" off hides them for hotkeys only; refusals, errors
  and the question before a load are always shown.
- **Auto battle** counts the click as the player's hand, so its first move comes 3 s after it was switched on.
- Tests: `tests/nx/test_hotkeys.py` (the real pad code, quick menu and FFNx shortcut mode together), `tests/launcher/test_play.cpp`,
  `tools/run_headless_mac.sh --m3 hotkeys` (speed, a state saved and loaded, auto battle and slow motion in the real game).

## Rumble (M3 Task 10)

HD rumble on the Switch 2 (`src/nx/nx_rumble.c` pure mapping, `nx_platform.c` HID side). PROVISIONAL until console
check Q-M3-8. The game's rumble booster (`boosters.txt`: `rumble=0|1|2`, off/light/strong) decides what is asked for;
this back end plays it.

- `FF7_RUMBLE=0` (env.txt): the back end logs `nx: rumble: FF7_RUMBLE=0 ...` once and ignores every request (default on).
- `ff7_platform_rumble(amplitude 0..255, ms)`: equal low and high band amplitudes at 160 and 320 Hz, stopped by a
  deadline checked every frame (and every 100 ms by nx_main's pump). `ff7_platform_pad_rumble(0, left, right)`: left motor
  is the low band, right the high band (0..65535), held until the next call.
- The pad's style picks the handles (handheld, Pro Controller, Joy-Con pair: 2; a single Joy-Con: 1) and they are
  re-initialised when it changes; nx.log says `nx: rumble: N vibration device(s) ...` and one line per device (type,
  position, mounted) once per (re)initialisation. A failing vibration call logs its rc (first 5, then every 100th).
- Neutral output on focus park, at the system's exit request and in `ff7_teardown`.

## Audio switches (M3 Task 9)

env.txt (or the environment on the Mac); each logs its state once, at startup:

- `FF7_AUDIO_LIMITER=0`: no soft limiter on the mixed sum (default on: identity up to +-0.8, tanh-shaped above,
  so DirectSound + SoLoud at 0.7 each sum to 1.4 and come out at 0.999 instead of clipping). Logs `[audio]
  limiter: on|OFF ...` at open, and `[audio] limiter engaged: sum peak ...` at most once a second while it works.
- `FF7_AUDIO_EARLY_OPEN=0`: the output opens at the game's `DirectSoundCreate` as before (default: at startup;
  Android's AAudio keeps the old order unless `=1`). Logs `[dsound] output opened at startup` or the reverse.
- audren's feeder waits for the frame event in 100 ms slices and re-checks its shutdown flag after each timed-out
  slice (`[audio] audren: no frame event for ...` is logged when one times out; none at rest). PROVISIONAL until
  console check Q-M3-7. No switch: it is the same wait with a bound.

## Font width fix

- `FF7_FONT_WIDTH_FIX=0` (env.txt, or the environment on the Mac): the built-in letter-width fix is off (default on). FF7's
  glyph width table (guest 0x99DDA8, filled from window.bin) has 8 for m, w, M and W, which ink wider, so the next letter
  was overdrawn; once the game has filled the table, the frame hook (`ff7_hext_frame`) sets the four entries to 10 (width
  x2 in the field, x5/3 in the menu) and logs `[font] letter widths m w M W 8 -> 10 (FF7_FONT_WIDTH_FIX=0 disables)` (again
  if the game reloads the table). If any enabled mod's hext writes into the table (the UI mods do) the fix steps aside and
  logs `left at the mods' values`. Not in the Android app (`__ANDROID__`: upstream behaviour). Q-M3-11.

## M2 bring-up (console run #1, Task 14)

The bring-up NRO (`build/nx-bringup/ff7nx-bringup.nro`, commit 2ad92dd) ran on the Switch 2 under KaiHEN, launched in title takeover. The result was 59 `[check]` PASS and 0 FAIL, with no crash or freeze. Zak saw the colours cycle, A/B/X/Y set red/green/blue/white, and the tone play while Y was held.

- **Memory:**
  - The loader handed over an 8991 MB heap. The split kept 3072 MB for the host and gave 5918 MB back.
  - TotalMemorySize is 9120 MB, and SystemResourceSizeTotal is 48 MB.
  - Tick frequency is 31.25 MHz. Cores mask is 0x3f, and a thread on core 1 ran.
- **Guest window (R20):**
  - The base was 0x2980000000, whose low 32 bits are 0x80000000, inside the alias region at [0x296c200000, +128 GB).
  - 1 GB was committed in 32 MB steps at about 2.12 ms each (67 ms of commit calls in total). The pages read back as zero.
  - The pattern verify passed, both per step and over the whole GB (no aliasing).
  - `svcQueryMemory` reports physically mapped pages as type 0x05.
- **Unmap (open question from M1, now settled):** one `svcUnmapPhysicalMemory` call over the whole mapped block worked, even though that block was built from 32 separate 32 MB map calls. Release took 0.7 ms. After it, process memory used dropped from 4222 MB to 3198 MB, and the heap restore to 9066 MB succeeded.
- **Vulkan:**
  - OunceVK is Mesa NVK ("Switch 2 GPU (NVK model 0x808)", vendor 0x10de, maxTextureSize 32768). bgfx init took 89 ms.
  - The game ran at 60 frames/s. The GPU memory budget is about 2.79 GB, taken from the 3 GB host heap.
  - NVK prints "not a conformant Vulkan implementation" at start. It is harmless.
- **Display:**
  - Docking changes the window from 1920x1080 to 3840x2160 and back, and `bgfx::reset` handled both changes.
  - Each transition also sends PerformanceMode (0↔1) and costs about 20 frames for one second.
- **HOME (focus):**
  - The process was **paused outright** for 7.5 s. No FocusStateChanged (Background) message was ever handled, so the focus park never fired: 0 parks and 0 resumes. Only the loop-gap line recorded the pause.
  - On return, rendering and audio carried on with no intervention.
  - So on Switch 2 the focus park is effectively unused, and the OS suspend is enough. The park code stays in place for Switch 1 / applet mode.
- **Audio (audren):**
  - `audrvUpdate` before start returned 0x0.
  - The feeder ran on core 2 at about 48000 frames/s, in 100 mix calls a second, with no underruns logged.
  - It recovered by itself after the HOME pause. Its close on exit joined the feeder and exited audren cleanly.
- **Exit:** Plus led to `bringup done`. Then the audio closed, the guest window was released and the heap was restored, in that order. The process went back to hbmenu.
- **Not tested: the album / applet-mode launch message.** KaiHEN can't launch homebrew in applet mode yet. This is deferred to the Switch 1 work, and Zak accepted that.

## Memory spike (Task 9)

`tools/nx/memspike` → `/switch/ff7-recomp-nx/ff7nx-memspike.nro`. Its log is
`/ff7-recomp-nx/logs/memspike.txt`.

### Findings

#### 2026-12-02: first run on the Switch 2

Source: `build/memspike.txt` (464 lines, fetched with `ftp.py get`), from the 4487464 build. It
ran in title takeover with a full-memory title (ProgramId 0x0400486024dec000), and completed
cleanly: every probe released its memory and the loader's heap was made whole again.

**Decision R20: the backing for `guest_mem_horizon.c` is probe A2** (svcMapPhysicalMemory into
the alias region).

- **Reserve:** `virtmemAddReservation` of 4 GB (the 2 GB window plus the R17 guard) inside the
  usable alias region. Find the range with an `svcQueryMemory` walk, not `virtmemFindAslr`:
  libounce's virtmem keeps every Find* result out of the alias region, as libnx does, and A1
  shows the kernel refuses physical memory anywhere else.
- **Commit:** `guest_mem_os_commit` is `svcMapPhysicalMemory`, in 2 MB (or 32 MB) granules.
  Commits are idempotent (R16), so only uncommitted runs reach the kernel.
- **Release:** `svcUnmapPhysicalMemory`.
- **Base:** a 4 GB-aligned address + 2 GB, so the base's low 32 bits are 0x80000000 and a host
  pointer truncated to 32 bits lands in the guard (R12/R17). The alias region has plenty of
  room: C2 found a 4 GB-aligned 2 GB window at 0x2a00000000.
- **Startup check:** M2 checks SystemResourceSizeTotal at startup. If it is 0, it stops with a
  clear message: "launch the homebrew menu by holding R on a different game".

**Why not probe B.** B works: the heap grows in 32 MB steps, and each piece is
`svcMapMemory`'d into the stack region. But `svcMapMemory` only maps into the stack region,
which is exactly 2 GB and already holds the main thread's 1 MB stack (at 0x4af44da000). It
can't hold a 2 GB window, let alone the 4 GB window plus guard. B also unmaps 14 times slower
than A.

**Memory budget (title takeover, this title).** TotalMemorySize is 9120 MB, of which
TotalNonSystemMemorySize is 9072 MB.

- **At start:** the loader takes nearly all of it for the heap it hands over. That heap is
  9001 MB at 0x12c2273000, and UsedMemorySize was 9116 MB, which left 4 MB.
- **After the shrink:** the spike's `__libnx_initheap` shrank the kernel heap from 9066 MB to
  194 MB. That 194 MB is the loader's ~66 MB below the handed heap, plus the program's own
  ~128 MB (mimalloc: 129 MB). This gave 8872 MB back to the kernel, and UsedMemorySize fell
  to 244 MB.
- **What the program can take:** about **8.7 GB (8875 MB)**, as Total − Used. The largest heap
  the kernel accepts is 9068 MB, which is 8874 MB above the 194 MB.
- **What `guest_mem_horizon.c` needs:** the same shrink at start, and the heap made whole again
  before returning to the loader.

| Item | Value |
|---|---|
| Address space | 39-bit: AddressSpaceSize 512 GB; ASLR region 0x8000000, 524160 MB |
| Alias region | 0x296c200000, 128 GB; AliasRegionExtraSize 0, so all of it is usable |
| Heap region | 0x12be200000, 12 GB |
| Stack region | 0x4ac6000000, exactly 2 GB; the main stack (1 MB, type 0xb) at 0x4af44da000 |
| Shadow-stack region | 0 / 0 (types 37/38 return 0) |
| SystemResourceSizeTotal | 48 MB (0.4 MB used); depends on the title |
| Tick frequency | 31.25 MHz |
| A1: `virtmemFindAslr` window + svcMapPhysicalMemory | refused at once: 2001-0110 (InvalidMemoryRegion) |
| A2: alias window, 32 × 32 MB | 1 GB, 0 bad pages. Map 1981 µs per 32 MB (~62 µs/MB, likely the kernel clearing pages); touch (one u64 per page) 197 µs; unmap 29 µs. UsedMemorySize 244 → 1268 MB (+1024) |
| B: heap grow + svcMapMemory into the stack region | 1 GB, 0 bad pages. Per 32 MB: grow 1999 µs + map 45 µs; touch 325 µs; unmap 413 µs; heap restore 727 µs |
| B: one large heap grow | ~62 µs/MB (from 194 MB to 9068 MB, 8874 MB, in 552 ms). Shrinking back costs ~6 ms. Sizes over the limit fail at once with 2001-0132 (LimitReached) |
| C1: 4 GB-aligned 2 GB in the ASLR region | reserves (0x1200000000), but nothing can back that region |
| C2: 4 GB-aligned 2 GB in the alias region | 0x2a00000000, and it backs like A2 (32 MB: map 1977 µs, unmap 33 µs) |
| C3 | the heap region could hold a 4 GB-aligned 2 GB range; the stack region can't |
| `envHasNextLoad` | yes: "Quit to launcher" can relaunch the program (§6.4) |
| `appletGetAppletType` | 0 (Application); `envHasHeapOverride` yes |

**SystemResourceSize caveat.** Mesosphere's svcMapPhysicalMemory refuses a process with no
system resource (`ResultInvalidState`). nx2-flow has seen Switch 2 titles with 0 MB. This
title has 48 MB, so A2 worked here. On a title with 0 MB it is expected to fail, but that is
untested on the Switch 2.

**Still unknown, for M2:**

- Whether A2 works when the taken-over title's SystemResourceSize is 0 (expected: no).
- How svcMapPhysicalMemory performs with granules smaller than 32 MB (2 MB): only 32 MB
  pieces were measured.
- Whether the ~2 ms per 32 MB commit matters at boot. The arena's first commit is 32 MB,
  about 2 ms.
- The Switch 1 numbers, from a separate run later.

#### Switch 1

Run by Zak on 2026-12-16 (Q-S1-1) on a Switch OLED under Atmosphère, in title takeover, on six titles: four retail
games and two NRO forwarders. The probe builds with `make -C tools/nx/memspike CONSOLE=switch1`. It writes
`memspike-<program id>.txt` per title, so several titles can be probed in one sitting.

| Item | Retail titles | Forwarders |
|---|---|---|
| TotalMemorySize | 3189 MB | 3285 MB |
| The heap the loader hands over | 3183 MB | 3279 MB |
| Largest heap the kernel accepts | 3186 MB | 3282 MB |
| SystemResourceSizeTotal | 0 (all four) | 0 (both) |
| Stack region | 2048 MB | 2048 MB |
| Alias region | 64 GB | 64 GB |
| applet type | 0 (Application), heap override yes | the same |

- **Probe A** (`svcMapPhysicalMemory`, ASLR and alias windows) is refused on the first 32 MB on every title:
  rc 0xfa01 (2001-0125), as expected with no system resource memory.
- **Probe B** (heap grown 32 MB at a time, each piece `svcMapMemory`'d into the stack region) reached 1 GB on every
  title with 0 bad pages:
  - grow about 5.6 ms, map 0.08 ms and touch 0.8 ms per 32 MB;
  - unmap 0.83 ms per 32 MB.
- **The stack region** holds the main thread's 1 MB stack at a random place, so it cannot hold the 2 GB window plus
  its 2 GB guard (C3). Holding the guest's `[0, 0x6C000000)` alone leaves 320 MB.
- **Why the forwarders had about 96 MB more** is unexplained.

**Decision (Zak, 2026-12-16):** Switch 1 backs the guest window with the heap (probe B's route, committed on demand),
and Zak revisits it if it can't be made to run within the limits. The fallback is our own forwarder whose NPDM declares
system resource memory. Design: `docs/superpowers/specs/2026-12-16-nx-switch1-design.md` §6.6. Plan: S1a Tasks 4a
and 4b.
