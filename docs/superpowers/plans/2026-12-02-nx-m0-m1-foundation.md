# ff7-recomp-nx M0–M1: Foundation Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Build and lift on macOS, move the engine core from flat guest memory to a base-offset
guest window, prove it with a headless runner on macOS arm64, and measure what memory mapping
the Switch 2 gives us.

**Architecture:** One header pair in the pcrecomp runtime (`guest_mem.h/.c`) owns the guest
window: reservation, commit-on-grow, and the only conversions between guest addresses (u32) and
host pointers (`G2H`/`H2G`). Every runtime, HLE, host, mods, save-state and interpreter cast goes
through it, enforced by a lint. Platform specifics (reserve/commit) sit behind three functions,
with a POSIX implementation now and a Horizon one decided by the Switch 2 spike (Task 9).

**Tech Stack:** C11/C++17, Apple clang (Mac host), devkitA64 GCC + libounce (Switch 2 spike),
Python 3 (pcrecomp lifter: capstone, pefile), CMake + Ninja, pytest.

**Spec:** `docs/superpowers/specs/2026-12-02-ff7-recomp-nx-design.md` (sections 3, 6.2, 6.9, 7 M0–M1, 9.1–9.2).

Later milestones (M2 Switch 2 boot onwards, including FFNx's own `gptr`/`gfn` conversion) get
their own plans, written with this plan's findings.

## Global Constraints

- Nothing from the game is committed: `game/`, `analysis/`, `generated/`, `external/`, `build*/`
  stay gitignored. No game bytes in tests or fixtures (tests that need the exe read it from
  `game/` and skip when it is missing).
- Large outputs live on `/Volumes/Overflow/ff7-recomp-nx/`; the repo's `external/`, `build/`,
  `generated/`, `analysis/`, `game/` are symlinks there.
- Game install for development: `/Volumes/Overflow/FINAL FANTASY VII Steam Edition/`
  (exe: `ff7/resources/ff7_1.02/ff7_en`, data: `ff7/workingdir/data`).
- Fix the toolkit through `patches/`, never the generated code. pcrecomp changes are new
  patches named `patches/pcrecomp/nx-NNNN-…`, applied after upstream's numbered 0001–0022
  (R15: the first ones, written as 0023–0026, are now nx-0001–nx-0004).
- Stay cherry-pickable from upstream `bhuiyah/ff7-recomp-android`: no reformatting or
  restructuring of shared files beyond what the conversion needs.
- Every behaviour change has a toggle and is logged; no silent fallbacks.
- Flat memory (`RECOMP_FLAT_MEMORY`) keeps building and working where it worked; base-offset is
  selected by not defining it.
- Branch `nx` in `~/repos/ff7-recomp-nx`. Commit messages end with
  `Claude-Session: https://claude.ai/code/session_01HF4uAWuUpRc57zLMxZF2pT`.
- Switch 2 FTP: `192.168.1.27:1337`. Protocol: Claude uploads and says what to test; Zak runs
  it and says when FTP is back up; Claude reads logs.

## Review Focus

1. **Guest NULL.** `G2H(0)` must give `NULL` and `H2G(NULL)` must give 0. Otherwise every
   `if (ptr)` after a conversion breaks silently. Pinned in Task 3's tests.
2. **A host pointer above 4 GB truncated by a missed cast.** It must fault at once, not
   corrupt memory. Tasks 3, 6 and 7 run with the window placed at or above 0x2'0000'0000, so
   any missed cast reads unmapped memory.
3. **The guest heap growing past what is committed.** It must commit more, not fault. Pinned
   in Task 5 (allocating 200 MB through `guest_alloc` with an initial commit of 32 MB).
4. **A host pointer outside the window handed to `H2G`** (host `malloc`, a stack buffer). It
   must stop with a named error in debug builds and be logged in release builds, never pass
   silently. Pinned in Task 3.
5. **Save states moving between runs with different window bases.** States must store guest
   addresses only. Pinned in Task 6 by the lint over `ff7_savestate.c` and a base-A save /
   base-B load round trip in the headless runner (Task 7, step 5).

---

### Task 1: macOS workspace and toolkit setup

**Files:**
- Create: `tools/setup.sh` (bash port of `tools/setup.ps1`: same pins, same patch order, same `ffnx_port.py`/`ffnx_edit_android.py` steps, `python3 -I` instead of `py -I`, `git apply --ignore-whitespace` for FFNx's CRLF files)
- Create: `tools/nx_workspace.sh` (makes `/Volumes/Overflow/ff7-recomp-nx/{external,build,generated,analysis,game,venv}` and the repo symlinks; creates the venv with `capstone==5.0.7`, `pefile==2024.8.26`, `pytest`)
- Modify: `tools/env.sh` (on Darwin/Linux: no `cygpath`, no `.exe`; `FF7_PREFIX_MAP` without `cygpath -m`; `HOST_CC`/`HOST_CXX` = `clang`/`clang++`; `PY` = the venv's `python3`)
- Modify: `tools/fetch_deps.sh` (skip the Python-for-Android download when `FF7_NX=1`; use `shasum -a 256` when `sha256sum` is missing)

**Interfaces:**
- Produces: `source tools/env.sh` exports `PY` (venv python) and `FF7_NX=1` on Darwin; `bash tools/setup.sh` leaves `external/{pcrecomp,FFNx,bx,bimg,bgfx,nfsu2-recompiled}` at their pins with patches applied; `external/deps/*` fetched.

- [ ] **Step 1:** Run `bash tools/nx_workspace.sh`. Expected: `ls -l` shows the five symlinks into `/Volumes/Overflow/ff7-recomp-nx/`, and `"$PY" -c "import capstone, pefile"` exits 0.
- [ ] **Step 2:** Run `bash tools/setup.sh`. Expected: it prints `applied pcrecomp/0001…0022`, `applied bgfx/0001…0009` and `applied ffnx/0001…0002`; then `ffnx_port.py gptr/casts/calls/overrides` and `ffnx_edit_android.py` exit 0.
- [ ] **Step 3:** Run `bash tools/setup.sh` a second time. Expected: the same output and exit 0 (idempotent: each repo is reset to its pin first).
- [ ] **Step 4:** Run `bash tools/fetch_deps.sh`. Expected: it ends with `deps ok`.
- [ ] **Step 5:** Run `"$PY" -m pytest tests/ffnx_port -q`. Expected: PASS.
- [ ] **Step 6:** Install the console portlibs the later milestones need. This takes `sudo`, so ask Zak to run `! sudo dkp-pacman -S --needed switch-mesa switch-libdrm_nouveau switch-sdl2 switch-curl switch-mbedtls switch-ffmpeg switch-libpng switch-zlib switch-freetype`. Then run `ls /opt/devkitpro/portlibs/switch/lib`. Expected: `libEGL.a`, `libGLESv2.a`, `libcurl.a` and `libavcodec.a` are present. If a package is missing, record its name in `docs/NX_NOTES.md` for M5.
- [ ] **Step 7:** Commit `tools/setup.sh tools/nx_workspace.sh tools/env.sh tools/fetch_deps.sh` with the message "nx: macOS workspace and toolkit setup".

### Task 2: Import and lift Zak's exe on the Mac

**Files:**
- Create: `tools/lift_local.sh` (usage: `bash tools/lift_local.sh "<FF7 install dir>"`; it runs `import_game.py`, `check_inputs.py`, then the device build's lift sequence with the committed catalog and every manifest: `run_lift.py lift game/ff7_en.exe config/catalog.json.gz generated/recomp --chunk-bytes 600000 --manifests <config/ffnx_manifests/*.json, comma-joined>`, then `FF7_CATALOG=config/catalog.json.gz FF7_EXE=game/ff7_en.exe gen_retn_table.py`, then `gen_extents.py generated/recomp`)
- Modify: `tools/import_game.py` (only if it uses Windows-only calls; it must link or copy `ff7/workingdir/data` into `game/data`)

**Interfaces:**
- Consumes: Task 1's `PY` and `external/pcrecomp`.
- Produces: `generated/recomp/recomp_{dispatch,variants,extents,funcs}.{c,h}` and `recomp_*.c`, the inputs `cmake/ff7core.cmake` checks for.

- [ ] **Step 1:** Run `bash tools/lift_local.sh "/Volumes/Overflow/FINAL FANTASY VII Steam Edition"`. Expected: `check_inputs.py` prints the `ff7_en.exe sha1`, the lift reports no `lift_failures`, and `ls generated/recomp/recomp_dispatch.c generated/recomp/recomp_variants.c generated/recomp/recomp_extents.c` succeeds.
- [ ] **Step 2:** Compile one generated file as a smoke test: `clang -c -O1 -w -fno-strict-aliasing -ffp-contract=off -I external/pcrecomp/runtime/recomp32 -I generated/recomp -include src/host/portable_guest.h generated/recomp/recomp_0000.c -o /tmp/r0.o`. Expected: exit 0.
- [ ] **Step 3:** Run `git status --short`. Expected: nothing under `game/` or `generated/` is listed (gitignored).
- [ ] **Step 4:** Commit `tools/lift_local.sh` and any `import_game.py` change with the message "nx: lift the player's exe on macOS/Linux".

### Task 3: The guest window (pcrecomp patch 0023, now nx-0001)

**Files:**
- Create in `external/pcrecomp` (then export as `patches/pcrecomp/nx-0001-recomp32-guest-window-G2H-H2G.patch`):
  - `runtime/recomp32/guest_mem.h`
  - `runtime/recomp32/guest_mem.c`
  - `runtime/recomp32/guest_mem_posix.c`
  - `runtime/recomp32/guest_mem_selftest.c`
- Modify: `runtime/recomp32/recomp_types.h:164-170` (non-flat `ADDR(va)` uses `G2H_RAW`, the null-free form, so generated code is unchanged in cost: `(uintptr_t)(uint32_t)(va) + g_mem_base`)

**Interfaces (produced, used by every later task):**
```c
/* guest_mem.h */
extern ptrdiff_t g_mem_base;                 /* host address of guest address 0 (0 when flat) */
#define G2H_RAW(va)  ((void *)((uintptr_t)(uint32_t)(va) + (uintptr_t)g_mem_base))
static inline void    *G2H(uint32_t va);     /* 0 -> NULL, else G2H_RAW */
static inline uint32_t H2G(const void *p);   /* NULL -> 0; in-window -> p - base; else guest_mem_bad_ptr(p) */
#define G2HT(T, va) ((T *)G2H(va))
void     guest_mem_bad_ptr(const void *p);   /* debug: abort with "[guest_mem] host pointer %p is outside the guest window [%p,%p)"; release: log once per call site, return 0 */
int      guest_mem_init(uint64_t window_size, uint64_t want_base);   /* reserve; want_base 0 = any; returns 0 ok */
int      guest_mem_commit(uint32_t lo, uint32_t hi);                 /* make [lo,hi) guest RW; idempotent; page-rounded */
int      guest_mem_in_window(const void *p);
/* platform layer (guest_mem_posix.c now; guest_mem_horizon.c in Task 9's follow-up) */
void    *guest_mem_os_reserve(uint64_t size, uint64_t want_base);
int      guest_mem_os_commit(void *host, uint64_t size);
```
Under `RECOMP_FLAT_MEMORY`: `g_mem_base` = 0, `G2H` is a zero-extension, `H2G` is a truncation,
and `guest_mem_init`/`commit` map at the fixed low addresses as today (`MAP_FIXED_NOREPLACE`).
The window size is 0x8000'0000 (guest 0 to 2 GB). `FF7_GUEST_BASE` (hex, environment) overrides
`want_base` in tests.

- [ ] **Step 1: Write the failing selftest** (`guest_mem_selftest.c`, built without `RECOMP_FLAT_MEMORY`, returns non-zero on failure):
```c
assert(guest_mem_init(0x80000000ull, 0x200000000ull) == 0);
assert((uintptr_t)g_mem_base >= 0x100000000ull);            /* the window sits above 4 GB */
assert(G2H(0) == NULL && H2G(NULL) == 0);                     /* Review Focus 1 */
assert(guest_mem_commit(0x00400000u, 0x00500000u) == 0);
*(uint32_t *)G2H(0x00400010u) = 0xDEADBEEFu;
assert(MEM32(0x00400010u) == 0xDEADBEEFu);                   /* recomp_types.h ADDR agrees */
assert(H2G(G2H(0x00400010u)) == 0x00400010u);
assert(guest_mem_commit(0x00400000u, 0x00500000u) == 0);     /* idempotent */
assert(guest_mem_in_window(G2H(0x7FFFFFF0u)) && !guest_mem_in_window(&local));
/* Review Focus 4: in a forked child, H2G(&local) must abort with the named message */
```
- [ ] **Step 2:** Build it with `clang -O1 -g -I runtime/recomp32 guest_mem.c guest_mem_posix.c guest_mem_selftest.c`. Expected: FAIL (undefined symbols).
- [ ] **Step 3:** Implement `guest_mem.c` and `guest_mem_posix.c`. Reserve with `mmap(want_base or NULL, size, PROT_NONE, MAP_PRIVATE|MAP_ANON|MAP_NORESERVE)`; pass `MAP_FIXED` only when `want_base` is non-zero and the hint was not honoured (check with a re-map test). Commit with `mprotect(PROT_READ|PROT_WRITE)`.
- [ ] **Step 4:** Build and run again. Expected: the selftest prints `guest_mem selftest ok` and exits 0, including the forked abort case.
- [ ] **Step 5:** Build the same three files with `-DRECOMP_FLAT_MEMORY` on Linux x86-64 in Docker (`docker run --rm -v "$PWD":/w -w /w gcc:14 …`), running the flat variant of the test (base 0, window at the low addresses). Expected: exit 0.
- [ ] **Step 6:** Export the patch (`git -C external/pcrecomp diff > patches/pcrecomp/nx-0001-…`) and re-run `bash tools/setup.sh`. Expected: `applied pcrecomp/nx-0001-…`. Commit the patch with the message "pcrecomp 0023: guest window and G2H/H2G".

### Task 4: The raw-cast lint

**Files:**
- Create: `tools/lint_guest_casts.py`
- Create: `config/guest_casts_allow.txt` (one `path:pattern` per line, each with a `# why` comment)
- Test: `tests/lint/test_lint_guest_casts.py`

**Interfaces:**
- Produces: `python3 tools/lint_guest_casts.py <paths…>` exits 1 and prints `file:line: raw guest cast: <text>` for any `(T *)(uintptr_t)<expr>`, `(uint32_t)(uintptr_t)<expr>`, `(void *)(uintptr_t)<expr>`, `(char *)(uintptr_t)<expr>`, or `reinterpret_cast<…>(static_cast<uintptr_t>(…))` outside `guest_mem.h`/`guest_mem.c` and the allowlist. A trailing `/* host-only */` marker exempts a line (pure host pointer arithmetic, e.g. pthread ids).

- [ ] **Step 1: Write the failing tests:**
  - `test_flags_pointer_from_u32`: `p = (char *)(uintptr_t)va;` gives one finding;
  - `test_flags_u32_from_pointer`: `RETP` written as `(uint32_t)(uintptr_t)ptr` gives one finding;
  - `test_allows_g2h`: `p = G2HT(char, va);` gives none;
  - `test_host_only_marker`: `(uint32_t)(uintptr_t)pthread_self() /* host-only */` gives none;
  - `test_allowlist`: the allowlist line suppresses exactly that file:pattern;
  - `test_exit_codes`: 0 when clean, 1 with findings.
- [ ] **Step 2:** Run `"$PY" -m pytest tests/lint -q`. Expected: FAIL (module missing).
- [ ] **Step 3:** Implement the lint with a regex per cast form. Strip comments and string literals before matching, except the `/* host-only */` marker.
- [ ] **Step 4:** Run `"$PY" -m pytest tests/lint -q`. Expected: PASS.
- [ ] **Step 5:** Run `"$PY" tools/lint_guest_casts.py external/pcrecomp/runtime/win32hle src/hle src/host src/mods src/interp src/ffnx_bridge | tail -1`. Expected: exit 1, with the count of findings recorded in the commit message as the baseline that Tasks 5 and 6 drive to 0.
- [ ] **Step 6:** Commit the lint, the allowlist and the tests with the message "nx: guest-cast lint (baseline N findings)".

### Task 5: Convert the pcrecomp runtime (patch 0024, now nx-0002)

**Files (in `external/pcrecomp`, exported as `patches/pcrecomp/nx-0002-runtime-base-offset-guest-memory.patch`):**
- Modify: `runtime/win32hle/win32hle.h:34-51`:
  - `hle_a32` reads through `MEM32`;
  - `APTR(i)` becomes `G2H(hle_a32(i))`;
  - `ASTR(i)` becomes `(char *)G2H(hle_a32(i))`;
  - `RETP(ptr, argc)` returns `H2G(ptr)`.
- Modify: `runtime/win32hle/pe_loader.c`. The image goes into the window:
  - `guest_mem_commit(image_base, image_base + span)`, then `memcpy` to `G2H(...)`;
  - the IAT, ILT and name reads use `G2H`;
  - `base` stays the guest u32.
- Modify: `runtime/win32hle/guest_alloc.c`:
  - `guest_alloc_init(lo, hi)` keeps the arena bounds in guest addresses but commits only the
    first 32 MB (`GA_COMMIT_STEP 0x02000000`);
  - first-fit growth calls `guest_mem_commit` up to the new high-water mark (32 MB steps);
  - pointers returned are host pointers into the window (`G2H(a)`);
  - `guest_free`/`realloc` convert with `H2G`;
  - the flat path keeps today's `mmap` code under `RECOMP_FLAT_MEMORY`.
- Modify: `runtime/win32hle/host_lite.c` (TIB `Self` and guest stacks use `H2G`), `kernel32.c`, `kernel32_ext.c`, `gdi32.c`, `user32.c`, `present.c` and `recomp32/image_loader.c` (every finding the lint reports).
- Modify: the existing selftests (`host_selftest.c`, `pe_loader_selftest.c`, `win32hle_selftest.c`, `kernel32_ext_selftest.c`, `pump_selftest.c`) to call `guest_mem_init(0x80000000ull, 0)` first in base mode.
- Create: `tools/run_pcrecomp_selftests.sh`. It builds each selftest with `-UFLAT` (base mode, window forced to `FF7_GUEST_BASE=0x200000000`) and runs it.

**Interfaces:**
- Consumes: Task 3's `guest_mem.h`.
- Produces: `guest_alloc_init(uint32_t lo, uint32_t hi)` (unchanged signature; now commits on demand); `void *guest_calloc/malloc/realloc`, which return host pointers inside the window.

- [ ] **Step 1: Write the failing test.** Add `test_arena_grows` to `host_selftest.c` (Review Focus 3): `guest_alloc_init(0x33000000u, 0x5B000000u)`; allocate 200 blocks of 1 MB; write the first and last byte of each; check that `H2G` of every block lies in `[0x33000000, 0x5B000000)`; free them all; then allocate 150 MB in one block, which succeeds.
- [ ] **Step 2:** Run `bash tools/run_pcrecomp_selftests.sh`. Expected: FAIL (link errors or a fault in `test_arena_grows`).
- [ ] **Step 3:** Convert the files listed above.
- [ ] **Step 4:** Run `bash tools/run_pcrecomp_selftests.sh`. Expected: every selftest prints `ok` and exits 0.
- [ ] **Step 5:** Run `"$PY" tools/lint_guest_casts.py external/pcrecomp/runtime/win32hle external/pcrecomp/runtime/recomp32`. Expected: exit 0.
- [ ] **Step 6:** Export patch nx-0002 and re-run `tools/setup.sh`. Expected: it applies cleanly after nx-0001.
- [ ] **Step 7:** Commit the patch and the script with the message "pcrecomp 0024: runtime on the guest window".

### Task 6: Convert the FF7 engine core (`src/`)

**Files:**
- Modify (casts to `G2H`/`H2G`, per lint findings): `src/hle/ff7_ddraw.c`, `ff7_dinput.c`, `ff7_kernel32.c`, `ff7_msacm.c`, `ff7_virtual.c`, `ff7_winmm.c`, `ff7_af3dn.c`, `ff7_paths.c`, `ff7_user32.c`; `src/host/ff7_hext.cpp`, `ff7_savestate.c`, `ff7_crash.c`, `ff7_overrides.c`; `src/mods/runtimevar.cpp`, `hext.cpp`; `src/interp/x86_interp.c`; `src/ffnx_bridge/guest_abi.h`, `ffnx_driver.cpp`, `ffnx_display.cpp`
- Modify: `src/host/ff7_boot.c`:
  - under non-flat, call `guest_mem_init(0x80000000ull, env FF7_GUEST_BASE or 0)` before
    `guest_alloc_init`;
  - skip `/proc/self/maps` (the window is ours, so the default layout always fits);
  - log `[ff7] guest window at %p (base mode)`.
- Modify: `src/hle/ff7_virtual.c` (VirtualAlloc region committed through `guest_mem_commit`)
- Create: `src/hle/ff7_audio_out.h` + `src/hle/ff7_audio_out_aaudio.c` (today's AAudio code moved verbatim) + `src/hle/ff7_audio_out_null.c` (a thread calling the mix callback every 10 ms into a discarded buffer). `ff7_dsound.c` calls only:
```c
typedef void (*ff7_audio_mix_fn)(float *stereo_out, int frames);
int  ff7_audio_out_open(int rate, ff7_audio_mix_fn mix);   /* 0 ok */
void ff7_audio_out_pause(int on);
```
- Modify: `src/host/ff7_crash.c` (ucontext access through `CRASH_PC(uc)`/`CRASH_LR(uc)` macros: Linux/Android `uc_mcontext.pc/regs[30]`; Darwin arm64 `uc_mcontext->__ss.__pc/__lr`; x86-64 `REG_RIP`)
- Modify: `src/hle/ff7_kernel32.c:34` (`guest_tid`: `gettid()` on Linux/Android, `pthread_threadid_np` on Darwin; marked `/* host-only */`)
- Modify: `cmake/ff7core.cmake`:
  - `FF7_FLAT_MEMORY` option (default ON on Android, OFF elsewhere) that selects
    `RECOMP_FLAT_MEMORY`;
  - add `guest_mem.c` + the platform file;
  - pick the audio backend: `aaudio` when `ANDROID`, `null` otherwise until M2.
- Modify: `src/hle/ff7_hle.h` or `src/host/ff7_boot.h` only where the declarations need `guest_mem.h`.

**Interfaces:**
- Consumes: Tasks 3–5.
- Produces: `ff7_core` builds in base mode on macOS; `ff7_audio_out_*` is the seam that M2 implements with `audout`.

- [ ] **Step 1:** Run the lint over `src/hle src/host src/mods src/interp src/ffnx_bridge`. Expected: exit 1 with the Task 4 baseline findings for these paths.
- [ ] **Step 2:** Convert the files, then re-run the lint. Expected: exit 0, with `src/host/ff7_savestate.c` clean (Review Focus 5).
- [ ] **Step 3:** Build the mods tests in base mode: `bash tools/test_mods.sh` made portable (macOS clang; `FF7_FLAT_MEMORY=OFF`). Expected: every case in `tests/mods/test_mods.cpp` passes.
- [ ] **Step 4:** Build and run `tests/pad_remap/test_pad_remap.cpp` with clang. Expected: PASS.
- [ ] **Step 5:** Commit with the message "nx: engine core on the guest window; audio-out and crash-context seams".

### Task 7: macOS headless runner

**Files:**
- Modify: `tests/headless/CMakeLists.txt` (builds on Apple clang; links `ff7_core` with `FF7_FLAT_MEMORY=OFF`)
- Create: `tools/build_headless_mac.sh` (configures `tests/headless` into `build/headless-mac` with Ninja, `-DCMAKE_BUILD_TYPE=RelWithDebInfo`, optional `--trace`)
- Create: `tools/run_headless_mac.sh` (copies nothing; runs `build/headless-mac/ff7_headless game/` with `FF7_GUEST_BASE=0x200000000 FF7_WATCHDOG=60`, tees `logs/headless-mac-N.log`)
- Modify: `src/host/ff7_headless_main.c` (only if the macOS build needs it; the companion stub `ff7_platform_companion_window` stays because shared code still calls it)

**Interfaces:**
- Consumes: Tasks 2, 5 and 6.
- Produces: `tools/run_headless_mac.sh` as the local regression run for every later engine change.

- [ ] **Step 1:** Run `bash tools/build_headless_mac.sh`. Expected: `build/headless-mac/ff7_headless` exists.
- [ ] **Step 2:** Run `bash tools/run_headless_mac.sh`. Expected log lines, in order:
  - `[ff7] guest window at 0x2…`;
  - `[ff7] guest arena [0x33000000,0x5B000000)`;
  - `[ff7] calling lifted entry 0x…`;
  - the run ends at the same point the Android headless runner reached before FFNx was linked: the graphics-driver stub stop (exit 93, `gfx::… not ported`).

  It must not end with a `SIGSEGV`/`SIGBUS` crash report.
- [ ] **Step 3:** If it crashes, run `bash tools/build_headless_mac.sh --trace` and use the entry ring in the crash report to find the missed conversion. Fix it in Task 5's or Task 6's files (amend that task's patch or commit) and repeat step 2 until it passes.
- [ ] **Step 4:** Run it again with `FF7_GUEST_BASE=0x300000000`. Expected: the same end point (a different base gives the same behaviour).
- [ ] **Step 5 (Review Focus 5):** With `FF7_SAVESTATE_TEST=1` (a new toggle in `ff7_savestate.c`: after N frames of the driver stub's loop, save slot 99 and exit; on start with the slot present, load it), run once at base 0x200000000 and once at 0x300000000. Expected: the second run logs `[savestate] loaded slot 99` and reaches the same end point.
- [ ] **Step 6:** Commit with the message "nx: macOS headless runner (base-offset guest memory)".

### Task 8: Interpreter difftest on the Mac in base mode

**Files:**
- Modify: `tools/interp_difftest.sh` (portable: `$HOST_CC`, `"$PY"`, no `cygpath`, no `/FIXED`/`/BASE` linker flags; builds without `RECOMP_FLAT_MEMORY`)
- Modify: `tests/interp/difftest_main.c` (maps `image.bin` into the guest window through `guest_mem_init` + `guest_mem_commit` instead of at its own VAs)
- Modify: `tools/interp_difftest.py` (only for Windows path handling)

- [ ] **Step 1:** Run `bash tools/interp_difftest.sh 6000 4`. Expected: the final summary line reports 0 mismatches.
- [ ] **Step 2:** Commit with the message "nx: interpreter difftest on macOS, base mode".

### Task 9: Switch 2 memory spike NRO, and the FTP helper

**Files:**
- Create: `tools/nx/ftp.py`:
  - commands `put <local> <remote>`, `get <remote> <local>`, `ls <remote>`, `sync <localdir> <remotedir>`;
  - `sync` skips files whose size and mtime match;
  - `--host 192.168.1.27 --port 1337` are the defaults; Python `ftplib`, passive mode;
  - the builder reuses it in M4.
- Test: `tests/nx/test_ftp_sync.py` (`sync` against `pyftpdlib` on localhost: uploads new files, skips unchanged ones, re-uploads changed ones)
- Create: `tools/nx/memspike/Makefile` (from `~/repos/ounce-devkit/examples/vulkan-clear/Makefile`, `TARGET := ff7nx-memspike`, `APP_TITLE := FF7NX memory probe`)
- Create: `tools/nx/memspike/source/main.c`
- Create: `docs/NX_NOTES.md` (running log of console findings, newest first)

**What the spike does in one launch.** Every line is written to
`sdmc:/ff7-recomp-nx/logs/memspike.txt` with `fflush` + `fsync`, and to the console, so a crash
mid-probe keeps everything before it:
1. Logs `svcGetInfo` for:
   - the address space, alias, heap and stack region bases and sizes;
   - total and used memory size, and the system resource size;
   - `InfoType_AddressSpaceSize` where it returns.
2. **Probe A: alias-region physical memory.**
   - Reserve 2 GB with `virtmemFindAslr(0x80000000, 0)` under `virtmemLock` and
     `virtmemAddReservation`.
   - `svcMapPhysicalMemory` 32 MB at window+0x00400000, then repeat in 32 MB steps up to 1 GB.
   - Write and read a pattern in each step, and time each map.
   - Log the result codes, the GB reached and how long it took.
3. **Probe B: heap to stack region.** `svcSetHeapSize` to the largest accepted size (binary
   search), then `svcMapMemory` 32 MB heap chunks into a `virtmemFindStack` window. Log the same
   things as probe A.
4. **Probe C: 4 GB-aligned window.** Try to reserve a 4 GB-aligned 2 GB window in the alias
   region (`virtmemFindAslr` with size 0x100000000, then align up). Log whether `H2G`-by-truncation
   would be possible.
5. Log `envHasNextLoad()` (whether "Quit to launcher" can relaunch itself, per §6.4), and
   `appletGetAppletType()`.
6. Release everything and log `memspike done`. Then wait for + to exit.

- [ ] **Step 1: Write the failing FTP test** (`test_ftp_sync.py`: start `pyftpdlib` on a free port; `sync` uploads 2 files; a second `sync` uploads 0; touch one file and `sync` uploads 1). Run `"$PY" -m pytest tests/nx -q`. Expected: FAIL.
- [ ] **Step 2:** Implement `tools/nx/ftp.py`. Run `"$PY" -m pytest tests/nx -q`. Expected: PASS.
- [ ] **Step 3:** Run `make -C tools/nx/memspike`. Expected: `tools/nx/memspike/ff7nx-memspike.nro` exists, built with `switch2_rules`.
- [ ] **Step 4:** Run `"$PY" tools/nx/ftp.py put tools/nx/memspike/ff7nx-memspike.nro /switch/ff7-recomp-nx/ff7nx-memspike.nro`. Expected: the upload succeeds and `ls /switch/ff7-recomp-nx` lists it. Ask Zak to launch it from the homebrew menu in title-takeover, press + when `memspike done` shows, and say when FTP is back up.
- [ ] **Step 5:** Run `"$PY" tools/nx/ftp.py get /ff7-recomp-nx/logs/memspike.txt build/memspike.txt`. Record the findings in `docs/NX_NOTES.md`:
  - which probe gives a ≥1 GB window with on-demand backing, and its per-32 MB cost;
  - whether a 4 GB-aligned window is possible;
  - whether `envHasNextLoad` is supported;
  - the homebrew memory budget.

  Name the chosen backing for `guest_mem_horizon.c` (written in the M2 plan).
- [ ] **Step 6:** Commit the FTP helper, its test, the spike and `NX_NOTES.md` with the message "nx: Switch 2 memory spike and FTP helper; findings".

### Task 10: Fork bookkeeping

**Files:**
- Create: `docs/UPSTREAM_SYNC.md`:
  - last upstream commit reviewed: `617385b` (2.0.10);
  - a table of upstream commits after it, each with: engine (cherry-pick) / launcher
    (port by hand) / Android-only (skip), and its status;
  - the procedure: `git fetch upstream`, then `git log 617385b..upstream/main --stat`, then
    classify.
- Modify: `README.md`: a short fork header above the upstream text. It says:
  - what ff7-recomp-nx is and its status (in development, not playable yet);
  - that Android lives upstream;
  - nothing else is changed yet.
- Remote: create the private GitHub repo `zakthompson/ff7-recomp-nx` and push branch `nx`, after telling Zak in one line (approved hosting).

- [ ] **Step 1:** Run `git fetch upstream`, then `git log --oneline 617385b..upstream/main | wc -l`. Classify each commit into `UPSTREAM_SYNC.md`. Expected: every listed commit has a class.
- [ ] **Step 2:** Run `gh repo create zakthompson/ff7-recomp-nx --private --source . --remote origin`, then `git push -u origin nx`. Expected: the branch is on GitHub and `git remote -v` shows `origin` and `upstream`.
- [ ] **Step 3:** Commit the docs with the message "nx: upstream sync log and fork README header" and push.
