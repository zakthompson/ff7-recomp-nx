# ff7-recomp-nx S1b: Switch 1 Parity Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Turn S1a's developer build into a release-ready Switch 1 build: the borealis launcher, the Switch 1 kit, a
builder that asks which console, the release with both kits, and the Switch 1-only launcher behaviour and deferred
items (design §6.3).

**Architecture:** One tree builds for both consoles. S1a split the build on the toolchain: CMake has `FF7NX_CONSOLE`,
C has `__SWITCH2__`, and the shell has `--console`.
- **The launcher on Switch 1 is borealis on deko3d** (decision D1 below). It is the same NRO in launcher mode, and
  Play still relaunches the NRO with `--play`. So the launcher's memory is freed before the game's process launch
  starts (spec §6.3.1).
- **Per-console knowledge lives in a few tables:**
  - one Python table for the builder and the tools (`builder/ff7nx/consoles.py`);
  - one C++ `constexpr` table for the launcher (`src/launcher/core/console.hpp`);
  - one kit-time table in `tools/nx/make_kit.py` (devkitPro paths, pinned libraries and licences).
- **Each kit names its console:** a `CONSOLE` file, and the zip name `kit-<console>-<V>.zip`. Kit format 2 stays: a
  kit without `CONSOLE` is a Switch 2 kit, which covers 0.1.0's.
- **The package carries both kits.** The builder takes the console from `--console`, or else from the kit, or else
  Switch 2. The guided start asks.

