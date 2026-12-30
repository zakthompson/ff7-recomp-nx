#!/usr/bin/env bash
# The regression entry point for the Switch fork (docs/NX_NOTES.md "Testing"). Runs every check
# of a tier, never stops at the first failure, prints a pass/fail table, exits 1 if any failed.
# usage: bash tools/nx_check.sh [--fast | --full]
#   --fast (default)  the guest-cast lint (must report 0 findings), pytest tests/lint tests/nx tests/builder tests/release
#                     tests/launcher, tests/builder/gui (the builder's window, without a screen, in the venv of
#                     tools/nx/gui_venv.sh; SKIPPED without it), tools/test_guest_mem.sh, tools/test_nx_pure.sh, tools/test_launcher.sh (the launcher core's Mac
#                     harness, ASan/UBSan), tools/test_audio_mix.sh (the null output's two
#                     mix sources, f32->s16), tools/test_trail.sh (FF7_TRAIL's slots and file), tools/test_ffnx_abi.sh, tools/run_pcrecomp_selftests.sh, tools/test_mods.sh,
#                     tests/nx/test_setup_guard.sh (setup.sh's unexported-work guard, scratch repos),
#                     tests/nx/test_launcher_xml.sh (the launcher's XML names against the romfs's sources),
#                     tools/ffnx_cast_census.sh (FFNx's casts at or under config/ffnx_cast_baseline.txt),
#                     build_headless_mac_ffnx: tools/build_headless_mac.sh --ffnx (only what changed is compiled again), so that
#                     the steps below run on this tree's sources and never on an older build; when it fails they do not run:
#                     sdl_names: tests/nx/test_sdl_names.sh (M4b-R3: the FFNx headless build's libffnx.a defines and
#                     references no SDL_* symbol),
#                     m3_field: tools/run_headless_mac.sh --ffnx --m3 field (needs game/, build/shaders),
#                     world_native: the headless build's ff7_world_native_test (the native world map terrain against the lift),
#                     field_native: its ff7_field_native_test (the native field tiles against the lift, on the install's own fields),
#                     matrix_native: its ff7_matrix_native_test (the engine's native matrix functions against the lift),
#                     time_cycle: tools/run_headless_mac.sh --ffnx --time-cycle (FFNx's day/night clock reads its addresses as guest VAs),
#                     movie_skip: tests/movie_skip/movie_skip_test.py on game/data/field/flevel.lgp (upstream 2.0.13, #107)
#   --full            fast, then the shaders (tools/compile_shaders.sh into build/shaders, after
#                     tools/build_shaderc.sh when shaderc is not built yet, then tests/nx/test_shaders.sh: the
#                     game NRO's stage step and the FFNx runs read them), tools/build_headless_mac.sh,
#                     tools/run_headless_mac.sh --all-bases, savestate_files: that build's ff7_savestate_files_test (save
#                     states with a mod's file open), tools/interp_difftest.sh 6000 4,
#                     tools/nx/build_switch2.sh --core,
#                     tools/nx/build_switch2.sh --bringup (the bring-up NRO: bgfx Vulkan on OunceVK),
#                     tools/nx/build_switch2.sh --game (the game NRO), tools/nx/build_switch1.sh --core (the Switch 1
#                     core on libnx) and tests/nx/test_console_flags.sh (its compile lines carry the A57's flags and no
#                     Switch 2 one), FFmpeg for libnx (tools/build_ffmpeg_nx.sh --switch1 when build/ffmpeg-switch1 is
#                     missing) and its flags (test_console_flags.sh --ffmpeg switch1), tools/nx/build_switch1.sh --game
#                     (the Switch 1 game NRO, the borealis launcher on deko3d), the engine kit (tools/nx/build_kit.sh
#                     --allow-dirty: nx_check may run on a tree with uncommitted work, so the kit may be -dirty; logged),
#                     the Switch 1 kit (build_kit.sh --console switch1 --allow-dirty: libnx, the A57's compile.args,
#                     the OpenGL ES shaders, deko3d; its gate scans runtime.o for ARMv8.1+ instructions),
#                     the builder end to end (tools/nx/builder_e2e.sh: the kit's newest zip, the real FF7 install at
#                     $FF7_INSTALL, a full guest compile, twice), then on the Switch 1 kit (builder_e2e.sh --console
#                     switch1: build/builder-e2e-switch1, the A57 scan of the ELF),
#                     tools/run_headless_mac.sh --ffnx --all-bases (boot to the title through FFNx), and the save-state
#                     scripts: tools/run_headless_mac.sh --m3 savestate and --m3 savestate_resume (M3 Task 6) and
#                     --m3 savestate_lang (M4b-R45: states from the other language refused, both ways) and savestate_mod (a
#                     state from before a mod), the scripts of single things in the first field: --m3 quickmenu, boosters,
#                     hotkeys, getdir and movie_disc, then
#                     tools/build_headless_mac.sh --ffmpeg and the FFmpeg movie scripts (--ffmpeg --m3 savestate_movie
#                     and movie_quit, movie_speed: a story movie at 2x and 3x loses no picture, movie_files: a movie at "sdmc:/..." opens and plays, and movie_damaged: one that cannot be
#                     opened costs only itself; SKIPPED with the reason when build/ffmpeg-mac is missing), then the world map scripts
#                     --m3 worldmap, worldmap_return, worldmap_battle, worldmap_clock, worldmap_camera, worldmap_camera_setting and
#                     worldmap_auto on the save FF7_WORLDMAP_SAVE names (its slot 1 starts on the world map), worldmap_battle twice
#                     more for FF7_BATTLE_RES (tools/nx/check_battle_res.py --long: in the hand, and docked in between), and worldmap and
#                     worldmap_return again with the mod profile FF7_WORLDMAP_PROFILE names
#                     (a mod with an external world mesh: the only runs over the kept, joined and culled mesh). No save and no
#                     mod is in this repository: without them the steps are SKIPPED, with the reason. Give both in the
#                     environment; a profile set in tools/env.local.sh is refused (every script reads that file again: the stock
#                     runs would get the mod)
# A SKIPPED step is no failure, but it is not counted as passed: the last line gives both numbers, and the tests that
# pytest skipped are listed under its step.
# Prerequisites, checked first (missing ones are listed and nothing runs, exit 2): bash, the
# repo venv's python ($FF7_NX_STORE/venv/bin/python3, as $PY from tools/env.sh; not a system
# fallback) with pytest, a running Docker (flat-memory runs in
# gcc:14), cmake + ninja, game/ff7_en.exe, generated/recomp (the in-tree lift, which the headless build compiles and
# builder_e2e compares with: bash tools/lift_local.sh "$FF7_INSTALL"). --full also: devkitPro at $DEVKITPRO (default /opt/devkitpro) with
# devkitA64, libounce (the Switch 2 builds and the kit) and libnx (the Switch 1 core), the FF7 Steam install at
# $FF7_INSTALL (no default: the environment or tools/env.local.sh; builder_e2e builds from it).
# FF7_NX_STORE (the store, whose venv is $PY) has no default either: tools/env.local.sh (copy
# tools/env.local.sh.example) or the environment.
# Each step's output goes to logs/nx_check-<time>/<step>.log; a failed step prints its tail.
if [ -z "${BASH_VERSION:-}" ]; then echo "nx_check.sh: run it with bash (bash tools/nx_check.sh)" >&2; exit 2; fi
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
source "$ROOT/tools/env.sh"
TIER=fast
for a in "$@"; do
  case "$a" in
    --fast) TIER=fast ;;
    --full) TIER=full ;;
    *) echo "usage: $0 [--fast | --full]" >&2; exit 64 ;;
  esac
