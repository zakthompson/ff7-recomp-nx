# ff7-recomp-nx: Switch 1 support (design)

Date: 2026-12-16. Status: approved by Zak, 2026-12-16 (builder check done; section 11 lists Claude's calls).
Parent spec: `docs/superpowers/specs/2026-12-02-ff7-recomp-nx-design.md` (milestone M5, risks 3, 4 and 6). Follows the
0.1.0 release (`nx-v0.1.0`, Switch 2 only). Roadmap item 1 in the README.

## 1. Intent

0.1.0 plays FF7 on the Switch 2. Switch 1 support is the next item on the public roadmap: a Switch 1 owner should get
the same thing a Switch 2 owner gets today. They run the builder on their PC with their own FF7 (Steam), and they get
the launcher and the game on their console, with the same features.

The work happens on the `switch1` branch (worktree `~/repos/ff7-recomp-nx-switch1`). Nothing reaches `nx` until the
release, so fixes can land on `nx` in the meantime. At release time `switch1` is rebased onto `nx` first.

## 2. Goals

1. **Feature parity with the Switch 2 build (Zak),** except 120 FPS, which the Switch 1 can't show. That means the
   borealis launcher with all its pages (mods and catalogs, save states, saves, settings, how the game starts), the
   game with its boosters, the quick menu, save states, mods (data and hext), movies, rumble and the font width fix.
   Also the builder's guided start and FTP push.
2. **60 FPS in the unmodded base game** (the spec's M5 target, Zak 2026-12-02): field, world map, battle and menus,
   docked and handheld, in title takeover. It is measured early (section 6.3). If it falls short, Zak decides
   between relaxing the target and optimising for it (Zak, 2026-12-16).
3. **One package per PC OS, holding both kits.** The builder asks which console it is building for (section 6.5).
4. **The Switch 2 build does not regress.** Shared code stays shared, and the Switch 2 keeps passing its checks.

## 3. Non-goals

- **120 FPS on Switch 1.** Hide the row (M4b-R13).
- **Frame generation.** Not in 0.1.0 on any console (`FF7_FRAMEGEN OFF`), and lsfg is Vulkan-only anyway.
- **The launcher's FF7-menu styling.** Deferred, as on Switch 2 (Zak, 2026-12-14). The stock borealis look stays.
- **Applet-mode play.** About 3.2 GB is only there in title takeover. An applet-mode launch gets a clear refusal
  (section 6.6), not a reduced game.
- **Heavy texture mods that don't fit.** They may not fit in Switch 1 memory. S1b measures popular heavy mods, and
  the run-time rail catches an out-of-memory (section 6.6). Making them fit is not a goal.
- **The setup GUI** (roadmap item 2) and other roadmap work.

## 4. Anti-goals (what would make this a failure even if it works)

- **The Switch 2 build breaking or getting slower** because of Switch 1 changes.
- **Forking the code per console.** Use one tree, with differences behind `#ifdef __SWITCH2__` (or a CMake console
  option) in a few files, as the parent spec §6.3 says. No copied files per console.
- **Silent fallbacks.** If memory runs short, or a mod set is too big, or the launch is in applet mode, the player
  gets a message and the log gets a line. The game does not quietly drop textures or crash later.
- **Game bytes in anything published.** Same standing rule as before.

## 5. Constraints and facts

- **Test hardware (Zak, 2026-12-16):** a Switch OLED (so docked and handheld are both testable) on a recent, not
  latest, Atmosphère. Homebrew starts by holding R over a game; Zak's donor title so far is "Final Fantasy
  Resonance", and he has others. FTP is the ftpd app on port 5000 (`FF7NX_CONSOLE` in the worktree's `tools/env.local.sh`). It is up only while Zak isn't using the
  console. If it's down, queue the console checks and keep going (section 7). Block only when nothing else can move.
- **CPU:** four Cortex-A57 cores; games run them at 1020 MHz. The hardware's official top clock is 1785 MHz
  (Nintendo uses it for loading). `appletSetCpuBoostMode` raises the CPU but drops the GPU to about 77 MHz, so it
  helps only during loads. The Switch 2 kit compiles for
  `-mcpu=cortex-a78c+crypto` (`$DEVKITPRO/libounce/switch2_cpu.mk`), which the A57 can't run. Switch 1 uses
  devkitPro's flags: `-march=armv8-a+crc+crypto -mtune=cortex-a57`. So the game's compile flags differ per console,
  and the builder's compile cache must be keyed per console.
- **GPU:** the Tegra X1 (Maxwell). There is no Vulkan for homebrew. switch-mesa 20.1.0 (nouveau) gives EGL and
  OpenGL ES 3.x. deko3d 0.5.0 (the native API) is installed with libnx 4.12.0.
- **Memory:** about 3.2 GB for the process in title takeover, much less as an applet. The Switch 2 numbers for
  scale: the host heap is a build setting, `FF7NX_HOST_HEAP_MB` = 3072. At 4K about 0.9 GB of it was in use
  (2.1 GB free), and the guest window is committed on demand. These have to be re-sized for Switch 1 from
  measurements.
- **Guest window backing:** `svcMapPhysicalMemory` in the alias region (R20). Mesosphère refuses it for a process
  whose taken-over title has no system resource memory (SystemResourceSize 0). The NRO already checks this at
  start and refuses with a message ("hold R on a different game"). Which Switch 1 titles have it is unknown, and
  the probe reports it for the donor title. **Measured (Q-S1-1):** all six titles Zak tried have none, including
  two NRO forwarders. So Switch 1 needs the heap-backed window (section 6.6).
- **Toolchain:** libnx 4.12.0 and the Switch 1 portlibs are installed in `/opt/devkitpro`: switch-mesa, switch-sdl2
  2.28.5, switch-ffmpeg, switch-curl (TLS already comes from it on Switch 2), mbedtls, freetype, harfbuzz. libounce
  mirrors libnx's API, so most of `src/nx` should build as is.
- **Displays:** 1280x720 handheld, 1920x1080 docked, 60 Hz.
- **What carries Switch 2 assumptions today** (the start of an inventory; the first plan completes it):
  - `cmake/bgfx.cmake`: `FF7_BGFX_RENDERERS=nx` is Vulkan-only on OunceVK. `src/nx/nx_vk_imports.c` is OunceVK's.
  - `cmake/borealis.cmake`: Switch 2 only (`PLATFORM_SWITCH2`, SDL3, `BOREALIS_USE_VULKAN`). This fork's borealis
    also has Switch 1 paths: deko3d (`BOREALIS_USE_DEKO3D`, upstream borealis' and Moonlight-Switch's Switch 1
    choice), SDL2 + EGL/GL, and GLFW + EGL/GL.
  - `src/nx/nx_frames.c` (OunceVK profile stats), `src/ffnx_port/pipeline_cache.cpp` (the Vulkan cache id),
    the 120 Hz request (`nwindowSetFrameRates`, M4b-R13).
  - The kit: `tools/nx/build_kit.sh`, `make_kit.py`, `make_runtime_block.py`, `kit_gate.py`; the kit name
    `kit-switch2-<V>.zip` in `builder/ff7nx/kitformat.py`, `frozen.py`, `kit.py` and `tools/release/make_package.py`.
  - The builder: `stage.py` pins `renderer_backend = 5` (Vulkan); `guided.py` and `ftp.py` say "Switch 2".
  - Scripts: `tools/nx/build_switch2.sh`, `tools/build_ffmpeg_switch2.sh`, `tools/nx/memspike` (libounce).
  - Release: `.github/workflows/release.yml` (one kit, and the `checksums` job expects exactly one kit), the README
    ("Switch 1 is not supported yet"), `docs/RELEASING.md`.

## 6. Approach

### 6.1 Approaches considered (decided with Zak, 2026-12-16)

The foundations are not optional whichever way the work is ordered: the game has to fit in Switch 1 memory, and it
has to draw through OpenGL ES. The choice was how to order the rest around the 60 FPS checkpoint.

1. **Foundations first; parity work while the frame rate is measured. (Chosen.)** First the memory probe, then the
   game booting on OpenGL ES. A frame-time run goes into Zak's console queue, and the launcher, kit, builder and
   release work goes on while it waits. Optimisation, if Zak picks it, is its own phase once there are numbers. The
   cost is more parallel threads to keep track of.
2. **Strictly in order:** probes, then the frame-rate decision, then parity. Simpler, but the parity work would wait
   on console passes for nothing, because Switch 1 ships either way.
3. **Port everything, then measure.** The quickest way to a full-featured build, but the biggest unknowns (memory,
   the GLES renderer, the frame rate) surface last. A problem there could mean rework across everything.

The renderer itself has no real alternative: the Switch 1 has no homebrew Vulkan, and a bgfx deko3d backend would be
a new renderer. So the game uses bgfx's OpenGL ES backend on switch-mesa through EGL, and reuses upstream's Android
GLES shader path (parent spec §6.3).

### 6.2 Phase S1a: foundations

The output is a developer build of the game NRO for Switch 1, staged with `tools/nx/stage_sd.py`. It boots to the
title, plays, and logs frame times. Its parts:

1. **The memory probe on Switch 1.** Build `tools/nx/memspike` against libnx and run it in title takeover on the
   donor title. It should report:
   - the totals (TotalMemorySize, the heap the loader hands over, what is left after the shrink);
   - the alias region and whether `svcMapPhysicalMemory` works there;
   - SystemResourceSize;
   - how much the guest window can commit.

   This is the first console check, and it decides the Switch 1 memory split.
2. **A Switch 1 build configuration.** A console option in the CMake build (libnx and devkitPro's
   `Switch.cmake` toolchain, or libounce's `Switch2.cmake`) and `tools/nx/build_switch1.sh` beside `build_switch2.sh`.
   Platform code gets `#ifdef`s only where libnx and libounce really differ.
3. **The memory split for Switch 1.** `FF7NX_HOST_HEAP_MB` and the guest window's commit budget are set per console
   from the probe's numbers. When an allocation fails, the log names the budget it hit (no silent fallback).
4. **bgfx OpenGL ES on switch-mesa.** A new `FF7_BGFX_RENDERERS` value for Switch 1: OpenGL ES through EGL on
   `nwindowGetDefault()`, linked statically. FFNx's `renderer_backend` is staged per console. The ESSL shaders come
   from the Android path. switch-mesa differences in FFNx's shaders (parent spec risk 6) are fixed through
   `patches/<project>/nx-NNNN-*.patch`.
5. **Audio, input, display and files on libnx.** audren, PadState, HD rumble and the dock/undock resize should carry
   over. Check them on Switch 1 in the same console pass.
6. **A frame-time run, queued for Zak.** The developer build with the frame log on, unmodded, at FFNx's 60 FPS mode
   (`ff7_fps_limiter = 3`, the staged default): a field walk, a world-map run and a battle, docked and handheld.
   - **The bar** is M3-R2's: under 1% of frames over 25 ms per mode, with movie frames left out (content rate).
     The log also gives p50/p99 per mode.
   - **Clocks:** stock (CPU 1020 MHz, the game's GPU and memory clocks), logged at the start of the run. sys-clk
     must not be overclocking the donor title during the run.
   - **Resolution:** docked at the Switch 2's default `internal_resolution_scale = 2` and at 1; handheld at
     whichever the Switch 1 staging picks first, logged. Zak picks the Switch 1 default at the checkpoint, with
     the numbers.

S1a ends with a short report to Zak: the memory numbers, the frame-time numbers and what limits them (CPU in the
lifted code, FFNx, or the GL driver, as far as the logs show). This is the **60 FPS checkpoint**. Zak decides
between relaxing the target and phase S1c. He also picks the Switch 1 default render scale there, and whether
raising clocks within official limits is one of S1c's levers (section 6.4).

### 6.3 Phase S1b: parity (runs alongside the checkpoint)

Everything that makes it a release rather than a developer build. This work doesn't depend on the frame-rate
decision.

1. **The launcher on Switch 1.** The same borealis launcher and pages, built for Switch 1. Which borealis graphics
   path to use is the builder's call (section 9), with these constraints:
   - the launcher runs in its own process launch, so its memory doesn't compete with the game's;
   - the input, audio, keyboard and focus fixes in `patches/borealis/nx-*` must keep working;
   - the launcher's look matches Switch 2's.
2. **The Switch 1 kit.** `kit-switch1-<V>.zip`, built by `tools/nx/build_kit.sh` for each console: the runtime
   block built against libnx and the Switch 1 portlibs, Switch 1 `compile.args` (A57 flags) and the Switch 1 link
   script. Kit format 2 holds for both. `kit_gate.py` checks both kits.
3. **The builder picks the console.** The guided start asks "Switch 1 or Switch 2?" (remembering the last answer),
   and `--console switch1|switch2` covers scripts. The builder:
   - uses the matching kit from the package;
   - keeps separate compile caches per console. This comes for free: the object cache is already keyed on the
     kit's COMPILEVERSION, which hashes `compile.args`. A successful build prunes the other entries, so developer
     runs use one fixed `--out` folder per console;
   - stages that console's settings (renderer, scale cap, no 120 FPS);
   - says the right console in its messages.

   One NRO name and SD layout serve both consoles.
4. **The release.**
   - Each OS package carries both kits.
   - `release.yml` checks both kits' VERSION.
   - The `checksums` job expects two kits and three packages.
   - `docs/RELEASING.md` covers building both kits at the tag.
   - The README: what you need (either console), install, known issues per console, and the roadmap.
5. **Switch 1-only launcher behaviour.**
   - The 120 FPS row is hidden.
   - The renderer row stays hidden, as on Switch 2.
6. **Deferred items now due** (NX_NOTES "Open items for M5 and M6"):
   - the applet-mode refusal and the album-launch message (M2-R29). The check exists already (`nx_launch.c`: the
     applet type and SystemResourceSize at start); it only needs its console test, on Switch 1, where hbmenu can be
     opened from the album;
   - the focus park (unused on Switch 2), which gets a console check on Switch 1;
   - feeding `ff7r_display_hz` (M4b-R35);
   - Quick Launch (#118);
   - deleting the dead `battle_menu.cpp` code.

### 6.4 Phase S1c: performance (only if Zak chooses it at the checkpoint)

Driven by the S1a numbers, from the parent spec's list:
- **raising clocks within official limits** (the NRO sets the CPU, and if needed the GPU and memory clocks, through
  pcv/clkrst while the game runs, never past Nintendo's own top clocks; restored at exit). If Zak picks it, it is a
  launcher setting, and the heat and battery cost in handheld is part of the choice;
- console profiling;
- `-O2`/LTO for the generated code (the lift is at `-O1` today);
- making `g_mem_base` invariant;
- `appletSetCpuBoostMode` during loads only (it drops the GPU clock);
- the game thread on its own core;
- warmed shader and program-binary caches on the SD card;
- less GL state churn in bgfx's GLES backend;
- internal resolution choices.

Each change keeps the Switch 2 build's frame times the same or better. A compile-flag change that alters the lift's
cache key is noted, because it costs every player a full recompile.

### 6.5 Packaging: one package, two kits (Claude's call, not contested)

A kit is about 25 MB, small next to the bundled LLVM, so each OS package carries both. That gives one download per
PC, and the builder asks which console. Two packages per OS would double the release matrix for little gain.

### 6.6 Memory safety rails

- **At start:** the existing SystemResourceSize check, and the applet-mode check (6.3.6), both with messages that
  tell the player what to do.
- **Donor titles.** The probe ran on six titles (Q-S1-1). Every one had SystemResourceSize 0, so the kernel refused
  `svcMapPhysicalMemory`. The forwarders had about 96 MB more memory in all (3285 MB against 3189 MB).
- **The heap-backed window (Zak, 2026-12-16).** When the title has no system resource memory, the heap backs the
  window.
  - **Commit:** the heap grows in pieces (`svcSetHeapSize`), and each piece is `svcMapMemory`'d onto the window in
    the 2 GB stack region, on demand. Probe B measured about 6 ms per 32 MB, with no bad pages.
  - **Size:** the window is the guest's `[0, 0x6C000000)`, which is 1728 MB. That leaves 320 MB of the region for
    thread stacks.
  - **No guard:** there is no room for it. The log says so.
  - **Host holes:** the main thread's stack lies at a random place in the region. It is kept out of the window when
    possible, or put in the guest's unused gap below `0x33000000`. Failing both, it becomes a host hole: the arena
    and VirtualAlloc ranges move around it by the existing Android layout rule. (Changed 2026-12-23: the ranges stay in
    every session and the hole goes beyond the part of them the game uses, so that save states load after a new start:
    docs/NX_NOTES.md, "The guest's memory on Switch 1".)
  - **Titles that have system resource memory** keep the alias backend, and the Switch 2 is one of them.
    `FF7_GUEST_BACKEND` forces either backend.
  - **Fallback:** if this can't be made to run within the limits, the fallback is our own forwarder whose NPDM
    declares system resource memory. That needs installing, with sigpatches. Zak revisits it then.
- **Heavy mods: measured, not warned (Zak, 2026-12-17).**
  - **Why heavy mods matter here:** the Switch 1 game has about 2 GB in all, shared with the GPU. So a heavy texture
    pack could run out of memory on Switch 1 where it is fine on Switch 2.
  - **Why there is no launcher warning:** the size on disk is the wrong measure. Popular mods such as Echo-S are well
    over 1 GB on disk. What counts is the texture data resident at once, so a disk-size threshold would warn on mods
    that may run fine.
  - **What S1b does instead:** the Switch 1 parity console pass runs Echo-S and a second heavy, popular texture pack.
    It records the memory headroom: the heap and guest-window peaks, and the GPU and texture use where the logs show
    them.
  - **If they fit,** the run-time rail below is the only guard.
  - **If they don't,** a later change adds a warning based on the measured numbers. That is outside S1b.
- **At run time:** an out-of-memory in the guest window or the GPU budget logs the budget it hit and ends the game
  with the existing error dialog, back to the launcher. No partial textures.

### 6.7 Keeping Switch 2 whole

- `nx_check --fast` and the Switch 2 kit build stay green on every change.
- Before the release, the rebased branch gets a Switch 2 regression card from the same kit build, and Zak runs a
  short pass on the Switch 2: boot, a battle, a save state, the launcher.

## 7. Testing and the exit test

- **Console checks** go in `docs/NX_CONSOLE_QUEUE.md` (ids `Q-S1-<n>`) with the build, the steps, what to look for
  and the log lines Claude reads. The card files are pre-built at queue time. Reuse one fixed builder `--out` folder
  for Switch 1 so the cache survives.
- **The Mac** keeps doing what it can: the headless runner, the lint, the builder and release tests, and a
  Switch 1 kit/link check in `nx_check`.
- **The exit test** (M5, extended to parity) runs on the OLED, from a clean SD, with the release-style builder
  package and the Switch 1 kit:
  1. The builder (guided, Switch 1) pushes over FTP.
  2. The launcher installs a catalog mod, changes settings and plays.
  3. Unmodded, a frame-time log over a field walk, a world-map run and a battle, docked and handheld, meets the
     60 FPS target (or the one Zak set at the checkpoint).
  4. A save state is made, loaded, and loaded again after a relaunch.
  5. The quick menu works and pauses the game.
  6. Quit to launcher and Quit to hbmenu are both clean.
  7. A 30-minute soak with a flat heap.
  8. An applet-mode launch is refused with the message.

  Plus the Switch 2 regression pass (6.7).

## 8. Standing rules this work inherits

These are binding; the handoff and Claude's project memory have the detail.
- **The console exit path:** no code after the atexit handlers, no new `--wrap`, no IPC sessions held across
  `__appExit`, no new `svcExitProcess` paths. Function-local statics are constant-initialised and trivially
  destructible. Every dispatch that touches exit carries this rule.
- **Patches:** FFNx and borealis change only through `patches/<project>/nx-NNNN-*.patch`.
- **Resources:** `taskpolicy -b`, `FF7NX_JOBS=3`, one heavy job at a time, no reviewers alongside builds, never
  search `/` or the mounted volumes, large outputs in the store (this worktree has its own store, `FF7_NX_STORE`
  in its `tools/env.local.sh`).
- **Process:** superpowers. writing-plans per phase, then subagent-driven development: one implementer and a reviewer
  per task, a ledger at `.superpowers/sdd/<plan>/progress.md`, and a final whole-branch review. Give every agent its
  model explicitly.
- **Git:**
  - Commits go on `switch1` only. Messages are plain, with no attribution trailers.
  - `nx` gets nothing until the release rebase.
  - Never force-push `nx`, and never push upstream.
- **Releases:** publishing, tags and GitHub issues need Zak's approval.

## 9. Left to the builder

- The borealis graphics path for the Switch 1 launcher. deko3d is borealis' own Switch 1 path and avoids starting
  Mesa in the launcher. GL through EGL would share the game's driver. Pick by what keeps the nx patches working
  with the least new code, and say why in the plan.
- Whether FFmpeg comes from the switch-ffmpeg portlib or from `build_ffmpeg_switch2.sh` made console-generic.
  Matching the Switch 2's FFmpeg version is the tie-breaker.
- How the CMake console option is spelled, and how `src/nx` splits libnx/libounce differences.
- The numbers in the Switch 1 memory split, from the probe.
- Splitting S1a and S1b into plans (expected: one plan each, S1c separately if chosen).

## 10. Decided with Zak (2026-12-16, and 2026-12-17 where dated)

- **Approach 1** (section 6.1): foundations first, with parity work alongside the 60 FPS checkpoint.
- **60 FPS** is the goal. If the measurement falls short, Zak decides between relaxing it and optimising (S1c).
- **Clocks (Zak: "your option"):** the checkpoint measures at stock clocks. Raising clocks within official limits is
  an option Zak can pick at the checkpoint, alongside or instead of code optimisation.
- **The guest window's backing on Switch 1 (after Q-S1-1):** the heap-backed route (section 6.6), "and revisit if we
  can't get it running within restraints". Our own forwarder with system resource memory is the fallback.
- **`switch1` stays local** until the release rebase onto `nx`, then it is pushed once. It is not pushed as a backup
  before then, so it never needs a force-push.
- **No mod-size warning (2026-12-17).** It is dropped from S1b in favour of a measurement (section 6.6). The parity
  pass runs Echo-S and a second heavy texture pack on Switch 1, and records the heap, guest-window, GPU and texture
  headroom. A warning built on the measured numbers is a follow-up, needed only if they don't fit.
- **Versioning (2026-12-17).** 0.2.0 is the first release with Switch 1. Any release before it is a bugfix and bumps
  only the patch version.
- **The exit test runs at release time (2026-12-17).** The full exit test (section 7) runs at release, from
  `docs/RELEASING.md`. S1b's own console proof is its two parity passes, Q-S1-5 and Q-S1-6.
- **The 60 FPS target is kept (2026-12-17, the S1a checkpoint).** 60 FPS, with under 1% of frames over 25 ms.
- **No S1c now (2026-12-17).** The 10 s hitch is fixed first and the world map measured; then S1c is revisited. If
  S1c comes, raising clocks within the official limits is one of its levers, used only where a measurement shows a
  shortfall.
- **The Switch 1 default render scale stays 2 (2026-12-17).** No code change: `FF7L_SWITCH1_SCALE_CAP` stays 2.

## 11. Calls made after the builder check (Claude's; Zak can overrule)

- **The 60 FPS bar** is M3-R2's (under 1% of frames over 25 ms, movie frames left out), at FFNx's 60 FPS mode.
- **Render scale:** the frame-time run measures docked at scale 2 (the Switch 2's default) and at 1. The Switch 1
  default and the staged cap were decided at the checkpoint (section 10: scale 2).
- **A SystemResourceSize 0 donor:** try other titles first. A different window backing is a question for Zak only if
  most titles fail (section 6.6). All six failed, and Zak chose the heap-backed route (section 10).
- **The compile cache** needs no new key. Developer runs keep one `--out` folder per console.