**Order:** 1, 2, 3 (queues Q-S1-5), 4, 5, 6, 7, 8, 9 (queues Q-S1-6), 10 (waits for Q-S1-6 and S1a's checkpoint).
Tasks 1 and 2 come before Task 3, because the Q-S1-5 card needs the Switch 1 staging and the launcher's Switch 1
`renderer_backend`.

**Tech Stack:**
- C11/C++20 on devkitA64:
  - libnx 4.12.0 (Switch 1);
  - libounce (Switch 2, unchanged);
  - deko3d 0.5.0 and its `uam` shader compiler (`$DEVKITPRO/tools/bin/uam`).
- borealis (zakthompson/borealis at Moonlight-Switch's commit, patches `nx-0001`..`nx-0006`).
- Python 3 with pytest: the builder, the kit tools and the release.
- The launcher core's Mac harness: `tools/test_launcher.sh` (clang++, ASan/UBSan).
- GitHub Actions: `release.yml`.

**Spec:** `docs/superpowers/specs/2026-12-16-nx-switch1-design.md`: §6.3 (this phase), plus §5, §6.5–§6.7, §7, §8,
§10 and §11. The S1a ledger is `.superpowers/sdd/2026-12-16-nx-s1a-switch1-foundations/progress.md`: its "S1b carry"
and Task 5 minors are folded in below.

## Builder's calls made in this plan (spec §9; Zak can overrule)

- **D1. The Switch 1 launcher draws through deko3d (`BOREALIS_USE_DEKO3D`), not GL through EGL.**
  - **It needs the least new code.**
    - It is borealis' own Switch 1 configuration, and borealis' CMake already supports it (`PLATFORM_SWITCH`
      without `PLATFORM_SWITCH2` → `switch_video.cpp`, `nanovg/deko3d`).
    - The GL routes would need a new borealis CMake branch: borealis knows SDL2 and GLFW on Switch, not SDL3.
    - `sdl_video.cpp`'s Switch resize code is marked "TODO: Not work", so docking would break the GL route.
    - deko3d handles docking itself: `appletGetDefaultDisplayResolutionChangeEvent` and the OperationMode hook.
  - **The nx patches keep working unchanged.**
    - `nx-0001`, `nx-0002`, `nx-0004` and `nx-0006` patch borealis' core and `switch_platform.cpp`.
    - `nx-0003` and `nx-0005` patch `switch_input.cpp`. Both consoles' `SwitchInputManager` compiles it.
    - `nx-0005`'s `sdl_input.cpp` hunk is not compiled on any Switch.
  - **No SDL3 on Switch 1.** The launcher's SDL3-specific work goes, behind `__SWITCH2__`:
    - `converge_before_exit`'s `SDL_Quit`;
    - the `FF7NX_L_FOCUSMODE=sdl` arm;
    - SDL's SuspendHomeSleepNotify mode.

    That mode is the focus-loss source Q-M4b-3 traced into SDL3.
  - **No Mesa in the launcher.** The game's Mesa starts in a fresh process launch, as on Switch 2, and Mesa's
    teardown (unproven, S1a Task 4) is never on the launcher → Play path.
  - **Memory doesn't decide it.** The launcher has its own process launch (§6.3.1). deko3d costs about 30 MB:
    three 1080p RGBA8 framebuffers, a 4 MB image pool, a 1 MB data pool and a 128 KB code pool.
  - **The cost:** the three nanovg shaders are compiled to `romfs:/shaders/*.dksh` with `uam` at configure time,
    and the Switch 1 kit links `libdeko3d.a`.
- **D2. The console rule for the builder and the guided start's folders.**
  - The console is `--console` if given, else the kit's `CONSOLE` if `--kit` is given, else `switch2`. So 0.1.0's
    command lines keep working.
  - A `--console` that differs from the kit's is refused with exit 3, before anything is lifted.
  - The guided start keeps `out/` and `work/` for Switch 2 (existing players keep their cache), and uses
    `out-switch1/` and `work-switch1/` for Switch 1. A successful build prunes the other kits in its `work`, so one
    folder pair per console keeps both caches (spec §6.3.3).
- **D3. Heavy mods are measured, not warned (Zak, 2026-12-17; spec §6.6, §10).** S1b has no mod-size warning.
  - **Why no warning:** the size on disk is the wrong measure. Echo-S and other popular mods are well over 1 GB, but
    what counts is the texture data resident at once.
  - **What runs instead:** Q-S1-6 (Task 9) runs Echo-S and a second heavy texture pack on Switch 1. Task 10 records
    the headroom in `NX_NOTES.md`.
  - **The guard:** the run-time rail (an out-of-memory logs the budget it hit and ends with the existing error dialog)
    stays the only one.
  - **If they don't fit:** a warning built on the measured numbers is a follow-up, outside S1b.
- **D4. Quick Launch (#118) fires only on a start from hbmenu**, which has no argument. A `--launcher` return from
  the game never fires it. A start after a game run that ended uncleanly (the run marker `logs/running` still there,
  as nx.log's boot line reports) skips it once, with a toast, so a game that fails at every start can't trap the
  player. (2026-12-19: this replaces holding B at start, which cannot work: Horizon does not report a button already
  held when the program sets up its controllers.)
- **D5. A stored 120 FPS setting on Switch 1** (`fps` 4, from a copied `launcher.json`) becomes 60 FPS (`fps` 3).
  The launcher saves the change at its start and logs it, and Play clamps the setting again.
- **D6. The first Switch 1 release is 0.2.0** (`nx-v0.2.0`; Zak, 2026-12-17). Any release before it is a bugfix and
  bumps only the patch version. Both kits carry the same VERSION. Tags and publishing stay Zak's.
- **D7. The release-style exit test (spec §7) runs at release time** (Zak, 2026-12-17), from `docs/RELEASING.md`.
  Its frame-time step needs the checkpoint's target, and S1c may come first. S1b's own console proof is Q-S1-5 and
  Q-S1-6. Q-S1-6 uses the builder from source and the Switch 1 kit, and covers exit-test steps 2, 4, 5, 6 and 8, the
  Switch 1-only items and the heavy-mod measurement.
- **D8. The dead `battle_menu.cpp` code** is the `move_only` field and its two readers. The `ff7_bm_filter_pad` hunk
  that set it was never taken. The rest of the file is upstream's, kept for syncs.

## Global Constraints

- **Worktree:** the `switch1` worktree (`ff7-recomp-nx-switch1`), branch `switch1`. It has its own store
  (`FF7_NX_STORE` in its `tools/env.local.sh`).
  - Commits go on `switch1` only: plain messages, **no attribution trailers**, and explicit paths (`git add <paths>`).
  - `switch1` stays **local**: no push until the release rebase onto `nx` (Zak, 2026-12-16).
  - Never touch `nx` or the main checkout `ff7-recomp-nx`.
- **Releases, tags, publishing and GitHub issues need Zak's approval.** No task tags, uploads or opens an issue.
- **The Switch 2 build does not regress** (spec §2.4, §4, §6.7).
  - After every task that touches shared code, `bash tools/nx/build_switch2.sh --game` still links.
  - `bash tools/nx_check.sh --fast` passes.
  - The Switch 2 heap limits stay `{3072, 2304, 1024}` (pinned by `test_heap_limits`).
- **One tree** (spec §4): console differences go behind `#ifdef __SWITCH2__` in C/C++ and `FF7NX_CONSOLE` in CMake.
  - The shell variable is `CONSOLE`. **Never use the shell or env `FF7NX_CONSOLE`**: that name is the console's FTP
    address (`tools/env.sh`).
  - No copied files per console.
- **No silent fallbacks** (spec §4): every console-dependent choice, refusal or clamp logs one line, and the player
  gets a message where they must act.
- **External code** (spec §8): FFNx, bgfx, bx, borealis and pcrecomp change only through new
  `patches/<project>/nx-NNNN-<slug>.patch` files, applied by `tools/setup.sh`.
  - The commit in `external/<p>` is made under setup.sh's identity: `GIT_AUTHOR_NAME=nx-setup
    GIT_AUTHOR_EMAIL=nx-setup@localhost`, the same for `GIT_COMMITTER_*`.
  - Export it with `git -C external/<p> diff --binary HEAD~1 > patches/<p>/nx-NNNN-<slug>.patch`.
  - Check the export with `git -C external/<p> diff --binary HEAD~1 | cmp - patches/<p>/nx-NNNN-<slug>.patch`.
  - Next free numbers: borealis `nx-0007`, bgfx `nx-0004`, bx `nx-0002`, FFNx `nx-0020`, pcrecomp `nx-0010`. Check
    with `command ls patches/<p>` first.
- **The console exit path (it broke a console's home-menu return before):**
  - no code after the atexit handlers;
  - no new `--wrap` (`make_runtime_block.py` and `tests/nx/test_exit_path_guard.py` enforce the six);
  - no IPC session held across `__appExit` (open, use and close a service within one function);
  - no new `svcExitProcess` paths;
  - function-local statics are constant-initialised and trivially destructible. New tables are `constexpr`.
- **Switch 1 CPU: A57 only.** No ARMv8.1+ instruction (LSE, RCpc) and no armv9 in any Switch 1 object.
  - Scan each Switch 1 ELF or `runtime.o` with this command, which must print 0:
    `"$DEVKITPRO/devkitA64/bin/aarch64-none-elf-objdump" -d <file> | grep -cwE 'ldadd[a-z]*|cas[a-z]*|swp[a-z]*|ldapr[a-z]*'`.
- **Resources:**
  - Every build runs through `tools/caps.sh` (`taskpolicy -b`, `FF7NX_JOBS=3`): the `build_*.sh` scripts source it.
  - One heavy job at a time. Run `pgrep -fl 'ninja|cmake|clang'` before one starts: the other checkout may be
    building.
  - No reviewer runs alongside a build.
  - Never search `/` or the mounted volumes; stay inside the repo, `external/` and `$DEVKITPRO`.
  - Large outputs go under `build/` (the store).
- **The public repo:** no committed file names the console's IP, a `/Volumes` path or a home path
  (`tests/release/test_public_scan.py`). Use `$FF7NX_CONSOLE`, `<console-ip>` or `build/...`. No game bytes anywhere.
- **Console checks are queued, never blocking** (spec §7). Each goes in `docs/NX_CONSOLE_QUEUE.md` as `Q-S1-<n>`.
  - Its card is pre-built at queue time.
  - Every step says **what the screen shows during loads, and when docking, undocking or HOME is safe**. A tester was
    confused twice in S1a.
  - hbmenu lists one NRO per folder, so any extra NRO goes in its own `/switch/<name>/` folder.
  - Switch 1 FTP is `$FF7NX_CONSOLE` from this worktree's `tools/env.local.sh` (port 5000). Push with
    `tools/nx/stage_sd.py push` or the builder's `--push-only`.
  - Switch 1 builder runs reuse one `--out`: `build/q-switch1`.
- **The launcher's look:** borealis, the same pages and look as Switch 2. FF7-menu styling is out of scope (spec §3).
- **Feature parity with Switch 2, except 120 FPS** (spec §2.1, §3).

## Review Focus

1. **The wrong kit for the console.** A player picks Switch 1, but gets the Switch 2 kit or 0.1.0's kit, which has no
   `CONSOLE`. Or a script passes `--console switch1 --kit kit-switch2-...`. Expected: exit 3 before any lift, with a
   line naming both consoles and the right kit's name. Pinned by Task 7's `test_console_mismatch_refused` and
   `test_old_kit_is_switch2`.
2. **Settings carried over from a Switch 2 card** (`fps` 4, 120 FPS) on a Switch 1. Expected: the launcher shows
   60 FPS, saves it, logs the change, and `FFNx.toml` gets `ff7_fps_limiter = 3`. Pinned by Task 2's
   `test_fps_120_clamped_on_switch1`.
3. **A 0.1.0 `last.json` (no `console`)** in the guided start. Expected: it reads as Switch 2, the "Last time" lines
   say "Console: Switch 2", and the folders stay `out/` and `work/`. Pinned by Task 7's
   `test_guided_old_last_json_is_switch2`.
4. **Quick Launch with a game that fails at every start.** Expected: the start after a crashed run keeps the
   launcher up (2026-12-19: was holding B, which cannot work), and a `--launcher` return never fires Quick Launch. Pinned by Task 4's `test_quick_launch_rules`.
5. **Docking, undocking and HOME in the deko3d launcher, then Play right after** (the Q-M4b-3 class). Expected: the
   picture follows 1280x720 ↔ 1920x1080, and Play still reaches the game. Pinned by Q-S1-5's steps 3–5 (Task 3) and
   Q-S1-6.

---

### Task 1: One console table for the builder and the tools; the staging minors

**Files:**
- Create: `builder/ff7nx/consoles.py`
- Modify: `builder/ff7nx/stage.py` (`SHADER_SETS`, the build hint and `CONSOLES` come from `consoles.py`; restage
  removes the other console's shaders)
- Modify: `tools/nx/stage_sd.py` (`default_nro` and `--console`'s choices come from `consoles.py`)
- Test: `tests/nx/test_stage_sd.py`, `tests/builder/test_stage.py`

**Interfaces:**
- Produces (`builder/ff7nx/consoles.py`, pure, no imports from the rest of `ff7nx`):

```python
@dataclass(frozen=True)
class Console:
    key: str          # "switch1" | "switch2"
    title: str        # "Switch 1" | "Switch 2" (what players read)
    shader_tag: str   # ".gles." | ".vk."  (FFNx's <shader>.<varying>.<tag>.<stage>)
    shader_set: str   # "OpenGL ES shaders (*.gles.*)" | "Vulkan shaders (*.vk.*)"
    dev_nro: str      # repo-relative: "build/nx1-game/ff7-recomp-nx.nro" | "build/nx-game/ff7-recomp-nx.nro"
    dev_build: str    # "FF7NX_LAUNCHER=stub bash tools/nx/build_switch1.sh --game" (Task 3 drops the prefix)
                      # | "bash tools/nx/build_switch2.sh --game"
KEYS = ("switch1", "switch2")
DEFAULT = "switch2"
def get(key: str) -> Console        # ValueError "unknown console 'x' (known: switch1, switch2)"
```

- `stage.SHADER_SETS` and `stage.CONSOLES` are removed. Callers use `consoles.get(c).shader_tag/.shader_set` and
  `consoles.KEYS`. `stage._console` keeps raising `StageError`.

- [ ] **Step 1: Write the failing tests.**
  - `test_consoles_table` (`tests/builder/test_stage.py`):
    - `consoles.get("switch1").shader_tag == ".gles."`;
    - `consoles.get("switch2").title == "Switch 2"`;
    - `consoles.get("switch3")` raises `ValueError` naming both known keys.
  - `test_switch1_overrides_are_known_keys` (ledger M1): `set(stage.FFNX_OVERRIDES_SWITCH1) <= {k for k, _ in
    stage.FFNX_OVERRIDES}`.
  - `test_restage_other_console_drops_shaders` (ledger M2, `tests/nx/test_stage_sd.py`):
    1. Stage `console="switch2"` into one `out`, then `console="switch1"` into the same `out`.
    2. `out/sd/ff7-recomp-nx/game/shaders/` holds only `*.gles.*` names.
    3. The log has one `stage: removed N Vulkan shaders (*.vk.*) from ...` line, with N the count staged first.
- [ ] **Step 2: Run them.** `"$PY" -m pytest tests/builder/test_stage.py tests/nx/test_stage_sd.py -k "consoles_table or
  known_keys or other_console" -v`. Expected: FAIL (no module `consoles`; the restage leaves `*.vk.*`).
- [ ] **Step 3: Implement.**
  - Write `consoles.py`, and switch `stage.py` and `stage_sd.py` to it (ledger M3).
  - In `stage_sd`, before copying shaders, unlink every file in the staged `shaders/` folder whose name lacks this
    console's tag, and log the count.
- [ ] **Step 4: Run the tests.** The same pytest, then all of `tests/nx/test_stage_sd.py tests/builder/`. Expected: PASS.
- [ ] **Step 5: Check.** `bash tools/nx_check.sh --fast`. Expected: pass. No build is needed: this is Python only.
- [ ] **Step 6: Commit** `builder/ff7nx/consoles.py builder/ff7nx/stage.py tools/nx/stage_sd.py tests/nx/test_stage_sd.py
  tests/builder/test_stage.py` with "nx: one console table for the builder and the tools; a restage for the other
  console drops the old shader set".

### Task 2: The launcher core knows its console (renderer, frame rates, scale cap)

**Files:**
- Create: `src/launcher/core/console.hpp` (header-only, `constexpr`)
- Modify: `src/launcher/core/game_install.hpp/.cpp` (`renderer_backend` member, used at `:104` and `:141`)
- Modify: `src/launcher/core/play.hpp/.cpp` (`fps_modes(Console)`, `clamp_to_console`, the scale cap from the
  traits, `write_engine_files`' console parameter)
- Modify: `src/launcher/core/settings_rows.hpp/.cpp` (`settings_rows_for(Console)`)
- Modify: `src/launcher/ui/app.cpp` (`start` calls `clamp_to_console` after `settings.load` and saves on a change)
- Test: `tests/launcher/test_play.cpp`, `tests/launcher/test_game_install.cpp`, `tests/launcher/test_console_traits.py`
  (new pytest)

**Interfaces:**
- Produces:

```cpp
namespace ff7l {
enum class Console { Switch1, Switch2 };
#ifndef FF7L_SWITCH1            // tests may force it; the NRO derives it from the toolchain
#if defined(__SWITCH__) && !defined(__SWITCH2__)
#define FF7L_SWITCH1 1
#else
#define FF7L_SWITCH1 0          // Switch 2, and the Mac's tests and desktop launcher
#endif
#endif
#define FF7L_SWITCH1_SCALE_CAP 2      // = stage.FFNX_OVERRIDES_SWITCH1["internal_resolution_scale"] (a test pins it)
struct ConsoleTraits {
    const char *renderer_backend;   // FFNx.toml: "1" (OpenGL ES on switch-mesa) | "5" (Vulkan on OunceVK)
    bool offers_120;                // Settings > Frame rate offers mode 4, "120 FPS (experimental)"
    int scale_cap;                  // Automatic resolution's cap (was Play::SCALE_CAP)
};
constexpr Console kThisConsole = FF7L_SWITCH1 ? Console::Switch1 : Console::Switch2;
constexpr ConsoleTraits console_traits(Console c);   // Switch1 {"1", false, FF7L_SWITCH1_SCALE_CAP}
                                                     // Switch2 {"5", true, 2}
const char *console_name(Console c);                 // "Switch 1" | "Switch 2"
}
namespace ff7l::Play {
std::vector<int> fps_modes(Console c);     // Switch2 {0,1,2,5,3,4}; Switch1 {0,1,2,5,3} (by value: no static)
bool clamp_to_console(LauncherSettings &s, Console c);   // fps 4 on a console without 120 -> 3; true if it changed
bool write_engine_files(const Paths &p, LauncherSettings &s, ModLibrary &lib, const std::string &quickboot_override,
                        const std::string &kit_version, std::string *err, Console c = kThisConsole);
}
std::vector<SettingsRow> settings_rows_for(Console c);   // by value; settings_rows() keeps its cached kThisConsole table
```

- `Play::SCALE_CAP` is removed. `GameInstall` gains `std::string renderer_backend = "5";`, and `write_engine_files`
  sets it from the traits.
- `clamp_to_console` logs `launcher: frame rate 120 FPS is not offered on Switch 1: set to 60 FPS` through
  `ff7l::log`.

- [ ] **Step 1: Write the failing tests.**
  - `test_play.cpp`:
    - `TEST(fps_modes_per_console)`: `fps_modes(Console::Switch1) == {0,1,2,5,3}` and
      `fps_modes(Console::Switch2) == {0,1,2,5,3,4}`.
    - `TEST(settings_rows_switch1_no_120)`: `settings_rows_for(Console::Switch1)`'s `fps` row values are
      `{"0","1","2","5","3"}`. No row anywhere has the key `renderer` or a title containing "renderer" (spec §6.3.5).
    - `TEST(fps_120_clamped_on_switch1)`: settings with `fps` 4 → `clamp_to_console(s, Switch1)` returns true and
      `s.get_int("fps") == 3`; a second call returns false; `clamp_to_console(s4, Switch2)` returns false and keeps 4.
    - `TEST(engine_files_switch1)`: `write_engine_files(..., Console::Switch1)` with `fps` 4 writes `FFNx.toml` with
      `renderer_backend = 1` (both places: also after a mod asks for `renderer_backend = 5`), `ff7_fps_limiter = 3`,
      and `internal_resolution_scale = 2` for Automatic.
    - The existing Switch 2 tests run unchanged (the default is `kThisConsole`, which is Switch 2 on the Mac). Edit
      only the `fps_modes()` call at `:216` to `fps_modes(Console::Switch2)`.
  - `tests/launcher/test_console_traits.py`:
    - `test_switch1_scale_cap_matches_staging`: parse `#define FF7L_SWITCH1_SCALE_CAP (\d+)` from `console.hpp` and
      assert it equals `int(dict(stage.FFNX_OVERRIDES_FOR("switch1"))["internal_resolution_scale"])`. S1a's Task 7 and
      this plan's Task 10 must change both.
    - `test_renderer_matches_staging`: `console.hpp`'s Switch 1 and Switch 2 `renderer_backend` strings equal
      `FFNX_OVERRIDES_FOR(c)`'s.
- [ ] **Step 2: Run them.** `bash tools/test_launcher.sh` and `"$PY" -m pytest tests/launcher/test_console_traits.py -v`.
  Expected: compile FAIL (no `console.hpp`), pytest FAIL.
- [ ] **Step 3: Implement** the interfaces above.
  - `settings_rows.cpp`'s `build()` takes the console. `settings_rows()` keeps its existing cached table, built for
    `kThisConsole`.
  - `ui::start` (`app.cpp`) calls `clamp_to_console(settings, kThisConsole)` right after a successful
    `settings.load` and saves when it returns true.
- [ ] **Step 4: Run the tests.** Same commands. Expected: `test_launcher: N passed`, and the pytest passes.
- [ ] **Step 5: Check Switch 2.** `bash tools/nx/build_switch2.sh --game` (links, with its ELF checks) and
  `bash tools/nx_check.sh --fast`. Expected: both pass.
- [ ] **Step 6: Commit** the files above with "nx: the launcher core knows its console: OpenGL ES's renderer_backend,
  no 120 FPS and a stored 120 set to 60 on Switch 1".

### Task 3: The borealis launcher on Switch 1 (deko3d) and Q-S1-5

**Files:**
- Modify: `cmake/borealis.cmake`
  - `ff7nx_add_borealis` branches on `FF7NX_CONSOLE`. switch2 is unchanged.
  - switch1 sets `PLATFORM_SWITCH ON`, `PLATFORM_SWITCH2 OFF`, `USE_SDL3 OFF`, `USE_SDL2 OFF` and
    `BOREALIS_USE_DEKO3D ON`. It adds no SDL3, defines `PLATFORM_SWITCH HAS_SOCKLEN_T=1` on `borealis`, and links
    `borealis` alone.
  - `ff7nx_launcher_romfs` compiles the deko3d shaders on switch1.
- Modify: `src/nx/CMakeLists.txt`: drop the `FF7NX_GAME on switch1 needs FF7NX_LAUNCHER=stub` refusal, and fix the
  comments that say "borealis on libnx is S1b's".
- Modify: `tools/nx/build_nx.sh`
  - Drop the switch1 stub refusal and its header text.
  - `UI` targets per console: switch1 builds `borealis ff7_launcher_ui`; switch2 builds `borealis SDL3-static
    ff7_launcher_ui`.
  - The brls branch runs `tests/nx/test_launcher_video.sh` and, on switch1, the A57 scan of the ELF.
- Modify: `src/launcher/nx_launcher_brls.cpp`
  - Put `#include <SDL3/SDL.h>`, `SDL_Quit` and the "120 Hz request withdrawn" wording behind `#ifdef __SWITCH2__`.
  - On Switch 1, `converge_before_exit` logs `nx: launcher exit: focus handling mode SuspendHomeSleep (rc ..),
    wireless priority Default (rc ..), swap interval 1 (rc ..)`.
  - `FF7NX_L_FOCUSMODE=sdl` logs `nx: launcher: FF7NX_L_FOCUSMODE=sdl has no SDL on Switch 1: default`.
- Modify: `builder/ff7nx/consoles.py` (switch1 `dev_build` loses `FF7NX_LAUNCHER=stub `)
- Modify: `tests/nx/test_console_flags.sh` (ledger M4: a missing `config.h` is a `FAIL` line, not a traceback)
- Modify: `tools/nx_check.sh`: `--full` gains these steps after `switch1_core`:
  - `ffmpeg_switch1`: `[ -f build/ffmpeg-switch1/lib/libavcodec.a ] || bash tools/build_ffmpeg_nx.sh --switch1`;
  - `switch1_ffmpeg_flags`: `bash tests/nx/test_console_flags.sh --ffmpeg switch1`;
  - `switch1_game`: `bash tools/nx/build_switch1.sh --game`.
- Create: `tests/nx/test_launcher_video.sh`
- Modify: `docs/NX_CONSOLE_QUEUE.md` (Q-S1-5), `docs/NX_NOTES.md` ("Switch 1 (S1b)": D1 and its reasons)

**Interfaces:**
- Consumes: Task 2's launcher core (the Q-S1-5 card's FFNx.toml must say `renderer_backend = 1` after Play); Task 1's
  `consoles.py`.
- Produces:
  - `bash tools/nx/build_switch1.sh --game` builds the borealis launcher by default: `build/nx1-game/ff7-recomp-nx.nro`
    with `build/nx1-game/romfs/shaders/{fill_vsh,fill_fsh,fill_aa_fsh}.dksh`.
  - `FF7NX_LAUNCHER=stub` remains a control on both consoles.
  - `tests/nx/test_launcher_video.sh <elf> <romfs> switch1|switch2` passes when:
    - **switch1:** the ELF defines `dkDeviceCreate` and no `SDL_Init`, and the romfs holds the three `.dksh` files;
    - **switch2:** the ELF defines `SDL_Init` and no `dkDeviceCreate`, and the romfs holds no `shaders/`.
  - Otherwise it prints `FAIL <what>` and exits 1.
- `uam` is run as borealis' `cmake/toolchain.cmake` `gen_dksh` runs it:
  `uam -s vert -o fill_vsh.dksh fill_vsh.glsl`, and `-s frag` for the two fragment shaders. The sources are in
  `external/borealis/library/lib/extern/nanovg/deko3d/shaders/`. A missing `uam` or a failed run is a FATAL_ERROR
  that names `$DEVKITPRO/tools/bin/uam` (dkp-pacman `uam`).
- If borealis needs a source change to build on libnx, it goes in `patches/borealis/nx-0007-*.patch` (Global
  Constraints); log it in the ledger. Today's reading of the sources says none is needed.

- [ ] **Step 1: Write `tests/nx/test_launcher_video.sh`** (devkitA64's `nm`, as `test_sdl_names.sh --nx` uses it).
- [ ] **Step 2: Run it.**
  - `bash tests/nx/test_launcher_video.sh build/nx-game/ff7-recomp-nx.elf build/nx-game/romfs switch2`. Expected:
    PASS.
  - `bash tests/nx/test_launcher_video.sh build/nx1-game/ff7-recomp-nx.elf build/nx1-game/romfs switch1`. Expected:
    FAIL (today's Switch 1 NRO has the stub launcher: no `dkDeviceCreate`, no romfs).
- [ ] **Step 3: Implement** the CMake, script, launcher-host and table changes above.
- [ ] **Step 4: Build Switch 1** (heavy: run it alone). `bash tools/nx/build_switch1.sh --game`. Expected:
  - `== nx1-game built`;
  - the static-init, exit-path, SDL-names, launcher-XML, no-libapplet and launcher-video checks print PASS;
  - the A57 scan prints 0.
- [ ] **Step 5: Check Switch 2.** `bash tools/nx/build_switch2.sh --game` and `bash tools/nx_check.sh --fast`.
  Expected: both pass, and the Switch 2 launcher-video check passes inside the build.
- [ ] **Step 6: Stage the card and queue Q-S1-5.**
  - **Stage:** `"$PY" tools/nx/stage_sd.py stage --console switch1 "$FF7_INSTALL" build/nx1-stage`, then push with
    `"$PY" tools/nx/stage_sd.py push build/nx1-stage` if FTP answers (`"$PY" -I tools/nx/ftp.py ls /`). Else leave it
    staged and say so in the entry.
  - **Logs:** before Zak runs it, move `logs/nx.log`, `logs/ff7.log` and `logs/launcher.log` aside on the card.
  - **Zak's steps.** Do each step only once the previous one shows on screen.
    1. Hold R on the donor title and start "FF7 Recomp NX". The screen is black for up to 15 s, then the launcher's
       Home tab appears. Press nothing while it is black. **Don't dock, undock or press HOME before step 3.**
    2. Compare it with the Switch 2 launcher: the same tabs, layout, fonts, colours and sounds. Visit each tab:
       Home, Mods, Get mods, Saves, Settings and Game files. Game files must say nothing is missing. In Settings >
       Frame rate, there is no "120 FPS (experimental)". In Get mods, type a search with the on-screen keyboard.
    3. With a page showing (not while it is black), undock, wait 5 s, and dock again. The launcher must fill the
       screen each time, with no black border or stretched corner.
    4. Press HOME, wait 5 s on the HOME menu, and come back. The launcher must carry on.
    5. Press Play at once. The screen goes black while the game starts: up to 2 minutes on the first start, when the
       shaders compile. Press nothing, and don't dock or press HOME until the title screen shows. Then continue the
       game or start a new one.
    6. Quick menu (hold Minus, press Plus) → Quit to launcher. The screen is black for up to 15 s, then the launcher
       returns.
    7. Exit from the launcher. The console returns to hbmenu.
  - **What Claude reads:**
    - `launcher.log`: borealis' `switch: ...` lines and any deko3d error;
    - `nx.log`:
      - `nx: launcher: borealis up (WxH)` at start (1280x720 handheld), and borealis' own `switch:` resolution
        lines after each dock change;
      - the focus timeline across the HOME visit;
      - `nx: launcher: Play` and the nextload line, then the `--play` start;
      - `nx: launcher exit: focus handling mode SuspendHomeSleep ...`;
      - `nx: heap total ... (newlib mallinfo)`, the launcher's idle heap;
      - no new `logs/crash.txt`;
    - the card's `game/FFNx.toml` after Play: `renderer_backend = 1` and `ff7_fps_limiter = 3`.
- [ ] **Step 7: Commit** the files above with "nx: the borealis launcher on Switch 1 (deko3d, no SDL3); the Switch 1
  game NRO builds it by default (Q-S1-5 queued)".

### Task 4: Quick Launch (#118)

**Files:**
- Modify: `src/nx/nx_launcher.h`, `src/nx/nx_main.c` (the cold-start seam)
- Modify: `src/launcher/core/settings.cpp` (key `quick_launch`), `src/launcher/core/settings_rows.cpp` (its row),
  `src/launcher/core/play.hpp/.cpp` (`quick_launch_now`)
- Modify: `src/launcher/nx_launcher_brls.cpp` (after the first frame: read B, decide, Play)
- Modify: `docs/UPSTREAM_SYNC.md` (`6218a39`'s #118 row: deferred → ported, with this commit)
- Test: `tests/launcher/test_play.cpp`, `tests/launcher/test_settings.cpp`

**Interfaces:**
- Produces:

```c
/* nx_launcher.h: 1 when this start came from hbmenu (no argument: nx_start_target == NX_NEXT_NONE), 0 for --launcher.
 * nx_main.c sets it before nx_launcher_run from a file-scope `static int` (constant-initialised). */
int nx_launcher_cold_start(void);
```

```cpp
namespace ff7l::Play {
// #118: Play at once when Quick Launch is on, this start came from hbmenu, and the last game run ended cleanly
// (2026-12-19: was "and B is not held"; the hold-B gesture was dropped, commit c648ead).
bool quick_launch_now(const LauncherSettings &s, bool cold_start, bool last_run_unclean);
}
```

- The settings table entry: `{"quick_launch", 'b', 0, "", "LauncherActivity.java (upstream 6218a39, #118)"}`.
- The row goes in the "Start" section, after `quickboot`. Title `Quick Launch`. Detail (exact): `Opening ff7-recomp-nx
  from the homebrew menu starts the game straight away. Quit to launcher brings you back here without starting it
  again. If the game didn't close properly last time, the launcher stays open instead.` (2026-12-19: was "Hold B while it
  opens to stay in the launcher.")
- **The host.** About 1 s after the first frame (`brls::delay(1000, ...)`), it:
  1. (2026-12-19: the B read is dropped, Horizon does not report a button already held at start; it reads "the last
     game run ended uncleanly" from nx_log_init's marker check instead);
  2. logs `nx: launcher: Quick Launch: Play (a start from the homebrew menu)`, `... skipped: the last game run did not
     end cleanly (...)` (with a toast) or `... not this start (back from the game)` (only when the setting is on);
  3. on Play, calls the same Play path as the Play button, so the missing-file check still applies.

- [ ] **Step 1: Write the failing tests.**
  - `TEST(quick_launch_rules)`: with the setting on, Play happens only when the start is cold and the last run
    was clean (2026-12-19: was "B is not held"). Every other pair gives no Play, and so does a setting that is off.
    The pairs are (cold, last run unclean):
    `(true, false)` → true; `(true, true)` → false; `(false, false)` → false; setting off with `(true, false)` → false.
  - `TEST(quick_launch_row)` (`test_play.cpp`): `settings_row("quick_launch")` is a toggle in "Start", right after
    `quickboot`, with the exact detail.
  - `test_settings.cpp`: the default of `quick_launch` is false.
- [ ] **Step 2: Run them.** `bash tools/test_launcher.sh`. Expected: FAIL.
- [ ] **Step 3: Implement** the seam, the setting, the row, `quick_launch_now` and the host's hook.
  - Nothing goes near the exit path: the hook runs from the main loop, before any Play, with no new atexit handler.
- [ ] **Step 4: Run the tests.** `bash tools/test_launcher.sh`. Expected: PASS.
- [ ] **Step 5: Build both consoles.** `bash tools/nx/build_switch1.sh --game`, `bash tools/nx/build_switch2.sh --game`
  and `bash tools/nx_check.sh --fast`. Expected: all pass, including `test_exit_path_guard.py` and
  `test_launcher_no_libapplet.py` in each build.
- [ ] **Step 6: Commit** the files above with "nx: Quick Launch (#118): a start from hbmenu plays at once; a return from
  the game keeps the launcher" (2026-12-19: the message said "B held, or"; hold-B was dropped, c648ead; the failsafe is
  "the last run ended uncleanly", with a toast).

### Task 5: The display rate for catch-up (M4b-R35), and the dead battle-menu code

**Files:**
- Modify: `src/nx/nx_display.c`, `src/nx/nx_display.h` (pure)
- Modify: `src/nx/nx_platform.c`:
  - `frame_rate_step` sets `ff7r_display_hz = nx_display_hz(g_fr_max)` after a successful request (Switch 2);
  - `nx_display_withdraw_120hz` sets it to 60;
  - the first frame step sets it to 60 on Switch 1.
- Modify: `src/ffnx_port/battle_menu.cpp` (remove `move_only` and its two readers at `:307` and `:333`; D8)
- Modify: `docs/UPSTREAM_SYNC.md` (the `6218a39` `battle_menu.cpp` last-hunk row notes the remnant's removal),
  `docs/NX_NOTES.md` ("Open items for M5 and M6": the four S1b items marked done or moved)
- Test: `tests/nx/test_nx_pure.c`

**Interfaces:**
- Produces: `float nx_display_hz(int fr_max);`, which returns 120.0f for 120 and 60.0f for anything else, 0 (unknown)
  included.
- `ff7r_display_hz` is written and read on the game thread only. The exit-time write runs after the game thread has
  ended, as `g_fr_max`'s does.

- [ ] **Step 1: Write the failing test.** `test_display_hz`: `nx_display_hz(120) == 120.0f`, `nx_display_hz(60) ==
  60.0f`, `nx_display_hz(0) == 60.0f`.
- [ ] **Step 2: Run it.** `bash tools/test_nx_pure.sh`. Expected: compile FAIL.
- [ ] **Step 3: Implement** both changes. The `nx_platform.c` change logs `nx: display rate N Hz for catch-up` once per
  change.
- [ ] **Step 4: Run the tests.** `bash tools/test_nx_pure.sh`. Expected: PASS.
- [ ] **Step 5: Build both consoles.** `bash tools/nx/build_switch1.sh --game`, `bash tools/nx/build_switch2.sh --game`
  (this compiles `battle_menu.cpp` in FFNx) and `bash tools/nx_check.sh --fast`. Expected: all pass.
- [ ] **Step 6: Note the Switch 2 behaviour change.** At 120 FPS, catch-up now banks owed time at 120 Hz in place of
  60. Task 8's Switch 2 regression list must name it: "120 FPS with catch-up on: a field walk, the counter near 120,
  no stuck skipping", and "docked in 120 FPS mode with catch-up on: no stuck skipping".
- [ ] **Step 7: Commit** the files above with "nx: catch-up knows the display rate (60, or 120 when Switch 2's request
  holds); the dead battle-menu move_only code goes".

### Task 6: The Switch 1 kit

**Files:**
- Modify: `builder/ff7nx/kitformat.py`:
  - `CONSOLE = "CONSOLE"`;
  - `ZIP_NAME = "kit-{console}-{version}.zip"`;
  - `def zip_name(console: str, version: str) -> str`;
  - the doc's layout gains `CONSOLE`.
- Modify: `tools/nx/make_kit.py`:
  - `make_kit(..., console="switch2")`, plus `--console switch1|switch2`;
  - the per-console table `KIT_CONSOLES`;
  - writes `CONSOLE`;
  - the `sd/shaders` set comes from `consoles.get(console).shader_tag`;
  - the FFmpeg dir is `build/ffmpeg-<console>`.
- Modify: `tools/nx/make_runtime_block.py` (`make_block(..., console)`: the expected script is
  `$DEVKITPRO/libnx/switch.ld` on switch1 and `libounce/switch.ld` on switch2; `SCRIPT_CHANGES` apply to both, since
  the two scripts are identical today)
- Modify: `tools/nx/kit_gate.py` (the console checks below; `gate(..., objdump=None)`)
- Modify: `tools/nx/build_kit.sh` (`--console switch1|switch2`, default switch2)
  - switch1 uses `$DEVKITPRO/cmake/Switch.cmake`, `build/nx1-kit`, `-DFF7_BGFX_RENDERERS=nx-gles`, and the target
    list without `SDL3-static`.
  - It passes `--console` to `make_kit.py` and needs `build/ffmpeg-<console>`.
- Create: `tools/release/licenses/kit/{libnx,mesa,libdrm,deko3d}/...`
  - These are the upstream licence texts of libnx 4.12.0, Mesa 20.1 (switch-mesa), libdrm (`drm_nouveau`) and deko3d
    0.5.0.
  - The implementer fetches each from the upstream repository at that version and records the URL in the notices.
  - Don't guess a licence: copy the file the project ships.
- Modify: `tools/release/THIRD-PARTY-NOTICES.md`
  - Split "The engine kit" into common, "Switch 2 kit only" (libounce, OunceVK, SDL3, nanovg-vulkan) and "Switch 1
    kit only" (libnx, Mesa, libdrm_nouveau, deko3d).
  - FFmpeg gets both builds (ledger M6), with the relinking steps per console:
    `build_ffmpeg_nx.sh --switch1|--switch2` and `build_kit.sh --console ...`.
- Modify: `tools/nx_check.sh` (`--full`: `kit_switch1` after `kit`)
- Test: `tests/nx/test_make_kit.py`, `tests/nx/test_kit_gate.py`, `tests/nx/test_runtime_block.py`,
  `tests/release/test_make_package.py` (`test_notices_list_every_kit_license` covers both consoles' lists)

**Interfaces:**
- Consumes: `consoles.get(c)` (Task 1). The Switch 1 game build with borealis on deko3d (Task 3).
- Produces:
  - `build/kit/kit-switch1-<V>.zip` and `build/kit/kit-switch2-<V>.zip`.
  - Each kit's `CONSOLE` file holds `switch1\n` or `switch2\n`.
  - Everything else is kit format 2 as today.
  - The per-console table `KIT_CONSOLES[c]` has these fields:

| field | switch2 (today's values) | switch1 |
|---|---|---|
| `syslib` | `libounce` | `libnx` (`-specs=@DEVKITPRO@/libnx/switch.specs`) |
| `pins` | today's `LINKED_PINS` | `z`, `minizip`, `curl` as today; `deko3d`: `libnx/lib/libdeko3d.a`; `EGL`, `GLESv2`, `glapi`, `drm_nouveau`: `portlibs/switch/lib/lib<name>.a` |
| `required_brls` | today's | today's without `libSDL3.a` |
| `licences` | today's `KIT_LICENSES` | common + libnx, mesa, libdrm, deko3d; without libounce, ouncevk, sdl3, nanovg-vulkan |

- **`kit_gate.gate` gains these console checks** (each a `REFUSED <file>: <why>` line):
  - `CONSOLE` is missing or not `switch1`/`switch2`.
  - **switch1 `compile.args`:** they must hold `-mtune=cortex-a57` and `-march=armv8-a+crc+crypto`, and none of
    `a78c`, `armv8.[1-9]`, `armv9`, `+lse` or `+rcpc`.
  - **switch2 `compile.args`:** they must hold `-mcpu=cortex-a78c`.
  - `sd/shaders/` holds at least one shader, and only shaders with the console's tag.
  - **switch1 `link/runtime.o`:** the A57 scan, with `objdump` (default devkitA64's), must find 0.

- [ ] **Step 1: Write the failing tests.**
  - `test_make_kit.py`:
    - `test_switch1_kit_layout`: with the existing fake-build fixtures and `console="switch1"`, the kit is named
      `kit-switch1-<V>.zip`, holds `CONSOLE` = `switch1`, and its `sd/shaders` holds only `*.gles.*`.
    - `test_switch1_pins`: a link line naming `-lEGL -lGLESv2 -lglapi -ldrm_nouveau -ldeko3d` passes. One resolving
      `-lEGL` elsewhere is refused.
    - `test_switch1_without_sdl3`: `required_brls` accepts a link with no `libSDL3.a`.
    - Today's tests keep passing with the default `console="switch2"`.
  - `test_kit_gate.py`:
    - `test_gate_refuses_a78c_in_switch1`;
    - `test_gate_refuses_wrong_shader_set`;
    - `test_gate_refuses_missing_console`;
    - `test_gate_refuses_lse_in_switch1_runtime`: a stand-in `objdump` script prints one `ldaddal` line.
  - `test_runtime_block.py`: `test_script_path_per_console`. switch1 accepts `<dkp>/libnx/switch.ld` and refuses
    libounce's. If `$DEVKITPRO/libnx/switch.ld` exists, applying `SCRIPT_CHANGES` to it succeeds.
- [ ] **Step 2: Run them.** `"$PY" -m pytest tests/nx/test_make_kit.py tests/nx/test_kit_gate.py
  tests/nx/test_runtime_block.py tests/release/test_make_package.py -v`. Expected: the new tests FAIL.
- [ ] **Step 3: Implement** the table, the `CONSOLE` file, the gate checks, `build_kit.sh --console` and the licence
  texts and notices.
- [ ] **Step 4: Run the tests.** Same command. Expected: PASS.
- [ ] **Step 5: Build both kits** (heavy; one at a time).
  1. `bash tools/build_ffmpeg_nx.sh --switch1`, if `build/ffmpeg-switch1` is missing.
  2. `bash tools/nx/build_kit.sh --console switch1 --allow-dirty`. Expected: `gate: PASS` and
     `kit: build/kit/kit-switch1-<V>.zip`.
  3. `bash tools/nx/build_kit.sh --allow-dirty`. Expected: `gate: PASS` and `kit-switch2-<V>.zip`.
- [ ] **Step 6: Check Switch 2.** `bash tools/nx/build_switch2.sh --game` and `bash tools/nx_check.sh --fast`. Expected:
  pass.
- [ ] **Step 7: Commit** the files above with "nx: the Switch 1 kit (kit-switch1-<V>.zip: libnx, A57 compile.args,
  the OpenGL ES shaders, deko3d and Mesa pinned); kits name their console; the gate checks both".

### Task 7: The builder picks the console

**Files:**
- Modify: `builder/ff7nx/kit.py` (`Kit.console`: the `CONSOLE` file, else `"switch2"`; the no-kit message names
  `kit-<console>-<VERSION>.zip`)
- Modify: `builder/ff7nx/frozen.py` (`default_kit(app_dir, console)`, `no_kit_message(app_dir, console)`; the glob
  is `kit-<console>-*.zip`)
- Modify: `builder/ff7nx_build.py`:
  - `--console switch1|switch2`, under rule D2, with exit 3 on a mismatch;
  - `stage_sd(console=kit.console)`;
  - the `kit:` log line names the console;
  - the doc names both consoles.
- Modify: `builder/ff7nx/stage.py` (`.staged` gains `console: <key>`)
- Modify: `builder/ff7nx/guided.py`:
  - the console question first;
  - `last.json`'s `"console"`;
  - console names in every message;
  - per-console `out`/`work` (D2).
- Modify: `builder/ff7nx/ftp.py` (the module doc says "the console", not "the Switch 2")
- Modify: `builder/ff7nx/selftest.py` (the kit is found by the same rule; it reports the console)
- Modify: `tools/nx/builder_e2e.sh` (`--console switch1|switch2`, default switch2: the newest
  `build/kit/kit-<console>-*.zip`, `build/builder-e2e-<console>/`)
- Modify: `tools/nx_check.sh` (`--full`: `builder_e2e_switch1` after `kit_switch1`)
- Modify: `docs/NX_CONSOLE_QUEUE.md` (the header's builder command names `--console` and `build/q-switch1`)
- Test: `tests/builder/test_cli.py`, `test_kit.py`, `test_frozen.py`, `test_guided.py`, `test_stage.py`

**Interfaces:**
- Consumes: `kitformat.CONSOLE`, `zip_name` (Task 6); `consoles.get` (Task 1).
- Produces:
  - **CLI:** `ff7nx_build.py --console switch1|switch2`. Rule D2. The refusal is one line, exit 3:
    `kit: this kit is for the Switch 2 (kit-switch2-<V>.zip), but the build is for the Switch 1: use
    kit-switch1-<VERSION>.zip, or --console switch2`.
  - **The guided start's console question** (before the FF7 folder):
    - `say("Which console are these files for?")`;
    - `say("  1: Nintendo Switch (the original, Lite or OLED)")`;
    - `say("  2: Nintendo Switch 2")`;
    - `ask("Type 1 or 2: ")`.

    If an old `last.json` was declined, Enter picks last time's console, and the prompt says so.
  - **`last.json`:** gains `"console"`. A file without it loads as `switch2`.
  - **`_describe`** puts `Console: Switch 1|Switch 2` first.
  - **Messages:** every "Switch 2" in `guided.py` becomes `consoles.get(c).title`, in the intro, the FTP hint, the
    target menu, the describe line and `closing`.
  - **Guided folders:** `out`/`work` for switch2; `out-switch1`/`work-switch1` for switch1.

- [ ] **Step 1: Write the failing tests.**
  - `test_cli.py`:
    - `test_console_from_kit`: a fake switch1 kit with no `--console` stages `*.gles.*`;
    - `test_console_mismatch_refused`: `--console switch1` with a switch2 kit exits 3, prints the exact line, and
      writes nothing under `--out` but `builder.log`;
    - `test_old_kit_is_switch2`: a kit without `CONSOLE` builds as Switch 2.
  - `test_frozen.py`: `test_default_kit_per_console`. A package `kit/` holding both kits returns the console's kit.
    One holding only the other console's kit returns None, and the message names `kit-switch1-*.zip`.
  - `test_guided.py`:
    - `test_guided_asks_console_first`: the answers `1`, Enter, `2`, `<ftp>`, Enter give argv with `--console
      switch1`, `--out <dd>/out-switch1` and `--work <dd>/work-switch1`. Every `say` line that names a console says
      "Switch 1".
    - `test_guided_old_last_json_is_switch2`: a `last.json` without `console` is offered, its first line is
      `Console: Switch 2`, and accepting it gives `--console switch2` with `out`/`work`.
    - `test_closing_names_console`.
  - `test_stage.py`: `test_staged_marker_names_console`.
- [ ] **Step 2: Run them.** `"$PY" -m pytest tests/builder -v -k "console or guided or default_kit or staged_marker"`.
  Expected: FAIL.
- [ ] **Step 3: Implement** the interfaces above.
- [ ] **Step 4: Run the tests.** `"$PY" -m pytest tests/builder tests/nx -q`. Expected: PASS.
- [ ] **Step 5: The builder end to end, Switch 1** (heavy: a full guest compile; run it alone).
  `bash tools/nx/builder_e2e.sh --console switch1`. Expected:
  - every `[e2e]` step passes: the lift equals `generated/recomp`, `-g` changes no instructions, run 2 reuses
    everything with the same `.text sha256`, and the NRO holds the romfs;
  - the exit-path ELF check passes on the builder-linked ELF;
  - the A57 scan of that ELF prints 0.
- [ ] **Step 6: Check.** `bash tools/nx_check.sh --fast`. Expected: pass. No shared C code changed, so no Switch 2 link
  is needed.
- [ ] **Step 7: Commit** the files above with "nx: the builder picks the console (--console, the kit's CONSOLE, the
  guided start's question, remembered); per-console guided folders".

### Task 8: The release carries both kits

**Files:**
- Modify: `tools/release/make_package.py`
  - `--kit` is given twice (`action="append"`), one kit per console, each named `kit-<console>-<V>.zip` with VERSION
    V.
  - The package holds `kit/kit-switch1-<V>.zip` and `kit/kit-switch2-<V>.zip`.
  - Both are scanned as the one kit is today.
- Modify: `.github/workflows/release.yml`:
  - **`draft` job:** checks that both kits are on the draft, with VERSION `V`.
  - **Package jobs:** download both kits and pass both `--kit`s. They run the package's self-test with `--console
    switch1` and again with `--console switch2`.
  - **`checksums` job:** five assets ("the two kits and three packages"); the step's name says five.
  - The header comment names both kits.
- Modify: `docs/RELEASING.md`:
  - **Builds:** build both kits at the tag (`build_kit.sh --release` and `build_kit.sh --console switch1 --release`)
    and upload both.
  - **Version:** the first Switch 1 release is 0.2.0 (D6).
  - **"Both consoles before publishing":**
    - Q-S1-G1 passed (the gate before the rebase);
    - after the rebase, a Switch 2 regression card from the same kit build, with Zak's short pass (spec §6.7): boot,
      a battle, a save state, the launcher, and Task 5's 120 FPS catch-up checks (handheld: a field walk, the counter near 120, no stuck
      skipping; docked in 120 FPS mode with catch-up on: no stuck skipping);
    - the Switch 1 exit test (spec §7), from a clean SD with the release-style package, guided start on Switch 1
      over FTP: all eight steps, with step 3 at the target Zak set at the checkpoint, and step 7's 30-minute soak.
- Modify: `README.md`:
  - What you need: either console. Switch 1: any model that runs homebrew with hbmenu, in title takeover.
  - Install: the guided start asks which console.
  - Play: hold R on a game, on both consoles.
  - Known issues per console. Switch 1: no 120 FPS; the Switch 1 has less memory, and a mod that runs out of it ends
    the game with an error message. Task 10 adds the measured frame-rate note and the heavy-mod results.
  - Roadmap: item 1 done.
  - "Switch 1 is not supported yet" goes.
- Test: `tests/release/test_make_package.py`, `tests/release/test_release_workflow.py` (new, text checks of the
  YAML)

**Interfaces:**
- Consumes: `kitformat.zip_name` (Task 6); `--console` and `--self-test` (Task 7).
- Produces: `make_package.py --os ... --kit kit-switch1-V.zip --kit kit-switch2-V.zip --version V ...`.
  - One `--kit`, two of one console, or a third is refused with a line naming what is missing or extra.

- [ ] **Step 1: Write the failing tests.**
  - `test_make_package.py`:
    - `test_package_carries_both_kits`: the layout holds both names;
    - `test_package_refuses_one_kit`;
    - `test_package_refuses_two_of_one_console`;
    - `test_package_refuses_another_versions_kit` (extended): either kit at the wrong VERSION is refused;
    - the existing layout tests updated to pass two kits.
  - `test_release_workflow.py`:
    - the file holds `kit-switch1-$V.zip` and `kit-switch2-$V.zip` in the draft job's check;
    - each package job's `make_package.py` line has two `--kit`;
    - the checksums job's count test is `-eq 5`;
    - a `--self-test --console switch1` line exists.
- [ ] **Step 2: Run them.** `"$PY" -m pytest tests/release -v`. Expected: FAIL.
- [ ] **Step 3: Implement** `make_package.py`, `release.yml`, `RELEASING.md` and the README.
- [ ] **Step 4: Run the tests.** `"$PY" -m pytest tests/release -v`, including `test_public_scan.py`. Expected: PASS.
- [ ] **Step 5: Check.** `bash tools/nx_check.sh --fast`. Expected: pass.
- [ ] **Step 6: Commit** the files above with "release: each package carries both kits; the workflow checks both;
  README and RELEASING for Switch 1 (0.2.0)".

### Task 9: The Switch 1 parity pass and the heavy-mod measurement (Q-S1-6)

**Files:**
- Modify: `docs/NX_CONSOLE_QUEUE.md` (Q-S1-6)

**Interfaces:**
- Consumes: the Switch 1 kit (Task 6) and the builder's `--console` (Task 7).
  - It runs after Q-S1-5 has passed. If Q-S1-5 found problems, fix them first, each as its own commit with its own
    review.
  - The heavy mods come from Zak's own library. The queue entry names them only as "Echo-S" and "a second heavy
    texture pack (Zak's choice)", with no download link or path.
- Produces: the logs Task 10 reads (D3).

- [ ] **Step 1: Build the card** (heavy: run it alone; the fixed `--out` keeps the cache).
  - Build: `"$PY" builder/ff7nx_build.py --console switch1 --kit build/kit/kit-switch1-<V>.zip --ff7 "$FF7_INSTALL" --out
    build/q-switch1`. Expected: exit 0, and `stage: ... for switch1`.
  - Push when FTP is up: `"$PY" builder/ff7nx_build.py --push-only --out build/q-switch1 --ftp "$FF7NX_CONSOLE"`.
  - Before the run, move `logs/nx.log`, `logs/ff7.log` and `logs/launcher.log` aside on the card. Do it again between
    the parts that the entry marks "new logs", so each run's peak is its own.
- [ ] **Step 2: Write Q-S1-6.** The steps are below. Each says what the screen shows and when docking or HOME is
  safe.
  - **Before the run (Zak, on the PC):** copy Echo-S and the second heavy texture pack from your library into the
    card's `/ff7-recomp-nx/mods/` folder, as each mod's archive or folder. The launcher's Mods tab lists what is there.
  - **Part A, the launcher:**
    1. Hold R on the donor title and start "FF7 Recomp NX". The screen is black for up to 15 s, then the launcher
       shows. Press nothing while it is black.
    2. **Get mods:** install a small data mod from the catalog. While it downloads, the page shows its progress;
       docking and HOME are safe then. In Mods, enable only that mod for now.
    3. **Settings:**
       - turn on "Show the frame-rate counter";
       - set Rumble to Strong;
       - set Start → Quick Launch on;
       - confirm again that there is no 120 FPS row.
    4. Press Play. The screen is black for up to 2 minutes (the shaders compile on the first start): press nothing,
       and don't dock or press HOME until the title shows.
  - **Part B, the game.** Docking and HOME are safe once you are walking in the field.
    1. Load a save or start a new game. Walk a field for 2 minutes.
    2. Fight a battle and feel the rumble.
    3. Watch a movie: the reactor bombing, or any FMV.
    4. **Focus park:** with music playing in the field, press HOME, wait 10 s, and come back. The music resumes.
    5. **Save state:** Quick menu → Save state, then Load state. Quit to launcher. Black screen, then the launcher.
    6. From the launcher: Play, then Continue. Load the save state again. Quick menu → Quit to hbmenu.
  - **Part C, Quick Launch:**
    1. Start "FF7 Recomp NX" from hbmenu (hold R on the donor title). The launcher may flash for a moment, then the
       game starts by itself.
    2. Quit to launcher: the launcher stays.
    3. (2026-12-19: holding B dropped, it cannot work.) After a crashed game run, the next start from hbmenu keeps the
       launcher up. Turn Quick Launch off, and Exit.
  - **Part D, applet mode** (M2-R29):
    1. From the HOME menu, open the Album. hbmenu opens; start "FF7 Recomp NX".
    2. A text screen says `Launch ff7-recomp-nx by holding R while starting a game (title takeover). Applet mode does
       not have enough memory.` Press A: back to hbmenu. Press HOME to close the Album.
  - **Part E, heavy mod 1: Echo-S** (new logs).
    1. Start "FF7 Recomp NX" (hold R on the donor title). In Mods, enable Echo-S alone and turn the catalog mod off.
    2. Press Play. The first start with a new mod set takes longer, up to 3 minutes of black screen while the mod's
       files are read: press nothing, and don't dock or press HOME until the title shows.
    3. Load a save that is in a field with voiced scenes, or start a new game and play to the first voiced scene.
       Play for 10 minutes: a field walk, two scene changes, a battle and a movie. Stay in handheld for the first 5
       minutes, then dock for the last 5. Docking is safe once you are walking in the field, not during a black
       screen.
    4. If the game stops with an error message, note the message and press A. The launcher comes back; that is a
       result, not a failure of the pass. Otherwise, Quick menu → Quit to launcher.
  - **Part F, heavy mod 2: the second heavy texture pack (Zak's choice)** (new logs).
    1. In Mods, turn Echo-S off and enable the second pack alone. Press Play. The black screen can last up to 3
       minutes: press nothing, and don't dock or press HOME until the title shows.
    2. Play the same 10 minutes as in Part E (handheld first, then docked), choosing fields and a battle the pack
       retextures.
    3. Then enable both heavy mods together, Play, and walk one field for 2 minutes. Same black-screen rule.
    4. As in Part E, an error message is a result: note it and press A. Otherwise, Quick menu → Quit to hbmenu.
  - **What Claude reads:**
    - `launcher.log` and `nx.log`'s launcher lines;
    - the Quick Launch lines: Play, `skipped: the last game run did not end cleanly` (2026-12-19: was `skipped: B held`)
      and `not this start`;
    - `focus park #1` and `focus resume #1`, or the loop-gap line if the OS suspended the process outright (both
      are a pass if the music resumes; the log records which);
    - the movie's `[ffnx]` FFmpeg lines;
    - the rumble lines;
    - `[quickmenu] save state` and both loads;
    - the clean exits;
    - the applet-mode `nx: launch check: applet type N` line and the refusal;
    - for each run (Parts B, E, F and F's combined run), the memory headroom:
      - the lowest `free` in the ten-second `nx: heap total N MB, free N MB (newlib mallinfo)` lines, the heap peak;
      - `nx: guest window blocks (before release)` and `nx: guest window before release: process memory used`,
        the guest window's peak (it only grows);
      - any GPU or texture memory line FFNx or bgfx logs. None is known on Switch 1 today; if there is none, say so;
      - any out-of-memory line, with the budget it names;
    - the frame-rate counter's readings and any long-frame lines, docked and handheld;
    - no new `logs/crash.txt`.
- [ ] **Step 3: Commit** `docs/NX_CONSOLE_QUEUE.md` with "docs: Q-S1-6, the Switch 1 parity pass (launcher, mods, save
  states, Quick Launch, focus park, applet mode) and the heavy-mod memory measurement".

### Task 10: The console results in (waits for Q-S1-6 and S1a's checkpoint)

**Files:**
- Modify: `src/launcher/core/console.hpp` (`FF7L_SWITCH1_SCALE_CAP`, only if the checkpoint changed `stage.py`)
- Modify: `docs/NX_NOTES.md` ("Switch 1 (S1b)": Q-S1-5's and Q-S1-6's results, the heavy-mod table), `README.md`
  (Switch 1's frame-rate note and the heavy-mod results, from the rulings)

**Interfaces:**
- **Inputs:**
  - Q-S1-6's logs (Task 9): per run, the heap's lowest free, the guest window's peak, any GPU or texture figures,
    and any out-of-memory line;
  - the unmodded run's figures, from Part B (or Q-S1-3 or Q-S1-4);
  - the checkpoint's Switch 1 scale and target (S1a Task 7's §10 entry).

  This task invents none of them, and it decides nothing about a mod warning (D3).

- [ ] **Step 1: Write the heavy-mod table** in `NX_NOTES.md`. It has one row per run: unmodded, Echo-S, the second
  pack, and both. Each row gives the heap's lowest free, the guest window's peak, the GPU and texture figures (or
  "not logged"), whether it ran out of memory, and the frame rate seen.
  - **If every heavy run fit:** write "the run-time rail is the only guard (spec §6.6)".
  - **If any didn't:** write "follow-up: a launcher warning built on these numbers (outside S1b)" and list it under
    NX_NOTES' open items. Write no warning code.
- [ ] **Step 2: Apply the scale cap, if it changed.**
  - Do this only if S1a's Task 7 changed `FFNX_OVERRIDES_SWITCH1["internal_resolution_scale"]`: set
    `FF7L_SWITCH1_SCALE_CAP` to the same value.
  - Run `"$PY" -m pytest tests/launcher/test_console_traits.py` and `bash tools/test_launcher.sh`. Expected: PASS
    (before the change, `test_switch1_scale_cap_matches_staging` fails).
  - With no change, skip the step and say so in the ledger.
- [ ] **Step 3: Write the README's Switch 1 notes:** the frame rate as Zak ruled it at the checkpoint, and one line on
  heavy mods from Step 1's result.
- [ ] **Step 4: Check.** If Step 2 changed code, run `bash tools/nx/build_switch1.sh --game`. Always run
  `bash tools/nx_check.sh --fast`. Expected: pass.
- [ ] **Step 5: Commit** the files above with "docs: S1b's Switch 1 console results (the parity passes, heavy-mod
  memory headroom)".