done

# A mod profile set in tools/env.local.sh would be in the stock world map runs too: every script reads that file again, after
# the steps' env -u. The file is asked, not searched: whatever way it sets it.
if [ "$TIER" = full ] && [ -f "$ROOT/tools/env.local.sh" ] \
   && [ -n "$(env -u FF7_WORLDMAP_PROFILE bash -c '. "$1" >/dev/null 2>&1; printf %s "${FF7_WORLDMAP_PROFILE:-}"' _ "$ROOT/tools/env.local.sh")" ]; then
  echo "[nx_check] tools/env.local.sh sets FF7_WORLDMAP_PROFILE: the stock world map runs would run with the mod. Take the line out and give it in the environment" >&2
  exit 2
fi

# ---- prerequisites ----
missing=()
VENV_PY="${FF7_NX_STORE:-?}/venv/bin/python3"
if [ -z "${FF7_NX_STORE:-}" ]; then
  missing+=("FF7_NX_STORE: not set (set it in tools/env.local.sh: copy tools/env.local.sh.example; or export it)")
elif [ "${PY:-}" != "$VENV_PY" ] || [ ! -x "$VENV_PY" ]; then
  missing+=("python: the repo venv $VENV_PY not found (tools/env.sh set PY=${PY:-<unset>}, a fallback; create the venv)")
