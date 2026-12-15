# ff7-recomp-nx M4a: Engine Kit, Builder v1, Upstream Sync, Android Removal, Relaunch, TLS Spike Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Build the first half of spec §7's M4 (the M4a row):
- the engine kit;
- PC builder v1 on the Mac;
- the one-NRO, two-process relaunch model, with a stub launcher;
- the TLS spike;
- the upstream sync to `5e7234a`;
- the removal of Android code.

M4b (the borealis launcher) then only replaces the stub.

**Architecture:**
- **Console risks first.** The relaunch model (spec §6.4 as revised) and the TLS spike are the
  two console risks. They go first, and each queues one console check.
- **Repo work next, in a fixed order:**
  1. a Mac port of the manifest refresh;
  2. the upstream sync, verified by that refresh;
  3. the kit packer, a port of `make_device_kit.py`;
  4. the Android removal, once the packer and the refresh exist (builder map §F.3).
- **The builder last.** It is a Python package under `builder/`. It checks the FF7 folder,
  opens the kit, lifts (cached), compiles the guest with devkitA64, links with the kit's
  `link.args`, makes the NRO, stages `out/sd` and `out/sd-seed`, and uploads over FTP.
  `tools/nx/stage_sd.py` and `tools/nx/ftp.py` become thin wrappers over the same modules.

**Tech Stack:**
- C11/C++17 (devkitA64 GCC 16.1, libounce, OunceVK; Apple clang for the Mac runs);
- Python 3 (the repo venv: pytest, capstone 5.0.7, pefile 2024.8.26);
- libcurl: PL1 switch-curl 7.69.1 over libnx `ssl`, or curl 8.14.1 + mbedTLS 2.28.10 on the
  fallback route;
- CMake + Ninja.

**Spec:** `docs/superpowers/specs/2026-12-02-ff7-recomp-nx-design.md`:
- §2 anti-goals, §5 decision 6, §6.1, §6.4 (revised), §6.5 (builder v1), §6.7 (the network line);
- §7 (rows M4a and M4b), §9 risk 5.

