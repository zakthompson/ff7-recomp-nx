# ff7-recomp-nx M2: Switch 2 Boot Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Get FF7 to its title screen with sound on the Switch 2, with the controller moving the
cursor (spec §7 M2).

**Architecture:** The work runs in three phases. Each phase proves its work before the next one
depends on it.

1. **Mac first.** FFNx moves onto the base-offset guest window: its pointer classes, its
   externals table and every raw cast. A compiler census tracks the casts and is driven to zero.
   The Mac headless runner then links FFNx with bgfx's Noop renderer. It must reach the title
   screen, play the music trace and move the title cursor from an injected pad press, at all three
   test bases.
2. **The Switch 2 platform layer.** A new `src/nx` layer provides:
   - the entry point;
   - the heap split and the alias-region guest window (R20);
   - an fsync-per-line log, plus an error-report readback for crashes;
   - pad mapping and display/focus handling;
   - an audren audio backend.

   bgfx gets a static-OunceVK Vulkan patch. A bring-up NRO checks the platform layer on the
   console in one launch.
3. **The game NRO.** The full game is built as an NRO, staged to the SD card over FTP, and
   brought up with Zak to the exit test.

**Tech Stack:**
- C11/C++17.
- Apple clang, for the Mac runs and the census.
- devkitA64 GCC 16.1 with libounce and OunceVK, through `$DEVKITPRO/libounce/cmake/Switch2.cmake` with Ninja.
- bgfx (Vulkan VI surface), FFNx 1.25.2 (ported), SoLoud with its null driver, audren.
- Python 3 (`ftplib`, pytest).

**Spec:** `docs/superpowers/specs/2026-12-02-ff7-recomp-nx-design.md`. The relevant sections are
§3, §6.2–6.4, §6.8 (frame pacing), §6.9, §7 M2 and §9.1–9.2.