fi
[ -n "${PY:-}" ] && [ -x "$PY" ] && ! "$PY" -c 'import pytest' 2>/dev/null && missing+=("pytest: not installed in $PY ($PY -m pip install pytest)")
if ! command -v docker >/dev/null; then missing+=("docker: not on PATH (flat-memory runs need Docker gcc:14)")
elif ! docker info >/dev/null 2>&1; then missing+=("docker: the daemon is not running (start Docker Desktop)"); fi
# cmake + ninja: every tier (the fast tier's ffnx_census configures the FFNx build)
command -v cmake >/dev/null && command -v ninja >/dev/null || missing+=("cmake/ninja: not on PATH (brew install cmake ninja)")
# the FFNx headless build and what its runs read (fast and full)
[ -f "$ROOT/game/ff7_en.exe" ] || missing+=("game/ff7_en.exe: missing (see game/README.md; the m3_field step runs the game)")
[ -f "$ROOT/game/data/field/flevel.lgp" ] || missing+=("game/data/field/flevel.lgp: missing (tools/import_game.py links game/data; the movie_skip step reads it)")
[ -f "$ROOT/build/shaders/FFNx.flat.vk.frag" ] || missing+=("build/shaders: missing (bash tools/compile_shaders.sh; the m3_field step's FFNx run reads it)")
[ -f "$ROOT/generated/recomp/recomp_dispatch.c" ] \
  || missing+=("generated/recomp: no in-tree lift (bash tools/lift_local.sh \"${FF7_INSTALL:-<the FF7 Steam install>}\"; the headless build compiles it)")
if [ "$TIER" = full ]; then
  _dkp="${DEVKITPRO:-/opt/devkitpro}"
  [ -x "$_dkp/devkitA64/bin/aarch64-none-elf-gcc" ] && [ -f "$_dkp/libounce/cmake/Switch2.cmake" ] \
    || missing+=("devkitPro: no devkitA64 + libounce at $_dkp (set DEVKITPRO; the Switch builds and the kit need it)")
  [ -f "$_dkp/cmake/Switch.cmake" ] && [ -f "$_dkp/libnx/lib/libnx.a" ] \
    || missing+=("devkitPro: no libnx at $_dkp (dkp-pacman -S switch-dev; the Switch 1 core needs it)")
  _ff7="${FF7_INSTALL:-}"
  if [ -z "$_ff7" ]; then missing+=("FF7_INSTALL: not set (the FF7 Steam install: tools/env.local.sh or the environment; builder_e2e builds from it)")
  elif [ ! -d "$_ff7" ]; then missing+=("FF7_INSTALL: no FF7 Steam install at $_ff7 (builder_e2e builds from it)"); fi