**Inputs this plan rests on (read them; don't re-derive them):**
- `/Volumes/Overflow/ff7-recomp-nx/analysis/m4-map-builder-platform.md` ("BM"):
  - A: builder steps, times and savings;
  - B: kit split and legal check;
  - C: entry, next-load, exit;
  - D: SD layout and version;
  - E: upstream;
  - F: Android inventory;
  - G: risks.
- `/Volumes/Overflow/ff7-recomp-nx/analysis/m4-map-launcher.md` ("LM"): B.6 (`7thHeaven.var`),
  C.1 (the `FFNx.template.toml` gap), D.8 (curl and TLS facts).
- `docs/NX_NOTES.md` "M3" (its open list) and `docs/UPSTREAM_SYNC.md` (procedure and classes).
- The M3 plan `docs/superpowers/plans/2026-12-03-nx-m3-switch2-playable.md`: the conventions
  this plan keeps.

## Global Constraints

- **M0–M3 constraints still hold:**
  - nothing from the game is committed or published;
  - toolkit fixes go through `patches/`:
    - pcrecomp: `nx-0007…` onwards;
    - FFNx: `patches/ffnx/nx-0014…` onwards, regenerated through `tools/setup.sh`, never
      hand-edited;
    - bgfx: `nx-0003…` onwards, after Task 5's rename;
  - stay cherry-pickable;
  - every behaviour change has a toggle and a log line; no silent fallbacks;
  - flat mode keeps working (Docker `gcc:14`, `tools/test_guest_mem.sh`);
  - work on branch `nx`;
  - commit trailer `Claude-Session: https://claude.ai/code/session_01HF4uAWuUpRc57zLMxZF2pT`.
- **`FFNX_ANDROID` stays 1** on Mac and NX: it is the "not Windows" seam, not Android code.
  NX-only code tests `__SWITCH__`.
- **Back-burner resources (M2-R35):**
  - every build and test runs through `tools/env.sh`/`tools/caps.sh` (3 jobs, background QoS);
  - one heavy job at a time;
  - any new parallel pool reads `FF7NX_JOBS`, never the CPU count (this covers the builder's
    compile pool);
  - each task runs `bash tools/nx_check.sh --fast` and targeted builds;
  - `--full` runs at milestone gates (Task 11), and after the upstream sync and the Android
    removal (ruling M4a-R16).
- **Console checks are queued, never awaited.**
  - Each check goes into `docs/NX_CONSOLE_QUEUE.md` under **Open**, giving:
    - the build (version string);
    - what to set in `env.txt`;
    - Zak's exact steps;
    - what he should see;
    - the log lines Claude reads.
  - Code that rests on an unpassed check is marked PROVISIONAL in a comment until it passes.
  - Nothing is sent by FTP unless FTP is known to be up.
- **No PRs or issues to upstream FFNx, ever.** Upstream to ff7-recomp-android only for something
  big, after asking Zak.
- **The kit and every published artifact hold no game bytes** (spec §2 anti-goal; ruling M4a-R7).
- **SD layout (M3-R1) is unchanged:**
  - `sdmc:/ff7-recomp-nx/{game,savestates,mods,achievements,logs,config}`;
  - `boosters.txt` beside `game/`;
  - the NRO at `sdmc:/switch/ff7-recomp-nx/ff7-recomp-nx.nro`.
- **The main thread stays the only applet pump and the only process exit (M2-R25/R30).**
- **Static link only.** Never link `dl` or `pthread` explicitly on NX.

## Rulings (decided here or by Zak; each is restated in the task it governs)

| # | Ruling |
|---|---|
| M4a-R1 | (Zak) Play restarts the NRO: `envSetNextLoad(self, "\"self\" --play")`. There is no in-process hand-over (spec §6.4 revised). |
| M4a-R2 | (Zak) Quick menu: "Quit to launcher" first, then "Quit to hbmenu". Quit to hbmenu is M3's clean exit, unchanged: `ff7_teardown`, the exit on the main thread, every thread ended, then `__real__exit` back to hbloader with no next load set. The game's own exit and boot failures go to the launcher. A failure in launcher mode goes to hbmenu, so nothing loops. No new `svcExitProcess` path: under title takeover it shows the system error dialog (NX_NOTES, M2-R30/R34), so it stays only M2's last resort for a thread still running. |
| M4a-R3 | A start with no arguments, or with `--launcher`, runs the launcher. Until M4b the launcher is a stub: a libnx console screen with "A Play" and "+ Exit" (Exit goes to the homebrew menu). `FF7NX_RELAUNCH=0` in env.txt restores M3 behaviour: a start with no arguments runs the game, and no next load is set. |
| M4a-R4 | The TLS spike is a bring-up NRO step. Route 1 (PL1 switch-curl over libnx `ssl`) and route 2 (curl 8.14.1 + mbedTLS + a romfs CA bundle) are built for the same console round. If route 1 passes, it is chosen. Otherwise route 2 is chosen if it passes. If both fail, stop and ask Zak. The losing route's build pieces are deleted when the spec line is corrected. |
| M4a-R5 | (Zak) Builder v1 is a CLI on the Mac with native devkitPro + libounce, `--kit <path>` (a local zip or folder) and `--ftp host:port`. Docker and fetching the kit from GitHub wait for M7. |
| M4a-R6 | Seed-only files are `game/FFNx.toml`, `boosters.txt` and `game/lighting/config.toml`, plus `mods/profile.xml` only when a test profile is staged (`test_mods`). So a normal run stages three, and a test-profile run four. They are staged under `out/sd-seed/`. FTP writes them only when absent on the card. `--reseed` overwrites them, with a log line. Everything else is builder-owned and goes under `out/sd/`. |
| M4a-R7 | The kit holds no game bytes. `tools/nx/kit_gate.py` (`ar t` + `nm --defined-only`) refuses any `recomp_*` member, any defined `sub_[0-9A-Fa-f]{8}` symbol, and any file named `ff7_en*` or `*.lgp`. `make_kit.py` runs the gate before writing the zip. |
| M4a-R8 | The version comes from the kit. `VERSION` holds the `git describe` of the tree the kit was packed from, which is compiled into the kit's objects. The NACP takes `NACP_VERSION` from the kit. Packing a `-dirty` tree is refused unless `--allow-dirty` is given (logged). |
| M4a-R9 | Only the Steam 1.02 exe (SHA-1 `ac306ae92615af75ff36bba6347c67ca1284151d`) is accepted. GOG hashes are unknown and none are invented. Any other exe is refused with a message that names its SHA-1 and asks GOG owners to report theirs. |
| M4a-R10 | The builder stages the two gaps: `mods/7thHeaven.var` and `game/FFNx.template.toml` (FFNx's pristine template), both builder-owned. The builder stages `lang-en/fr/de/es` (spec §8) and skips `lang-ja`. The developer stager keeps English only plus its trace overrides. |
| M4a-R11 | The guest objects never go into an archive: they reach the link through a response file. That is always on, since it is cheap. The guest compiles without `-g` by default (`-g` changes no instructions; clang may reorder them), and `--guest-debug` keeps `-g`. |
| M4a-R12 | The kit vendors no devkitPro libraries. `TOOLCHAIN` pins the GCC version and the SHA-256 of `libounce.a`, PL2 `libvulkan.a`, PL1 `libz.a`, PL1 `libcurl.a` (the TLS route Q-M4a-2 chose) and `switch.specs`. A GCC mismatch is refused (exit 3) unless `--allow-toolchain-mismatch` is given (logged). A library hash mismatch is a warning line. |
| M4a-R13 | Upstream picks are taken unedited (upstream's own toggles stay as they are). One exception: 2.0.18 (`df8065e`, `0664cdc`) is split by hand, because one file (`ffnx_edit_android.py`) mixes the #116 audio edits with the librashader edits; the result is upstream's final form of the audio part. librashader and the RetroArch shader presets are skipped and recorded. The fork's bgfx patches `0010-nx-*` and `0011-nx-*` are renamed `nx-0001-*` and `nx-0002-*`, because upstream now uses `0010`. |
| M4a-R14 | Removal scope (Task 7): `android/`, `src/android/` (`un7z.c` moves to `src/launcher/un7z.c` for M4b), the companion-only files `companion.cpp` and `companion_render.cpp` (spec §6.1), the Android tools listed in BM F.1, the flat Android link step, the cmake `ANDROID` branches, the Android half of `env.sh` and `tests/probe_lowmem/`. Kept: the `FFNX_ANDROID` seam, `ffnx_edit_android.py`, the `*_android.cpp` files the NRO compiles, the GLES path, `server/` and `setups/`. Also kept: `framegen*.cpp` and `patches/lsfg-vk-android/`, held until the Switch 2 frame-generation decision. |
| M4a-R15 | The builder's compile pool defaults to `FF7NX_JOBS`, else 3. `--jobs N` overrides it. M7 revisits the default for players. |
| M4a-R16 | Two `nx_check --full` runs fall outside the gates: one at the end of the upstream sync, as `UPSTREAM_SYNC.md`'s procedure requires, and one after the Android removal, which changes every CMake file and `nx_check` itself (BM F.3). |
| M4a-R17 | Builder paths: `--out` defaults to `./ff7nx-out` and `--work` to `<out>/.work`. Staged files are hard links when the install is on the same volume, and copies otherwise (said once in the log). |

## Review Focus

1. **Running the builder again over a card the player has already set up** (an edited
   `FFNx.toml`, `boosters.txt` or `profile.xml`). The player's edits survive, and only
   builder-owned files change.
   Pinned by `test_seed_only_keeps_remote`, `test_seed_split` and `test_seed_split_test_mods`
  (Task 9), and by the exit test's
   second run.
2. **A wrong or damaged FF7 folder:**
   - GOG or another release;
   - the 2013 edition;
   - a text-mode copy of the exe;
   - one data file missing;
   - a path with spaces or non-ASCII letters.

   Each is refused before any lift, with a message naming the problem, exit 2, and nothing
   written to `out/`.
   Pinned by `test_check_*` (Task 8) and `test_cli_bad_input_exit2_writes_nothing` (Task 10).
3. **An interrupted builder run** (Ctrl-C during the ~16-minute compile) and a rerun:
   - only complete objects are reused;
   - a lift made from another exe or kit is never reused.

   Pinned by `test_partial_object_not_reused` and `test_lift_key_changes_with_exe_and_kit`
   (Task 10).
4. **A relaunch loop.** A failure in launcher mode, or a game that fails at boot every time,
   must never bounce between modes on its own.
   Pinned by `test_exit_target` (the launcher-mode rows) and the unset-mode case (Task 2).
5. **A kit and a toolchain that don't match** (another devkitPro GCC, or a kit zip cut short).
   Refused with both versions named, before 836 files are compiled.
   Pinned by `test_open_kit_verifies_manifest`, `test_truncated_zip_refused` and
   `test_toolchain_mismatch_refused_before_compile` (Task 10), and `test_gcc_mismatch_refused`
   (Task 8).

---

### Task 1: Spec edits (done in this plan's commit)

**Files:**
- Modify: `docs/superpowers/specs/2026-12-02-ff7-recomp-nx-design.md`:
  - §6.4: the relaunch model and the quit targets;
  - §6.5: builder v1 rulings;
  - §6.6 and §6.7: the network line now reads "decided by the M4a TLS spike";
  - §6.8: the quick menu's two quit items;
  - §7: the M4 row split into M4a and M4b, each with its exit test;
  - §9: risk 5 says M4a's first console check (Q-M4a-1) retires it;
  - §5 decision 6: one sentence on the Switch-only removal (F26: the Android-only tools go, the
    companion code stays behind `FF7_COMPANION`).

- [x] **Step 1:** Edit the spec. This was committed with the plan.
- [ ] **Step 2: Verify.** Run `grep -c '<pattern>' docs/superpowers/specs/2026-12-02-ff7-recomp-nx-design.md`
  once per pattern: `M4a TLS spike`, `Quit to hbmenu`, `^| M4a `, `^| M4b `, `Switch-only`.
  Expected: each prints 1 or more.

### Task 2: Process modes, next-load relaunch, the stub launcher, the quit targets

This retires spec §9 risk 5 first: Q-M4a-1 is the first console check.

**Files:**
- Create:
  - `src/nx/nx_launcher.h`: the seam M4b replaces;
  - `src/nx/nx_stub_launcher.c`: the M4a stub.
- Modify:
  - `src/nx/nx_pure.c` and `.h`: the pure decisions below;
  - `src/nx/nx_startup.c` and `.h`: add `nx_startup_ex`;
  - `src/nx/nx_main.c`:
    - keep `argc`/`argv`, log them, and decide the mode;
    - launcher mode: run `nx_launcher_run()`;
    - game mode: redirect stdio, then the M3 flow;
    - consume `logs/nextload.txt` in either mode;
  - `src/nx/nx_exit.c`:
    - add `nx_exit_set_mode` and `nx_exit_request_next`;
    - choose the target in `decide()` (`__wrap__exit` is unchanged);
  - `src/nx/CMakeLists.txt`: add `nx_stub_launcher.c` to `nx_game_main`, and add `FF7NX_VERSION`
    to its source properties;
  - `src/host/ff7_boot.h`: add `ff7_platform_exit_to`;
  - `src/host/ff7_headless_main.c` and `src/nx/nx_platform.c`: implement it;
  - `src/ffnx_port/quickmenu.h` and `quickmenu.cpp`: two quit rows;
  - `tools/run_headless_mac.sh:226-232`: the quickmenu script's expected lines.
- Test:
  - `tests/nx/test_nx_pure.c`;
  - `tests/ffnx_port/test_quickmenu.cpp`;
  - the Mac `--m3 quickmenu` run.

**Interfaces:**
- Produces (pure; `nx_pure.h`; Mac-tested):
  - `typedef enum { NX_MODE_UNSET = 0, NX_MODE_LAUNCHER, NX_MODE_GAME } nx_mode;`
  - `typedef enum { NX_NEXT_NONE = 0, NX_NEXT_LAUNCHER, NX_NEXT_PLAY, NX_NEXT_HBMENU } nx_next;`
    `NX_NEXT_HBMENU` is an explicit request for hbmenu (Quit to hbmenu): it overrides the game
    mode's default of LAUNCHER, and sets no next load.
  - `#define NX_NRO_PATH "sdmc:/switch/ff7-recomp-nx/ff7-recomp-nx.nro"`
  - `nx_mode nx_mode_from_args(int argc, char *const argv[], int relaunch_on, char *why, size_t n)`:
    - `--play` gives GAME;
    - `--launcher` gives LAUNCHER;
    - no argument gives LAUNCHER when `relaunch_on`, and GAME otherwise;
    - an unknown argument is treated as no argument, and `why` names it.
  - `const char *nx_self_path(int argc, char *const argv[])`: `argv[0]` when it starts with
    `sdmc:/` and ends with `.nro`, else `NX_NRO_PATH`.
  - `int nx_next_load_argv(nx_next next, const char *self, char *out, size_t n)`: writes
    `"<self>" --play` or `"<self>" --launcher`. Returns 0, or -1 for NONE, for HBMENU, or when the
    result doesn't fit.
  - `nx_next nx_exit_target(nx_mode mode, nx_next requested, int relaunch_on)`, in this order:
    1. relaunch off: NONE;
    2. otherwise a request wins;
    3. GAME with no request gives LAUNCHER;
    4. LAUNCHER or UNSET with no request gives NONE.
  - `int nx_nextload_format(char *out, size_t n, uint64_t tick, nx_next t)` and
    `int nx_nextload_parse(const char *text, uint64_t *tick, nx_next *t)`. The text is
    `tick=<u64> target=<play|launcher>\n`. `nx_nextload_format` returns -1 for NONE and
    HBMENU (no file is written for them).
  - `const char *nx_next_name(nx_next)`: `none`, `launcher`, `play` or `hbmenu`.
- Produces (platform):
  - `void nx_startup_ex(int redirect_stdio)`. `nx_startup()` is `nx_startup_ex(1)`, so the
    bring-up NRO doesn't change.
  - `nx_next nx_launcher_run(void)` (`nx_launcher.h`): runs on the main thread. It returns
    `NX_NEXT_PLAY` or `NX_NEXT_NONE`. M4b's borealis launcher implements the same function.
  - `void nx_exit_set_mode(nx_mode mode, const char *self, int relaunch_on)`.
  - `void nx_exit_request_next(nx_next next)`: atomic. It logs `nx: exit target requested: <name>`.
  - `void ff7_platform_exit_to(int target)` (`ff7_boot.h`), with `FF7_EXIT_TO_LAUNCHER 1` and
    `FF7_EXIT_TO_HBMENU 2`:
    - NX (`nx_platform.c`, in `nx_game_platform`) reaches `nx_exit_request_next` through a weak
      reference, as `nx_launch.c` reaches `nx_exit_hold_watchdog`. The bring-up NRO links
      `nx_game_platform` without `nx_exit.c`. Without the symbol it logs
      `nx: no exit routing in this NRO`;
    - headless logs `[ff7] exit to <launcher|hbmenu> (headless: exit only)`.
  - `ff7qm::Item`: `…, GAME_MENU, QUIT_LAUNCHER, QUIT_HBMENU, N_ITEMS`. `Targets::quit` becomes
    `void (*quit)(int target)`, with `ff7qm::EXIT_LAUNCHER = 1` and `ff7qm::EXIT_HBMENU = 2` in
    `quickmenu.h` (the header-only test sees no `ff7_boot.h`). `quickmenu.cpp`
    `static_assert`s that they equal `FF7_EXIT_TO_*`. The labels are exactly "Quit to launcher" and "Quit to
    hbmenu". The log names are `quit to launcher` and `quit to hbmenu`.
- Consumes: `decide()`, `nx_exit_finish` and `__wrap__exit` (`src/nx/nx_exit.c:320-441`), and
  `nx_first_missing` (`nx_files.c`).

- [ ] **Step 1: Write the failing tests** in `test_nx_pure.c`:
  - `test_mode_from_args`:
    - `{}` with relaunch on gives LAUNCHER;
    - `{"x.nro","--play"}` gives GAME;
    - `{"x.nro","--launcher"}` gives LAUNCHER;
    - `{}` with relaunch off gives GAME;
    - `{"x.nro","--bogus"}` gives LAUNCHER, and `why` contains `--bogus`.
  - `test_self_path`:
    - `sdmc:/switch/ff7-recomp-nx/ff7-recomp-nx.nro` is returned as is;
    - `NULL`, `""` and `romfs:/a.nro` give `NX_NRO_PATH`.
  - `test_next_load_argv`:
    - PLAY gives exactly `"\"sdmc:/switch/ff7-recomp-nx/ff7-recomp-nx.nro\" --play"`;
    - NONE and HBMENU give -1;
    - a 10-byte buffer gives -1.
  - `test_exit_target`: the table above, including:
    - LAUNCHER mode with no request gives NONE;
    - GAME mode with an HBMENU request gives HBMENU (not LAUNCHER);
    - UNSET with no request gives NONE;
    - relaunch off with a PLAY request gives NONE.
  - `test_nextload_roundtrip`: format then parse gives the same tick and target, and the text
    `garbage` gives -1; formatting NONE or HBMENU gives -1.
  - `test_next_name`: the four names, exactly `none`, `launcher`, `play`, `hbmenu`.

  In `test_quickmenu.cpp`:
  - `quickmenu_quit_targets`: rows 6 and 7 carry the two labels. Choosing each calls
    `quit(ff7qm::EXIT_LAUNCHER)` or `quit(ff7qm::EXIT_HBMENU)` exactly once.
  - Update `quickmenu_actions` to match.
- [ ] **Step 2:** Run `bash tools/test_nx_pure.sh` and `bash tools/test_ffnx_abi.sh` (it builds
  and runs `test_quickmenu`). Expected: FAIL (missing symbols and rows).
- [ ] **Step 3: Implement.**
  - **`main`:**
    1. `nx_startup_ex(0)`;
    2. log `nx: argv: [0] … [1] …`;
    3. read `FF7NX_RELAUNCH` (off only when it is `0`), and log `nx: relaunch off
       (FF7NX_RELAUNCH=0): no next load; a start with no arguments runs the game` when it is
       off;
    4. decide the mode and log `nx: mode <launcher|game> (<why>)`;
    5. call `nx_exit_set_mode`.
  - **`logs/nextload.txt`, in either mode** (right after step 5): if it exists, it is parsed and
    deleted, and the log says `nx: relaunched in N ms (next load: <target>)`, from
    `armGetSystemTick` and `armGetSystemTickFreq`. So a file left by Quit to launcher is consumed
    by the launcher launch, and a later start never logs a stale relaunch.
  - **Game mode:** `nx_log_redirect_stdio()`; then the M3 flow, unchanged. ff7.log rotates only
    for game launches.
  - **Launcher mode:** `nx_exit_request_next(nx_launcher_run()); exit(0);`.
  - **The stub:**
    - `nx_stub_launcher.c` falls back to `#define FF7NX_VERSION "unknown"` when the build
      gives none (`--core`).
    - `consoleInit(NULL)`; the pad as `nx_launch.c:show_on_console` sets it (skip the first
      update).
    - The text, exactly:
      `FF7 Recomp NX  <FF7NX_VERSION>\n\nLauncher placeholder: the full launcher comes in a later build.\n\n  A  Play\n  +  Exit to the homebrew menu\n`.
    - When `nx_first_missing(NX_GAME_DIR)` names a file, it adds
      `\nMissing game file: <dir>/<file>. Run the builder again.\n`. A then does nothing, and
      the log says `nx: launcher: Play refused: <file> missing`.
    - Each choice is logged (`nx: launcher: Play` or `nx: launcher: Exit`).
  - **Exit (`decide()`, logs still open):**
    - When the decision is `NX_EXIT_TO_LOADER`, compute
      `t = nx_exit_target(mode, requested, relaunch_on)`.
    - PLAY or LAUNCHER: write `logs/nextload.txt` (fsync), call
      `envSetNextLoad(self, argv_text)`, and log
      `nx: next load: envSetNextLoad("<self>", "<argv>") rc 0x<rc>`.
    - HBMENU: log `nx: exit to hbmenu: Quit to hbmenu, no next load`.
    - NONE: log `nx: exit to hbmenu: no next load`.
    - Neither sets a next load, and both leave by `__real__exit`, as M3's Quit does.
    - On the `svcExitProcess` branch (a thread still running) with a relaunch target, log
      `nx: exit: relaunch impossible (a thread is still running)`. That branch is M2's last
      resort and is not changed. No new `svcExitProcess` call is added anywhere (M4a-R2).
  - **The quick menu.** `do_quit(int target)` calls `ff7_platform_exit_to(target)`, then the M3
    exit path. Comment `// PROVISIONAL until Q-M4a-1` on the next-load code.
- [ ] **Step 4:** Run `bash tools/test_nx_pure.sh` and `bash tools/test_ffnx_abi.sh`, then
  `bash tools/run_headless_mac.sh --m3 quickmenu`. Expected: PASS. The quickmenu script's
  expected lines now end with `'[quickmenu] quit to launcher' '[ff7] exit to launcher'`, then the
  teardown lines.
- [ ] **Step 5:** Run `nx_check --fast`, then `bash tools/nx/build_switch2.sh --game`, then
  `stage_sd.py stage` (not pushed unless FTP is up). Queue **Q-M4a-1** (relaunch probe):
  - **Build:** the version printed by the `--game` build.
  - **env.txt:** no `FF7NX_RELAUNCH` line (steps 1–6), then `FF7NX_RELAUNCH=0` (step 7).
  - **Zak's steps:**
    1. Start FF7 Recomp NX from hbmenu. The stub text shows.
    2. Press A. The game reaches the title: note roughly how many seconds that took.
    3. Continue to a field. Quick menu → Quit to launcher. The stub shows again.
    4. Press A. The game starts.
    5. Quick menu → Quit to hbmenu. hbmenu shows, with no error dialog.
    6. Start again from hbmenu, then press + on the stub. hbmenu shows.
    7. Claude sets `FF7NX_RELAUNCH=0`. Start: the game comes up with no stub. Quick menu →
       Quit to launcher: hbmenu shows.
    8. Claude replaces `game/ff7_en.exe` with a 4-byte file. Start, then press A. The boot
       error dialog shows. Dismiss it: the stub shows. Press +. Claude restores the exe.
  - **Log lines Claude reads (nx.log):**
    - `nx: mode launcher (no arguments)`;
    - `nx: next load: envSetNextLoad("sdmc:/switch/ff7-recomp-nx/ff7-recomp-nx.nro", "\"…\" --play") rc 0x0`;
    - `nx: argv: [0] sdmc:/… [1] --play`;
    - `nx: mode game (--play)`;
    - `nx: relaunched in N ms (next load: play)`;
    - the launch check's heap override, equal on every launch (8991 MB on Zak's title);
    - `… --launcher rc 0x0`;
    - `nx: exit to hbmenu: Quit to hbmenu, no next load`;
    - `nx: relaunch off (FF7NX_RELAUNCH=0) …`;
    - step 8: `nx: the game did not start: boot error 72`, then `next load … --launcher`.
- [ ] **Step 6:** Commit with the message "nx: one NRO, two modes: --launcher/--play relaunch through envSetNextLoad, stub launcher, Quit to launcher / hbmenu (FF7NX_RELAUNCH)".

### Task 3: TLS spike (both routes, one console round)

**Files:**
- Create:
  - `tests/nx/bringup/tls_check.c` and `tls_check.h`: `void bringup_tls_check(void)`;
  - `tools/build_curl_switch2.sh`: route 2. It follows Moonlight-Switch's
    `scripts/switch2/dependencies.sh` with its `sources.sha256` and `mbedtls_entropy.c`
    (`~/repos/Moonlight-Switch`):
    - zlib 1.3.1, mbedTLS 2.28.10 (`MBEDTLS_NO_PLATFORM_ENTROPY`,
      `MBEDTLS_ENTROPY_HARDWARE_ALT` over csrng) and curl 8.14.1 (`CURL_USE_MBEDTLS=ON`, threaded
      resolver off);
    - also `cacert.pem` from curl.se, pinned by its SHA-256 written into the script;
    - output to `build/curl-switch2/`; runs under `tools/caps.sh`.
- Modify:
  - `src/nx/nx_pure.c` and `.h`: `nx_tls_result` and `nx_tls_verdict`;
  - `tests/nx/bringup/main.cpp`: call `bringup_tls_check()` after the display checks, when it
    is built in;
  - `src/nx/CMakeLists.txt`: option `FF7NX_TLS` (`off`|`libnx`|`mbedtls`, bring-up only):
    - `libnx` links `$DEVKITPRO/portlibs/switch/lib/libcurl.a` and `libz.a`, with PL1's
      include path;
    - `mbedtls` links `build/curl-switch2/lib/{libcurl,libmbedtls,libmbedx509,libmbedcrypto,libz}.a`,
      and gives the NRO a romfs holding `cacert.pem`;
  - `tools/nx/build_switch2.sh`:
    - `--bringup` adds `-DFF7NX_TLS=libnx`;
    - a new `--bringup-tls2` builds `build/nx-bringup-tls2/ff7nx-bringup-tls2.nro` with
      `-DFF7NX_TLS=mbedtls`, after `build_curl_switch2.sh` when its output is missing.
- Test: `tests/nx/test_nx_pure.c`, and the console.

**Interfaces:**
- Produces:
  - `typedef struct { int curl_code; long http; size_t bytes; char head[16]; } nx_tls_result;`
  - `int nx_tls_verdict(const nx_tls_result *r, const char *expect_first, int expect_refused, char *why, size_t n)`:
    returns 1 for PASS. `expect_first` is a set of accepted first characters of the body (for
    example `"<"` or `"{["`).
    - Expected success: `curl_code == 0 && http == 200 && bytes > 0`, and `head[0]` is one of
      `expect_first`.
    - Expected refusal: `curl_code` is 60 (`CURLE_PEER_FAILED_VERIFICATION`) or 35
      (`CURLE_SSL_CONNECT_ERROR`). A 200 here fails with
      `why = "certificate verification is off"`.
- Consumes: the bring-up `[check]` helpers (`tests/nx/bringup/main.cpp:66-103`).

- [ ] **Step 1: Write the failing test** `test_tls_verdict`:
  - 200, 5000 bytes, head `<?xml` with `"<"`: PASS;
  - 200, head `{"a"` with `"{["`: PASS; head `[1,2]` with `"{["`: PASS;
  - 200, head `<html` with `"{["`: FAIL;
  - 0 bytes: FAIL;
  - refusal expected with code 60: PASS;
  - refusal expected with 200: FAIL, with `why` containing "verification is off".
- [ ] **Step 2:** Run `bash tools/test_nx_pure.sh`. Expected: FAIL.
- [ ] **Step 3: Implement the verdict and `bringup_tls_check`.**
  - **Before the GETs**, log `[check] INFO tls: route <libnx-ssl|mbedtls>, <curl_version()>`,
    then the rc of each service it initialises:
    - `socketInitializeDefault`;
    - `nifmInitialize(NifmServiceType_User)`;
    - `curl_global_init(CURL_GLOBAL_DEFAULT)`;
    - route 1: nothing more. PL1's `libcurl.a` calls `sslInitialize`, `sslCreateContext`,
      `csrngInitialize` and `nifmInitialize` itself (`nm`: they are `U` symbols in it;
      `sslInitialize(u32 num_sessions)` is in `switch/services/ssl.h`). The check logs the
      `curl_global_init` rc, which carries that init's result;
    - route 2: `romfsInit` and `csrngInitialize` (mbedTLS's entropy source).
  - `tls_check.c` declares `bringup_tls_check` in `tls_check.h` inside `extern "C"` guards, so
    `main.cpp` can call it.
  - **Three GETs**, each with `CURLOPT_SSL_VERIFYPEER=1`, `VERIFYHOST=2`, follow redirects
    (≤ 8), a 30 s timeout and the user agent `ff7-recomp-nx-bringup`. Route 2 adds
    `CURLOPT_CAINFO "romfs:/cacert.pem"`. The GETs:
    1. `https://github.com/tsunamods-codes/7th-Heaven-Catalogs/releases/download/canary/qhimm.xml`,
       first character `"<"` (the body starts `<?xml`; the line also logs the first 5 bytes);
    2. `https://raw.githubusercontent.com/bhuiyah/ff7-recomp-android/main/setups/setups.json`,
       first character `"{["`;
    3. `https://expired.badssl.com/`, refusal expected.
  - **Each GET logs one line:**
    `[check] PASS|FAIL tls <name>: curl <code> http <status> <bytes> bytes in <ms> ms (<why>)`.
- [ ] **Step 4:** Run `bash tools/test_nx_pure.sh`. Expected: PASS. Then run
  `bash tools/nx/build_switch2.sh --bringup`, `bash tools/build_curl_switch2.sh` (alone) and
  `bash tools/nx/build_switch2.sh --bringup-tls2`. Expected: both NROs are made, and
  `aarch64-none-elf-nm` shows `Curl_ssl_libnx` in route 1's ELF and `mbedtls_ssl_handshake` in
  route 2's.
- [ ] **Step 5:** Queue **Q-M4a-2** (TLS spike):
  - **Builds:** both NROs, at `/switch/ff7nx-bringup/` and `/switch/ff7nx-bringup-tls2/`
    (hbmenu shows one NRO per folder).
  - **env.txt:** none.
  - **Zak's steps:** with Wi-Fi connected, run each from hbmenu until it says to press +, then
    press +.
  - **What he sees:** nothing to judge on screen.
  - **Log lines Claude reads:** the `[check] … tls` lines and init rcs of both runs, and the
    summary line.
  - **Decision (M4a-R4):** route 1 if its three lines PASS; else route 2 if its three PASS; else
    stop and ask Zak.
- [ ] **Step 6:** Commit with the message "bringup: TLS spike, route 1 (switch-curl over libnx ssl) and route 2 (curl + mbedTLS + romfs CA bundle)".
- [ ] **Step 7 (when Q-M4a-2's result is in; Task 11 checks it was done):**
  - Correct spec §6.6 and §6.7 to the chosen route, with one line on why.
  - Delete the losing route's pieces:
    - if route 1 wins: `tools/build_curl_switch2.sh` and `--bringup-tls2`;
    - if route 2 wins: the `libnx` branch, and `--bringup` then passes `-DFF7NX_TLS=mbedtls`
      (`--bringup-tls2` goes away, its build becomes `--bringup`'s).
  - Record the result in NX_NOTES "TLS (M4a)": the route, the curl version, timings, and that
    the expired certificate was refused.
  - Commit "docs: TLS route decided by the M4a spike (<route>)".

### Task 4: Manifest refresh on the Mac

**Files:**
- Create:
  - `tools/refresh_manifests_mac.sh`: `[--check] [modes="1 2 3 4 4b"] [aspects="0 2"]`;
  - `tools/manifest_compare.py`: `a.json b.json`. Exits 0 when equal as data, and 1 with the
    first difference printed.
- Modify:
  - `tools/run_headless_mac.sh`: `FF7_FFNX_TOML_SET="k=v;k=v"`, applied to the run directory's
    `FFNx.toml` after its defaults, with one log line per key;
  - `tools/hext_manifest.sh:5,30`: point at the new script.
- Test: `tests/nx/test_manifest_compare.py`.

**Interfaces:**
- Produces: `refresh_manifests_mac.sh` writes `config/ffnx_manifests/ffnx_manifest_l<mode>[_ar2].json`.
  - It runs one `--ffnx` title run per mode and aspect, with `FF7_FFNX_MANIFEST=<tmp>/m.json`,
    `FF7_BATTLE120=<1 for 4b>` and
    `FF7_FFNX_TOML_SET="ff7_fps_limiter=<mode without b>;aspect_ratio=<ar>;enable_uncrop=<ar!=0>"`.
  - The file names, modes and aspects are the same as `tools/refresh_manifests.sh`.
  - `--check` writes to a temporary folder and compares each file with
    `manifest_compare.py`. It exits 1 on any difference.
  - It never touches `ffnx_manifest_worldmesh.json` or `hext_*.json`.
  - After a real (non-`--check`) refresh that changed a file, it prints
    `next: bash tools/lift_local.sh "<install>" (the manifests changed)`.
- `manifest_compare.py` compares `hooks`, `code_writes` (sorted by offset), `code_variants` and
  `data_writes` as data.

- [ ] **Step 1: Write the failing tests:**
  - `test_equal_reordered`: the same code writes in another order are equal.
  - `test_differs_on_bytes`: one changed byte gives exit 1, and the output names the offset.
- [ ] **Step 2:** Run `"$PY" -m pytest -q tests/nx/test_manifest_compare.py`. Expected: FAIL.
- [ ] **Step 3:** Implement both scripts.
- [ ] **Step 4:** Run `bash tools/refresh_manifests_mac.sh --check` (alone: 10 title runs).
  Expected: `manifests: 10 of 10 equal to config/ffnx_manifests`, exit 0.
  - A difference means FFNx on the Mac patches differently from the device. Stop and report the
    first difference, and don't commit regenerated manifests. This is the proof the port is
    faithful.
- [ ] **Step 5:** Run `nx_check --fast`, then commit with the message "tools: manifest refresh on the Mac headless FFNx runner (--check proves it matches the device's)".

### Task 5: Upstream sync `617385b..5e7234a` (2.0.11–2.0.21)

**Files:**
- Modify (by cherry-pick; upstream's code unedited, M4a-R13):
  - `tools/ffnx_edit_android.py`;
  - `src/ffnx_port/{battle_menu.cpp,savestate_ffnx.cpp,ff7_text_utf8.h}`;
  - `tests/movie_skip/movie_skip_test.py`;
  - `tests/ff7_text/ff7_text_test.py`;
  - `docs/NOTES.md`.
- Rename:
  - `patches/bgfx/0010-nx-static-vulkan.patch` to `nx-0001-static-vulkan.patch`;
  - `patches/bgfx/0011-nx-vulkan-startup-traces.patch` to `nx-0002-vulkan-startup-traces.patch`.
- Modify:
  - `docs/UPSTREAM_SYNC.md`;
  - `tools/nx_check.sh` (fast step `movie_skip`).

**Interfaces:** none new. Consumes Task 4's `refresh_manifests_mac.sh --check`.

Classification (the executor records it in UPSTREAM_SYNC as one row per class):

| Commit | Engine: pick | Launcher: M4b port item | Skip |
|---|---|---|---|
| `562e903` 2.0.11 | – | cache refresh after app/mod updates (`refreshCaches`, `modcache.stamps`, "Clear it after updates"), keyed on the kit version | picture-in-picture, version, image |
| `c5209b6` 2.0.12 | `docs/NOTES.md` hunk | Mod Trimmer (`ModTrimmer.java`, `LauncherActivity`, `ModLibrary`, native `src/android/mod_trim.cpp`: port to `src/launcher/`) | gradle, images |
| `09e9e4f` 2.0.13 | movie skip: `ffnx_edit_android.py` + `tests/movie_skip/` | – | gradle |
| `acfbd8f` 2.0.14 | `ff7_text_utf8.h`, `battle_menu.cpp`, `savestate_ffnx.cpp`, `tests/ff7_text/` | – | `companion.cpp` (companion-only, deleted by Task 7; restore it before the commit), gradle, image |
| `7d44826` 2.0.15 | – | Save files on the Save states page (`SaveFiles.java`, `PsxSaves`, `LauncherActivity`) | gradle, images |
| `1c4d5bc` 2.0.16, `15bc9d8` 2.0.17 | CRT styles, curvature and vignette: `ffnx_edit_android.py` | the Display settings for them (`GameInstall`, `LauncherActivity`) | README, gradle, images, `TestControl` |
| `df8065e`, `0664cdc` 2.0.18 | #116 sound-mod voice limit and channel-6 leak: port the `audio.cpp` edits of `ffnx_edit_android.py` by hand (both commits' final form) | – | librashader and RetroArch presets: `slang.cpp`, `patches/bgfx/0010-slang-preset-hook.patch`, `src/third_party/librashader/`, `build_librashader.sh`, the `renderer.cpp` slang edit, the `ffnx.cmake`/`ffnx_boot.cpp` lines, `SlangShaders.java`, the launcher page, `make_device_kit.py`/`build_all.sh`/`setup.ps1` lines (M4a-R13: a Rust library, not on Switch for now) |
| `8dc3450` 2.0.19 | long field animations at 60/120 FPS: `ffnx_edit_android.py` | – | gradle, image |
| `932c841` 2.0.20 | `battle_menu.cpp` hunk (a shared file, kept per §5 decision 6) | – | `BattleHud`, `CompanionView`, `GameActivity`, README, images (second screen) |
| `5e7234a` 2.0.21 | – | – | `CompanionView` (second screen) |

- [ ] **Step 1:** Rename the two bgfx patches with `git mv`. Run `bash tools/setup.sh`.
  Expected: it applies bgfx `0001…0009` then `nx-0001`, `nx-0002`, with no error. Then
  `bash tools/nx/build_switch2.sh --core`. Expected: it builds. Commit with the message "patches: bgfx fork patches named nx-NNNN (upstream now uses 0010)".
- [ ] **Step 2:** Pick in upstream order, per `UPSTREAM_SYNC.md` "Part of a mixed commit":
  `git cherry-pick -n`, restore the skipped paths, then `git commit -c <sha>`. The
  `df8065e`/`0664cdc` audio edits are ported by hand into one commit named after both (the
  M4a-R13 exception). After
  each pick: `bash tools/setup.sh`, the lint, `nx_check --fast`.
- [ ] **Step 3:** Run `"$PY" -I tests/movie_skip/movie_skip_test.py game/data/field/flevel.lgp`.
  Expected: exit 0, with "played" and "new skip" passing and "old skip" soft-locking. Then
  `"$PY" -I tests/ff7_text/ff7_text_test.py`. Expected: exit 0 (it still reads `android/`
  before Task 7). Add `movie_skip` to `nx_check --fast` (it needs `game/`, like `m3_field`).
- [ ] **Step 4:** Run `bash tools/refresh_manifests_mac.sh --check`. Expected: 10 of 10 equal.
  - On a difference: refresh without `--check`, commit the manifests, re-lift
    (`tools/lift_local.sh`) and rebuild `--game`. Name the cause in the commit.
- [ ] **Step 5:** Update `docs/UPSTREAM_SYNC.md`:
  - "Last upstream commit reviewed: `5e7234a` (2.0.21)";
  - the table above, with a status per row (picked, port in M4b, skipped);
  - a "Skipped by decision" line: librashader, Claude's ruling at planning; Zak OK'd 2026-12-04,
    revisit if it ever builds for Horizon;
  - under Procedure: bgfx patches follow the same `NNNN-`/`nx-NNNN-` rule as pcrecomp.
- [ ] **Step 6:** Run `bash tools/nx_check.sh --full`, alone (M4a-R16). Expected: all steps pass.
  Build `--game`, then queue **Q-M4a-3** (the synced engine):
  - **Build:** the version printed by the `--game` build.
  - **env.txt:** none.
  - **Zak's steps:**
    - Claude sets `crt_filter = true` and `crt_style = 1` in the card's `FFNx.toml`.
    - Zak plays 5 minutes: field, one battle, a menu.
  - **What he should see:** the Curved TV look.
  - **Log lines Claude reads:** the `nx: frames:` lines, which must meet M3-R2 as in Q-M3-3.
    No new `[check]`-style lines apply.
  - **Afterwards:** Claude restores `FFNx.toml`.
- [ ] **Step 7:** Commit the docs with the message "docs: upstream reviewed to 5e7234a (2.0.21): engine picked, launcher items listed for M4b, librashader skipped".

### Task 6: The engine kit (packer and no-game-bytes gate)

**Files:**
- Create:
  - `tools/nx/build_kit.sh [--allow-dirty]`: passes `--allow-dirty` on to `make_kit.py`;
  - `tools/nx/make_kit.py`: a port of `tools/make_device_kit.py:40-266` to the NX link;
  - `tools/nx/kit_gate.py`;
  - `builder/ff7nx/__init__.py` and `builder/ff7nx/kitformat.py`: the one definition of the kit
    format, shared by `make_kit.py` (which inserts `<root>/builder` on `sys.path`, as Task 9's
    wrappers do) and Task 10's `kit.py`. It holds the token constants
    (`KIT = "@KIT@"`, `GEN = "@GEN@"`, `DEVKITPRO = "@DEVKITPRO@"`, `GUEST_RSP = "@GUEST_RSP@"`,
    `OUT = "@OUT@"`), the file names (`VERSION`, `NACP_VERSION`, `LIFTVERSION`,
    `COMPILEVERSION`, `TOOLCHAIN`, `MANIFEST.sha256`, …) and `class KitError(Exception)`.
- Modify:
  - `.gitignore`: `/build*/` also matches `builder/`, so add `!/builder/` after it (moved here
    from Task 8, since this task creates `builder/` first).
- Modify: `src/nx/CMakeLists.txt`:
  - option `FF7NX_KIT`: it sets `FF7NX_GAME` ON and `FF7_NO_GUEST` ON (cache, FORCE) before
    `ff7core.cmake`;
  - `ff7-recomp-nx` is `EXCLUDE_FROM_ALL` under it;
  - it writes `${CMAKE_BINARY_DIR}/ff7nx_version.txt` (`version=…`, `nacp=…`) from the
    `FF7NX_VERSION` and `FF7NX_NACP_VERSION` variables `src/nx/CMakeLists.txt:104-120` already
    computes (no second computation).
- Test: `tests/nx/test_make_kit.py` and `tests/nx/test_kit_gate.py`.

**Interfaces:**
- Produces `build/kit/kit-switch2-<VERSION>.zip`, holding:
  - **Version and toolchain files:**
    - `VERSION`, `NACP_VERSION`;
    - `LIFTVERSION`: SHA-1, the first 16 hex digits, of the files under `lift/` only (the
      scripts, the pcrecomp tools, `config/*.txt`, the catalog, the manifests). A new kit whose
      lifter is unchanged keeps the lift (spec §6.5: an update only re-links);
    - `COMPILEVERSION`: SHA-1 of `include/`, `compile.args` and `TOOLCHAIN`'s `gcc`;
    - `TOOLCHAIN` (JSON: `gcc`, `sha256` of `libounce.a`, PL2 `libvulkan.a`, PL1 `libz.a`, PL1 `libcurl.a`,
      `switch.specs`; `packages`, the dkp packages a user needs);
    - `nacp.json` (`name` "FF7 Recomp NX", `author` "ff7-recomp-nx", `version`).
  - **Argument templates:**
    - `compile.args`: harvested from the `ff7_no_guest.c` compile line.
    - `link.args`: harvested from `ninja -t commands ff7-recomp-nx.elf`'s link line. The token
      `@GUEST_RSP@` goes before `-Wl,--start-group`, and the output is `-o @OUT@.elf -Wl,-Map=@OUT@.map`.
  - **`rt/`:** every archive and object on the link line, with debug info stripped
    (`aarch64-none-elf-strip --strip-debug`). This includes `nx_main.o`, `nx_exit.o`,
    `nx_stub_launcher.o`, `nx_initheap.o`, `nx_thread_detach.o` and the 5 FFmpeg libraries.
  - **`include/`:** the recomp32 headers and `portable_guest.h`.
  - **`lift/`:**
    - `run_lift.py`, `gen_retn_table.py`, `gen_extents.py`;
    - `pcrecomp/tools/{pe,disasm,lift}` (patched);
    - `config/*.txt`, `catalog.json.gz`, `ffnx_manifests/*.json`.
  - **`sd/`:**
    - `shaders/*`;
    - FFNx's `FFNx.toml` template and `FFNx.*.toml`;
    - `FFNx.lighting.toml`;
    - `7thHeaven.var` (from `external/7th-Heaven/AppUI/Resources/`);
    - `icon.jpg` (sips, as `build_switch2.sh`).
  - **`MANIFEST.sha256`**, written last: one `sha256  path` line per file.
- The templates' tokens are `@KIT@`, `@GEN@`, `@DEVKITPRO@`, `@GUEST_RSP@` and `@OUT@`, taken
  from `kitformat.py`.
- `make_kit.py` CLI: `make_kit.py <build_dir> <out_dir> [--allow-dirty]`. Exit codes: 0 written;
  1 the gate refused, or a harvest error (`KitError`); 2 a `-dirty` version without
  `--allow-dirty`. `--allow-dirty` logs `make_kit: packing a dirty tree (--allow-dirty): VERSION <v>`.
- `make_kit.py` functions:
  - `harvest_compile_args(line: str, root: str, devkitpro: str) -> list[str]`: `-I…/recomp32`
    becomes `-I@KIT@/include`, `-I…/generated/recomp` becomes `-I@GEN@`, and the `-include`
    target becomes `@KIT@/include/portable_guest.h`. Drop `-MD`, `-MT`, `-MF`, `-o`, `-c` and
    their arguments. Keep `-g`: the builder decides (M4a-R11).
  - `harvest_link_args(line: str, build_dir: str, devkitpro: str) -> tuple[list[str], list[str]]`:
    returns the args and the rt files. It maps each input under `build_dir` or
    `build/ffmpeg-switch2` to `@KIT@/rt/<basename>` (`.obj` becomes `.o`), and each `/opt/devkitpro`
    prefix to `@DEVKITPRO@`.
  - `map_path(…) -> str` raises `KitError` for any absolute path left unmapped.
- `kit_gate.py`: `gate(kit_dir: str, nm: str, ar: str) -> list[str]`. It returns the problems,
  each one line `REFUSED <file>: <why>`. CLI: `kit_gate.py <zip|dir> [--nm NM] [--ar AR]`; a zip
  is unpacked to a temporary folder first. It prints `gate: PASS (<n> archives, 0 recomp_
  members, 0 sub_ symbols)` and exits 0, or the REFUSED lines and exits 1. `make_kit.py` calls
  `gate()` and prints the same PASS line.

- [ ] **Step 1: Write the failing tests.**
  - `test_make_kit.py`, with fixtures that are recorded Ninja command lines from
    `build/nx-game/build.ninja`, pasted into the test with the paths made generic:
    - `test_compile_args_mapped`: no token starts with `/`, and `-I@GEN@`, `-I@KIT@/include`
      and `-D__SWITCH2__` are present.
    - `test_link_args_guest_slot`: `@GUEST_RSP@` sits before `-Wl,--start-group`, every `.a` is
      under `@KIT@/rt/`, and `-specs=@DEVKITPRO@/libounce/switch.specs` is present.
    - `test_unmapped_path_refused`: `/Users/x/foo.a` raises `KitError` naming it.
    - `test_dirty_refused`: a version ending in `-dirty` without `--allow-dirty` exits 2.
    - `test_liftversion_ignores_rt`: changing a file in `rt/` leaves `LIFTVERSION` as it was and
      changes `MANIFEST.sha256`.
    - `test_liftversion_ignores_version_and_sd`: changing `VERSION` or a file in `sd/` leaves
      `LIFTVERSION` as it was; changing a file in `lift/` changes it.
    - `test_allow_dirty_logged`: with `--allow-dirty`, a `-dirty` version packs and the log line
      is printed.
  - `test_kit_gate.py`, with fixtures built in tmp with `$DEVKITPRO/devkitA64` gcc and ar
    (skipped, with the reason, when absent; on this Mac they run, and Step 4 runs the real gate
    either way):
    - `test_gate_refuses_recomp_member`: an archive with `recomp_0001.o`;
    - `test_gate_refuses_sub_symbol`: an object defining `sub_00401000`;
    - `test_gate_refuses_game_file_names`: `lift/ff7_en.exe` or `sd/x.lgp`;
    - `test_gate_passes_clean_kit`.
- [ ] **Step 2:** Run `"$PY" -m pytest -q tests/nx/test_make_kit.py tests/nx/test_kit_gate.py`.
  Expected: FAIL.
- [ ] **Step 3:** Implement the CMake option, `make_kit.py`, `kit_gate.py` and `build_kit.sh`:
  - configure `build/nx-kit` like `--game`, with `-DFF7NX_KIT=ON`;
  - build the archive targets `build_switch2.sh --game` lists;
  - `make_kit.py build/nx-kit build/kit`;
  - print `kit: <zip> (<MB> MB), version <VERSION>, <n> rt files`, after the gate's PASS line.
- [ ] **Step 4:** Run the tests. Expected: PASS. Then `bash tools/nx/build_kit.sh --allow-dirty`
  (alone; the tree holds this task's uncommitted work)
  and `"$PY" tools/nx/kit_gate.py build/kit/kit-switch2-*.zip`. Expected: `gate: PASS (<n> archives, 0 recomp_ members, 0 sub_ symbols)`.
  Record the zip's size, packed and unpacked, in the report.
- [ ] **Step 5:** Run `nx_check --fast`, then commit (with `.gitignore`, `builder/ff7nx/__init__.py`
  and `kitformat.py`) with the message "kit: Switch 2 engine kit packer (no guest, harvested compile/link templates, stripped rt, lift, sd) and the no-game-bytes gate".

### Task 7: Android removal

**Files:**
- Delete:
  - `android/` and `src/android/{ff7_android_main.cpp,ff7_launcher_jni.cpp,pyrun.c}`;
  - `src/hle/ff7_audio_out_aaudio.c`;
  - `src/ffnx_port/companion.cpp` and `companion_render.cpp`;
  - `tests/probe_lowmem/`;
  - the tools: `build_all.sh`, `build_device_clang.sh`, `train_device_clang.sh`,
    `build_device_kit.sh`, `make_device_kit.py`, `stage_apk_assets.sh`, `run_app.sh`,
    `run_device.sh`, `push_game_data.sh`, `deploy_ffnx.sh`, `play_newgame.sh`,
    `play_to_battle.sh`, `battle_speed_probe.sh`, `fps_probe.sh`, `speed_probe.sh`,
    `ss_cmd.sh`, `symbolize.sh`, `build_headless.sh`, `build_ffmpeg_android.sh`,
    `build_headless_android_flat.sh`, `asan/`, `refresh_manifests.sh`, `ffnx_probe.sh`,
    `ffnx_link_probe.sh` (Android NDK probes: they read `$ANDROID_SDK_ROOT`, which this task
    removes from `env.sh`).
- Move: `src/android/un7z.c` to `src/launcher/un7z.c`, not built. Its only change is a header
  comment saying M4b ports its `mmap` path (LM B.5).
- Modify:
  - `cmake/{ff7core,ffnx,bgfx,ffnx_audio,ffnx_deps}.cmake`: remove the 16 `ANDROID` branches.
    `FF7_COMPANION` ON becomes `FATAL_ERROR "the companion files are removed in this fork
    (spec §6.1)"`. `FF7_FRAMEGEN` stays (M4a-R14).
  - `tools/env.sh`: drop the Android SDK/NDK/JDK/ADB lines and `FF7_PREFIX_MAP`. Keep the
    caps, the Mac half and the Windows `LLVM_DIR`/`MSBUILD`.
  - `tools/nx_check.sh`: drop the `build_headless_android_flat` step, the NDK prerequisite and
    their usage text.
  - `.gitignore`: drop the Android lines.
  - `README.md`: one line at the top, "This fork targets the Nintendo Switch; the Android app
    lives upstream (bhuiyah/ff7-recomp-android)"; and line 197 drops `ANDROID_SDK_ROOT` and
    `JAVA_HOME` (it becomes "set `LLVM_DIR` or `MSBUILD`").
  - `tools/hext_manifest.sh:12`: the `adb pull` example becomes
    `python3 tools/nx/ftp.py get /ff7-recomp-nx/mods/profile.xml profile.xml && bash tools/hext_manifest.sh profile.xml`.
  - `tests/headless/CMakeLists.txt:2`: the comment names `tools/build_headless_mac.sh`, not
    `adb shell` and `tools/build_headless.sh`.
  - `docs/UPSTREAM_SYNC.md`:
    - the AAudio rule becomes "skip";
    - `android/` is gone: read the launcher Java from `git show upstream/main:android/…`, or in
      `~/repos/ff7-recomp-android`;
    - `tests/ff7_text/ff7_text_test.py` reads `android/…/GameFont.java`: run it in an upstream
      checkout;
    - the deleted Android tools show as modify/delete conflicts when an upstream commit touches
      them: resolve by keeping them deleted (`git rm`).

**Interfaces:** none new. `src/launcher/` exists only as M4b's folder.

- [ ] **Step 1: Check the reference copy.**
  - `git -C ~/repos/ff7-recomp-android rev-parse HEAD` gives `617385b…`.
  - `diff -rq android ~/repos/ff7-recomp-android/android -x .gradle` and
    `diff -q src/android/un7z.c ~/repos/ff7-recomp-android/src/android/un7z.c` print nothing.
  - `git diff --stat 617385b HEAD -- android` prints nothing.

  If any of these differs, stop and report: the fork must not delete the only copy of a change.
- [ ] **Step 2:** Remove and edit as listed. Then
  `git grep -nI "ANDROID_NDK\|adb\b\|gradlew\|ANDROID_SDK" -- ':!docs' ':!external'`.
  Expected: no hits at all. Then
  `git grep -lI "build_headless\.sh\|build_ffmpeg_android\|build_all\.sh\|make_device_kit\|tools/refresh_manifests\.sh\|build_device_kit\|stage_apk_assets\|run_app\.sh\|deploy_ffnx\|ffnx_probe\.sh\|ffnx_link_probe" -- ':!docs' ':!external'`.
  Expected: hits only in these files, and only in comments or prose that name a deleted script
  as history (no call): `cmake/ff7core.cmake`, `cmake/ffnx.cmake`, `README.md`,
  `src/ffnx_port/movies_no_ffmpeg.cpp`, `src/host/ff7_trace.c`, `tools/build_ffmpeg_switch2.sh`,
  `tools/build_headless_mac.sh`, `tools/fetch_deps.sh`, `tools/ffnx_link_stubs.py`. Any other
  file, or a call, is fixed in this task.
- [ ] **Step 3:** Run `bash tools/nx_check.sh --full`, alone. Expected: all steps pass, with no
  NDK prerequisite listed and no `build_headless_android_flat` step. `test_guest_mem` (Docker,
  flat) still passes.
- [ ] **Step 4:** Commit with the message "repo: Switch-only. Android app, JNI, AAudio, companion-only files and adb/NDK tools removed (upstream keeps them); un7z.c kept for the launcher".

### Task 8: Builder inputs: the FF7 folder check and the toolchain check

**Files:**
- Create (`builder/ff7nx/__init__.py` exists from Task 6):
  - `builder/ff7nx/check.py`;
  - `builder/ff7nx/toolchain.py`;
  - `tests/builder/conftest.py`: puts `<root>/builder` on `sys.path`, and provides a fake
    install fixture;
  - `tests/builder/test_check.py`;
  - `tests/builder/test_toolchain.py`.
- Modify:
  - `tools/nx_check.sh`: the pytest step runs `tests/lint tests/nx tests/builder`.
- Reference (read only; `android/` is gone after Task 7): the launcher's check in
  `~/repos/ff7-recomp-android/android/app/src/main/java/com/ff7recomp/GameInstall.java`
  (its `REQUIRED` array, its `importGame` search order, `TEXT_MODE_SHA1`, `SHA1_2013_PREFIX`)
  and `GameBuild.java` (`EXE_SHA1`) beside it.

**Interfaces:**
- Produces, in `check.py`:
  - `STEAM_102_SHA1 = "ac306ae92615af75ff36bba6347c67ca1284151d"`;
  - `TEXT_MODE_SHA1 = "31fe8ea66cc70fe01b75b07cce0060bfd0d6347b"`;
  - `SHA1_2013_PREFIX = "1c9a6f4b6f55"`;
  - `REQUIRED`: the 11 paths of `GameInstall.java`'s `REQUIRED` array:
    `field/char.lgp`, `field/flevel.lgp`, `battle/battle.lgp`, `battle/magic.lgp`,
    `menu/menu_us.lgp`, `minigame/chocobo.lgp`, `minigame/condor.lgp`, `wm/world_us.lgp`,
    `cd/moviecam.lgp`, `sound/audio.fmt`, `sound/audio.dat`;
  - `class InputError(Exception)`;
  - `@dataclass Install(root: str, exe: str, data: str, sha1: str, layout: str)`, where
    `layout` is `"steam"` or `"search"`;
  - `check_install(root: str) -> Install`, which raises `InputError` with exact copy:
    - none found: `No ff7_en game file was found under <root>. The builder needs FINAL FANTASY VII as sold on Steam today (ff7/resources/ff7_1.02/ff7_en).`
    - text mode: `<exe> is the right file, but it was damaged while being copied (sent as text). Copy it again.`
    - 2013 (an exe with the prefix, or `FF7_Launcher.exe` under the root): `<root> is FINAL FANTASY VII - 2013 Edition, the older Steam version. The builder needs the current Steam release.`
    - other: `<exe> (SHA-1 <sha1>) is not the Steam 1.02 release this builder is made for. Other releases, such as GOG's, are not supported yet: no hash for them is known. If this is a GOG copy, please report its SHA-1.` (M4a-R9)
    - data: `The game's data folder <data> is incomplete. Missing: <a>, <b>.`
  - The search order follows `GameInstall.java`'s `importGame`:
    1. Steam's places: `ff7/resources/ff7_1.02/ff7_en` and `ff7/workingdir/data`;
    2. then a recursive search for `ff7_en` or `ff7_en.exe`, and for a `data` folder that holds
       `field/` and `menu/`.

    Names match ignoring case.
- Produces, in `toolchain.py`:
  - `class ToolchainError(Exception)`;
  - `@dataclass Toolchain(devkitpro, gcc, gxx, objcopy, strip, nacptool, elf2nro, gcc_version)`;
  - `find_toolchain(env: Mapping[str,str]) -> Toolchain`: needs `$DEVKITPRO`, else
    `/opt/devkitpro`.
  - `compare(tc: Toolchain, kit_toolchain: dict, allow_mismatch: bool) -> list[str]`. It returns
    the warnings, and raises `ToolchainError` on a GCC mismatch unless `allow_mismatch`.

- [ ] **Step 1: Write the failing tests.** The fixtures monkeypatch `STEAM_102_SHA1` and the other
  constants to the fake exe's hashes.
  - `test_check_steam_layout_accepted`;
  - `test_check_none_found`: an empty root gives the "No ff7_en game file was found" message;
  - `test_check_search_layout_found`: the exe at `GOG Games/FF7/ff7_en.exe`, with data
    elsewhere under the root;
  - `test_check_gog_hash_refused`: the message contains `not the Steam 1.02 release` and the
    SHA-1;
  - `test_check_text_mode_diagnosed`;
  - `test_check_2013_detected`;
  - `test_check_missing_lists_all`: two files missing, both named;
  - `test_check_case_insensitive`: `FIELD/Char.LGP` is accepted;
  - `test_check_spaces_and_unicode`: the root `FINAL FANTASY VII Öß Steam`;
  - `test_check_real_install`: skipped unless `FF7_INSTALL` is set, in which case the layout is
    `steam` and the SHA-1 is `STEAM_102_SHA1`;
  - `test_gcc_mismatch_refused`: the message names both versions;
  - `test_gcc_mismatch_allowed_warns`;
  - `test_lib_hash_mismatch_warns`;
  - `test_missing_devkitpro_message`.
- [ ] **Step 2:** Run `"$PY" -m pytest -q tests/builder`. Expected: FAIL.
- [ ] **Step 3:** Implement. **Step 4:** run them with
  `FF7_INSTALL="/Volumes/Overflow/FINAL FANTASY VII Steam Edition"`. Expected: PASS. Run
  `git status --short builder/`. Expected: the new files are listed, not ignored (Task 6's
  `.gitignore` line).
- [ ] **Step 5:** Run `nx_check --fast`, then commit with the message "builder: FF7 folder check (Steam 1.02 only, diagnoses text-mode and 2013 copies) and toolchain check".

### Task 9: Staging and FTP, shared by the builder and the dev tools (seed-only)

**Files:**
- Create:
  - `builder/ff7nx/stage.py`: moved from `tools/nx/stage_sd.py`
    (`Copier`, `toml_set`, `ffnx_toml`, `BOOSTERS_DEFAULT`, the layout constants), plus the
    owned/seed split;
  - `builder/ff7nx/ftp.py`: moved from `tools/nx/ftp.py`, plus `seed_only` and `mv`;
  - `tests/builder/test_stage.py`.
- Modify:
  - `tools/nx/stage_sd.py` and `tools/nx/ftp.py`: thin CLIs that import `builder/ff7nx`
    (through a `sys.path` insert of `<root>/builder`) and re-export the names their tests use;
  - `tests/nx/test_stage_sd.py`: in Step 1, its layout tests change to the `sd/` + `sd-seed/`
    split (`FFNx.toml` and `boosters.txt` under `sd-seed/`);
  - `tests/nx/test_ftp_sync.py`.

**Interfaces:**
- Produces:
  - `@dataclass StageSources(install: Install, nro: str, shaders: str, misc: str, var7h: str | None)`.
  - `stage_sd(src: StageSources, out: str, *, languages=("en","fr","de","es"), dev=False, test_mods=False) -> StageReport`.
    - `out/sd/` (owned): the NRO; `game/ff7_en.exe`; `game/data/` (the chosen `lang-*` only);
      `ff7input.cfg`; `shaders/`; `FFNx.*.toml`; `game/FFNx.template.toml` (byte-equal to
      `misc/FFNx.toml`); `mods/7thHeaven.var`; the empty folders.
    - `out/sd-seed/`: `game/FFNx.toml` (the template plus the launcher defaults plus the NX
      overrides, without `trace_*` unless `dev`); `boosters.txt`; `game/lighting/config.toml`;
      `mods/profile.xml` (only with `test_mods`).
    - Files are hard-linked when on the same volume, else copied, with one log line
      `stage: copying (the install is on another volume)` (M4a-R17).
  - `stage_sd.py`'s CLI calls it with `dev=True` and `languages=("en",)` (M4a-R10). It builds
    its `Install` with `check_install(<the folder it is given>)`, the same Steam folder it reads
    today, so it refuses what the builder refuses.
  - `ftp.sync(conn, localdir, remotedir, seed_only=False) -> SyncReport(uploaded: int, skipped: int, kept: int)`.
    With `seed_only`, a file that exists on the card is kept, with the line
    `kept <path> (seed-only: already on the card)`.
  - `ftp.mv(conn, src, dst)` (RNFR/RNTO), and the CLI `ftp.py mv <from> <to>`.
  - `push(out, host, port, reseed=False) -> SyncReport`: `sd/` normally, then `sd-seed/` with
    `seed_only=not reseed`, and returns the two `SyncReport`s summed field by field. `--reseed`
    logs `push: --reseed: the card's seed files are overwritten`.

- [ ] **Step 1: Write the failing tests:**
  - `test_stage.py`:
    - `test_seed_split`: a default call puts exactly three seed paths (`game/FFNx.toml`,
      `boosters.txt`, `game/lighting/config.toml`) under `sd-seed/`, and none of them under `sd/`;
    - `test_seed_split_test_mods`: with `test_mods=True`, exactly four (the three plus
      `mods/profile.xml`);
    - `test_template_is_pristine`;
    - `test_shipped_ffnx_toml_has_no_dev_traces`: builder mode has no `trace_music = true`, and
      dev mode has it;
    - `test_7thheaven_var_staged`;
    - `test_languages`: the default stages `lang-en/fr/de/es` and not `lang-ja`, and
      `("en",)` stages English only;
    - `test_hardlinks_same_volume`: the staged exe's `st_ino` equals the install's.
  - `test_ftp_sync.py` (all server modes):
    - `test_seed_only_keeps_remote`: the remote `FFNx.toml` holds `edited`, and after a seed sync
      it still does. An absent `boosters.txt` is uploaded. `kept == 1`.
    - `test_push_reseed_overwrites`;
    - `test_push_returns_summed_report`: `uploaded`, `skipped` and `kept` are the sums of the
      two syncs;
    - `test_mv_renames`.
- [ ] **Step 2:** Run `"$PY" -m pytest -q tests/builder tests/nx`. Expected: the new tests and
  the `test_stage_sd.py` tests changed in Step 1 FAIL; the others pass.
- [ ] **Step 3:** Move the code and implement. **Step 4:** run them. Expected: all PASS.
- [ ] **Step 5:** Run `nx_check --fast`, then commit with the message "builder: shared staging and FTP; launcher-edited files are seed-only (sd-seed/), FFNx.template.toml and 7thHeaven.var staged".

### Task 10: Builder v1 pipeline and CLI

**Files:**
- Create:
  - `builder/ff7nx_build.py` (the CLI);
  - `builder/ff7nx/kit.py`, `lift.py`, `compile.py`, `link.py`;
  - `tests/builder/test_kit.py`, `test_cache.py`, `test_cli.py`;
  - `tests/builder/fakecc.py`: a stand-in compiler and linker for the tests;
  - `tools/nx/builder_e2e.sh`.
- Modify:
  - `tools/nx_check.sh`: `--full` steps `kit` (`build_kit.sh`) and `builder_e2e`;
  - `docs/NX_NOTES.md`: a "Builder v1" section (usage, outputs, exit codes, cache layout).

**Interfaces:**
- Consumes:
  - `check_install`, `find_toolchain` and `compare` (Task 8);
  - `stage_sd`, `StageSources` and `push` (Task 9);
  - the kit layout and tokens (Task 6).
- Produces:
  - **`kit.py`:**
    - `KitError` and the token constants, imported from `kitformat.py` (Task 6), not defined
      again;
    - `@dataclass Kit(root, version, nacp_version, liftversion, compileversion, toolchain: dict, nacp: dict)`;
    - `open_kit(path: str, work: str) -> Kit`:
      - a zip is unpacked once to `<work>/kit/<VERSION>/`, and a folder is used in place;
      - every file in `MANIFEST.sha256` is checked on every open, and a mismatch raises
        `KitError("kit file <path> does not match its manifest: the kit is damaged; download it again")`;
    - `compile_cmd(kit, tc, gen_dir, src, obj, debug: bool) -> list[str]`: `-g` is dropped unless
      `debug`;
    - `link_cmd(kit, tc, rsp: str, out_base: str) -> list[str]`;
    - `substitute(tokens: list[str], mapping: dict[str,str]) -> list[str]`.
  - **`lift.py`:**
    - `lift_key(sha1: str, kit: Kit) -> str`, giving `f"{sha1[:12]}-{kit.liftversion}"`;
    - `ensure_lift(kit, install, work, python: str) -> str`:
      - returns `<work>/lift/<key>/recomp`;
      - when missing, it runs the kit's `run_lift.py lift <exe> catalog.json.gz <tmp> --chunk-bytes 600000 --manifests <all>`,
        `gen_retn_table.py` (`FF7_CATALOG`, `FF7_EXE`, `FF7_RETN_OUT`) and `gen_extents.py`,
        with `PCRECOMP=<kit>/lift/pcrecomp`, into `<key>.tmp`, then renames it. Any `<key>.tmp`
        left by an interrupted run is deleted first, with the log line
        `lift: removed an unfinished lift (<key>.tmp)`;
      - it checks that `capstone` and `pefile` import first, and prints the `pip install`
        line if they don't.
  - **`compile.py`:** `compile_guest(kit, tc, gen_dir, obj_dir, jobs: int, debug: bool) -> CompileReport(objs: list[str], compiled: int, reused: int, seconds: float)`.
    - It compiles `gen_dir/recomp_*.c`, the set `cmake/ff7core.cmake:84` globs.
    - `obj_dir = <work>/obj/<lift_key>-<compileversion>-<g|nog>/`.
    - Each object is compiled to `x.o.tmp` and renamed to `x.o` on success. An existing `x.o` is
      reused.
    - It runs in a thread pool of `jobs` workers. The first failure stops new work and prints
      the compiler's last 20 lines.
  - **`link.py`:**
    - `write_rsp(objs: list[str], path: str)`: one path per line, double-quoted, with `\` and `"`
      escaped (GCC's response-file rules);
    - `link_nro(kit, tc, objs, out_dir) -> LinkReport(elf, nro, text_sha256, seconds)`: the link,
      then `nacptool --create "<name>" "<author>" "<nacp_version>" out.nacp`, then
      `elf2nro <elf> <nro> --icon=<kit>/sd/icon.jpg --nacp=out.nacp`. The `.text` hash comes
      from `objcopy -O binary --only-section=.text`.
  - **CLI:**
    `ff7nx_build.py --kit KIT --ff7 DIR [--out DIR] [--work DIR] [--ftp HOST:PORT] [--jobs N] [--guest-debug] [--languages en,fr,de,es] [--reseed] [--allow-toolchain-mismatch]`.
    - Exit codes: 0 done, 1 build failure, 2 input refused, 3 kit or toolchain refused, 64 usage.
    - Every stage logs `[builder] <stage>: …` to the terminal and to `out/builder.log`:
      - `check`;
      - `kit: version V`;
      - `toolchain`;
      - `lift: cached|done in Ns`;
      - `compile: C compiled, R reused in Ns (without -g; --guest-debug keeps it)`;
      - `link: Ns, .text sha256 H`;
      - `nro: path (bytes)`;
      - `stage`;
      - `ftp: U uploaded, S unchanged, K seed files kept` (`S` is `SyncReport.skipped`).
    - Order: check → kit → toolchain compare → lift → compile → link → stage → ftp. Before check,
      kit and toolchain all pass, nothing is staged, lifted or compiled: the only writes are
      the kit's unpack under `<work>/kit/` and `builder.log` (when `--out` exists).
    - `StageSources` from the kit: `shaders=<kit>/sd/shaders`, `misc=<kit>/sd`,
      `var7h=<kit>/sd/7thHeaven.var`, `nro` from `link_nro`, `install` from `check_install`.
    - The `ftp:` line prints `push`'s summed `SyncReport` as `U uploaded, S unchanged
      (skipped), K seed files kept`.

- [ ] **Step 1: Write the failing tests.** `fakecc.py` copies the input to the output, writes
  its arguments to a side file, and exits non-zero when the source contains `#error`.
  - `test_kit.py`:
    - `test_open_kit_verifies_manifest`: one flipped byte gives a `KitError` naming the file;
    - `test_truncated_zip_refused`;
    - `test_substitute_tokens`: no `@…@` token is left;
    - `test_compile_cmd_drops_g_by_default`: with `debug=True`, `-g` stays;
    - `test_link_cmd_has_rsp`: `@<work>/guest.rsp` is present.
  - `test_cache.py`:
    - `test_lift_key_changes_with_exe_and_kit`;
    - `test_stale_lift_tmp_removed`: a leftover `<key>.tmp` holding a stray file is removed, and
      the finished lift does not contain that file (the lift scripts are faked);
    - `test_partial_object_not_reused`: a stray `x.o.tmp` and no `x.o`, so `x` is compiled;
    - `test_reuse_counts`: a second run gives `compiled == 0` and `reused == N`;
    - `test_rsp_quotes_spaces`: a path with a space and a `"` round-trips through GCC's rule.
  - `test_cli.py`:
    - `test_cli_bad_input_exit2_writes_nothing`: `--out` doesn't exist afterwards (`--work` given
      outside it);
    - `test_toolchain_mismatch_refused_before_compile`: a kit `gcc` of `99.0` gives exit 3 and
      no `obj/` folder;
    - `test_cli_ftp_arg`: `192.168.1.27:1337` is parsed, and `hostonly` gives exit 64;
    - `test_cli_exit_codes`, one case each, with `fakecc.py` as the toolchain:
      - 0: a fake kit and fake install build through to staging (no `--ftp`);
      - 1: a lifted source containing `#error` fails the compile;
      - 2: a folder with no `ff7_en`;
      - 3: a kit whose `MANIFEST.sha256` doesn't match;
      - 64: `--ftp hostonly`.
- [ ] **Step 2:** Run `"$PY" -m pytest -q tests/builder`. Expected: the new tests FAIL.
- [ ] **Step 3:** Implement. **Step 4:** run them. Expected: PASS.
- [ ] **Step 5:** Write `tools/nx/builder_e2e.sh`. It sources `tools/env.sh`, takes the install
  from `FF7_INSTALL` (default `/Volumes/Overflow/FINAL FANTASY VII Steam Edition`) and the
  newest `build/kit/*.zip`, and works in `build/builder-e2e/`. It fails on the first unmet
  expectation:
  1. **Run 1.** Exit 0; `lift: done`; `compile: 836 compiled, 0 reused`, where the count equals
     the number of `recomp_*.c` files in the lift; the NRO exists.
  2. **The lift is deterministic.** A tree hash of `<work>/lift/<key>/recomp` equals one of
     `generated/recomp` (the same exe and manifests). It prints `[e2e] lift equals the in-tree lift`.
  3. **`-g` changes no instructions** (clang may reorder them). `recomp_0100.c` is compiled with and without `-g`, and the two
     `objcopy --only-section=.text` outputs are byte-equal.
  4. **Run 2.** The same command gives `lift: cached`, `compile: 0 compiled, 836 reused`, and
     the same `.text sha256` as run 1 (save states survive a rebuild).
  5. **The staged tree.** `out/sd-seed/game/FFNx.toml` exists, and `out/sd/game/FFNx.toml`
     doesn't.

  Run `bash tools/nx/build_kit.sh --allow-dirty` (this task's work is not committed yet), then
  `bash tools/nx/builder_e2e.sh`, both alone. Expected:
  `[e2e] PASS`, with the run-1 and run-2 times printed (record them in the report).
- [ ] **Step 6:** Add the `kit` (`build_kit.sh --allow-dirty`, logged: `nx_check` may run on a
  tree with uncommitted work) and `builder_e2e` steps to `nx_check --full`, after
  `switch2_game`. Run `nx_check --fast`. Write the NX_NOTES section, then commit with the message "builder: v1 CLI (kit, cached lift, guest compile without ar, link, NRO, staging, FTP) and its end-to-end check".

### Task 11: M4a exit test (milestone gate)

**Files:**
- Modify:
  - `docs/NX_NOTES.md`: an "M4a" section with what was delivered, the Mac results, the console
    results as they arrive, the open items for M4b, and the M4b interfaces listed below;
  - `docs/NX_CONSOLE_QUEUE.md`: **Q-M4a-4**, the exit test;
  - the spec §9 risk 5 line, once Q-M4a-1 has passed (mark it retired, with the date).

**Interfaces (for M4b, recorded in NX_NOTES):**
- `nx_launcher_run()`: replace `nx_stub_launcher.c`, and keep its return contract.
- `nx_exit_request_next`, `ff7_platform_exit_to`, `--launcher` and `--play`.
- The kit's `compile.args`/`link.args` tokens: M4b adds borealis, SDL3, curl and a romfs to the
  kit link.
- `game/FFNx.template.toml` and the seed-only class.
- The TLS route.
- The UPSTREAM_SYNC M4b items.

- [ ] **Step 1:** Check that Q-M4a-1 and Q-M4a-2 have passed, or are queued and noted. Check that
  Task 3 Step 7 is done if Q-M4a-2's result is in.
- [ ] **Step 2:** Write the M4a notes and the Q-M4a-4 entry (Step 3's text), then commit with
  the message "nx: M4a ready for the console exit test". The tree is now clean, so the exit-test
  kit carries a commit's version.
- [ ] **Step 3:** Run `bash tools/nx_check.sh --full`, alone. Expected: every step passes,
  including `kit` and `builder_e2e`. Then check:
  - `test ! -e android && test ! -e src/android && echo gone` prints `gone`;
  - `grep -c 5e7234a docs/UPSTREAM_SYNC.md` prints 1 or more.

  Then build the exit-test kit from the clean tree, without `--allow-dirty`:
  `bash tools/nx/build_kit.sh`. Expected: its VERSION has no `-dirty`.

  **Q-M4a-4** (the exit test, written in Step 2). The build is the kit `build_kit.sh` makes from
  the "nx: M4a ready" commit; its VERSION is that commit's `git describe`, printed by the build:
  1. **The card.** Claude moves M3's folders off the card's paths with `ftp.py mv` (paths
     relative to the card's root, no `sdmc:` prefix): `/ff7-recomp-nx` to `/ff7-recomp-nx.m3`,
     and `/switch/ff7-recomp-nx` to `/ff7-recomp-nx.m3/switch-nro` (out of `/switch`, so hbmenu
     doesn't list the old NRO). The card is clean and M3's saves are kept.
  2. **Run 1.** Claude runs, on the Mac:
     `"$PY" builder/ff7nx_build.py --kit build/kit/kit-switch2-<V>.zip --ff7 "/Volumes/Overflow/FINAL FANTASY VII Steam Edition" --out build/m4a-exit --ftp 192.168.1.27:1337`.
     Expected: exit 0, and `ftp: … 0 seed files kept`.
  3. **Zak plays:**
     - start from hbmenu: the stub shows the kit's version;
     - A: the game starts;
     - a new game to the first field;
     - a state save and a load from the quick menu;
     - Quit to launcher: the stub shows;
     - A, then Continue (or the state);
     - Quit to hbmenu: hbmenu shows, with no error dialog.
  4. **The player's edits.** Claude changes `boosters.txt` to `speed=2` and `FFNx.toml`'s
     `show_fps = true` on the card.
  5. **Run 2.** Claude runs the builder again. Expected: `compile: 0 compiled`, and
     `ftp: … K seed files kept` with K ≥ 2.
  6. **Zak:** start, then A. The FPS counter shows and the speed is 2x: the edits survived.
  7. **TLS.** Q-M4a-2 passed by the chosen route, and the spec line says which.
  8. **Claude reads:**
     - nx.log: the mode, next-load and relaunch lines of each launch, and no `FAIL`;
     - the frame lines (M3-R2);
     - `builder.log` from both runs.
- [ ] **Step 4:** When Zak has run Q-M4a-4:
  - read the logs;
  - fix what fails (each fix gets its own review);
  - mark spec §9 risk 5 retired;
  - commit "nx: M4a exit test passed on Switch 2" once it passes.