**Inputs this plan rests on (read them; don't re-derive them):**
- `/Volumes/Overflow/ff7-recomp-nx/analysis/m2-map-android-ffnx.md`: the Android run path, the FFNx
  build, the cast census and its ranked blockers B1–B8, and the title-screen data list.
- `/Volumes/Overflow/ff7-recomp-nx/analysis/m2-map-switch2-platform.md`: the libounce and OunceVK
  facts, the bgfx gaps, the audren sequence and the crash-capture approach.
- `docs/NX_NOTES.md`: the memspike findings and ruling R20.

## Global Constraints

- Everything in the M0–M1 plan's Global Constraints still holds:
  - nothing from the game is committed;
  - Overflow symlinks;
  - toolkit fixes go through `patches/`;
  - stay cherry-pickable;
  - toggles and logging, no silent fallbacks;
  - flat mode keeps working;
  - branch `nx`;
  - the commit trailer is `Claude-Session: https://claude.ai/code/session_01HF4uAWuUpRc57zLMxZF2pT`.
- `bash tools/nx_check.sh --full` passes at the end of every task. Tasks that add a step add it
  to `nx_check.sh`.
- **pcrecomp changes** are new patches `patches/pcrecomp/nx-0006-…` onwards. Export them with
  `git -C external/pcrecomp diff --binary HEAD > patches/pcrecomp/nx-NNNN-<slug>.patch`, after
  committing in the external repo, as setup.sh's guard prints.
- **FFNx source changes** go in new `patches/ffnx/nx-NNNN-<slug>.patch` files. Task 5 adds a
  `tools/setup.sh` step that applies them *after* `ffnx_port.py` and `ffnx_edit_android.py`.
  Upstream's edit script is not changed: an upstream sync then shows up as a failed patch, not a
  silent merge. `src/ffnx_port/` is our tree and is edited in place.
- **`FFNX_ANDROID` stays defined as 1** on Mac and NX builds. It is the "recomp port" flag (94
  uses). Do not add an `FFNX_NX`. NX-only code tests `__SWITCH__`.
- **Companion code** builds only when `FF7_COMPANION` is ON. It is ON only for Android builds
  (spec §5.6); `companion*.cpp` is not compiled when it is OFF.
- **SD layout (spec §6.3):**
  - NRO: `sdmc:/switch/ff7-recomp-nx/ff7-recomp-nx.nro`
  - game: `sdmc:/ff7-recomp-nx/game/`, holding `ff7_en.exe`, `data/`, `shaders/`, `FFNx.toml`
    and `ff7input.cfg`, in the Android layout
  - siblings: `mods/`, `save/`, `logs/`, `config/`
  - logs: `sdmc:/ff7-recomp-nx/logs/` holds `ff7.log`, `FFNx.log` (cwd-relative, as upstream),
    `nx.log`, `crash.txt` and the marker `running`.
- **Switch 2 FTP:** `192.168.1.27:1337` via `tools/nx/ftp.py`. Each console round trip is costly:
  - every console build logs generously and flushes and fsyncs every line;
  - each launch checks everything it safely can;
  - the plan says exactly what Zak should do and look at.
- **The Switch 2 system tick is 31.25 MHz.** Never hard-code 19.2 MHz; use
  `armGetSystemTickFreq()` or `clock_gettime`.
- **Static linking only.** Static libounce has no `dlopen` and no `dladdr`. Use `-lvulkan`, which
  is OunceVK. Never link `dl` or `pthread` explicitly on NX.

## Review Focus

1. **Docking or undocking while the game runs** (1920x1080 handheld to the TV mode docked). The
   game keeps running and bgfx resets to the new size. Pinned by `test_nx_display_change` (Task 12)
   and by the console checklist in Tasks 14 and 16.
2. **HOME, or putting the console to sleep, mid-game.** The game thread parks and audio stops;
   on return, both resume with no crash and no audio burst. Pinned by `test_nx_focus_park`
   (Task 12) and the console checklists in Tasks 14 and 16.
3. **Launching from the album (applet mode), not in title takeover.** The heap is small and
   SystemResourceSize may be 0. The NRO must show "Launch ff7-recomp-nx by holding R while
   starting a game" through the error applet and exit, not crash. Pinned by
   `test_nx_launch_problem` (Task 10) and one album launch in Task 14.
4. **Missing or partial game data on the SD card.** Before boot, list the first missing required
   file by path in `nx.log` and on screen. Pinned by `test_nx_required_files` (Task 15).
5. **Host heap pressure at 4K docked.** OunceVK takes every VkDeviceMemory from the malloc heap.
   - Log the host heap's total and free bytes at boot and every 10 s.
   - `FF7NX_HOST_HEAP_MB` in `env.txt` overrides the split.
   - Pinned by `test_nx_heap_split` (Task 10) and the heap lines checked in Task 16.

---

### Task 1: Engine portability for Horizon, and a Switch 2 compile of the core

The engine core (`ff7_core`) and the lifted game (`ff7_guest`) compile with devkitA64 for
Switch 2. The four blockers recorded in M1 are gone, and Horizon-style SD paths resolve.

**Files:**
- Create: `src/nx/CMakeLists.txt`, the NX project. This task adds only the `ff7_core` and
  `ff7_guest` static libraries, via `cmake/ff7core.cmake`. Task 15 adds the NRO.
- Create: `tools/nx/build_switch2.sh`, usage `--core | --bringup | --game` (this task implements
  `--core`). It configures with `-G Ninja -DCMAKE_TOOLCHAIN_FILE=$DEVKITPRO/libounce/cmake/Switch2.cmake -DCMAKE_BUILD_TYPE=Release`
  into `build/nx-<mode>`.
- Modify: `cmake/ff7core.cmake`:
  - the NX branch: no `RECOMP_FLAT_MEMORY`;
  - `FF7_AUDIO_OUT` accepts `audren` (the regex at 48-60), with the source added in Task 13;
  - link `m` only.
- Modify: `src/hle/ff7_kernel32.c`:
  - `gettid` becomes `ff7_thread_id()` (Horizon: `svcGetThreadId(&id, CUR_THREAD_HANDLE)`);
  - `tm_gmtoff` is used only `#ifndef __SWITCH__` (Horizon uses UTC offset 0, logged once).
- Modify: `src/host/ff7_savestate.c`. `pthread_getattr_np` is used only `#ifndef __SWITCH__`.
  On Horizon the stack bounds come from `svcGetInfo`, or are skipped with a log line.
- Modify: `src/host/ff7_crash.c`. Its signal and dladdr handler is `#ifndef __SWITCH__`. The
  watchdog stays. `guest_mapped()` uses `guest_mem_committed()` in base mode, replacing `mincore`.
- Modify: `src/hle/ff7_paths.c:88`. A guest path that starts with a device prefix of two or more
  characters followed by `:/` (for example `sdmc:/`) is host-absolute. `C:\` and `C:/` keep their
  drive-letter meaning.
- Test: `tests/hle/test_paths.c` with `tools/test_paths.sh`, a Mac build of `ff7_paths.c` against the
  test's own getcwd/stat stubs.
- Modify: `tools/nx_check.sh`. Add `test_paths` to the fast steps and `switch2_core` to the full ones.

**Interfaces:**
- Produces:
  - `uint32_t ff7_thread_id(void)`, declared in `src/hle/ff7_hle.h` and defined in
    `ff7_kernel32.c`; it replaces `gettid()` at `ff7_kernel32.c:38` and `win32_compat.cpp:60`;
  - `tools/nx/build_switch2.sh --core`, which exits 0;
  - the `src/nx/CMakeLists.txt` skeleton that Tasks 10–15 extend.

- [ ] **Step 1: Write the failing path test.** `test_paths.c` asserts that
  `hle_host_path("sdmc:/ff7-recomp-nx/game/data/x.lgp")` returns that exact string unchanged.
  It also asserts that `C:\FF7\data\x.lgp` still maps to `<cwd>/data/x.lgp`. Run
  `bash tools/test_paths.sh`. Expected: FAIL on the `sdmc:` case.
- [ ] **Step 2:** Change `ff7_paths.c:88` as described. Run `bash tools/test_paths.sh`. Expected: PASS.
- [ ] **Step 3:** Run `bash tools/nx/build_switch2.sh --core`. Expected: FAIL, naming
  `gettid` / `tm_gmtoff` / `pthread_getattr_np` / signal headers. This confirms the blockers.
- [ ] **Step 4:** Make the kernel32, savestate and crash changes, and the cmake NX branch. Run
  `bash tools/nx/build_switch2.sh --core`. Expected: exit 0, with `libff7_core.a` and the
  `ff7_guest` objects under `build/nx-core`. Note GCC's total guest `.text`
  (`aarch64-none-elf-size`) in the commit message.
- [ ] **Step 5:** Run `bash tools/nx_check.sh --full`. Expected: all steps pass, including the new
  `test_paths` and `switch2_core`.
- [ ] **Step 6:** Commit with the message "nx: engine core compiles for Switch 2; device-prefixed host paths".

### Task 2: The Horizon guest window (pcrecomp nx-0006)

This implements ruling R20 behind the existing OS seam in `guest_mem.h`:

```c
guest_mem_os_reserve
guest_mem_os_commit
guest_mem_os_release
guest_mem_os_page_size
```

The address-picking algorithm is pure, so it is tested on the Mac.

**Files:**
- Create, in `external/pcrecomp/runtime/recomp32/`:
  - `guest_mem_horizon.c`, the four OS functions, built only under `__SWITCH__`;
  - `guest_mem_pick.c/.h`, pure and built everywhere.
- Modify: `guest_mem.c`. `guest_mem_init` becomes idempotent: a second call with the same size
  returns 0 and changes nothing. A second call with a different size returns -1 and logs.
- Modify: `src/hle/ff7_virtual.c`:
  - `VirtualAlloc(MEM_RESERVE)` reserves guest VAs without committing;
  - `MEM_COMMIT` commits exactly the requested pages through `guest_mem_commit`.
- Modify: `guest_alloc.c`. `guest_alloc_init` fails with a named log line when `hi` > window size.
- Patch: `patches/pcrecomp/nx-0006-guest_mem-horizon-alias-window.patch` (pcrecomp files only).
- Test: `tests/nx/test_guest_mem_pick.c`, run from `tools/test_guest_mem.sh`.
- Test: extend the `ff7_virtual` coverage in `tools/test_guest_mem.sh`.

**Interfaces:**
- Produces:
  ```c
  typedef struct { uint64_t addr, size; int free; } gm_region;
  uint64_t gm_pick_base(const gm_region *map, size_t n, uint64_t lo, uint64_t hi,
                        uint64_t reserve_size, uint64_t low32);
  ```
  - It returns the lowest address A such that:
    - `A % 2^32 == low32`;
    - `[A, A+reserve_size)` lies inside `[lo, hi)`;
    - `[A, A+reserve_size)` lies entirely in free regions.
  - It returns 0 when no such A exists.
  - Horizon calls it with:
    - the `svcQueryMemory` walk of the alias region;
    - `reserve_size = 0x100000000` (2 GB window + 2 GB guard);
    - `low32 = 0x80000000`.
- Horizon behaviour:
  - **Reserve:** `virtmemLock()`, then pick, then `virtmemAddReservation`, then unlock. Check
    `svcGetInfo(InfoType_SystemResourceSizeTotal)` > 0 first, and return NULL with a log line if
    it is 0.
  - **Commit:** `svcMapPhysicalMemory` in 2 MB-aligned pieces, logging the result code on failure.
  - **Release:** `svcUnmapPhysicalMemory`, then `virtmemRemoveReservation`.
  - **Page size:** 0x1000. The commit granule is the caller's business: `guest_mem_commit`
    already rounds.

- [ ] **Step 1: Write the failing tests** in `test_guest_mem_pick.c`:
  - `pick_first_fit_low32`: a map with one free region `[0x296c200000, +128 GB)` gives
    `0x2980000000 + 0x80000000`. That is the first address ≥ lo whose low 32 bits are 0x80000000.
  - `pick_skips_used`: a used region covering that address moves the result to the next 4 GB step.
  - `pick_none`: a free region smaller than 4 GB gives 0.
  - `pick_straddle`: two adjacent free regions that together hold the reserve are accepted.

  Run `bash tools/test_guest_mem.sh`. Expected: FAIL (`gm_pick_base` undefined).
- [ ] **Step 2:** Implement `guest_mem_pick.c`. Run `bash tools/test_guest_mem.sh`. Expected: PASS.
- [ ] **Step 3: Write the failing ff7_virtual and init tests:**
  - `virtual_reserve_does_not_commit`: after `VirtualAlloc(MEM_RESERVE, 64 MB)`,
    `guest_mem_committed` is 0 for that range.
  - `virtual_commit_commits_pages`: after `MEM_COMMIT` of 1 MB inside it, that 1 MB is committed
    and the rest is not.
  - `init_idempotent`: a second `guest_mem_init` returns 0 and `g_mem_base` is unchanged.
  - `alloc_init_hi_bound`: `hi` = window size + 1 fails.

  Expected: FAIL.
- [ ] **Step 4:** Make the `guest_mem.c`, `ff7_virtual.c` and `guest_alloc.c` changes. Run
  `bash tools/test_guest_mem.sh && bash tools/run_headless_mac.sh --all-bases`. Expected: PASS.
- [ ] **Step 5:** Write `guest_mem_horizon.c` and build `--core`. Expected: it compiles. It is first
  exercised on the console in Task 14.
- [ ] **Step 6:** Export patch nx-0006. Run `nx_check --full`. Commit with the message
  "nx: Horizon guest window (R20), reserve-only VirtualAlloc, idempotent init".

### Task 3: Exact guest-pointer classification, and a lazy FFNx static block

This fixes blockers B1–B3 from the Android map.

**Files:**
- Modify: `src/ffnx_bridge/guest_abi.h`:
  - **B1.** `ptr_of_raw<T>` for a function type T returns `reinterpret_cast<T*>((uintptr_t)va)`,
    keeping the VA. It is not G2H'd.
  - **B2.** Every `<= 0xFFFFFFFF` "guest address" test (lines 52-58, 257, 491-493, 528-529) is
    decided by the source type, not the value:
    - an integer argument means a guest VA;
    - a host function pointer always means a host_pool thunk;
    - `is_guest_ptr` in base mode is `guest_mem_in_window(p)` only.
- Modify: `src/ffnx_port/ffnx_guest_static.cpp`:
  - In base mode, `ffnx_guest_static_alloc` calls `guest_mem_init(GUEST_WINDOW_SIZE, 0)` itself if
    `g_mem_base` is 0, which is safe now that init is idempotent.
  - It then commits `[0x6B000000, +64 KB)` and returns `G2H(0x6B000000)`.
  - The mmap and `/proc/self/maps` paths stay for flat mode only.
- Test: `tests/ffnx_port/test_guest_abi.cpp` and `test_guest_static.cpp`, built by a new
  `tools/test_ffnx_abi.sh` (Mac, base mode, all three bases via `FF7_GUEST_BASE`). It is added to
  the fast `nx_check`.

**Interfaces:**
- Consumes: `guest_mem_init` (idempotent, from Task 2).
- Produces: unchanged signatures. Behaviour: `gfn` built from a host function pointer is a thunk
  whatever its numeric value.

- [ ] **Step 1: Write the failing tests:**
  - `fnptr_get_arg_compiles`: `get_arg<void(*)()>` compiles and returns the VA unchanged.
  - `host_fn_below_4g_is_thunk`: a host function pointer reinterpret-cast from `0x00001000u` and
    put through `put_arg` / `gfn::operator=` takes the thunk path. It is not called.
  - `int_is_guest_va`: `gfn = 0x0040'1000u` stores the VA.
  - `static_block_before_init`: a namespace-scope static that calls `ffnx_guest_static_alloc`
    before `main` gets a pointer inside the window. `H2G` of it is 0x6B000000.

  Run `bash tools/test_ffnx_abi.sh`. Expected: FAIL. The first test fails to compile, which is B1.
- [ ] **Step 2:** Make the `guest_abi.h` and `ffnx_guest_static.cpp` changes. Run
  `bash tools/test_ffnx_abi.sh`. Expected: PASS at all three bases.
- [ ] **Step 3:** Run `nx_check --full`. Commit with the message
  "ffnx_bridge: classify guest pointers by type; lazy guest-static block in the window".

### Task 4: FFNx builds on the Mac in base mode, with a cast census

This task makes FFNx, its dependencies and the port compile on the Mac in base mode, in the same
configuration the Switch 2 will use:
- bgfx with only the Noop renderer;
- SoLoud with `WITH_NULL`;
- the FFmpeg stub;
- no lsfg;
- `FF7_COMPANION` OFF.

The census is the gate that Tasks 5–7 drive to zero.

**Files:**
- Modify: `cmake/ffnx.cmake`:
  - The clang-only flags apply only when `CMAKE_CXX_COMPILER_ID` is Clang/AppleClang.
  - The GCC equivalents are `-fms-extensions -fpermissive`, without `-ferror-limit` and
    `-Wno-microsoft`.
  - Companion sources compile only when `FF7_COMPANION` is ON.
  - lsfg/framegen sources compile only when `FF7_FRAMEGEN` is ON; `framegen_init` gets a stub
    otherwise.
- Modify: `cmake/ffnx_audio.cmake`. Add `FF7_SOLOUD_BACKEND` = `miniaudio` (Android) or `null`
  (Mac, NX).
- Modify: `cmake/bgfx.cmake`. Add `FF7_BGFX_RENDERERS` = `android` (today's values) or `noop`
  (every renderer config 0).
- Modify: `cmake/ffnx_deps.cmake`. zlib comes from the platform: the NDK, macOS libz, or the
  switch portlib.
- Modify: `tests/headless/CMakeLists.txt`. Add option `FF7_HEADLESS_FFNX` (OFF by default), which
  builds `ffnx` and links it into `ff7_headless`.
- Create: `tools/ffnx_cast_census.sh`.
  - It compiles every ffnx and port translation unit with
    `-fsyntax-only -Wint-to-pointer-cast -Wpointer-to-int-cast -Wvoid-pointer-to-int-cast`
    (base defines, Apple clang).
  - It also runs the hex-literal check below.
  - It prints `census: <N>` and a per-file table to `build/ffnx_census.txt`.
  - It fails if N > `config/ffnx_cast_baseline.txt`, prints "lower the baseline" when N < baseline,
    and fails at N > 0 once the baseline is 0.
- Modify: `tools/lint_guest_casts.py`. Add rule `hex-literal-ptr`:
  `\(\s*[A-Za-z_][\w\s:<>]*\*\s*\)\s*0x[0-9A-Fa-f]{5,}` outside comments.
- Test: `tests/lint/test_lint_guest_casts.py`, with `test_hex_literal_ptr_flagged` and
  `test_hex_literal_int_not_flagged` (`(uint32_t)0x9ADE28`).
- Modify: `tools/nx_check.sh`. Add `ffnx_census` (fast) and `build_headless_mac_ffnx` (full).

**Interfaces:**
- Produces:
  - the cmake options `FF7_COMPANION`, `FF7_FRAMEGEN`, `FF7_SOLOUD_BACKEND` and
    `FF7_BGFX_RENDERERS`;
  - `bash tools/build_headless_mac.sh --ffnx`, which links into `build/headless-mac-ffnx/ff7_headless`;
  - `config/ffnx_cast_baseline.txt`, a single integer.

- [ ] **Step 1: Write the failing lint tests.** Run `"$PY" -m pytest -q tests/lint`. Expected: FAIL.
- [ ] **Step 2:** Add the lint rule. Run the tests. Expected: PASS.
- [ ] **Step 3:** Make the cmake option changes. Run `bash tools/build_headless_mac.sh --ffnx`.
  Expected: it links. Casts are warnings in this step.
- [ ] **Step 4:** Write `ffnx_cast_census.sh` and run it. Record N, which should be about 800, in
  `config/ffnx_cast_baseline.txt`. Run it again. Expected: PASS at N = baseline.
- [ ] **Step 5:** Check that the Android flat headless build still builds: run
  `bash tools/build_headless_android_flat.sh`. Expected: PASS. The defaults reproduce today's
  Android configuration.
- [ ] **Step 6:** Run `nx_check --full`. Commit with the message
  "ffnx: base-mode Mac build (Noop bgfx, null SoLoud, no companion/framegen); cast census".

### Task 5: The externals table in base mode

Fix the census's biggest block in one place: `ff7_data.h`'s roughly 595 int-to-pointer casts
of `get_absolute_value` / `get_relative_call` results, and the hex-literal externals.

**Files:**
- Modify: `tools/setup.sh`. After the edit scripts, apply `patches/ffnx/nx-*.patch` in order,
  with `git apply --3way`. Then commit "nx-setup: ffnx nx patches".
- Create: `patches/ffnx/nx-0001-externals-base-offset.patch`:
  - Add a helper `template<class T> T *gva_ptr(uint32_t va)` that returns `(T*)G2H(va)`, in
    `src/ffnx_bridge/guest_abi.h`, which Task 3 owns.
  - Every `(T*)get_absolute_value(...)` and `(T*)get_relative_call(...)` in `ff7_data.h` /
    `ff7_data_*.h` that is stored as a host pointer becomes `gva_ptr<T>(...)`. Members that hold
    VAs (`uint32_t`) are untouched.
  - The hex-literal externals in `externals_102_us.h` (lines 42, 51, 54, 55, 66, 67 and 74,
    including `gamepad_status` 0x9ADE28) and `overlay.cpp:337-338` become `gva_ptr<T>(0x…)`.
- Modify: `config/ffnx_cast_baseline.txt`. Set it to the new N.

**Interfaces:**
- Consumes: Task 4's census.
- Produces: `gva_ptr<T>(uint32_t) -> T*`. Tasks 6–7 use it for every guest VA turned into a
  host pointer.

- [ ] **Step 1:** Run `bash tools/ffnx_cast_census.sh` and save the per-file table. Expected:
  `ff7_data.h` ≈ 595.
- [ ] **Step 2:** Write the patch, apply it through the new setup step (`bash tools/setup.sh`),
  then run the census. Expected: N drops by at least 600, and `lint_guest_casts.py external/FFNx/src`
  shows no `hex-literal-ptr` hits in `externals_102_us.h`.
- [ ] **Step 3:** Lower the baseline. Run `nx_check --full`, then
  `bash tools/build_headless_android_flat.sh`. Expected: PASS. In flat mode `G2H` is the identity.
- [ ] **Step 4:** Commit with the message "ffnx: externals table through gva_ptr (base-offset)".

### Task 6: The rest of FFNx in base mode

Drive the census over `external/FFNx/src` to zero:
- the 73 pointer-to-int truncations;
- the remaining int-to-pointer sites;
- the 51 lint findings;
- the `(uintptr_t)` flat casts that `ffnx_edit_android.py` emits. Correct them in the nx patch:
  the edit script stays unchanged.

**Files:**
- Create: `patches/ffnx/nx-0002-ffnx-sources-base-offset.patch`, applied after nx-0001. The rules:
  - A guest VA that becomes a host pointer goes through `gva_ptr<T>` or `G2H`.
  - A host pointer that becomes a guest VA goes through `ffnx_guest_va` / `H2G`, which asserts it
    is in the window.
  - A host object the game must read becomes `ffnx_guest_static_copy`. Examples:
    - the MCI strings at `common.cpp:3075-3084`;
    - `SetWindowLongA(..., engine_wndproc)` at `common.cpp:676`, through a gfn thunk VA.
  - Code-patch writes of host function addresses (`patch_code_dword(x, (DWORD)&fn)`) use the
    host_pool thunk VA. The edit script's `rewrite_patch_values` already emits
    `ffnx_guest_va`; check each one.
  - voice.cpp and world.cpp are converted too. They aren't on the title path, but the census
    covers every translation unit.
- Modify: `config/ffnx_cast_baseline.txt` to 0.
- Modify: `cmake/ffnx.cmake`. Base-mode builds add `-Werror=int-to-pointer-cast -Werror=pointer-to-int-cast`.

**Interfaces:**
- Consumes: `gva_ptr<T>` (Task 5), and `ffnx_guest_va` / `ffnx_guest_static_copy` (existing,
  `src/ffnx_port/include/ffnx_guest.h:17-54`).

- [ ] **Step 1:** Run the census. Expected: N > 0, a per-file table with `src/ffnx_port` files
  excluded (Task 7 owns those).
- [ ] **Step 2:** Write the patch file by file, in the census's order, re-running the census
  after each file. Expected: FFNx's own count reaches 0.
- [ ] **Step 3:** Set the baseline to 0 for FFNx and add the `-Werror` flags. Run
  `bash tools/build_headless_mac.sh --ffnx`. Expected: it builds.
- [ ] **Step 4:** Run `"$PY" tools/lint_guest_casts.py external/FFNx/src`. Expected: 0 findings.
  Run `nx_check --full` and the Android flat build. Expected: PASS.
- [ ] **Step 5:** Commit with the message "ffnx: every FFNx source base-offset clean (census 0, -Werror)".

### Task 7: The FFNx port files in base mode

Clear the port's 48 lint findings, apart from the companion files, which are now excluded. Port
the cast-sensitive Android pad code into a shared place, so that Task 12 reuses it.

**Files:**
- Modify: `src/ffnx_port/patch_recomp.cpp` (17 sites), `boosters.cpp` (11),
  `savestate_ffnx.cpp` (5), `battle_menu.cpp` (2), `rumble.cpp` (1), `quickboot.cpp:176`
  (`TITLE_CURSOR` → `gva_ptr<volatile uint8_t>`), and `include/dsound.h:17` (`slot()`). Use the
  Task 6 rules.
- Modify: `src/ffnx_port/shim_ids.cpp`. Use `dladdr` only `#ifndef __SWITCH__`. On Horizon,
  `shim_ids` is disabled with a log line. It is needed only by save states (M3).
- Modify: `src/ffnx_port/win32_compat.cpp`:
  - `GlobalMemoryStatus` on Horizon uses `svcGetInfo(InfoType_TotalMemorySize/UsedMemorySize)`;
  - `gettid` becomes `ff7_thread_id()` (Task 1);
  - `sysconf` is used only `#ifndef __SWITCH__`.
- Modify: `src/ffnx_port/pipeline_cache.cpp`. On NX the device key is
  `"nx-ouncevk-" FF7NX_VERSION`.
- Create: `src/host/ff7_pad_common.c/.h`. Move the guest-memory reads from
  `ff7_android_main.cpp:195-250` here (`FF7_PAD_MAP` and the `k_cfg_wait` 0xDC16B4 check), using
  `G2H`. Android calls it from there; Task 12 calls it from `src/nx`.
- Modify: `tools/nx_check.sh`. The lint paths include `src/ffnx_port` and `src/nx`.

**Interfaces:**
- Produces:
  ```c
  void ff7_pad_finish(ff7_pad_state *st, int index);
  ```
  It applies `FF7_PAD_MAP`, the save-state combo mask and autofire, all formerly inline in
  `ff7_android_main.cpp`, to a state the platform layer has already filled from its hardware.
  Android and NX both call it.

- [ ] **Step 1:** Run `"$PY" tools/lint_guest_casts.py src/ffnx_port src/android`. Expected:
  findings in the files listed above.
- [ ] **Step 2:** Make the changes. Run the lint again. Expected: 0 findings in `src/ffnx_port`,
  and in `src/android` apart from what moved.
- [ ] **Step 3:** Run the census, `build_headless_mac.sh --ffnx` and the Android flat build.
  Expected: census 0, and both builds pass.
- [ ] **Step 4:** Run `nx_check --full`. Commit with the message
  "ffnx_port: base-offset clean; shared pad finishing; Horizon-safe win32 compat".

### Task 8: FFNx shaders built on the Mac

**Files:**
- Modify: `tools/build_shaderc.sh`. Add a Darwin branch: `../bx/tools/bin/darwin/genie --with-tools --gcc=osx-arm64 gmake`,
  then `make -C .build/projects/gmake-osx-arm64 shaderc config=release`. The output is
  `external/bgfx/.build/osx-arm64/bin/shadercRelease`. The Windows branch is unchanged.
- Modify: `tools/compile_shaders.sh`. Pick `SHADERC` by OS. `w()` is `cygpath -w` only on
  Windows and the identity elsewhere. The flags are unchanged: `--platform android --profile spirv` for `.vk`.
- Test: `tests/nx/test_shaders.sh`.

- [ ] **Step 1: Write the failing test.** It checks that `build/shaders` holds the 43 expected
  `*.vk.*` files: 10 shaders × flat/smooth × vert/frag, plus 3 skinned vertex shaders. It also
  checks that each file starts with bgfx's `VSH`/`FSH` magic. Run `bash tests/nx/test_shaders.sh`.
  Expected: FAIL.
- [ ] **Step 2:** Make the script changes. Run `bash tools/build_shaderc.sh && bash tools/compile_shaders.sh`.
  Expected: "86 shaders -> build/shaders" (vk + gles).
- [ ] **Step 3:** Run `bash tests/nx/test_shaders.sh`. Expected: PASS. Commit with the message
  "tools: build shaderc and FFNx shaders on macOS".

### Task 9: The Mac headless run reaches the title screen through FFNx

This is the Mac M2 gate. The lifted game runs with FFNx and the Noop renderer, from boot through
the opening, until the title screen is reached. It shows the music trace, and an injected Down
press moves the title cursor. It passes at all three test bases.

**Files:**
- Modify: `src/host/ff7_headless_main.c`:
  - `ff7_platform_pad_inject` stores the buttons;
  - `ff7_platform_pad_state` / `ff7_platform_pad_buttons` return them;
  - the window functions return NULL and 1280x720.
- Create: `src/ffnx_port/test_title.cpp`, with `void test_title_frame()`, called from `step_code()`
  next to `quickboot_frame()` (`patch_recomp.cpp:270`). It is active only when `FF7_TEST_TITLE=1`.
  - Once `driver_mode == MODE_MAIN_MENU` has held for 1500 ms, it logs
    `[nx-test] title reached after <ms> ms, cursor <c>`.
  - It then injects `PAD_DOWN` for 250 ms, waits 500 ms and reads `TITLE_CURSOR`.
  - It logs `[nx-test] cursor <c0> -> <c1>` and calls `exit(c1 != c0 ? 0 : 3)`.
  - If the title is not reached within 120 s, it logs the last mode and exits 4.
- Modify: `tools/run_headless_mac.sh`. Add `--ffnx`. This uses the FFNx binary and writes a
  `FFNx.toml` into a run directory with:
  - `renderer_backend = 2`, the default case of `getUserChosenRenderer`, which is Noop;
  - `external_audio_sample_rate = 48000`;
  - `trace_music = true`, `trace_sfx = true`.

  The script sets `FF7_TEST_TITLE=1` and `FF7_AUDIO_OUT` null. It passes when the exit code is 0
  and `FFNx.log` holds an `NxAudioEngine::` music trace line (`audio.cpp:61`).
- Modify: `tools/nx_check.sh`. Add the full step `run_headless_mac_ffnx` (`--ffnx --all-bases`).

**Interfaces:**
- Consumes: Tasks 3–8.
- Produces: `FF7_TEST_TITLE=1`, which Task 16 also uses on the console as an automatic check
  before Zak's manual one.

- [ ] **Step 1:** Write `test_title.cpp` and the runner changes. Run
  `bash tools/run_headless_mac.sh --ffnx --all-bases`. Expected: the first failures. Fix each one
  at its cause, following the Task 5–7 rules. A missed cast faults at the above-4 GB bases. Every
  fix keeps the census at 0 and the lint clean. Log each cause in `docs/NX_NOTES.md` under
  "M2 Mac bring-up".
- [ ] **Step 2:** Repeat until it passes. Expected, at each of the three bases:
  `[nx-test] title reached`, `[nx-test] cursor 0 -> 1`, exit 0, and the music trace present.
- [ ] **Step 3:** Run `nx_check --full`. Commit with the message
  "nx: Mac headless reaches the title through FFNx (Noop) at all bases; cursor and music checks".

### Task 10: The nx runtime core

These are the parts of `src/nx` that every NRO needs: the entry point, the memory split, the
launch check, logging and crash readback. The pure parts are tested on the Mac.

**Files:**
- Create: `src/nx/nx_heap.c/.h`:
  - `__libnx_initheap` override, following `tools/nx/memspike/source/main.c:74-111`;
  - restore on exit, following memspike `:660-697`.
- Create: `src/nx/nx_log.c/.h`:
  - redirect stdout/stderr to `logs/ff7.log`, after rotating it to `ff7.prev.log`;
  - `nx.log` for platform lines, with fflush + fsync per line;
  - the `running` marker.
- Create: `src/nx/nx_erpt.c/.h`, porting `~/repos/nx2-flow/loader/runtime/erpt.c:19-80`.
- Create: `src/nx/nx_launch.c/.h`: the launch check, `env.txt` loading, and the fatal path.
- Create: `src/nx/nx_main.c`:
  - `main`:
    1. Run the logging, then the launch check, then `env.txt`.
    2. If the `running` marker was left behind, ask the error-report service for the newest
       crash report and write it to `logs/crash.txt` (and a line to `nx.log`).
    3. Start the game thread, which calls `ff7_boot_and_run("sdmc:/ff7-recomp-nx/game")`.
    4. Run `appletMainLoop` on the main thread until the game exits.
  - The game thread:
    - is created with `threadCreate`;
    - has a 64 MB stack;
    - runs at priority 0x2C on core 1.
- Test: `tests/nx/test_nx_pure.c`, built on the Mac by `tools/test_nx_pure.sh` from the pure
  sources only. It is added to the fast `nx_check`.

**Interfaces:**
- Produces:
  ```c
  typedef struct { uint64_t host_bytes, give_back_bytes; } nx_heap_plan;
  nx_heap_plan nx_heap_split(uint64_t override_bytes, uint64_t want_host_bytes, uint64_t granule);
  ```
  - `want_host_bytes` is 3072 MB by default, or `FF7NX_HOST_HEAP_MB`.
  - The host share is rounded up to `granule` (2 MB) and capped at the override size.
  - If what is left would be below 2304 MB (the 2 GB window, plus headroom for the 48 MB system
    resource and the kernel), the host share is reduced to keep that 2304 MB.
  - If the host share would then fall below 1024 MB, `host_bytes` is 0, which means "refuse".
  ```c
  typedef struct { int applet_type; uint64_t sys_resource; uint64_t heap_override; } nx_launch_info;
  const char *nx_launch_problem(const nx_launch_info *);
  ```
  It returns NULL when the launch is fine. Otherwise it returns this exact text:
  "Launch ff7-recomp-nx by holding R while starting a game (title takeover). Applet mode does not
  have enough memory."
  - `int nx_env_load(const char *path)`: reads `KEY=VALUE` lines (`#` starts a comment), calls
    `setenv` for each, and returns the count. This is the same format as `ff7_android_main.cpp:357`.
  - `void nx_logf(const char *fmt, ...)`.
  - `_Noreturn void nx_fatal(const char *msg)`:
    1. Writes the message to `nx.log`.
    2. Shows it through libounce's error applet (`errorApplicationCreate` and
       `errorApplicationShow`, `switch/applets/error.h`; if those are missing, only the log).
    3. Restores the heap and exits.
  - `int nx_erpt_last_crash(char *out, size_t n)`. It writes the newest report with code
    `2168-xxxx` and its meaning (0000 undefined instruction, 0001 instruction abort, 0002 data
    abort, 0003 misaligned access, 0006 break, 0008 forbidden SVC). It returns 1 when it found one.
  - `__libnx_exception_handler` is defined and logs pc, lr, far and esr. It does nothing harmful
    on Switch 2, where it never runs.

- [ ] **Step 1: Write the failing tests:**
  - `test_nx_heap_split`, with these cases:
    - (9001 MB, 3072 MB, 2 MB) gives a 3072 MB host share;
    - (5000 MB, 3072 MB) gives 2696 MB, leaving 2304 MB;
    - (3000 MB, 3072 MB) gives 0 (refuse);
    - an odd request is rounded up to 2 MB.
  - `test_nx_launch_problem`:
    - `applet_type` 0 with 48 MB and 9001 MB gives NULL;
    - system resource 0 gives the exact text;
    - `applet_type` ≠ 0 (an applet) gives the exact text.
  - `test_nx_env_load`: comments, blank lines and `A=b=c` (whose value is `b=c`).

  Run `bash tools/test_nx_pure.sh`. Expected: FAIL.
- [ ] **Step 2:** Implement the pure functions. Run the tests. Expected: PASS.
- [ ] **Step 3:** Implement the Horizon parts:
  - `__libnx_initheap` uses `nx_heap_split`. On refusal, it records the problem so that `main`
    calls `nx_fatal`.
  - Logging, the error-report readback and `main`.
  - Log at boot:
    - every `svcGetInfo` value memspike logged;
    - the heap plan;
    - `heapGetTotalSize` / `heapGetFreeSize`;
    - `armGetSystemTickFreq()`.

  Then log the heap's total and free bytes every 10 s from the main loop. Run
  `bash tools/nx/build_switch2.sh --core` with `src/nx` added as the `nx_platform` static
  library. Expected: it compiles.
- [ ] **Step 4:** Run `nx_check --full`. Commit with the message
  "nx: runtime core (heap split, launch check, fsync log, erpt readback)".

### Task 11: bgfx and bx for Switch 2 (static OunceVK)

**Files:**
- Create: `patches/bgfx/0010-nx-static-vulkan.patch`, guarded by `BX_PLATFORM_NX`:
  - `renderer_vk.cpp:1441-1467`: no `bx::dlopen`. `m_vulkan1Dll` is set to a non-NULL sentinel.
    The 6 global `VK_IMPORT` entry points come from a new `src/nx/nx_vk_imports.c`, compiled
    without `VK_NO_PROTOTYPES`. It returns `&vkCreateInstance` and the other entry points by name.
  - `renderer_vk.cpp:8537`: `preTransform = surfaceCapabilities.currentTransform`.
- Create: `patches/bx/0001-nx-gcc-is_target_os.patch`. At `platform.h:207`, split the
  `__has_builtin(__is_target_os)` test so that GCC never parses `__is_target_os(...)`.
  - Add `bx` to setup.sh's patch loop, as already done for bgfx.
  - `bx::getHardwareThreads` uses `svcGetInfo(InfoType_CoreMask)` popcount under `BX_PLATFORM_NX`.
    This is in the same patch.
- Create: `src/nx/nx_vk_imports.c`. It provides
  `PFN_vkVoidFunction nx_vk_global(const char *name)` for the 6 names in `renderer_vk.h:53-60`.
- Modify: `cmake/bgfx.cmake`. Add `FF7_BGFX_RENDERERS=nx`:
  - Vulkan=1, NVN=0, OPENGLES=0, OPENGL=0, WEBGPU=0;
  - PUBLIC `-D__NX__`;
  - no `dl` or `pthread`;
  - link `vulkan`.

  Also provide `ff7_bgfx_vk_trace` (patch 0004's symbol) on NX, returning `""`.
- Create: `tests/nx/bringup/main.cpp` with bgfx Vulkan init on `nwindowGetDefault()` and a clear
  only, built by `build_switch2.sh --bringup` into `build/nx-bringup/ff7nx-bringup.nro`. Task 14
  extends it into the full bring-up.

**Interfaces:**
- Produces: `PFN_vkVoidFunction nx_vk_global(const char *name)` (NULL for an unknown name), and
  the `nx` value for the cmake option.

- [ ] **Step 1:** Run `bash tools/setup.sh` with the new patches, then build bgfx with
  `FF7_BGFX_RENDERERS=nx` through `build_switch2.sh --bringup`. Expected: it compiles and links
  against `-lvulkan`.
- [ ] **Step 2:** Run `aarch64-none-elf-nm` on the linked bring-up ELF.
  - Expected present: `vkCreateViSurfaceNN`.
  - Expected absent: undefined references to `dlopen`, `dlsym`, `sysconf` or `popen`.
- [ ] **Step 3:** Run `nx_check --full`. The Android flat build still applies patches 0001–0009
  unchanged. Commit with the message "bgfx/bx: Switch 2 static OunceVK Vulkan, GCC platform fix".

### Task 12: The nx platform functions: window, display, focus and pad

This task implements the ten `ff7_platform_*` functions in `src/host/ff7_boot.h` for the Switch 2.

**Files:**
- Create: `src/nx/nx_platform.c`:
  - `ff7_platform_window` returns `nwindowGetDefault()` and its size. At startup it calls
    `nwindowSetModeDimensions(nw,0,0,0,0)` and `nwindowSetFrameRates(nw,60,60,true)`.
  - `ff7_platform_frame_window` polls the display and focus:
    - it returns the same `NWindow*`;
    - when the size changes it calls `bgfx::reset` through FFNx's existing new-window path
      (`renderer.cpp:1821-1825`), which treats a size change as a reset;
    - when focus is `Background` it parks, as `ff7_android_main.cpp:128-146` does: it calls
      `ff7_dsound_suspend` and `ff7r_ffnx_audio_suspend`, and waits.
  - Pad functions, keyboard (`hidGetKeyboardStates` mapped to the existing VK table), rumble
    (no-op, logged once) and `companion_window` (NULL).
  - `appletSetFocusHandlingMode(AppletFocusHandlingMode_SuspendHomeSleepNotify)`.
- Create: `src/nx/nx_pad_map.c/.h` and `src/nx/nx_display.c/.h`, both pure.
- Test: add to `tests/nx/test_nx_pure.c`.

**Interfaces:**
- Consumes: `ff7_pad_finish` (Task 7).
- Produces:
  ```c
  uint16_t nx_pad_to_xinput(uint64_t hid, int layout);
  ```
  - `layout` 0 is Nintendo (the default):
    - A → 0x2000
    - B → 0x1000
    - X → 0x8000
    - Y → 0x4000
    - Plus → 0x10
    - Minus → 0x20
    - L → 0x100
    - R → 0x200
    - D-pad → 0x1 / 0x2 / 0x4 / 0x8
    - StickL / StickR clicks → 0x40 / 0x80
  - `layout` 1 (Xbox positions) swaps A↔B and X↔Y.
  ```c
  void nx_stick_to_xinput(int32_t x, int32_t y, int16_t *lx, int16_t *ly);
  typedef struct { uint32_t w, h; int changed; } nx_display;
  int nx_display_poll(nx_display *d, uint32_t w, uint32_t h);
  typedef enum { NX_RUN, NX_PARK, NX_RESUME } nx_focus_action;
  nx_focus_action nx_focus_step(int *parked, int focus_state);
  ```
  - ZL/ZR go to lt/rt as 0 or 255.
  - `nx_stick_to_xinput` uses HID's ±32767, with the y axis kept as XInput's (up positive).
  - `nx_display_poll` returns 1 only on the first poll and on a change.

- [ ] **Step 1: Write the failing tests:**
  - `test_nx_pad_map_nintendo`: each button maps to its bit; A+B together gives 0x3000.
  - `test_nx_pad_map_xbox`: A gives 0x1000.
  - `test_nx_display_change`:
    1. (1920,1080) gives 1;
    2. the same again gives 0;
    3. (3840,2160) gives 1.
  - `test_nx_focus_park`: InFocus → RUN, Background → PARK, Background → RUN (still parked, no
    repeat), InFocus → RESUME.

  Run `bash tools/test_nx_pure.sh`. Expected: FAIL.
- [ ] **Step 2:** Implement the pure files. Run the tests. Expected: PASS.
- [ ] **Step 3:** Implement `nx_platform.c`. Run `bash tools/nx/build_switch2.sh --core`.
  Expected: it compiles.
- [ ] **Step 4:** Commit with the message "nx: platform functions (window, display, focus park, pad)".

### Task 13: Audio on Switch 2 (audren), with SoLoud mixed in

**Files:**
- Modify: `src/hle/ff7_audio_out.h`. Add the following:
  ```c
  int  ff7_audio_out_add_source(ff7_audio_mix_fn mix);
  void ff7_audio_f32_to_s16(const float *in, int16_t *out, size_t n);
  ```
  - `add_source` adds a second stereo-float mix source, summed with the first before output.
    At most 2 sources; it returns -1 beyond that.
  - `ff7_audio_f32_to_s16` clamps to [-1,1] and scales by 32767.
  - The null backend runs both sources as well, so the Mac exercises the mixing.
- Create: `src/hle/ff7_audio_out_audren.c`. It follows the sequence in the platform map §2:
  - `AudioRendererOutputRate_48kHz`;
  - s16 stereo;
  - 4 wave buffers of 480 frames;
  - a feeder thread at priority 0x2B on core 2;
  - `ff7_audio_out_pause` stops and restarts the voice.
- Modify: `src/ffnx_port/` and FFNx through nx patch `patches/ffnx/nx-0003-soloud-null-mix.patch`:
  - when `FF7_SOLOUD_BACKEND=null`, `NxAudioEngine::init` initialises SoLoud with `SoLoud::NULLDRIVER`
    at 48000 Hz, stereo;
  - it registers `ff7r_ffnx_audio_mix(float*, unsigned)`, which calls `_engine.mix`, through
    `ff7_audio_out_add_source`.
- Modify: `cmake/ff7core.cmake`. `FF7_AUDIO_OUT=audren` builds `ff7_audio_out_audren.c` and is
  the NX default.
- Test: `tests/hle/test_audio_mix.c` (Mac, null backend), in the fast `nx_check`.

**Interfaces:**
- Consumes: `ff7_audio_out_open(int rate, ff7_audio_mix_fn mix)` and `ff7_audio_out_pause(int)`
  (existing).
- Produces: `ff7_audio_out_add_source` and `ff7_audio_f32_to_s16`.

- [ ] **Step 1: Write the failing tests:**
  - `f32_to_s16_clamps`: 1.5 gives 32767, -1.5 gives -32767, 0.5 gives 16383.
  - `two_sources_sum`: with the null backend, source A writes 0.25, source B writes 0.25, and the
    backend's last mixed block reads 0.5. Expose `ff7_audio_out_null_last(float*, n)` for the test.
  - `third_source_rejected`: a third source returns -1.

  Expected: FAIL.
- [ ] **Step 2:** Implement the header, the null-backend summing and the conversion. Run the
  tests. Expected: PASS.
- [ ] **Step 3:** Implement the audren backend and the SoLoud null-mix patch. Run
  `build_switch2.sh --core` and `bash tools/run_headless_mac.sh --ffnx --all-bases`. Expected:
  both pass. The Mac now mixes SoLoud through the null backend.
- [ ] **Step 4:** Run `nx_check --full`. Commit with the message
  "audio: audren backend, second mix source (SoLoud null driver), f32->s16".

### Task 14: The bring-up NRO (console run #1)

A single launch checks the platform layer before the game exists on the console: memory, the
guest window, Vulkan, the pad, audio, display changes, focus and the launch check.

**Files:**
- Modify: `tests/nx/bringup/main.cpp` (Task 11 created it with bgfx init and a clear only), built by `build_switch2.sh --bringup` into
  `build/nx-bringup/ff7nx-bringup.nro`. It runs `nx_main`'s startup: logging, the launch check and
  the heap split. Then it:
  1. `guest_mem_init(0x80000000, 0)`, then commits 1 GB in 32 MB steps, writing and checking a
     pattern. It logs the base (expected low 32 bits = 0x80000000), the per-step ms and the total.
  2. Starts bgfx Vulkan on `ff7_platform_window`, clearing to a color that cycles each second.
     The A, B, X and Y buttons set the color to red, green, blue and white, and log
     `nx_pad_to_xinput`.
  3. Plays a 440 Hz sine through `ff7_audio_out_open` while Y is held.
  4. Logs every display change, focus step and heap line.
  5. Exits on Plus, logging `bringup done`. This releases the window and restores the heap.
- Uses: `tools/nx/ftp.py`.

- [ ] **Step 1:** Run `bash tools/nx/build_switch2.sh --bringup`. Expected:
  `build/nx-bringup/ff7nx-bringup.nro` exists.
- [ ] **Step 2:** Run `"$PY" tools/nx/ftp.py put build/nx-bringup/ff7nx-bringup.nro /switch/ff7-recomp-nx/ff7nx-bringup.nro`.
  Then ask Zak to do the following, in this order, and say when FTP is back up:
  1. Launch it in title takeover, holding R on a game.
  2. Confirm the screen cycles colors.
  3. Press A, B, X and Y, checking that each sets its color. Hold Y and confirm a steady tone.
  4. Dock, then undock.
  5. Press HOME, wait 5 s, and return.
  6. Press Plus.
  7. Launch it once more from the album (applet mode) and confirm the error message.
- [ ] **Step 3:** Run `"$PY" tools/nx/ftp.py get /ff7-recomp-nx/logs/nx.log build/nx-bringup.log`. Check:
  - the base's low 32 bits are 0x80000000;
  - 1 GB is committed and verified;
  - each button maps to the right bit;
  - two display changes;
  - park/resume lines;
  - heap lines;
  - `bringup done`;
  - the album run's launch-problem line.

  Record the findings, including Zak's report on color and tone, in `docs/NX_NOTES.md` under
  "M2 bring-up". Fix any failure in its owning task's files and repeat steps 1–3.
- [ ] **Step 4:** Commit with the message "nx: bring-up NRO verified on Switch 2 (memory, Vulkan, pad, audio, focus)".

### Task 15: The game NRO and SD staging

**Files:**
- Modify: `src/nx/CMakeLists.txt`. Add the `ff7-recomp-nx` executable:
  - `nx_main`;
  - `ff7_core` and `ff7_guest`, compiled with GCC `-O1` and the existing guest flags;
  - `nx_platform`;
  - `ffnx` with all its dependencies;
  - bgfx with `nx`.

  Then `nx_generate_nacp` and `nx_create_nro`:
  - name "FF7 Recomp NX", author "ff7-recomp-nx", version from `git describe`;
  - icon: `tools/make_icon.py` output resized to 256x256 JPEG, or else `$DEVKITPRO/libounce/default_icon.jpg`.

  If GCC can't build the FFNx sources, build that target with clang
  `--target=aarch64-none-elf` (see the Android map §5.3). Record the choice in `docs/NX_NOTES.md`.
- Modify: `tools/nx/build_switch2.sh`. `--game` prints the ELF's `.text`/`.bss` and the NRO size.
- Create: `tools/nx/stage_sd.py`, with two commands:
  - `stage <ff7 install> <out>`: writes `out/sd/` in the SD layout under Global Constraints:
    - the exe, as `ff7_en.exe`;
    - `data/`, without `lang-de/es/fr/ja`;
    - `shaders/*.vk.*` from `build/shaders`;
    - `ff7input.cfg`;
    - `FFNx.toml`, from `external/FFNx/misc/FFNx.toml` with the Android overrides
      (`GameInstall.writeFfnxToml`) plus `renderer_backend = 5`,
      `external_audio_sample_rate = 48000`, `trace_music = true` and `trace_sfx = true`;
    - the NRO.
  - `push <out> [--host --port]`: `ftp.py sync`.
- Create: `src/nx/nx_files.c/.h`: `const char *nx_first_missing(const char *game_dir)`.
  - It checks, in order: `ff7_en.exe`, `data/lang-en/kernel/KERNEL.BIN`, `data/menu`,
    `data/sound/audio.dat`, `shaders/FFNx.flat.vk.vert` and `FFNx.toml`.
  - Matching is case-insensitive.
  - It returns NULL when all are present.
  - `nx_main` calls `nx_fatal("Missing game file: <path>. Run the stage step again.")` on a miss.
- Test: `tests/nx/test_stage_sd.py`. Staging into a temp dir from a fake install yields the
  layout and the FFNx.toml overrides, without game bytes. `test_nx_required_files` goes in
  `test_nx_pure.c`.

**Interfaces:**
- Consumes: everything above.
- Produces: `build/nx-game/ff7-recomp-nx.nro`, and `tools/nx/stage_sd.py stage|push`. The
  builder (M4) reuses both.

- [ ] **Step 1: Write the failing tests** `test_stage_sd.py` and `test_nx_required_files`. The
  latter covers: a temp dir with every file gives NULL; removing `FFNx.toml` gives
  `"FFNx.toml"`; a lowercase `kernel.bin` still counts as present. Expected: FAIL.
- [ ] **Step 2:** Implement `stage_sd.py` and `nx_files.c`. Expected: the tests pass.
- [ ] **Step 3:** Run `bash tools/nx/build_switch2.sh --game`. Expected: the NRO exists. Record
  `.text`, `.bss`, the NRO size and the link time in the commit message.
- [ ] **Step 4:** Run `"$PY" tools/nx/stage_sd.py stage "/Volumes/Overflow/FINAL FANTASY VII Steam Edition" build/nx-stage`.
  Expected: `build/nx-stage/sd/ff7-recomp-nx/game/...` is about 2.9 GB.
- [ ] **Step 5:** Run `nx_check --full`. Commit with the message "nx: game NRO and SD staging".

### Task 16: Switch 2 boot to the title screen (the exit test)

The controller (the session itself, not a subagent) runs this task with Zak, because every round
needs the console. It is debugging. Use superpowers:systematic-debugging for each failure, and fix
each failure in the owning task's files under the same rules.

**The music check.** The map flags that the vanilla title menu may be silent. So "music" is
judged on the opening that leads to the title (credits → title), plus the title cursor's sound
effect. Zak's ears are the judge. The log check is a `NxAudioEngine::` music trace line plus
SFX lines.

- [ ] **Step 1:** Run `"$PY" tools/nx/stage_sd.py push build/nx-stage`. This is the first full
  push, about 2.9 GB, and later rounds push only the NRO. Expected: `ftp.py ls /ff7-recomp-nx/game`
  lists `ff7_en.exe`, `data`, `shaders` and `FFNx.toml`.
- [ ] **Step 2: Round 1 (automatic).** Put `FF7_TEST_TITLE=1` in
  `sdmc:/ff7-recomp-nx/game/env.txt`. Ask Zak to:
  - launch it in title takeover;
  - leave it until it exits by itself (`exit` 0, 3 or 4) or stops;
  - say what he saw and heard;
  - say when FTP is up.

  Then fetch `nx.log`, `ff7.log`, `FFNx.log` and `APP.LOG` into `build/nx-run-<n>/`.
  Expected: `[nx-test] title reached` and `cursor 0 -> 1`.
- [ ] **Step 3:** Repeat Step 2 after each fix until round N passes. Record each round's cause
  and fix in `docs/NX_NOTES.md` under "M2 console bring-up".
- [ ] **Step 4: The manual exit test.** Remove `env.txt`. Ask Zak to:
  1. Launch the game.
  2. Confirm the opening and the title screen are drawn correctly.
  3. Confirm he hears music.
  4. Move the cursor up and down with the D-pad and the left stick (with sound effects).
  5. Dock and undock once.
  6. Press HOME and come back.
  7. Exit with HOME → close.

  Expected:
  - Zak confirms every point;
  - `nx.log` shows the display changes, park/resume, and steady heap lines;
  - `nx.log` shows no error-report crash at the next launch.
- [ ] **Step 5:** Update `docs/NX_NOTES.md` with the M2 result and the measured boot time to the
  title. Run `nx_check --full`. Commit with the message "nx: M2 exit test passed on Switch 2 (title, music, cursor)".

## Not in this plan (deferred, so they aren't lost)

- **M3:**
  - the save-state second-pass commit;
  - runtimevar `read_in_place` checked with `guest_mem_committed`;
  - the save-state hooks in FFNx (kernel2 truncated pointers, file/texture VAs);
  - `shim_ids` on Horizon;
  - movies (FFmpeg for Switch 2);
  - rumble;
  - the quick menu;
  - Quit to launcher (`envSetNextLoad`).
- **M5 (performance):**
  - inline or hoist `H2G`, `va_of` and `sample_at`'s per-sample `G2HT`;
  - the `g_mem_base` invariant;
  - core and priority tuning.
- **M4:** deleting `android/` and `src/android/`, which the launcher replaces.
- **Upstream reports:** the arm64 lift bugs (nx-0004), waiting on Zak's answer.