fi
if [ ${#missing[@]} -ne 0 ]; then
  echo "[nx_check] missing prerequisites ($TIER):" >&2
  printf '  - %s\n' "${missing[@]}" >&2
  exit 2
fi

# logs/ (gitignored) lives on the store volume like build/ (as tools/run_headless_mac.sh).
if [ ! -e "$ROOT/logs" ]; then
  if [ -n "${FF7_NX_STORE:-}" ]; then mkdir -p "$FF7_NX_STORE/logs"; ln -s "$FF7_NX_STORE/logs" "$ROOT/logs"
  else mkdir -p "$ROOT/logs"; fi
fi
LOGS="$ROOT/logs/nx_check-$(date '+%Y%m%d-%H%M%S')"
mkdir -p "$LOGS"
echo "[nx_check] tier $TIER; logs in $LOGS"

NAMES=(); RESULTS=(); TIMES=(); PYTEST_SKIPS=""
# step NAME CMD...: run CMD from the repo root, output to $LOGS/NAME.log; record the result.
step() {
  local name="$1"; shift
  local log="$LOGS/$name.log" t0 rc
  echo "[nx_check] == $name: $*"
  t0=$(date +%s)
  (cd "$ROOT" && "$@") >"$log" 2>&1
  rc=$?
  NAMES+=("$name"); TIMES+=("$(( $(date +%s) - t0 ))s")
  if [ "$rc" = 0 ]; then RESULTS+=(PASS); echo "[nx_check]    PASS"
  else
    RESULTS+=("FAIL (exit $rc)")
    echo "[nx_check]    FAIL (exit $rc); last lines of $log:"
    tail -n 20 "$log" | sed 's/^/    | /'
  fi
}
# skipped NAME WHY: a step left out because something it needs is not on this machine (no failure, and not a pass).
skipped() { NAMES+=("$1"); RESULTS+=("SKIPPED ($2)"); TIMES+=("-"); echo "[nx_check] == $1: SKIPPED ($2)"; }
# skip NAME WHY: a step that could not run because an earlier one failed (counts as a failure).
skip() { NAMES+=("$1"); RESULTS+=("FAIL (not run: $2)"); TIMES+=("-"); echo "[nx_check] == $1: not run ($2)"; }
passed() { local i; for i in "${!NAMES[@]}"; do [ "${NAMES[$i]}" = "$1" ] && [ "${RESULTS[$i]}" = PASS ] && return 0; done; return 1; }

# external/FFNx/src: FFNx's own sources are base-offset clean (patches/ffnx/nx-0004, M2 Task 6)
# src/ffnx_port (M2 Task 7) and src/nx. The lint takes files or dirs; the port tree is passed as its
# source files.
PORT_FILES=()
while IFS= read -r f; do PORT_FILES+=("$f"); done < <(cd "$ROOT" && find src/ffnx_port -type f \
  \( -name '*.c' -o -name '*.cc' -o -name '*.cpp' -o -name '*.cxx' -o -name '*.h' -o -name '*.hpp' -o -name '*.inl' \) \
  | sort)
LINT_PATHS=(external/pcrecomp/runtime/win32hle external/pcrecomp/runtime/recomp32
            src/hle src/host src/mods src/interp src/ffnx_bridge external/FFNx/src src/nx "${PORT_FILES[@]}")
step lint            "$PY" tools/lint_guest_casts.py "${LINT_PATHS[@]}"
step pytest          "$PY" -m pytest -q -rs tests/lint tests/nx tests/builder tests/release tests/launcher
grep '^SKIPPED \[' "$LOGS/pytest.log" | sed 's/^/    | /'
# the builder's window, in its own venv: the first one has no Qt, so that the rest is known to work without it
if [ -x "$FF7_NX_STORE/venv-gui/bin/python3" ]; then
  step pytest_gui    "$FF7_NX_STORE/venv-gui/bin/python3" -m pytest -q -rs tests/builder/gui
else skipped pytest_gui "$FF7_NX_STORE/venv-gui missing: bash tools/nx/gui_venv.sh"; fi
PYTEST_SKIPS="$(sed -nE 's/^.*[ ,]([0-9]+) skipped.* in [0-9.]+s.*$/\1/p' "$LOGS/pytest.log" | tail -n 1)"
step test_guest_mem  bash tools/test_guest_mem.sh
step test_paths      bash tools/test_paths.sh
step test_nx_pure    bash tools/test_nx_pure.sh
step test_audio_mix  bash tools/test_audio_mix.sh
step test_trail      bash tools/test_trail.sh
step test_ffnx_abi   bash tools/test_ffnx_abi.sh
step test_launcher   bash tools/test_launcher.sh
step pcrecomp_selftests bash tools/run_pcrecomp_selftests.sh
step test_mods       bash tools/test_mods.sh
step setup_guard     bash tests/nx/test_setup_guard.sh
# M4b Task 2 (Q-M4b-3 try 1): every XML the launcher loads exists where borealis reads it (romfs:/xml/<name>)
step launcher_xml    bash tests/nx/test_launcher_xml.sh
step ffnx_census     bash tools/ffnx_cast_census.sh
# The FFNx headless build, always: the steps below prove things about src/ (the native functions equal the lifted ones to
# the bit), so they run on what is in src/ now
ON_FFNX_BUILD=(sdl_names m3_field world_native field_native matrix_native time_cycle)
step build_headless_mac_ffnx bash tools/build_headless_mac.sh --ffnx
if passed build_headless_mac_ffnx; then
  # M4b-R3 (final review M3): libffnx.a defines and references no SDL_* symbol (the FFNx headless build's; the NRO's is
  # checked by build_switch2.sh --game)
  step sdl_names       bash tests/nx/test_sdl_names.sh
  # M3 Task 5: new game to the first field through FFNx (one base); needs game/ and build/shaders
  step m3_field        bash tools/run_headless_mac.sh --ffnx --m3 field
  # S1c Task 22: the native world map terrain (src/host/ff7_world_native.c) against the lifted functions, on the game's own
  # image and the blocks of its three maps: every output byte, the code checks and their variants, the knob
  step world_native    "$ROOT/build/headless-mac-ffnx/ff7_world_native_test" "$ROOT/game"
  # S1c Task 34: the native field tiles (src/host/ff7_field_native.c) in the same way, on the tiles of every field in flevel.lgp
  step field_native    "$ROOT/build/headless-mac-ffnx/ff7_field_native_test" "$ROOT/game"
  # S1c Task 35: the engine's native matrix functions (src/host/ff7_matrix_native.c) in the same way, on random matrices and bones
  step matrix_native   "$ROOT/build/headless-mac-ffnx/ff7_matrix_native_test" "$ROOT/game"
  # the day/night clock (FFNx time.cpp, patches/ffnx/nx-0020): a time cycle config's addresses are guest VAs (Echo-S crashed at Play)
  step time_cycle      bash tools/run_headless_mac.sh --ffnx --time-cycle
else
  for s in "${ON_FFNX_BUILD[@]}"; do skip "$s" "build_headless_mac_ffnx failed"; done
fi
# upstream 2.0.13 (#107): a skipped field movie must not soft-lock a script waiting for a movie frame (needs game/)
step movie_skip      "$PY" -I tests/movie_skip/movie_skip_test.py game/data/field/flevel.lgp
if [ "$TIER" = full ]; then
  # build/shaders first: every later step that reads it (the FFNx runs, stage_sd.py) gets this build's shaders
  step shaders bash -c '[ -x external/bgfx/.build/osx-arm64/bin/shadercRelease ] || bash tools/build_shaderc.sh
                        bash tools/compile_shaders.sh && bash tests/nx/test_shaders.sh'
  step build_headless_mac bash tools/build_headless_mac.sh
  if passed build_headless_mac; then
    step run_headless_mac_all_bases bash tools/run_headless_mac.sh --all-bases
    # 0.2.2: states with a mod's file open, read from its .iro in place or as its copy, over new processes
    step savestate_files "$ROOT/build/headless-mac/ff7_savestate_files_test" "$ROOT/game"
  else skip run_headless_mac_all_bases "build_headless_mac failed"; skip savestate_files "build_headless_mac failed"; fi
  step interp_difftest bash tools/interp_difftest.sh 6000 4
  # M3 Task 8: FFmpeg n9.0.2 for libounce, built once when missing (the game NRO below links it: FFNx movies)
  step ffmpeg_switch2  bash -c '[ -f build/ffmpeg-switch2/lib/libavcodec.a ] || bash tools/build_ffmpeg_switch2.sh'
  step switch2_core    bash tools/nx/build_switch2.sh --core
  step switch2_bringup bash tools/nx/build_switch2.sh --bringup
  step switch2_game    bash tools/nx/build_switch2.sh --game
  # S1a Task 1: the Switch 1 core (libnx, the A57), then its compile lines' CPU flags
  step switch1_core    bash tools/nx/build_switch1.sh --core
  if passed switch1_core; then step switch1_flags bash tests/nx/test_console_flags.sh
  else skip switch1_flags "switch1_core failed"; fi
  # S1b Task 3: FFmpeg for libnx (built once when missing), its configure's CPU flags, then the Switch 1 game NRO
  # (borealis on deko3d by default; build_nx.sh checks it, the launcher-video check and the A57 scan included)
  step ffmpeg_switch1  bash -c '[ -f build/ffmpeg-switch1/lib/libavcodec.a ] || bash tools/build_ffmpeg_nx.sh --switch1'
  if passed ffmpeg_switch1; then step switch1_ffmpeg_flags bash tests/nx/test_console_flags.sh --ffmpeg switch1
  else skip switch1_ffmpeg_flags "ffmpeg_switch1 failed"; fi
  step switch1_game    bash tools/nx/build_switch1.sh --game
  # M4a Task 10: the engine kit, then the builder on it (each a heavy job: they run one after the other)
  echo "[nx_check] kit: build_kit.sh --allow-dirty (this tree may hold uncommitted work: the kit's VERSION says -dirty)"
  step kit             bash tools/nx/build_kit.sh --allow-dirty
  # S1b Task 6: the Switch 1 kit (build/nx1-kit, build/kit/kit-switch1-*.zip), from the FFmpeg step above
  if passed ffmpeg_switch1; then step kit_switch1 bash tools/nx/build_kit.sh --console switch1 --allow-dirty
  else skip kit_switch1 "ffmpeg_switch1 failed"; fi
  if passed kit; then step builder_e2e bash tools/nx/builder_e2e.sh
  else skip builder_e2e "kit failed"; fi
  # S1b Task 7: the builder end to end on the Switch 1 kit (--console switch1: build/builder-e2e-switch1, the A57 scan)
  if passed kit_switch1; then step builder_e2e_switch1 bash tools/nx/builder_e2e.sh --console switch1
  else skip builder_e2e_switch1 "kit_switch1 failed"; fi
  if passed build_headless_mac_ffnx; then step run_headless_mac_ffnx bash tools/run_headless_mac.sh --ffnx --all-bases
  else skip run_headless_mac_ffnx "build_headless_mac_ffnx failed"; fi
  # the quick menu to its Quit, the speed button and auto battle's switch, the hotkeys, and two of the game's functions hooked
  M3_FIELD=(quickmenu boosters hotkeys getdir movie_disc)
  # M3 Task 6: save, walk, load in the field; and the cross-launch pair (FF7_QUICKBOOT="resume 1")
  if passed build_headless_mac_ffnx; then
    step m3_savestate        bash tools/run_headless_mac.sh --m3 savestate
    step m3_savestate_resume bash tools/run_headless_mac.sh --m3 savestate_resume
    # M4b-R45: a state made in the other language is refused (both ways), the game goes on through a field transition
    step m3_savestate_lang   bash tools/run_headless_mac.sh --m3 savestate_lang
    step m3_savestate_mod    bash tools/run_headless_mac.sh --m3 savestate_mod
    for s in "${M3_FIELD[@]}"; do step "m3_$s" bash tools/run_headless_mac.sh --m3 "$s"; done
    step m3_soak             env FF7_SOAK_MIN=3 bash tools/run_headless_mac.sh --m3 soak   # M3 Task 12 (3 minutes; the 30-minute run is by hand)
  else
    skip m3_savestate "build_headless_mac_ffnx failed"; skip m3_savestate_resume "build_headless_mac_ffnx failed"
    for s in savestate_lang savestate_mod "${M3_FIELD[@]}"; do skip "m3_$s" "build_headless_mac_ffnx failed"; done
    skip m3_soak "build_headless_mac_ffnx failed"
  fi
  # M4b Task 1 (I3): the FFmpeg movie player's regressions (a save state and a quit with a movie open; a mod's movie, whose
  # path begins "sdmc:"; a movie that cannot be opened). They need the FFmpeg Mac build; without build/ffmpeg-mac these steps
  # are skipped, with the reason (a note, not a failure: tools/build_ffmpeg_switch2.sh --mac builds it).
  if [ -f "$ROOT/build/ffmpeg-mac/lib/libavcodec.a" ]; then
    step build_headless_mac_ffmpeg bash tools/build_headless_mac.sh --ffmpeg
    if passed build_headless_mac_ffmpeg; then
      step movie_savestate bash tools/run_headless_mac.sh --ffmpeg --m3 savestate_movie
      step movie_quit      bash tools/run_headless_mac.sh --ffmpeg --m3 movie_quit
      step movie_speed     bash tools/run_headless_mac.sh --ffmpeg --m3 movie_speed
      step movie_files     bash tools/run_headless_mac.sh --ffmpeg --m3 movie_files
      step movie_damaged   bash tools/run_headless_mac.sh --ffmpeg --m3 movie_damaged
    else
      for s in movie_savestate movie_quit movie_speed movie_files movie_damaged; do skip "$s" "build_headless_mac_ffmpeg failed"; done
    fi
  else
    for s in build_headless_mac_ffmpeg movie_savestate movie_quit movie_speed movie_files movie_damaged; do
      skipped "$s" "build/ffmpeg-mac missing: bash tools/build_ffmpeg_switch2.sh --mac"
    done
  fi
  # The world map (S1c Tasks 19, 28, 35; upstream 2.0.48, 2.0.64, 2.0.72: a battle's clock, its camera, auto battle): the
  # game's own map, then a mod's external mesh with the FFNx options the launcher would give it. The save and the mod are the caller's (see the header).
  WM_STOCK=(worldmap worldmap_return worldmap_battle worldmap_clock worldmap_camera worldmap_camera_setting worldmap_auto); WM_MESH=(worldmap worldmap_return)
  wm_all() { for s in "${WM_STOCK[@]}" battle_res; do "$1" "$s" "$2"; done; for s in "${WM_MESH[@]}"; do "$1" "${s}_mesh" "$2"; done; }
  if [ -z "${FF7_WORLDMAP_SAVE:-}" ]; then wm_all skipped "FF7_WORLDMAP_SAVE not set: a save file whose slot 1 starts on the world map"
  elif ! passed build_headless_mac_ffnx; then wm_all skip "build_headless_mac_ffnx failed"
  else
    for s in "${WM_STOCK[@]}"; do
      step "$s" env -u FF7_WORLDMAP_PROFILE FF7_RUN_TIMEOUT=1200 bash tools/run_headless_mac.sh --m3 "$s"
    done
    step battle_res "$PY" tools/nx/check_battle_res.py --long
    for s in "${WM_MESH[@]}"; do
      if [ -z "${FF7_WORLDMAP_PROFILE:-}" ]; then skipped "${s}_mesh" "FF7_WORLDMAP_PROFILE not set: the profile.xml of a mod with a world mesh"
      else
        step "${s}_mesh" env FF7_RUN_TIMEOUT=1200 FF7_FFNX_TOML_SET="enable_worldmap_external_mesh=true;enable_analogue_controls=true" \
          bash tools/run_headless_mac.sh --m3 "$s"
      fi
    done
  fi
fi

fails=0; skips=0
echo
echo "[nx_check] $TIER results (logs in $LOGS):"
printf '  %-28s %-8s %s\n' STEP TIME RESULT
for i in "${!NAMES[@]}"; do
  printf '  %-28s %-8s %s\n' "${NAMES[$i]}" "${TIMES[$i]}" "${RESULTS[$i]}"
  case "${RESULTS[$i]}" in PASS) ;; SKIPPED*) skips=$((skips + 1)) ;; *) fails=$((fails + 1)) ;; esac
done
n=${#NAMES[@]}; note=""
[ -z "$PYTEST_SKIPS" ] || note=" (pytest: $PYTEST_SKIPS skipped, listed above)"
if [ "$fails" != 0 ]; then echo "[nx_check] $TIER: $fails of $n steps FAILED, $skips SKIPPED$note"; exit 1; fi
if [ "$skips" != 0 ]; then echo "[nx_check] $TIER: $((n - skips)) of $n steps passed, $skips SKIPPED (see the table)$note"
else echo "[nx_check] $TIER: all $n steps passed$note"; fi
exit 0
