# ff7-recomp-nx S1a: Switch 1 Foundations Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** A developer build of the game NRO that boots, plays and logs frame times on a Switch 1 (OLED, title
takeover), plus the memory and frame-time numbers for the 60 FPS checkpoint (design §6.2).

**Architecture:** One tree builds for both consoles.
- **The console comes from the toolchain:** libounce's `Switch2.cmake` defines `__SWITCH2__`; devkitPro's libnx
  `Switch.cmake` doesn't. CMake derives `FF7NX_CONSOLE` (switch1/switch2) from the toolchain, and C/C++ code splits
  on `__SWITCH2__` in the few places libnx and libounce differ.
- **Rendering:** Switch 1 draws through bgfx's OpenGL ES backend on switch-mesa through EGL (renderer set
  `nx-gles`). It uses the ESSL 310 shaders that `tools/compile_shaders.sh` already builds (`*.gles.*`).
- **Memory:** the heap split becomes per-console limits. Switch 1 keeps a guest *budget* in place of a physical
  reservation for the whole 2 GB window.
- **The guest window's backing:** every Switch 1 title Zak tried has SystemResourceSize 0 (Q-S1-1), so
  `svcMapPhysicalMemory` is refused. When a title has none, the window is backed by the heap instead: the heap grows
  in pieces and each piece is `svcMapMemory`'d into a window in the 2 GB stack region, committed on demand (Zak,
  2026-12-16; Tasks 4a and 4b).
- **Order:** 1, 2, 3, 4a, 4b, 4, 5, 6, 7. The memory probe and the bring-up NRO run first on the console. Then comes the game NRO (with M4a's
  stub launcher; borealis is S1b), then the frame-time run.

**Tech Stack:**
- C11/C++17.
- devkitA64 GCC with **libnx 4.12.0** via `$DEVKITPRO/cmake/Switch.cmake` (Switch 1), and libounce via
  `$DEVKITPRO/libounce/cmake/Switch2.cmake` (Switch 2, unchanged).
- switch-mesa 20.1.0 (EGL, GLESv2, glapi, drm_nouveau).
- bgfx (OpenGL ES 3.1), FFNx (ported), FFmpeg n9.0.2.
- Python 3 (pytest), Ninja.

**Spec:** `docs/superpowers/specs/2026-12-16-nx-switch1-design.md` (§5, §6.2, §6.6, §7, §8, §10, §11). Parent:
`docs/superpowers/specs/2026-12-02-ff7-recomp-nx-design.md` §6.2–6.3.

## Global Constraints

- **Worktree:** `~/repos/ff7-recomp-nx-switch1`, branch `switch1`. It has its own store (`FF7_NX_STORE` in its `tools/env.local.sh`).
  - Commits go on `switch1` only: plain messages, **no attribution trailers**, and explicit paths (`git add <paths>`).
  - `switch1` stays **local**: no push until the release rebase onto `nx` (Zak, 2026-12-16).
  - Never touch `nx` or the main checkout `~/repos/ff7-recomp-nx`.
- **The Switch 2 build does not regress** (design §2.4, §4).
  - After every task that touches shared code, `bash tools/nx/build_switch2.sh --game` still links.
  - `bash tools/nx_check.sh --fast` passes.
  - The Switch 2 heap limits stay 3072/2304/1024 MB (Task 3's test pins them).
- **One tree** (design §4): differences go behind `#ifdef __SWITCH2__` or `FF7NX_CONSOLE`. No copied files per
  console.
- **No silent fallbacks:** every behaviour change has a toggle or a log line. If memory runs short, the log names the
  budget it hit.
- **Patches:** FFNx, bgfx, borealis and pcrecomp change only through new `patches/<project>/nx-NNNN-<slug>.patch`
  files, applied by `tools/setup.sh`.
  - Export after committing in the external repo: `git -C external/<p> diff --binary HEAD~1 > patches/<p>/nx-NNNN-<slug>.patch`.
  - The next free numbers today: bgfx `nx-0003`; check `command ls patches/<p>` for the others.
- **Console exit path (it once broke KaiHEN):**
  - no code after the atexit handlers;
  - no new `--wrap`;
  - no IPC session held across `__appExit` (open, use and close services like clkrst within one function);
  - no new `svcExitProcess` paths;
  - function-local statics are constant-initialised and trivially destructible;
  - the final link never passes `--wrap`.
- **Resources:**
  - Every build runs through `tools/caps.sh` (`taskpolicy -b`, `FF7NX_JOBS=3`), one heavy job at a time, with no
    reviewer running alongside a build.
  - Never search `/` or the mounted volumes (find, grep -r, mdfind); stay inside the repo and `/opt/devkitpro`.
  - Large outputs go under `build/` (the store).
- **The console:** Switch 1 FTP is `<console-ip>:5000` (`FF7NX_CONSOLE` in this worktree's `tools/env.local.sh`).
  - Committed files never name the console's IP or a machine path (`tests/release/test_public_scan.py`).
  - FTP is down while Zak uses the Switch: queue the check in `docs/NX_CONSOLE_QUEUE.md` as `Q-S1-<n>` and keep
    going. Block only when no other task can move.
  - Pre-build the card files when queuing.
  - Push with `tools/nx/stage_sd.py push` or `tools/nx/ftp.py`, never a plain sync over seed files.
- **The Switch 1 display:** 1280x720 handheld, 1920x1080 docked, 60 Hz. libnx's default window is 1280x720; docked
  1080p must be asked for.
- **No game bytes** in anything committed.

## Review Focus

1. **Shared-code guards flipped:** a `#ifdef __SWITCH2__` written the wrong way silently changes the Switch 2. The
   Switch 2 game must still link (every task), and the Switch 2 limits are pinned by a test (Task 3).
2. **A donor title with SystemResourceSize 0:** the heap-backed window takes over, logged, with no refusal; an
   applet-mode launch still gets the refusal message, with no crash and no hang. Pinned by Task 4b's
   `nx_launch_problem` cases and the Q-S1-2 guest window check.
3. **Docking and undocking on Switch 1:** the picture follows 1280x720 ↔ 1920x1080 through `bgfx::reset`, with no
   stretched or black frame left. Pinned by Task 4's `nx_display_target` test and the Q-S1-2 dock check.
4. **Guest memory past the Switch 1 budget:** the commit failure is logged with the budget and the game ends with
   boot error 70 or the error dialog, never a hang or a later fault. Pinned by Task 3's split tests and its log-line
   check.
5. **Cortex-A78C code in the Switch 1 NRO** (an illegal instruction on the A57): a Switch 2 flag leaking into a
   Switch 1 object or library (the build, FFmpeg). Pinned by Task 1's flag check and Task 5's FFmpeg flag check.

---

### Task 1: The console switch in the build, and the Switch 1 core

**Files:**
- Create: `tools/nx/build_nx.sh` (the body of today's `build_switch2.sh`, taking `--console switch1|switch2`)
- Modify: `tools/nx/build_switch2.sh` (becomes `exec bash "$ROOT/tools/nx/build_nx.sh" --console switch2 "$@"`)
- Create: `tools/nx/build_switch1.sh` (`exec ... --console switch1 "$@"`)
- Modify: `src/nx/CMakeLists.txt` (derive `FF7NX_CONSOLE`; header comment says both consoles)
- Modify: `cmake/bgfx.cmake` (accept `nx-gles` in `FF7_BGFX_RENDERERS`; refuse mismatches; `nx-gles` body comes in Task 5)
- Modify: `src/nx/nx_platform.c`, `src/nx/nx_frames.c` (guard the four libounce-only calls)
- Modify: `tools/nx_check.sh` (`--full` gains `switch1_core`)
- Test: `tests/nx/test_console_flags.sh`

**Interfaces:**
- Produces:
  - **CMake:** `FF7NX_CONSOLE` (`switch1` when `NX_ROOT` does not match `libounce`, else `switch2`), set before
    `ff7core.cmake` is included. Every later CMake change keys on it.
  - **Build script:** `build_nx.sh --console switch1|switch2 --core|--bringup|--game`. Output goes to
    `build/nx-<mode>` for switch2 (unchanged paths: the kit and nx_check rely on them) and `build/nx1-<mode>` for
    switch1.
  - **Toolchain:** `--console switch1` uses `$DEVKITPRO/cmake/Switch.cmake` and passes `-DFF7_BGFX_RENDERERS=nx-gles`.
  - **Renderer values:** `FF7_BGFX_RENDERERS` accepts `android|noop|nx|nx-gles`. `nx` with `FF7NX_CONSOLE=switch1`
    is a FATAL_ERROR, and so is `nx-gles` with switch2.

- [ ] **Step 1: Write `tests/nx/test_console_flags.sh`.** It reads `build/nx1-core/compile_commands.json` (configure
  with `-DCMAKE_EXPORT_COMPILE_COMMANDS=ON`) and asserts:
  - every compile line holds `-mtune=cortex-a57`;
  - none holds `cortex-a78c`;
  - none holds `-D__SWITCH2__`.

  With `--switch2` it checks `build/nx-core` the other way round: every line has `-mcpu=cortex-a78c` and
  `-D__SWITCH2__`. The script exits 0 with `PASS` and the line count, and 1 naming the first offending file.
- [ ] **Step 2: Run it.** `bash tests/nx/test_console_flags.sh`. Expected: FAIL, because `build/nx1-core` doesn't
  exist yet.
- [ ] **Step 3: Implement the build split.**
  - Add `build_nx.sh` and the two wrappers.
  - Derive `FF7NX_CONSOLE` in `src/nx/CMakeLists.txt`, log it with `message(STATUS ...)`, and add
    `CMAKE_EXPORT_COMPILE_COMMANDS ON`.
  - Do the `FF7_BGFX_RENDERERS` validation in `bgfx.cmake`. For now `nx-gles` gets the noop renderer definitions
    plus `__NX__` on bx; Task 5 fills it in.
  - Guard `nwindowSetFrameRates`, `nwindowSetModeDimensions`, `nwindowGetPresentInterval`, `nwindowGetVi2Display`
    and the `ouncevk/profile.h` stats with `#ifdef __SWITCH2__`. On Switch 1, `nx_platform.c`'s 120 Hz request logs
    `nx: 120 Hz request skipped (Switch 1: 60 Hz only)` once and keeps `g_fr_max` at 60.
- [ ] **Step 4: Build the Switch 1 core.** `bash tools/nx/build_switch1.sh --core`. Expected: `== nx1-core built`.
  This compiles the lift for the A57: about 26 minutes at 3 jobs, run alone. Fix compile errors in `src/` with
  `__SWITCH2__` guards only where libnx really lacks the API, and log each one in the ledger.
- [ ] **Step 5: Run both flag checks.** `bash tests/nx/test_console_flags.sh` and, after
  `bash tools/nx/build_switch2.sh --core`, `bash tests/nx/test_console_flags.sh --switch2`. Expected: both `PASS`.
- [ ] **Step 6: Check Switch 2 still builds.** `bash tools/nx/build_switch2.sh --game` (links) and
  `bash tools/nx_check.sh --fast`. Expected: both pass. Add `step switch1_core bash tools/nx/build_switch1.sh --core`
  and the flag check after it to `nx_check.sh --full`.
- [ ] **Step 7: Commit** `tools/nx/build_nx.sh tools/nx/build_switch1.sh tools/nx/build_switch2.sh src/nx/CMakeLists.txt
  cmake/bgfx.cmake src/nx/nx_platform.c src/nx/nx_frames.c tools/nx_check.sh tests/nx/test_console_flags.sh` with
  "nx: Switch 1 build configuration (libnx toolchain, FF7NX_CONSOLE, build_nx.sh); the core compiles for the A57".

### Task 2: The memory probe on Switch 1 (console check Q-S1-1)

**Files:**
- Modify: `tools/nx/memspike/Makefile` (`CONSOLE ?= switch2`; `switch1` includes `$(DEVKITPRO)/libnx/switch_rules`;
  the output is `ff7nx-memspike-<console>.nro`)
- Modify: `tools/nx/memspike/source/main.c`
- Modify: `docs/NX_CONSOLE_QUEUE.md` (add Q-S1-1), `docs/NX_NOTES.md` ("Memory spike": a Switch 1 subsection placeholder)

**Interfaces:**
- Produces: `make -C tools/nx/memspike CONSOLE=switch1` builds `tools/nx/memspike/ff7nx-memspike-switch1.nro`. The
  log goes to `sdmc:/ff7-recomp-nx/logs/memspike.txt` (unchanged path).

- [ ] **Step 1: Make the probe build per console.**
  - `#ifdef __SWITCH2__` only where libounce-only calls appear.
  - Add these lines, logged on both consoles:
    - `spike: console switch1|switch2`;
    - `spike: stack region 0x.. size N MB`, and whether probe B could hold the 2 GB window plus its 2 GB guard
      there (design §6.6);
    - `spike: SystemResourceSizeTotal N MB` (already logged; keep the wording).
  - Probe A2's commit target `TARGET` stays 1 GB on both consoles: Switch 1 has about 3.2 GB.
- [ ] **Step 2: Build both.** `make -C tools/nx/memspike CONSOLE=switch1` and `make -C tools/nx/memspike CONSOLE=switch2`.
  Expected: both NROs are made, and `aarch64-none-elf-objdump -d` of the switch1 ELF shows no instruction the A57
  lacks. Check with `aarch64-none-elf-objdump -d <elf> | grep -cwE 'ldadd[a-z]*|cas[a-z]*|swp[a-z]*|ldapr[a-z]*'`, which must
  print 0 (LSE and RCpc are ARMv8.1+).
- [ ] **Step 3: Queue Q-S1-1** in `docs/NX_CONSOLE_QUEUE.md`.
  - **Staging:** the NRO at `sdmc:/switch/ff7-recomp-nx/ff7nx-memspike.nro`, pushed with `tools/nx/ftp.py put` if FTP
    answers (`python3 -I tools/nx/ftp.py ls /`, which reads `FF7NX_CONSOLE`), else left staged under
    `build/nx1-stage-memspike/`.
  - **Steps for Zak:** hold R on the donor title, start "FF7NX memory probe", wait for "done", and press Plus.
    Repeat with one other game if the log says SystemResourceSizeTotal 0.
  - **What Claude reads:**
    - TotalMemorySize, the handed heap, Total−Used after the shrink, the largest heap accepted;
    - A2's result and its µs per 32 MB;
    - SystemResourceSizeTotal and the stack region lines;
    - the applet type.
- [ ] **Step 4: Commit** `tools/nx/memspike/Makefile tools/nx/memspike/source/main.c docs/NX_CONSOLE_QUEUE.md docs/NX_NOTES.md`
  with "nx: memory probe builds for Switch 1 (Q-S1-1 queued)".

### Task 3: Per-console heap limits and the guest budget

**Files:**
- Modify: `src/nx/nx_pure.h`, `src/nx/nx_pure.c` (limits become a struct per console)
- Modify: `src/nx/nx_initheap.c` (use `nx_heap_limits_current()`; the refusal text names the budget)
- Modify: `src/nx/CMakeLists.txt` (`FF7NX_HOST_HEAP_MB`'s default depends on `FF7NX_CONSOLE`)
- Modify (only if it doesn't already log the refused commit with its rc and mapped total): `external/pcrecomp/runtime/recomp32/guest_mem_horizon.c`
  via a new `patches/pcrecomp/nx-NNNN-guest-commit-refusal-log.patch`
- Test: `tests/nx/test_nx_pure.c`

**Interfaces:**
- Produces:

```c
typedef struct { uint32_t default_host_mb, keep_mb, min_host_mb; } nx_heap_limits;
nx_heap_limits nx_heap_limits_for(int switch2);          /* pure: both consoles' values, testable on the Mac */
nx_heap_limits nx_heap_limits_current(void);             /* nx_heap_limits_for(1) under __SWITCH2__, else (0) */
nx_heap_plan nx_heap_split(uint64_t override_bytes, uint64_t want_host_bytes, uint64_t granule,
                           const nx_heap_limits *lim);   /* the old rule, with lim's keep/min in place of the macros */
```

- The Switch 2 values stay `{3072, 2304, 1024}`.
- The Switch 1 values are **provisional** `{2048, 640, 1024}`: a 512 MB guest budget plus the system resource and
  slack. The Switch 2 runs committed about 44 MB of guest memory and used about 0.95 GB of host heap at 4K. Task 7
  replaces them with values from Q-S1-1 and Q-S1-3, recorded as a ruling.
- `NX_HEAP_DEFAULT_HOST_MB`, `NX_HEAP_KEEP_MB` and `NX_HEAP_MIN_HOST_MB` are removed. No caller keeps a console
  constant.

- [ ] **Step 1: Write the failing tests** in `tests/nx/test_nx_pure.c`, `test_heap_limits`:
  - **Switch 2 pinned:** `nx_heap_limits_for(1)` equals `{3072, 2304, 1024}`. `nx_heap_split(8991 MB, 3072 MB, 2 MB,
    &sw2)` gives host 3072 MB and gives back 5919 MB.
  - **Switch 1 fits:** with `sw1 = nx_heap_limits_for(0)`, `nx_heap_split(2900 MB, 2048 MB, 2 MB, &sw1)` gives host
    2048 MB (2900−2048 ≥ 640).
  - **Switch 1 shrinks the host:** `nx_heap_split(2500 MB, 2048 MB, 2 MB, &sw1)` gives host 1860 MB (2500−640).
  - **Switch 1 refuses:** `nx_heap_split(1500 MB, 2048 MB, 2 MB, &sw1)` gives host 0 (1500−640 < 1024).
  - **Launch problem** (applet type 0, SystemResourceSize 0): `nx_launch_problem` returns the hold-R message, for
    both consoles' limits.
- [ ] **Step 2: Run the tests.** `bash tools/test_nx_pure.sh`. Expected: compile FAIL (no `nx_heap_limits`).
- [ ] **Step 3: Implement the limits.**
  - Add the struct and the functions; pass `&lim` everywhere `nx_heap_split` is called.
  - The refusal in `nx_initheap.c` reads: `"Not enough memory for ff7-recomp-nx: the loader's heap (N MB) is too
    small (it needs at least H MB for the game and G MB for its guest memory). Start it with title takeover (hold R
    while starting a game)."`
  - `nx_heap_log_boot` logs `nx: heap limits (switch1|switch2): host H MB, guest keep K MB, min host M MB`.
  - If `guest_mem_horizon.c` doesn't already log a failed `svcMapPhysicalMemory` with its rc and the MB mapped so
    far, add that line in the patch: `[guest_mem] commit refused rc 0x.. at N MB mapped`. The kernel's limit is the
    budget, so the line names the MB.
- [ ] **Step 4: Run the tests.** `bash tools/test_nx_pure.sh`. Expected: PASS, including `test_heap_limits`.
- [ ] **Step 5: Check both consoles.** `bash tools/nx/build_switch1.sh --core`, `bash tools/nx/build_switch2.sh --game`
  and `bash tools/nx_check.sh --fast`. Expected: all pass.
- [ ] **Step 6: Commit** the touched files (plus the pcrecomp patch if made) with "nx: per-console heap limits;
  Switch 1 keeps a guest budget, not the whole window (provisional until Q-S1-1)".

### Task 4a: The heap-backed window's placement and the guest layout around it (pure, Mac-tested)

**Files:**
- Modify (patch `patches/pcrecomp/nx-0008-stack-window-pick.patch`): `external/pcrecomp/runtime/recomp32/guest_mem_pick.h`,
  `guest_mem_pick.c`
- Test: `tests/nx/test_guest_mem_pick.c` (built by `tools/test_guest_mem.sh`)
- Modify: `src/host/ff7_boot.c` (the layout picker takes the window's host-owned ranges in base memory)
- Test: the layout picker's test (add `tests/host/test_ff7_layout.c` and wire it into `tools/test_guest_mem.sh`, or
  the nearest existing Mac test of `ff7_boot.c`, if there is one)

**Why:** in the stack region the window cannot hold its 2 GB guard, and the main thread's 1 MB stack sits at a random
place in the region (Q-S1-1: 0x2767813000 in [0x273be00000, 0x27bbe00000)). The guest needs `[0, 0x6B010000)`:
- the exe at `[0x00400000, 0x00B6F000)`;
- the arena at `[0x33000000, 0x5B000000)` and VirtualAlloc at `[0x5B000000, 0x6B000000)` (`src/hle/ff7_hle.h`);
- FFNx's static block at `0x6B000000` (64 KB, `src/ffnx_port/ffnx_guest_static.cpp`).

So the window is `0x6C000000` bytes (1728 MB, 2 MB aligned), which leaves 320 MB of the region for thread stacks.
A used block that cannot be kept out of the window becomes a *host hole*: a guest range the game must never use.

**Interfaces:**
- Produces (pcrecomp, pure):

```c
typedef struct { uint32_t lo, hi; } gm_hole;   /* guest offsets [lo,hi) a used host block takes inside the window */
/* A 2 MB-aligned base in [lo,hi) (the stack region) for a size-byte window. map/n is the region's block walk
 * (gm_region, as gm_pick_base). In order of preference:
 *   1. every used block lies outside [base, base+size);
 *   2. the used blocks inside fall within guest [pref_lo, pref_hi) (the unused gap: 0x01000000..0x33000000);
 *   3. the used blocks inside fall at guest offsets >= min_hole and clear of every avoid range (the exe below
 *      0x01000000; FFNx's static block [0x6B000000,0x6B010000)).
 * Returns 0 when no base qualifies. Writes up to max_holes holes (guest offsets, page-rounded) and their count. */
uint64_t gm_pick_stack_window(const gm_region *map, size_t n, uint64_t lo, uint64_t hi, uint64_t size,
                              uint32_t pref_lo, uint32_t pref_hi, uint32_t min_hole,
                              const gm_hole *avoid, size_t n_avoid,
                              gm_hole *holes, size_t max_holes, size_t *n_holes);
```

- Produces (ours): `ff7_pick_layout` keeps the usual layout unless a hole touches `[FF7_ARENA_LO, FF7_VM_HI)`; then
  arena and VirtualAlloc move into the largest gap that is clear of every hole, by the Android rule that already
  exists (the occupied list is the holes, not `/proc/self/maps`). It logs the move. The usual layout is kept whenever
  it can be, so save states keep their addresses.

- [ ] **Step 1: Write the failing tests.** Use a 2048 MB region with one used 1 MB block at offset S, and window
  `0x6C000000`.
  - `S = 100 MB`: the block lies below the base (preference 1), and there are no holes.
  - `S = 1900 MB`: base = region start, and there are no holes.
  - `S = 700 MB`: the hole is inside guest `[0x01000000, 0x33000000)`.
  - `S = 1500 MB`: the hole is at guest offset ≥ `0x33000000` and clear of `[0x6B000000, 0x6B010000)`.
  - A region of 1500 MB returns 0.
  - Two used blocks: both are handled, or the function returns 0.
  - The layout picker, given a hole inside the arena: arena and VirtualAlloc lie in one gap clear of the hole,
    and the arena is at least `FF7_ARENA_NEED`. With no hole, or a hole in the gap: the usual layout.
- [ ] **Step 2: Run them.** `bash tools/test_guest_mem.sh` (and the layout test). Expected: FAIL (no function).
- [ ] **Step 3: Implement both** (the pcrecomp half in `external/pcrecomp`, committed there and exported as
  `nx-0008`). Expected: PASS. The existing `gm_pick_base` tests still pass.
- [ ] **Step 4: Check.** `bash tools/nx_check.sh --fast`. Expected: pass.
- [ ] **Step 5: Commit** with "nx: placement of a heap-backed guest window in the stack region, and the guest layout
  around host holes (pure)".

### Task 4b: The heap-backed guest window on Horizon

**Files:**
- Modify (patch `patches/pcrecomp/nx-0009-heap-backed-window.patch`):
  - `external/pcrecomp/runtime/recomp32/guest_mem_horizon.c` (the second backend);
  - `guest_mem.c` and `guest_mem.h` (the granted window size, the guard dropped when the backend has none, and the
    holes).
- Modify: the `GUEST_WINDOW_SIZE` bound users in `src/` (`ff7_savestate.c`, `ff7_crash.c`, `ff7_virtual.c`,
  `ff7_boot.c`, `ffnx_guest_static.cpp`) take `guest_mem_window_size()` where they mean "inside the window".
- Modify: `src/nx/nx_pure.c` (`nx_launch_problem`: SystemResourceSize 0 is no longer a problem in title takeover;
  applet mode still is) and its test in `tests/nx/test_nx_pure.c` (Task 3's SystemResourceSize-0 case flips).
- Modify: `src/nx/nx_guest_window.c` (its log line names the backend; the release check covers it).
- Modify: `tests/nx/bringup/main.cpp` (asks `guest_mem_init(GUEST_WINDOW_SIZE, 0)`, accepts the granted size,
  and commits 1 GB or the budget if that is lower).

**Interfaces:**
- `guest_mem_os_reserve(uint64_t size, uint64_t want_base, uint64_t *granted, int *guard_ok)`: the backend says what
  it gave. The alias backend gives `size` with the guard, as today. The heap backend gives `0x6C000000` with no guard.
  `guest_mem_window_size()` returns the granted size. `guest_mem_init`'s idempotence compares the *requested* size.
- `size_t guest_mem_holes(gm_hole *out, size_t max)`. `guest_mem_commit` refuses a range that overlaps a hole and
  logs `[guest_mem] commit [lo,hi) overlaps the host hole [lo,hi)`.
- **The backend choice:** the alias backend (`svcMapPhysicalMemory`, unchanged) when SystemResourceSizeTotal > 0; the
  heap backend when it is 0. `FF7_GUEST_BACKEND=alias|heap` in the environment forces one. Either way it logs
  `[guest_mem/nx] backend heap|alias (SystemResourceSizeTotal N MB[, forced])`.
- **The heap backend:**
  - **Reserve:** walk the stack region (`InfoType_StackRegionAddress/Size`), call `gm_pick_stack_window` (Task 4a),
    then `virtmemAddReservation`, so that libnx thread stacks stay out of the window. Log the base, the size, `no guard`
    and each hole.
  - **Commit:** in 2 MB granules. For each granule of the range not yet mapped, grow the heap (`svcSetHeapSize`, up to
    32 MB at a time) and `svcMapMemory` the new heap piece onto the granule. Keep each granule's source address. A
    refusal logs Task 3's `[guest_mem] commit refused rc 0x.. at N MB mapped ...` line and rolls back this call's
    pieces.
  - **Release:** `svcUnmapMemory` every mapped granule, then shrink the heap back to its size before the first commit
    (so `nx_heap_restore` can make the loader's heap whole), then `virtmemRemoveReservation`. Every failure is logged.
- **The exit path is unchanged in shape:** `nx_guest_window_release` (atexit, and nx_exit's steps) still runs before
  `nx_heap_restore`. There are no new atexit handlers, `svcExitProcess` paths or `--wrap`s.

- [ ] **Step 1: Write the failing tests.**
  - `nx_launch_problem`: applet type 0 with SystemResourceSize 0 gives NULL; applet type ≠ 0 gives the message.
  - The pcrecomp Mac tests (`tools/test_guest_mem.sh`, the POSIX backend): a granted window smaller than requested
    makes `guest_mem_window_size()` return it, and a commit over a hole returns -1. Use the POSIX backend's test hook,
    or a fake `guest_mem_os_reserve` in the test.
- [ ] **Step 2: Run them.** Expected: FAIL.
- [ ] **Step 3: Implement.** Commit in `external/pcrecomp`, then export `nx-0009`. Then make the `src/` changes.
- [ ] **Step 4: Run the Mac tests.** `bash tools/test_nx_pure.sh` and `bash tools/test_guest_mem.sh`. Expected: PASS.
- [ ] **Step 5: Build both consoles.** `bash tools/nx/build_switch1.sh --core` (and `--bringup` if Task 4 is done),
  then `bash tools/nx/build_switch2.sh --game`, then `bash tools/nx_check.sh --fast`. Expected: all pass. The Switch 2
  donor has SystemResourceSize 48 MB, so it keeps the alias backend; its log line says so.
- [ ] **Step 6: Console check.** The bring-up's guest window check on Switch 1 (Q-S1-2, which Task 4 queues). It must
  show `backend heap`, the 1 GB (or budget) commit with fresh pages reading zero, the release with nothing left
  mapped, and the loader's heap made whole.
- [ ] **Step 7: Commit** with "nx: a heap-backed guest window when the title has no system resource memory
  (svcMapMemory into the stack region, committed on demand)".

### Task 4: bgfx OpenGL ES on switch-mesa, and the Switch 1 bring-up NRO (Q-S1-2)

**Files:**
- Modify: `cmake/bgfx.cmake` (`nx-gles`)
- Create, if bgfx's EGL context needs Switch code: `patches/bgfx/nx-0003-nx-egl-gles.patch` (`glcontext_egl.cpp`:
  `BX_PLATFORM_NX` takes `EGL_DEFAULT_DISPLAY` and the `NWindow*` nwh, with EGL linked statically and no `dlopen`)
- Create: `src/nx/nx_display_target.c`, `src/nx/nx_display_target.h` (pure)
- Modify: `src/nx/nx_platform.c` (on Switch 1, set the window to the operation mode's size at start and on
  `AppletMessage_OperationModeChanged`)
- Modify: `src/nx/CMakeLists.txt` (link `EGL glapi drm_nouveau` for `nx-gles`; the bring-up takes either renderer
  set; `nx_display_target.c` goes in `nx_platform`)
- Modify: `tests/nx/bringup/main.cpp` (the renderer follows the build)
- Modify: `tools/nx/build_nx.sh` (`--bringup` for switch1 passes `nx-gles`)
- Test: `tests/nx/test_nx_pure.c`
- Modify: `docs/NX_CONSOLE_QUEUE.md` (Q-S1-2)

**Interfaces:**
- Consumes: `FF7NX_CONSOLE` and `build_nx.sh` (Task 1).
- Produces:

```c
typedef struct { uint32_t w, h; } nx_dims;
nx_dims nx_display_target(int switch2, int docked);  /* switch1: docked 1920x1080, handheld 1280x720;
                                                         switch2: {0,0} (libounce's nwindowSetModeDimensions(0..) picks) */
```

- `bgfx::RendererType::OpenGLES` is the renderer on `nx-gles`. It runs with `BGFX_CONFIG_RENDERER_OPENGLES=31` and
  every other renderer off, never falling back.

- [ ] **Step 1: Write the failing test.** `test_display_target`:
  - `nx_display_target(0,1)` is `{1920,1080}`;
  - `nx_display_target(0,0)` is `{1280,720}`;
  - `nx_display_target(1,x)` is `{0,0}`.
- [ ] **Step 2: Run it.** `bash tools/test_nx_pure.sh`. Expected: compile FAIL.
- [ ] **Step 3: Implement `nx_display_target`** and use it in `nx_platform.c` on Switch 1:
  - call `nwindowSetDimensions` with the target size;
  - log `nx: window WxH (docked|handheld)`;
  - mark the size changed, so the game's existing `bgfx::reset` path runs.

  Run `bash tools/test_nx_pure.sh`. Expected: PASS.
- [ ] **Step 4: Fill in `nx-gles` in `bgfx.cmake`** (OPENGLES=31, everything else 0, `__NX__` on bx, link
  `EGL glapi drm_nouveau nx`), plus the bgfx patch if bgfx won't create the EGL surface on `BX_PLATFORM_NX` as is.
- [ ] **Step 5: Make the bring-up NRO follow the build.**
  - Under `nx-gles` it inits `RendererType::OpenGLES` with no fallback. Its FAIL/fatal texts and trace helper say
    OpenGL ES.
  - It logs `GL_VENDOR`, `GL_RENDERER` and `GL_VERSION` (through bgfx's caps or one `glGetString` after init).
  - It clears to the cycling colour.
  - Its existing checks (cores, guest window, audren, pad, display, focus, TLS) run unchanged.
- [ ] **Step 6: Build it.** `bash tools/nx/build_switch1.sh --bringup`. Expected:
  `build/nx1-bringup/ff7nx-bringup.nro` is made. `bash tools/nx/build_switch2.sh --bringup` still builds.
- [ ] **Step 7: Queue Q-S1-2.** It can run in the same console pass as Q-S1-1.
  - **Steps:** hold R on the donor title, start "ff7nx bring-up", and leave it 10 s.
    - Undock and dock again; the picture must fill the screen each time.
    - Press HOME and come back.
    - Press a few buttons, then Plus.
  - **Claude reads:** every `[check]` line, the guest window's `backend heap` lines (Task 4b), the GL strings, `nx: window` lines across the dock changes, the audren
    tone check and the focus park lines.
- [ ] **Step 8: Commit** with "nx: bgfx OpenGL ES on switch-mesa (nx-gles) and the Switch 1 bring-up NRO (Q-S1-2 queued)".

### Task 5: The game NRO on Switch 1 (Q-S1-3)

**Files:**
- Modify: `tools/build_ffmpeg_switch2.sh` → rename to `tools/build_ffmpeg_nx.sh` with
  `--switch1|--switch2|--mac`, leaving a `build_ffmpeg_switch2.sh` wrapper (same FFmpeg n9.0.2 and component list;
  switch1 uses libnx's `switch_rules` flags and outputs to `build/ffmpeg-switch1`)
- Modify: `cmake/ffnx_deps.cmake` (or wherever FFmpeg's path is set) to pick `build/ffmpeg-$FF7NX_CONSOLE`
- Modify: `src/ffnx_port/pipeline_cache.cpp` (the cache build id is `nx-mesa-gles-<VERSION>` on Switch 1)
- Modify: `builder/ff7nx/stage.py` (a `console` parameter: the FFNx overrides and the shader set per console)
- Modify: `tools/nx/stage_sd.py` (`--console switch1|switch2`, default switch2; the default NRO is
  `build/nx1-game/...` for switch1)
- Modify: `tools/nx/build_nx.sh` (`--game` for switch1 passes `nx-gles` and requires `FF7NX_LAUNCHER=stub` until S1b)
- Test: `tests/nx/test_stage_sd.py`, `tests/nx/test_console_flags.sh` (an FFmpeg check)
- Modify: `docs/NX_CONSOLE_QUEUE.md` (Q-S1-3)

**Interfaces:**
- Consumes: the `nx-gles` renderer and the bring-up proof (Task 4); the heap limits (Task 3).
- Produces:
  - `stage_sd(src, out, *, console="switch2", ...)`. The default keeps today's behaviour.
  - `FFNX_OVERRIDES_FOR(console) -> list[tuple[str, str]]`: switch2 is today's list. switch1 has `renderer_backend`
    `"1"` (OpenGL, which FFNx maps to OpenGLES), and `internal_resolution_scale` `"2"` until Task 7.
  - The staged shaders are `*.gles.*` for switch1 and `*.vk.*` for switch2. The error for a missing set names it.

- [ ] **Step 1: Write the failing tests** in `test_stage_sd.py`:
  - **switch1:** `test_stage_switch1_gles` checks that staging with `console="switch1"` writes `FFNx.toml` with
    `renderer_backend = 1`, copies only `*.gles.*` shaders, and raises `StageError` mentioning "OpenGL ES shaders"
    when none exist;
  - **switch2 unchanged:** `test_stage_switch2_unchanged` checks `renderer_backend = 5` and `*.vk.*` only.
- [ ] **Step 2: Run them.** `$PY -m pytest tests/nx/test_stage_sd.py -k "switch1 or switch2_unchanged" -v`.
  Expected: FAIL.
- [ ] **Step 3: Implement the per-console staging** in `stage.py` and `stage_sd.py`. Run the same pytest. Expected:
  PASS. The full `tests/nx/test_stage_sd.py` passes too.
- [ ] **Step 4: Build FFmpeg for Switch 1.** `bash tools/build_ffmpeg_nx.sh --switch1`. Extend
  `test_console_flags.sh --ffmpeg switch1` to check that `build/ffmpeg-switch1/config.log` (or the configure command
  it records) holds `cortex-a57` and no `a78c`. Expected: PASS.
- [ ] **Step 5: Give the pipeline cache a Switch 1 build id,** and build the game.
  `FF7NX_LAUNCHER=stub bash tools/nx/build_switch1.sh --game`. Expected: `build/nx1-game/ff7-recomp-nx.nro`, with the
  ELF's checks (static-init threads, the `__wrap_` guard) passing as on Switch 2. A shader that switch-mesa rejects at
  run time (Q-S1-3's `FFNx.log`) is fixed with a new `patches/ffnx/nx-NNNN-*.patch` or in `src/ffnx_port/shader_gles*.cpp`
  (ours), never by editing `external/` without a patch (parent spec risk 6).
- [ ] **Step 6: Check Switch 2.** `bash tools/nx/build_switch2.sh --game` and `bash tools/nx_check.sh --fast`.
  Expected: pass.
- [ ] **Step 7: Stage and queue Q-S1-3.** `$PY tools/nx/stage_sd.py stage --console switch1 "$FF7_INSTALL" build/nx1-stage`,
  and push if FTP answers.
  - **Steps for Zak:** hold R on the donor title and start ff7-recomp-nx; the stub screen's Play starts the game.
    1. Credits and title with music.
    2. New game.
    3. Walk the reactor to the first battle and fight it.
    4. Quick menu → save state, then load it.
    5. Undock and dock once.
    6. Quick menu → Quit to hbmenu.
  - **Claude reads:** first-frame and title times, `[ffnx]` renderer lines, any GL or shader errors in `FFNx.log`, the
    frame lines, the heap and guest window lines at exit, and a clean exit.
- [ ] **Step 8: Commit** with "nx: the game NRO builds for Switch 1 (OpenGL ES, stub launcher); per-console staging
  and FFmpeg (Q-S1-3 queued)".

### Task 6: Clocks in the log, the frame report and the frame-time run (Q-S1-4)

**Files:**
- Modify: `src/nx/nx_platform.c` (log the clocks once after the first frame)
- Create: `tools/nx/frame_report.py`
- Test: `tests/nx/test_frame_report.py`, `tests/nx/data/frames_sample.log`
- Modify: `docs/NX_CONSOLE_QUEUE.md` (Q-S1-4)

**Interfaces:**
- Produces:
  - **The clock line:** `nx: clocks cpu N MHz gpu N MHz emc N MHz (clkrst|pcv rc 0x..)`. It comes from `clkrst`
    (`PcvModuleId_CpuBus`, `PcvModuleId_GPU`, `PcvModuleId_EMC`), with sessions opened and closed inside the one
    function, or from `pcvGetClockRate` where clkrst is unavailable. Logged on both consoles; a failure logs the rc.
  - **The frame report:** `frame_report.py <nx.log> [--from LINE_RE] [--to LINE_RE]` prints, per game mode:
    windows, frames, p50 and p99 (the median of the windows'), max, the % of frames over 25 ms raw, and the % with
    movie windows left out (M3-R2), then PASS or FAIL against the <1% bar.
  - **Movie windows:** a window is a movie window when its p50 is between 64 and 70 ms (a 15 fps movie at 66.7 ms).
- The frame line format is `nx: frames: mode M n N p50 ... p99 ... max ... >25ms K (buckets)` (`src/nx/nx_frames.c`).
  Read that file for the exact fields before writing the parser.

- [ ] **Step 1: Write `tests/nx/data/frames_sample.log`.** About twelve frame lines across modes 0, 1 and 2,
  including two movie windows (p50 66.7 ms) and one window with 3 frames over 25 ms. Then write
  `test_frame_report.py`:
  - per-mode counts;
  - the raw and movie-excluded percentages, to 2 decimals, computed by hand in the test;
  - FAIL for the mode over 1% after exclusion, PASS for the others;
  - the `--from` and `--to` slicing.
- [ ] **Step 2: Run it.** `$PY -m pytest tests/nx/test_frame_report.py -v`. Expected: FAIL (no module).
- [ ] **Step 3: Implement `frame_report.py`.** Run the same command. Expected: PASS.
- [ ] **Step 4: Add the clock line,** then rebuild:
  - `FF7NX_LAUNCHER=stub bash tools/nx/build_switch1.sh --game`;
  - `bash tools/nx/build_switch2.sh --game`;
  - `bash tools/nx_check.sh --fast`.

  Expected: all pass. Restage `build/nx1-stage`.
- [ ] **Step 5: Queue Q-S1-4.** Unmodded, at stock clocks; Zak checks sys-clk isn't overclocking the donor title.
  - **Launch A** (`internal_resolution_scale = 2`), docked:
    - a 2-minute field walk (Sector 1 after the reactor, or any free-roam field);
    - a 2-minute world-map run (if a save that far is on the card; otherwise noted as not covered);
    - two battles;
    - then undocked: 1 minute of field walking and one battle.
  - **FTP up:** Claude sets scale 1 in `FFNx.toml`.
  - **Launch B,** docked: the same field walk and one battle.
  - **Claude runs** `frame_report.py` per segment, using the dock and mode lines as cut points.
- [ ] **Step 6: Commit** with "nx: clock log line, tools/nx/frame_report.py (M3-R2's bar, movie windows excluded);
  Q-S1-4 queued".

### Task 7: The checkpoint report

**Files:**
- Modify: `docs/NX_NOTES.md` (a new "Switch 1 (S1a)" section)
- Modify: `src/nx/nx_pure.c` (the final Switch 1 limits), `tests/nx/test_nx_pure.c` (their values)
- Modify: `builder/ff7nx/stage.py` (the Switch 1 render scale only if Zak picks one at the checkpoint)

This task runs when Q-S1-1 to Q-S1-4 have results. Until then, S1b's plan can start; the checkpoint doesn't block it.

- [ ] **Step 1: Write NX_NOTES "Switch 1 (S1a)".** It holds:
  - the probe's table (as in "Memory spike");
  - the heap and guest numbers from Q-S1-3;
  - the frame report per segment;
  - the GL strings;
  - what limits the frame time, as far as the logs show (the game thread's window time against the frame, and GL
    or present waits).
- [ ] **Step 2: Set the final Switch 1 heap limits** from the measured numbers: host = the measured peak + 50%, guest
  keep ≥ 4× the measured guest peak and ≥ 256 MB. Update `test_heap_limits` and run `bash tools/test_nx_pure.sh`.
  Expected: PASS. Record the values as a ledger ruling.
- [ ] **Step 3: Report to Zak** in a short message: memory headroom, the frame report's PASS/FAIL per mode and
  resolution, and what limits it. Ask for the three checkpoint decisions:
  - the target (keep or relax);
  - S1c or not, and whether raising clocks within official limits is one of its levers;
  - the Switch 1 default render scale.

  Record his answers in the design's §10.
- [ ] **Step 4: Commit** `docs/NX_NOTES.md src/nx/nx_pure.c tests/nx/test_nx_pure.c` (and the stage change if any)
  with "nx: S1a checkpoint: Switch 1 memory and frame-time numbers; final Switch 1 heap limits".
