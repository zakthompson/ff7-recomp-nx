#!/usr/bin/env bash
# Run the macOS headless runner (tools/build_headless_mac.sh) on game/ and keep its log. Copies
# nothing; the game is read from game/ in place. The run ends at the first gap the port has not
# filled (today: the graphics-driver stub stop, exit 93 "gfx::lock -- not ported yet"); a crash
# report (SIGSEGV/SIGBUS) is a regression.
#
# THE REGRESSION RUN for every engine change:   bash tools/run_headless_mac.sh --all-bases
#   1. the stop-point run at three window bases: 0x10000000000, 0x18000000000 and 0x10080000000
#      (low 32 bits not zero: a host address truncated to 32 bits where a guest address belonged
#      lands outside the window there, where 4 GB-aligned bases hide it);
#   2. the save-state cycle (FF7_SAVESTATE_TEST=1, a fresh FF7_SAVESTATE_DIR per base): slot 99
#      saved at each base, the 0x10000000000 one loaded at 0x10080000000 and at 0x18000000000
#      ("checksum ok"), and the states compared offline (tools/ss_compare.py: everything but
#      guest memory byte-identical, a few timer words of guest memory at most, no host pointer).
#   3. the same with a made-up host block in the guest window, as Switch 1 has one (FF7_TEST_GUEST_HOLE=<lo>-<hi>, hex guest
#      offsets; the window is then the 0x6C000000 bytes Switch 1 gets): states saved with none, or with one at one place, load
#      with one at another, or none, are saved again byte for byte, and hold nothing of it; where the block leaves the
#      game's memory no choice but to move, a state of the usual layout is refused, by that name.
#   Fails (exit 1) if any run does not end at exit 93 with its expected line. Summary at the end.
#   The states (build/headless-mac/allbases.XXXXXX) are deleted when every check passes and
#   kept, with their path printed, when any fails.
#
# THE FFNx RUN (M2 Task 9):   bash tools/run_headless_mac.sh --ffnx --all-bases
#   build/headless-mac-ffnx (FFNx linked, bgfx Noop, null SoLoud, FF7_AUDIO_OUT=null) from boot
#   through the logos and the credits to the title screen, with FF7_TEST_TITLE=1
#   (src/ffnx_port/test_title.cpp): "[nx-test] title reached", then an injected Down moves the
#   title cursor ("[nx-test] cursor 1 -> 0": any change passes; a press that leaves it in place
#   is retried, up to 5) and the run exits 0. Each run gets a fresh run
#   directory ($BUILD/run.XXXXXX): ff7_en.exe and data/ linked from game/, shaders/ linked to
#   build/shaders (tools/compile_shaders.sh), FFNx's FFNx.*.toml tables, and FFNx.toml = FFNx's
#   defaults with renderer_backend = 2 (Noop: the default case of
#   Renderer::getUserChosenRenderer), external_audio_sample_rate = 48000, trace_music = true and
#   trace_sfx = true. A run passes when it exits 0 with both [nx-test] lines and no crash
#   report, and its FFNx.log (kept as logs/headless-mac-N.FFNx.log) holds an
#   NxAudioEngine::playMusic trace line. --all-bases runs the three bases (no save-state
#   cycle); the run directories are deleted when all pass and kept when any fails.
#   In every --ffnx and --m3 run that reaches the teardown, the teardown must also log its watcher threads stopped
#   ("[ff7] teardown: N watcher thread(s) stopped after M ms", none left; the watchdog runs in every run here).
#
# THE M3 FIXTURE (M3 Task 5):   bash tools/run_headless_mac.sh --m3 <script> [--all-bases]
#   --ffnx run with FF7_TEST_M3=<script> and FF7_QUICKBOOT=newgame instead of FF7_TEST_TITLE
#   (src/ffnx_port/test_m3.cpp: scripts are rows of one table; "field" = new game to the first field, mode field, the
#   savemap location set, 16:9 + uncrop in effect). FFNx.toml gets aspect_ratio = 2 and enable_uncrop = true, as
#   tools/nx/stage_sd.py stages them. A run passes when it exits 0 with the script's "[m3-test] step" lines and no crash report.
#   Save states (M3 Task 6): "savestate" saves slot 1 in the field, walks 2 s and loads it (the savemap checksum after
#   the load equals the one saved); "savestate_resume" is the cross-launch pair: a savestate_save run, then a run in the
#   same run directory with FF7_QUICKBOOT="resume 1" that must load it (same savemap checksum, same host stack depth).
#   "savestate_holes" is the same pair with a host block in the guest window, at another place in each run (Switch 1; --all-bases, 3).
#   "savestate_battle_resume" is the same pair with run 1 saving after the first field's battle (M3-R23: the
#   "[shims] made N" lines of both runs measure the cross-launch gap). On the Mac its run 1 does not reach the battle (the headless
#   first field does not move the player): kept for the console.
#   "savestate_lang" (M4b-R45): five runs in one run directory, FFNx.toml's game_language set per run (1 English,
#   2 French): (1) English savestate_save; (2) French savestate_lang_refused with FF7_QUICKBOOT="resume 1": the state is
#   refused, naming English (no "State loaded"), then a field transition through the field's first gateway loads the
#   next field (before the refusal it crashed there); (3) French savestate_save; (4) English savestate_lang_refused:
#   refused naming Français, not "unknown shim key", then the transition; (5) French savestate_lang_resume: the French
#   state loads in French (same savemap checksum), then the transition.
#   "savestate_mod": four runs in one run directory: (1) savestate_save without a mod, the battle rewards doubled
#   (boosters.txt); (2) savestate_resume at the usual rewards with a mod that sends the battle set-up's call to another function
#   of the game: the state loads; (3) the same with a mod that blanks that call; (4) savestate_mod_refused with a mod that
#   sends that call and the field movies' to code of its own in the exe's data section, which a state replaces: refused, and the game goes on through a field transition.
#   "soak" (M3 Task 12): FF7_SOAK_MIN minutes (default 30) of walking, menus, a state save and load every 3 minutes and
#   one "[soak] min N: ..." line a minute (heap, threads, saves/loads, frame p50/p99); exit 0 at the end. The headless
#   field character does not move, so no battle is reached on the Mac. nx_check --full runs it with FF7_SOAK_MIN=3.
#   "quickmenu" (M3 Task 11): pad presses open the quick menu (hold Minus, then press Plus), check the pause (3 s open:
#   the game's timer tick, play time and frame count stand still; they move again after the close), save slot 1 in the
#   hold, close it, load and save slot 1 with the game running, open it, load slot 1 in the hold and Quit to launcher;
#   the run must exit 0 through the teardown with the [quickmenu] and "[m3-test] pause:" lines in order (Quit to
#   launcher's "[ff7] exit to launcher" before the teardown) and every save and load at one host stack depth.
#   A movie still open at a load or at the exit (M4a, Q-M4a-4; --ffmpeg only, the stub's movies end at once; both run
#   with FF7_QUICKBOOT=off, the script itself pressing New Game, so the opening FMV plays):
#   "savestate_movie" is a pair as savestate_resume: run 1 savestate_save, run 2 loads slot 1 while the opening plays and
#   must log "[savestate] load: the open movie (...) was released first" and no movie open after the load;
#   "movie_quit" runs the teardown while the opening plays and must log "[ffnx] teardown: a movie was still open" and no
#   movie open after it.
#   "movie_speed" (--ffmpeg only; 0.3.1): the opening at 1x, 2x, 3x and half speed: as many of its pictures a second as at 1x, no game
#   frame left out, the speed kept as set; without a movie 2x leaves frames out again.
#   "movie_files" (--ffmpeg only; final test, session 5): the player opens and plays to its end a copy of the game's eidos
#   logo at "sdmc:/..." (a folder of the run directory: a mod's movie on the console), then the same file by a relative and
#   by an absolute path. FF7_TEST_MOVIES="a;b" names other files instead (FF7_RUN_PREP can put them in the run directory).
#   "movie_damaged" (--ffmpeg only; the same test): New Game with an opening movie that cannot be opened (a text file in
#   FFNx's override folder): the movie is missing, but the field's picture comes and the game goes on.
#   "worldmap_return" (S1c Task 28): the same save; the map is entered 15 more times by the game's own ways (a town, a
#   battle, a save state, a later story step, the snow map), about 8 minutes: set FF7_RUN_TIMEOUT=1200. With a mod's world
#   mesh (FF7_WORLDMESH_KEEP) it must be loaded 5 times and used again 11 times (FF7_WORLDMAP_LOADS=5/11); with a mod
#   profile and no mesh loaded at all it fails, as "worldmap" does with the mesh turned on in FFNx.toml
#   (FF7_WORLDMAP_LOADS=0/0: a profile without a world mesh is meant).
#   The battle enhancement is on, as in worldmap_battle.
#   FF7_TEST_HEAP_MB=N plays a heap of N MB, 150 less from the battle on.
#   "getdir" (upstream 2.0.68, #154): the game's GETDIR for every facing, as the ice floes' field and others read it.
#   "movie_disc" (upstream 2.0.74, #163): a field movie opened with the wrong disc number in the save, and the cases left alone.
#   "boosters" (upstream 2.0.59, #149): the speed button set to 3x on/off (boosters.txt, as the launcher writes it),
#   and auto battle's switch.
#   "hotkeys" (upstream 2.0.57, #149): the sticks clicked in the first field: speed, a state saved and loaded, auto battle, slow motion;
#   what the game and FFNx's shortcut mode see of the clicks; a damaged setting and a button given twice in boosters.txt.
#   "worldmap" (S1c Task 19): FF7_QUICKBOOT=continue with the save file FF7_WORLDMAP_SAVE names, whose slot 1 starts on
#   the world map: the map is reached, the player walks, the camera turns all the way round twice, the menu opens and closes
#   (the map is entered twice), and the player walks again. Without FF7_WORLDMAP_SAVE it is skipped (one line, exit 0):
#   no save is in this repository. FF7_WORLDMAP_PROFILE names a mod profile (profile.xml, absolute mod paths) to run it
#   with; give that mod's FFNx options in FF7_FFNX_TOML_SET, as the launcher would. Random battles are off
#   (boosters.txt). It fails when FFNx.log says that a function runs interpreted. With FF7_PERF=1 the summary shows the
#   external world mesh's draw counts ("wmesh kept", src/nx/nx_perf.h) and the terrain's time and blocks ("terrain").
#   FF7_WORLD_NATIVE_CHECK=<n> (S1c Task 22, src/host/ff7_world_native.c; passed to the runner): the native terrain functions
#   run lifted too and are compared, with all of the guest's memory at every n-th call (25 is a good n; about 100 ms a
#   frame); a difference fails the run. FF7_WORLD_NATIVE=0 runs the lifted ones.
#   FF7_FIELD_NATIVE_CHECK=<n> (S1c Task 34, src/host/ff7_field_native.c; passed to the runner): in every --m3 run, each n-th
#   native call for a field's background tiles runs lifted too and is compared (5 is a good n, 1 for "field", which draws only a
#   few frames of its field); a difference fails the run, and so does a "field" run without a comparison.
#   FF7_FIELD_NATIVE=0 runs the lifted ones, alt both in turns.
#   The same settings are the engine's matrix functions' (S1c Task 35, src/host/ff7_matrix_native.c), in every mode of every --m3 run:
#   each n-th call of each is compared; a mode's counts are logged when it is left and every 500 frames of it.
#   "worldmap_battle" (S1c Task 35): worldmap's save; two random battles, fought to their end. The battle enhancement is on
#   (boosters.txt), so that the party wins whatever it meets.
#   "worldmap_battle_res": worldmap's save; one random battle, left for the title after 8 s. For tools/nx/check_battle_res.py.
#   With FF7_BATTLE_RES set, any --m3 run's FFNx.toml says that Resolution is on Automatic, as Switch 1's launcher writes it.
#   FF7_TEST_DOCK_FRAMES=N docks or undocks the run every N frames (1920x1080 and 1280x720).
#   "worldmap_clock" (upstream 2.0.48, #108): worldmap's save; a battle left for the title while a script holds its clock, then
#   another one: its gauges must move. A profile whose mod changed the call at 0x429B90 runs the other way of letting go.
#   "worldmap_auto" (upstream 2.0.72, #161): worldmap's save; auto battle fights two random battles without input (the second
#   with the speed at 3x and the battle enhancement, so with Limits); on the way a hand on the pad, the quick menu, a save
#   state and its load, and switching it off each come in the middle of one of its presses, and so does an OK of the player's
#   at another command: what it opens stays the player's.
#   FF7_TEST_M3_SLOWER=N gives every step of a script N times its time limit (60 FPS under the background throttle).
#   "worldmap_camera" (upstream 2.0.64): worldmap's save, a pair as savestate_holes: run 1 saves a state in a battle whose
#   camera the player has turned rests, run 2, a fresh start with its memory elsewhere, loads it: the camera must rest in the same
#   place, and go back to the formation's own view at R3.
#   "worldmap_camera_setting": four runs in one run directory, FFNx's analogue controls off, off, on, off: a state saved with them
#   off loads with the formation's own view, also when they are on; one saved with them on is refused when they are off.
#
# THE TIME CYCLE RUN (the Echo-S Play crash):   bash tools/run_headless_mac.sh --ffnx --time-cycle [--all-bases]
#   --m3 time_cycle (the field run, src/ffnx_port/test_m3.cpp) with enable_time_cycle = true, frames_per_minute = 1 and a
#   time/config.toml of our own: eight addresses in ff7_en.exe's .bss. FFNx's day/night clock must take them as guest
#   addresses (a raw guest VA used as a host pointer faults in Time::update). The fixture sets the clock to 23:59 on day
#   31 of month 11 with the options byte's bits 0 and 1 on, so the first minute rolls everything over and the clock
#   reads and writes all eight addresses; the run fails unless it did ("[m3-test] time cycle: the clock ran ...") and
#   FFNx.log has the "time cycle: clock addresses" line.
#
# usage: bash tools/run_headless_mac.sh [--trace] [--ffnx] [--time-cycle] [--m3 SCRIPT] [--all-bases] [extra args to ff7_headless]
#   --trace          run build/headless-mac-trace (the entry-ring build) instead
#   --ffmpeg         --ffnx on build/headless-mac-ffnx-ffmpeg (FFmpeg n9.0.2 Mac kit: the real movie player)
#   --ffnx           the FFNx run above (build/headless-mac-ffnx; with --trace -ffnx-trace)
#   --all-bases      the regression run above (single run otherwise)
# Environment:
#   FF7_GUEST_BASE   single run: host address of the guest window, hex (default 0x10000000000;
#                    macOS arm64 refuses reservations at about 4-480 GB). Must be above 4 GB.
#   FF7_WATCHDOG     period of the sampling profile of the lifted code, seconds (src/host/ff7_crash.c;
#                    default 60): a hung run prints where it spends its time
#   FF7_RUN_TIMEOUT  wall-clock limit per run in seconds (default 300); exit 142 = timed out
#   FF7_SAVESTATE_TEST=1  save-state test at the stop point (src/host/ff7_savestate.c): no slot 99
#                    in FF7_SAVESTATE_DIR -> save it; present -> load it and verify its checksum
#   FF7_SAVESTATE_DIR    single run: where states go (default build/headless-mac/savestates)
#   FF7_FFNX_TOML_SET    --ffnx/--m3: "key=value;key=value" set in the run directory's FFNx.toml after
#                    the settings above (a "[run_headless_mac] FFNx.toml: key = value" line each; a key
#                    missing from FFNx's defaults is an error). Not passed to the runner.
#                    tools/refresh_manifests_mac.sh sets ff7_fps_limiter, aspect_ratio and enable_uncrop.
#   FF7_RUN_PREP     --ffnx/--m3: a command run with the fresh run directory as its last argument, after the settings
#                    above and before the runner (a fixture: a folder made there, a mod added beside it with --m3 mods;
#                    S1c Task 0's probe-skip runs). Exit non-zero = error. Not passed to the runner.
# The runner gets a fixed, minimal environment (env -i: HOME, PATH and the FF7_* variables,
# sorted, the base zero-padded to 16 digits): the host stack's depth, which a save state must
# match to load, includes argv and the environment.
# Logs: logs/headless-mac-N.log per run (N = the next free number).
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
source "$(dirname "${BASH_SOURCE[0]}")/env.sh"
ALL=0; TRACE=0; FFNX=0; FFMPEG=0; M3=""; TIMECYCLE=0; MOVIES_OWN=0
while [ $# -gt 0 ]; do
  case "$1" in
    --trace) TRACE=1; shift ;;
    --ffnx) FFNX=1; shift ;;
    --ffmpeg) FFNX=1; FFMPEG=1; shift ;;   # the FFNx run on build/headless-mac-ffnx-ffmpeg (tools/build_headless_mac.sh --ffmpeg)
    --all-bases) ALL=1; shift ;;
    --time-cycle) TIMECYCLE=1; FFNX=1; M3=time_cycle; shift ;;
    --m3) [ $# -ge 2 ] || { echo "error: --m3 needs a script name (field)" >&2; exit 64; }; M3="$2"; FFNX=1; shift 2 ;;
    *) break ;;
  esac
done
case "$M3" in savestate_movie|movie_quit|movie_speed|movie_files|movie_damaged)
  [ "$FFMPEG" = 1 ] || { echo "error: --m3 $M3 needs the FFmpeg movie player: --ffmpeg --m3 $M3 (without FFmpeg a movie ends at its first frame)" >&2; exit 64; } ;;
esac
if [[ "$M3" = worldmap* ]]; then
  if [ -z "${FF7_WORLDMAP_SAVE:-}" ]; then
    echo "[run_headless_mac] worldmap: skipped (FF7_WORLDMAP_SAVE not set: a save file whose slot 1 starts on the world map)"
    exit 0
  fi
  [ -f "$FF7_WORLDMAP_SAVE" ] || { echo "error: FF7_WORLDMAP_SAVE: no such file" >&2; exit 64; }
  [ -z "${FF7_WORLDMAP_PROFILE:-}" ] || [ -f "$FF7_WORLDMAP_PROFILE" ] || { echo "error: FF7_WORLDMAP_PROFILE: no such file" >&2; exit 64; }
fi
BUILD="$ROOT/build/headless-mac"
[ "$FFNX" = 1 ] && BUILD="$BUILD-ffnx"
[ "$FFMPEG" = 1 ] && BUILD="$BUILD-ffmpeg"
[ "$TRACE" = 1 ] && BUILD="$BUILD-trace"
GAME_DIR="$ROOT/game"
BIN="$BUILD/ff7_headless"
[ -x "$BIN" ] || { echo "error: $BIN not built (bash tools/build_headless_mac.sh)" >&2; exit 1; }
[ -f "$ROOT/game/ff7_en.exe" ] || { echo "error: game/ff7_en.exe missing (see game/README.md)" >&2; exit 1; }

# logs/ (gitignored) lives on the store volume like build/.
if [ ! -e "$ROOT/logs" ]; then
  if [ -n "${FF7_NX_STORE:-}" ]; then mkdir -p "$FF7_NX_STORE/logs"; ln -s "$FF7_NX_STORE/logs" "$ROOT/logs"
  else mkdir -p "$ROOT/logs"; fi
fi

if [ "$FFNX" = 1 ]; then
  # the build's sound output must be the null one (cmake/ff7core.cmake FF7_AUDIO_OUT)
  grep -qx 'FF7_AUDIO_OUT:STRING=null' "$BUILD/CMakeCache.txt" \
    || { echo "error: $BUILD is not built with FF7_AUDIO_OUT=null (bash tools/build_headless_mac.sh --ffnx)" >&2; exit 1; }
  if [ -n "$M3" ]; then
    # the M3 fixture (src/ffnx_port/test_m3.cpp): quickboot newgame to the first field, the named script's steps
    export FF7_TEST_M3="$M3" FF7_QUICKBOOT=newgame
    case "$M3" in movie_quit|movie_speed|movie_damaged) export FF7_QUICKBOOT=off ;; esac   # the script presses New Game itself: the opening FMV plays
    [[ "$M3" = worldmap* ]] && export FF7_QUICKBOOT=continue
    unset FF7_TEST_TITLE
  else
    export FF7_TEST_TITLE=1
  fi
  [ -f "$ROOT/build/shaders/FFNx.flat.vk.frag" ] || { echo "error: build/shaders missing (bash tools/compile_shaders.sh)" >&2; exit 1; }
fi

TIMEOUT="${FF7_RUN_TIMEOUT:-300}"
# the soak (M3 Task 12) runs FF7_SOAK_MIN minutes (default 30) after the boot: its limit follows unless set
[ "$M3" = soak ] && TIMEOUT="${FF7_RUN_TIMEOUT:-$(( (${FF7_SOAK_MIN:-30} + 6) * 60 ))}"
WATCHDOG="${FF7_WATCHDOG:-60}"

# make_run_dir: a fresh FFNx run directory (see the header); sets GAME_DIR.
make_run_dir() {
  local misc="$ROOT/external/FFNx/misc" k
  RUN_ROOT=""
  if [[ "$M3" = worldmap* ]]; then
    # save/, the mod profile, its cache and boosters.txt: beside the game folder, in a parent of this run's own
    RUN_ROOT="$(mktemp -d "$BUILD/runworld.XXXXXX")"
    GAME_DIR="$RUN_ROOT/game"; mkdir "$GAME_DIR" "$GAME_DIR/save"
    cp "$FF7_WORLDMAP_SAVE" "$GAME_DIR/save/save00.ff7"
    echo "encounters=off" > "$RUN_ROOT/boosters.txt"
    # the scripts that fight: the party wins whatever it meets (a lost battle ends on the game over screen, for good)
    case "$M3" in worldmap_battle|worldmap_return|worldmap_camera|worldmap_camera_setting) echo "battle=on" >> "$RUN_ROOT/boosters.txt" ;; esac
    # the install's key bindings (beside its data folder, as staged on the console): without them the D-pad moves nobody
    local input; input="$(cd -P "$ROOT/game/data/.." && pwd)/ff7input.cfg"
    [ -f "$input" ] || { echo "error: worldmap: no ff7input.cfg beside the install's data folder" >&2; exit 1; }
    cp "$input" "$GAME_DIR/ff7input.cfg"
    if [ -n "${FF7_WORLDMAP_PROFILE:-}" ]; then
      mkdir "$RUN_ROOT/mods"; cp "$FF7_WORLDMAP_PROFILE" "$RUN_ROOT/mods/profile.xml"
    fi
  elif [ "$M3" = boosters ] || [ "$M3" = hotkeys ]; then   # boosters.txt sits beside the game folder: a parent of this run's own
    RUN_ROOT="$(mktemp -d "$BUILD/runboost.XXXXXX")"
    GAME_DIR="$RUN_ROOT/game"; mkdir "$GAME_DIR"
    echo "speedsteps=4" > "$RUN_ROOT/boosters.txt"
    [ "$M3" = boosters ] || printf 'hotkey_%s\n' speed=l3 slow=l9 battles=l3 save=r3 >> "$RUN_ROOT/boosters.txt"
  elif [ "$M3" = savestate_mod ]; then
    RUN_ROOT="$(mktemp -d "$BUILD/runmods.XXXXXX")"
    GAME_DIR="$RUN_ROOT/game"; mkdir "$GAME_DIR"
  elif [ "$M3" = mods ]; then
    # the mods folder sits beside the game folder (ff7_paths_parent): its own parent, so no other run sees the profile.
    # Built from the game's own KERNEL.BIN, here only (tools/nx/stage_sd.py test-mods); never committed.
    RUN_ROOT="$(mktemp -d "$BUILD/runmods.XXXXXX")"
    GAME_DIR="$RUN_ROOT/game"; mkdir "$GAME_DIR"
    "$PY" -I "$ROOT/tools/nx/stage_sd.py" test-mods "$ROOT/game/data" "$RUN_ROOT/mods" >/dev/null
    export FF7_PATH_TRACE=1   # the "[path] ... (mod)" lines
  else
    GAME_DIR="$(mktemp -d "$BUILD/run.XXXXXX")"
  fi
  ln -s "$ROOT/game/ff7_en.exe" "$GAME_DIR/ff7_en.exe"
  ln -s "$ROOT/game/data" "$GAME_DIR/data"
  ln -s "$ROOT/build/shaders" "$GAME_DIR/shaders"   # the Vulkan set: FFNx reads it for Noop too
  cp "$misc"/FFNx.*.toml "$GAME_DIR/"
  sed -e 's/^renderer_backend = .*/renderer_backend = 2/' \
      -e 's/^external_audio_sample_rate = .*/external_audio_sample_rate = 48000/' \
      -e 's/^trace_music = .*/trace_music = true/' \
      -e 's/^trace_sfx = .*/trace_sfx = true/' \
      "$misc/FFNx.toml" > "$GAME_DIR/FFNx.toml"
  if [ "$FFMPEG" = 1 ]; then   # the movie player's prepare/update traces, which the check below reads
    sed -i.bak -e 's/^trace_movies = .*/trace_movies = true/' "$GAME_DIR/FFNx.toml"; rm -f "$GAME_DIR/FFNx.toml.bak"
    grep -qx 'trace_movies = true' "$GAME_DIR/FFNx.toml" || { echo "error: FFNx.toml: could not set trace_movies" >&2; exit 1; }
  fi
  if [ -n "$M3" ]; then
    # as tools/nx/stage_sd.py stages the console's FFNx.toml
    sed -i.bak -e 's/^aspect_ratio = .*/aspect_ratio = 2/' -e 's/^enable_uncrop = .*/enable_uncrop = true/' "$GAME_DIR/FFNx.toml"
    rm -f "$GAME_DIR/FFNx.toml.bak"
    for k in 'aspect_ratio = 2' 'enable_uncrop = true'; do
      grep -qx "$k" "$GAME_DIR/FFNx.toml" || { echo "error: FFNx.toml: could not set '$k' (FFNx's defaults changed?)" >&2; exit 1; }
    done
  fi
  if [ "$TIMECYCLE" = 1 ]; then
    # our own fixture text: guest addresses inside ff7_en.exe's .bss, one byte apart
    sed -i.bak -e 's/^enable_time_cycle = .*/enable_time_cycle = true/' "$GAME_DIR/FFNx.toml"; rm -f "$GAME_DIR/FFNx.toml.bak"
    grep -qx 'enable_time_cycle = true' "$GAME_DIR/FFNx.toml" || { echo "error: FFNx.toml: could not set enable_time_cycle" >&2; exit 1; }
    mkdir -p "$GAME_DIR/time"
    cat > "$GAME_DIR/time/config.toml" <<'TOML'
options_address = "0xE00000"
minutes_address = "0xE00001"
hours_address = "0xE00002"
days_address = "0xE00003"
months_address = "0xE00004"
month_char_0_address = "0xE00005"
month_char_1_address = "0xE00006"
month_char_2_address = "0xE00007"
frames_per_minute = 1
month_0_char_0 = 65
month_0_char_1 = 66
month_0_char_2 = 67
TOML
  fi
  for k in 'renderer_backend = 2' 'external_audio_sample_rate = 48000' 'trace_music = true' 'trace_sfx = true'; do
    grep -qx "$k" "$GAME_DIR/FFNx.toml" || { echo "error: FFNx.toml: could not set '$k' (FFNx's defaults changed?)" >&2; exit 1; }
  done
  if [ "$M3" = worldmap_camera ]; then   # FFNx's free camera, on in the launcher's settings
    sed -i.bak -e 's/^enable_analogue_controls = .*/enable_analogue_controls = true/' "$GAME_DIR/FFNx.toml"; rm -f "$GAME_DIR/FFNx.toml.bak"
    grep -qx 'enable_analogue_controls = true' "$GAME_DIR/FFNx.toml" || { echo "error: FFNx.toml: could not set enable_analogue_controls" >&2; exit 1; }
  fi
  [ -z "${FF7_BATTLE_RES:-}" ] || [ -z "$M3" ] || printf '\nff7r_resolution_auto = true\n' >> "$GAME_DIR/FFNx.toml"
  toml_set
  if [ "$M3" = movie_files ] && { [ "$MOVIES_OWN" = 1 ] || [ -z "${FF7_TEST_MOVIES:-}" ]; }; then
    mkdir "$GAME_DIR/sdmc:"; cp "$ROOT/game/data/movies/eidoslogo.avi" "$GAME_DIR/sdmc:/eidoslogo.avi"
    MOVIES_OWN=1
    export FF7_TEST_MOVIES="sdmc:/eidoslogo.avi;data/movies/eidoslogo.avi;$GAME_DIR/sdmc:/eidoslogo.avi"
  fi
  if [ "$M3" = movie_damaged ]; then
    mkdir -p "$GAME_DIR/override/movies"; echo "not a movie" > "$GAME_DIR/override/movies/opening.avi"
  fi
  if [ -n "${FF7_RUN_PREP:-}" ]; then
    echo "[run_headless_mac] FF7_RUN_PREP: $FF7_RUN_PREP $GAME_DIR"
    $FF7_RUN_PREP "$GAME_DIR" || { echo "error: FF7_RUN_PREP failed" >&2; exit 1; }
  fi
}

# call_mod KIND: savestate_mod's mod beside the run's game folder, a hext that changes calls. KIND "game": the battle set-up's
# goes to 0x6CC173, a function of the game; "blank": it is gone (nops); "own": it and the field movies' go to code in the exe's
# data section, which goes on to where they went by push + ret; "none": no mod, and doubled rewards.
call_mod() {
  local h="$RUN_ROOT/mods/CallMod/hext/call.hext"
  rm -rf "$RUN_ROOT/mods" "$RUN_ROOT/boosters.txt"
  [ "$1" != none ] || { printf 'exp=2\ngil=2\n' > "$RUN_ROOT/boosters.txt"; return 0; }
  mkdir -p "$(dirname "$h")"
  echo '<ModInfo><ID>00000000-0000-0000-0000-0000000000a3</ID><Name>Call mod</Name><Version>1.0</Version></ModInfo>' > "$RUN_ROOT/mods/CallMod/mod.xml"
  echo '<Profile Language="en"><Mod Path="CallMod"/></Profile>' > "$RUN_ROOT/mods/profile.xml"
  if [ "$1" = game ]; then printf 'Call mod\n429B90 = E8 DE 25 2A 00\n' > "$h"
  elif [ "$1" = blank ]; then printf 'Call mod\n429B90 = 90 90 90 90 90\n' > "$h"
  else printf 'Call mod\n913E20 = 68 2D A7 42 00 C3\n913E30 = 68 B0 AD 40 00 C3\n429B90 = E8 8B A2 4E 00\n40B308 = E8 23 8B 50 00\n' > "$h"; fi
}

# toml_set: FF7_FFNX_TOML_SET="k=v;k=v" (tools/refresh_manifests_mac.sh) set last in the run directory's FFNx.toml,
# over the settings above; each key must already be in FFNx's defaults. One log line per key.
toml_set() {
  local kv key val kvs
  [ -n "${FF7_FFNX_TOML_SET:-}" ] || return 0
  IFS=';' read -ra kvs <<<"$FF7_FFNX_TOML_SET"
  for kv in "${kvs[@]}"; do
    [ -n "$kv" ] || continue
    key="${kv%%=*}"; val="${kv#*=}"
    if [ "$key" = "$kv" ] || ! [[ "$key" =~ ^[A-Za-z0-9_]+$ ]] || [[ "$val" =~ [/\\\&] ]] || [ -z "$val" ]; then
      echo "error: FF7_FFNX_TOML_SET: '$kv' is not key=value (key [A-Za-z0-9_], a value without / \\ &)" >&2; exit 64
    fi
    grep -q "^$key = " "$GAME_DIR/FFNx.toml" || { echo "error: FF7_FFNX_TOML_SET: no '$key = ' line in FFNx.toml" >&2; exit 1; }
    sed -i.bak -e "s/^$key = .*/$key = $val/" "$GAME_DIR/FFNx.toml"; rm -f "$GAME_DIR/FFNx.toml.bak"
    grep -qxF "$key = $val" "$GAME_DIR/FFNx.toml" || { echo "error: FFNx.toml: could not set '$key = $val'" >&2; exit 1; }
    echo "[run_headless_mac] FFNx.toml: $key = $val (FF7_FFNX_TOML_SET)"
  done
}

# run_one BASE SAVESTATE_DIR TEST(0|1) [args]: one run; sets RC and LOG.
run_one() {
  local base ssdir test n v
  base="$(printf '0x%016X' "$(( $1 ))")"; ssdir="$2"; test="$3"; shift 3
  # the next free number, taken in one step: two runs can start at once (tools/nx/check_battle_res.py)
  n=1
  until (set -C; : > "$ROOT/logs/headless-mac-$n.log") 2>/dev/null; do
    [ -e "$ROOT/logs/headless-mac-$n.log" ] || { echo "error: cannot write to logs/" >&2; exit 1; }
    n=$((n + 1))
  done
  LOG="$ROOT/logs/headless-mac-$n.log"
  : > "$LOG"
  local envs=(HOME="$HOME" PATH=/usr/bin:/bin)
  # the caller's other FF7_* settings (sorted, so every run sees them in the same order)
  while IFS= read -r v; do
    case "$v" in FF7_GUEST_BASE=*|FF7_SAVESTATE_DIR=*|FF7_SAVESTATE_TEST=*|FF7_WATCHDOG=*|FF7_RUN_TIMEOUT=*|FF7_FFNX_TOML_SET=*|FF7_RUN_PREP=*|FF7_WORLDMAP_*=*) ;; *) envs+=("$v") ;; esac
  done < <(env | grep '^FF7_' | LC_ALL=C sort || true)
  envs+=(FF7_GUEST_BASE="$base" FF7_SAVESTATE_DIR="$ssdir" FF7_SAVESTATE_TEST="$test" FF7_WATCHDOG="$WATCHDOG")
  {
    echo "[run_headless_mac] $(date '+%Y-%m-%d %H:%M:%S') $BIN"
    echo "[run_headless_mac] FF7_GUEST_BASE=$base FF7_WATCHDOG=$WATCHDOG FF7_RUN_TIMEOUT=$TIMEOUT FF7_SAVESTATE_TEST=$test FF7_SAVESTATE_DIR=$ssdir"
    echo "[run_headless_mac] env -i ${envs[*]}"
  } | tee -a "$LOG"
  set +e
  env -i "${envs[@]}" perl -e 'alarm shift @ARGV; exec @ARGV or die "exec: $!"' "$TIMEOUT" "$BIN" "$GAME_DIR" "$@" 2>&1 | tee -a "$LOG"
  RC=${PIPESTATUS[0]}
  set -e
  if [ "$RC" = 142 ]; then echo "[run_headless_mac] timed out after $TIMEOUT s (FF7_RUN_TIMEOUT)" | tee -a "$LOG"; fi
  echo "[run_headless_mac] exit $RC; log $LOG" | tee -a "$LOG"
  if [ "$FFNX" = 1 ]; then
    if [ -f "$GAME_DIR/FFNx.log" ]; then cp "$GAME_DIR/FFNx.log" "${LOG%.log}.FFNx.log"; else : > "${LOG%.log}.FFNx.log"; fi
    echo "[run_headless_mac] FFNx.log: ${LOG%.log}.FFNx.log (run directory $GAME_DIR)" | tee -a "$LOG"
  fi
}

# movies_ok: --ffmpeg runs: FFNx's FFmpeg player opened the eidoslogo movie (VP8 + Vorbis) and a movie ran to its end.
movies_ok() {
  local f="${LOG%.log}.FFNx.log"
  grep -qE 'INFO: prepare_movie: data/movies/eidoslogo\.avi; vp8/vorbis ' "$f" || { echo "no FFmpeg prepare_movie line for eidoslogo.avi"; return 1; }
  grep -qF 'TRACE: movie end' "$f" || { echo "no 'movie end' in FFNx.log"; return 1; }
}

# watchers_stopped LOG: a run that reached the teardown with the watchdog on (FF7_WATCHDOG, every run here) logs its
# watcher threads stopped there, none left (src/host/ff7_crash.c ff7_stop_watchdog: on the Switch a watcher still
# running at the exit means svcExitProcess and no relaunch). Prints why not and returns 1 otherwise.
watchers_stopped() {
  local log="$1"
  grep -qF '[ff7] teardown (' "$log" || return 0
  [ "${WATCHDOG:-0}" -gt 0 ] 2>/dev/null || return 0
  grep -qE '^\[ff7\] teardown: [1-9][0-9]* watcher thread\(s\) stopped after [0-9]+ ms$' "$log" \
    || { echo "the teardown did not stop every watcher thread (no '[ff7] teardown: N watcher thread(s) stopped' line, or some left)"; return 1; }
}

# check_ffnx: the last FFNx run passed (see the header); prints why not and returns 1 otherwise.
# a piece of music started (NxAudioEngine::playMusic, FFNx audio.cpp; the credits' Prelude before
# the title), not just the engine reading its config
MUSIC_RE='NxAudioEngine::playMusic: '
check_ffnx() {
  local why=() music
  [ "$RC" = 0 ] || why+=("exit $RC, not 0")
  grep -qF '[nx-test] title reached after' "$LOG" || why+=("no '[nx-test] title reached'")
  grep -qE '^\[nx-test\] cursor [0-9]+ -> [0-9]+$' "$LOG" || why+=("no '[nx-test] cursor'")
  ! grep -qE 'SIGSEGV|SIGBUS' "$LOG" || why+=("crash report")
  local w; w="$(watchers_stopped "$LOG")" || why+=("$w")
  if [ "$FFMPEG" = 1 ]; then local m; m="$(movies_ok)" || why+=("$m"); fi
  music="$(grep -E "$MUSIC_RE" "${LOG%.log}.FFNx.log" | head -n 1 || true)"
  [ -n "$music" ] || why+=("no NxAudioEngine::playMusic trace in FFNx.log")
  grep -E '^\[nx-test\] (title reached|cursor)' "$LOG" | sed 's/^/[run_headless_mac]   /'
  [ -z "$music" ] || echo "[run_headless_mac]   music: $music"
  if [ ${#why[@]} -ne 0 ]; then echo "[run_headless_mac] FAIL: ${why[*]}"; return 1; fi
  return 0
}

# applog_ok: FFNx.log holds every byte FFNx logged (S1c Task 27: its lines wait in a buffer in play), after a normal exit
# and after a forced crash alike. The count is the runner's own.
applog_ok() {
  local n have
  n="$(sed -nE 's/^\[m3-test\] FFNx\.log: ([0-9]+) bytes logged$/\1/p' "$LOG" | tail -n 1)"
  have="$(wc -c <"${LOG%.log}.FFNx.log" | tr -d ' ')"
  [ -n "$n" ] || { echo "no '[m3-test] FFNx.log: N bytes logged' line"; return 1; }
  [ "$n" = "$have" ] || { echo "FFNx.log is not complete: $have of $n bytes"; return 1; }
  echo "FFNx.log complete: $n bytes"
}

# check_m3: the last --m3 run passed: exit 0, every step logged, the exit step reached, no crash report. With
# FF7_TEST_ABORT=<seconds> or segv:<seconds> (src/host/ff7_crash.c) the run is a forced crash: only the crash report and FFNx.log are checked.
check_m3() {
  local why=() applog
  if applog="$(applog_ok)"; then echo "[run_headless_mac]   $applog"; else why+=("$applog"); fi
  if [ -n "${FF7_TEST_ABORT:-}" ]; then
    [ "$RC" != 0 ] || why+=("exit 0 from a forced crash")
    grep -qE '^\[ff7\] FAULT: signal (6|11) ' "$LOG" || why+=("no crash report")
    if [ ${#why[@]} -ne 0 ]; then echo "[run_headless_mac] FAIL: ${why[*]}"; return 1; fi
    return 0
  fi
  [ "$RC" = 0 ] || why+=("exit $RC, not 0")
  grep -qF "[m3-test] FF7_TEST_M3=$M3:" "$LOG" || why+=("no '[m3-test] FF7_TEST_M3=$M3' line")
  if [ "$TIMECYCLE" = 1 ]; then   # the clock was set up from the fixture, at the guest addresses it names, and ran
    grep -qF "[m3-test] time cycle: the clock ran and wrote all eight addresses" "$LOG" || why+=("the clock never advanced (no '[m3-test] time cycle: the clock ran' line)")
    grep -qE 'INFO: time cycle: clock addresses options 0xe00000 minutes 0xe00001 hours 0xe00002 days 0xe00003 months 0xe00004 month chars 0xe00005 0xe00006 0xe00007' \
      "${LOG%.log}.FFNx.log" || why+=("no 'time cycle: clock addresses' line in FFNx.log")
  fi
  if [ "$M3" = quickmenu ]; then
    # M3 Task 11: the run ends by the quick menu's Quit (exit 0 through the teardown), not an exit step; these lines
    # appear in this order
    grep -qE '^\[m3-test\] step [0-9]+: wait_exit: ' "$LOG" || why+=("the wait_exit step was not reached")
    local at=0 n l
    # The pause (FF7_QUICKMENU_PAUSE, on): held while open, the game's counters frozen for 3 s, running again after the
    # close; slot 1 saved in the hold, loaded and saved again with the game running, loaded in the hold (one frame
    # draws it, then held again).
    for l in '[quickmenu] on: open with' '[quickmenu] pause: on' '[quickmenu] overlay: on' '[quickmenu] open' '[quickmenu] paused (mode' \
             '[m3-test] pause: frozen' '[quickmenu] save state: slot 1' '[savestate] saving at host stack depth' \
             '[quickmenu] close' '[quickmenu] resumed (mode' '[m3-test] pause: running again' \
             '[savestate] loading at host stack depth' '[savestate] saving at host stack depth' \
             '[quickmenu] open' '[quickmenu] paused (mode' '[quickmenu] load state: slot 1' '[savestate] loading at host stack depth' \
             '[quickmenu] pause: a state was loaded' '[quickmenu] paused again' \
             '[quickmenu] quit to launcher' '[ff7] exit to launcher' '[ff7] teardown (quickmenu quit)' '[ff7] teardown done'; do
      n="$(grep -nF -- "$l" "$LOG" | cut -d: -f1 | awk -v a="$at" '$1 > a { print; exit }')"
      if [ -z "$n" ]; then why+=("no '$l' after line $at"); break; fi
      at="$n"
    done
    # every save and load, in the hold or not, at one host stack depth (the same safe point)
    local depths
    depths="$(grep -oE '^\[savestate\] (saving|loading) at host stack depth [0-9]+' "$LOG" | awk '{print $NF}' | sort -u | tr '\n' ' ')"
    [ "$(wc -w <<<"$depths" | tr -d ' ')" = 1 ] || why+=("save/load host stack depths differ: $depths")
    grep -E '^\[quickmenu\] |^\[m3-test\] pause: ' "$LOG" | sed 's/^/[run_headless_mac]   /'
  elif [ "$M3" = movie_quit ]; then
    # the script's last call runs the teardown in the movie and ends the run (no exit step)
    local at=0 n l
    for l in '[m3-test] movie open: ' '[ff7] teardown (test_m3 movie_quit)' '[ffnx] teardown: a movie was still open (' \
             '[ff7] teardown done' '[m3-test] after the teardown: no movie open'; do
      n="$(grep -nF -- "$l" "$LOG" | cut -d: -f1 | awk -v a="$at" '$1 > a { print; exit }')"
      if [ -z "$n" ]; then why+=("no '$l' after line $at"); break; fi
      at="$n"
    done
    grep -E '^\[m3-test\] (movie open|after the teardown)|^\[ffnx\] teardown: a movie' "$LOG" | sed 's/^/[run_headless_mac]   /'
  else
    grep -qE '^\[m3-test\] step [0-9]+: exit 0 ' "$LOG" || why+=("the exit step was not reached")
  fi
  if [ "$M3" = hotkeys ]; then   # boosters.txt's damaged value and its button given twice: off, a line each
    grep -qF "[hotkeys] hotkey_slow=l9 not understood" "$LOG" || why+=("no line for the damaged hotkey")
    grep -qF "[hotkeys] hotkey_battles=l3: that button has a hotkey before it" "$LOG" || why+=("no line for the button given twice")
  fi
  [ "$M3" != movie_speed ] || grep -E '^\[m3-test\] (movie speed|after the movie)' "$LOG" | sed 's/^/[run_headless_mac]   /'
  if [ "$M3" = movie_files ]; then
    local want; want="$(tr ';' '\n' <<<"$FF7_TEST_MOVIES" | grep -c .)"
    [ "$(grep -cE '^\[m3-test\] movie file .*: played to its end, ' "$LOG")" = "$want" ] || why+=("not all $want movie files were played to their end")
    [ "$MOVIES_OWN" = 0 ] || ! grep -qE '^\[m3-test\] movie file .*, 0\.0 s of sound$' "$LOG" || why+=("a movie file played without its sound")
    grep -E '^\[m3-test\] movie file' "$LOG" | sed 's/^/[run_headless_mac]   /' || true
  fi
  if [ "$M3" = savestate_movie ]; then
    local at=0 n l
    for l in '[m3-test] movie open: ' '[savestate] loading at host stack depth' '[savestate] load: the open movie (' \
             '[m3-test] after the load: no movie open'; do
      n="$(grep -nF -- "$l" "$LOG" | cut -d: -f1 | awk -v a="$at" '$1 > a { print; exit }')"
      if [ -z "$n" ]; then why+=("no '$l' after line $at"); break; fi
      at="$n"
    done
    grep -E '^\[m3-test\] (movie open|after the load)|^\[savestate\] load: the' "$LOG" | sed 's/^/[run_headless_mac]   /'
  fi
  ! grep -qF '[m3-test] FAIL' "$LOG" || why+=("a step failed")
  if [ "$FFMPEG" = 1 ]; then local m; m="$(movies_ok)" || why+=("$m"); fi
  ! grep -qE 'SIGSEGV|SIGBUS' "$LOG" || why+=("crash report")
  local w; w="$(watchers_stopped "$LOG")" || why+=("$w")
  if [ "$M3" = field ]; then
    grep -qE '^\[m3-test\] field: mode [0-9]+, location \(map id\) [0-9]+' "$LOG" || why+=("no '[m3-test] field:' line")
    grep -qF '[m3-test] widescreen: aspect_ratio=2 widescreen_enabled=1 enable_uncrop=1' "$LOG" || why+=("no widescreen line")
    # the built-in letter-width fix: said once, and the four widths are 10 (src/host/ff7_font_width.h)
    [ "$(grep -cF '[font] letter widths m w M W 8 -> 10' "$LOG")" = 1 ] || why+=("the '[font] letter widths ... 8 -> 10' line is not there exactly once")
    grep -qF '[m3-test] font widths m w M W: 10 10 10 10' "$LOG" || why+=("the m w M W widths are not 10")
  fi
  case "$M3" in savestate|savestate_save|savestate_battle_save)
    grep -qE '^\[m3-test\] savemap checksum at the save: 0x' "$LOG" || why+=("no savemap checksum at the save") ;;
  esac
  if [ "$M3" = soak ]; then   # M3 Task 12: the loop ran, cycled a state, logged every minute and ended itself
    grep -qE '^\[soak\] min [0-9]+: heap free -?[0-9]+ MB used -?[0-9]+ MB, threads [0-9]+, saves [0-9]+ loads [0-9]+, battles [0-9]+, mode [0-9]+, frames p50/p99 ' "$LOG" || why+=("no [soak] minute line")
    grep -qE '^\[soak\] done: ' "$LOG" || why+=("no [soak] done line")
    grep -qE '^\[soak\] cycle 1 done: saves 1 loads 1' "$LOG" || why+=("no completed state cycle")
    ! grep -qE '^\[soak\] FAIL' "$LOG" || why+=("[soak] FAIL")
    grep -E '^\[soak\] ' "$LOG" | sed 's/^/[run_headless_mac]   /'
  fi
  # S1c Task 34: the field tiles' native code said its state, and where it was checked nothing differed
  grep -qE '^\[field\] FF7_FIELD_NATIVE=' "$LOG" || why+=("no '[field] FF7_FIELD_NATIVE=' line")
  ! grep -qE '^\[field\] check: .* DIFFERENT' "$LOG" || why+=("the native field tiles differ from the lifted ones")
  if [ -n "${FF7_FIELD_NATIVE_CHECK:-}" ] && [ "$M3" = field ]; then
    grep -qE '^\[field\] check: calls compared: ' "$LOG" || why+=("no '[field] check: calls compared' line")
  fi
  # S1c Task 35: the same for the engine's matrix functions, which run in every mode
  ! grep -qE '^\[engine\] check: .* DIFFERENT' "$LOG" || why+=("the native matrix functions differ from the lifted ones")
  if [ -n "${FF7_FIELD_NATIVE_CHECK:-}" ] && [ "${FF7_FIELD_NATIVE:-1}" != 0 ]; then
    grep -qE '^\[engine\] check: mode ' "$LOG" || why+=("no '[engine] check: mode' line")
  fi
  case "$M3" in worldmap_camera*) grep -E '^\[m3-test\] battle (camera|state)|^\[shims\] (made|state:)' "$LOG" | sed 's/^/[run_headless_mac]   /' || true ;; esac
  if [ "$M3" = worldmap_battle ]; then
    [ "$(grep -cF '[m3-test] world map: the battle is over' "$LOG")" = 2 ] || why+=("not two battles fought to their end")
  fi
  { grep -E '^\[engine\] ' "$LOG" | grep -vE '^\[engine\] check: mode ' | sed 's/^/[run_headless_mac]   /'; } || true
  # the last line of each mode
  { grep -E '^\[engine\] check: mode ' "$LOG" | awk '{ l[$4] = $0 } END { for (m in l) print l[m] }' | sed 's/^/[run_headless_mac]   /'; } || true
  { grep -E '^\[field\] (FF7_FIELD_NATIVE|background|0x)' "$LOG" | sed 's/^/[run_headless_mac]   /'; } || true
  { grep -E '^\[field\] check: calls compared: ' "$LOG" | tail -n 1 | sed 's/^/[run_headless_mac]   /'; } || true
  if [[ "$M3" = worldmap* ]]; then   # S1c Task 19
    grep -qE '^\[m3-test\] world map: mode 2, map type [0-9]+, progress ' "$LOG" || why+=("no '[m3-test] world map:' line")
    ! grep -qF 'runs interpreted' "${LOG%.log}.FFNx.log" || why+=("FFNx.log: a function runs interpreted")
    grep -qE '^\[world\] FF7_WORLD_NATIVE=' "$LOG" || why+=("no '[world] FF7_WORLD_NATIVE=' line")
    ! grep -qE '^\[world\] check: .* DIFFERENT' "$LOG" || why+=("a native terrain function's result differs from the lifted one's")
    [ -z "${FF7_WORLD_NATIVE_CHECK:-}" ] || grep -qE '^\[world\] check: calls compared: ' "$LOG" || why+=("no '[world] check: calls compared' line")
    { grep -E '^\[world\] (FF7_WORLD_NATIVE|terrain|0x)' "$LOG" | sed 's/^/[run_headless_mac]   /'; } || true
    { grep -E '^\[world\] check: calls compared: ' "$LOG" | tail -n 1 | sed 's/^/[run_headless_mac]   /'; } || true
    if [ -n "${FF7_WORLDMAP_PROFILE:-}" ]; then
      grep -qE '^\[mods\] .* [0-9.]+: ' "$LOG" || why+=("no mod was loaded")
      ! grep -qF '[mods] skipped' "$LOG" || why+=("a mod was skipped")
      # the mesh that the run is for must be there: without it the checks of its counts have nothing to look at
      if { [ "$M3" = worldmap_return ] || grep -qx 'enable_worldmap_external_mesh = true' "$GAME_DIR/FFNx.toml"; } \
         && [ "${FF7_WORLDMAP_LOADS:-}" != 0/0 ] && ! grep -qE 'FF7_WORLDMESH_KEEP(=0|: loaded: )' "${LOG%.log}.FFNx.log"; then
        why+=("a mod profile was given and no external world mesh was loaded (is enable_worldmap_external_mesh=true in FF7_FFNX_TOML_SET?)")
      fi
    fi
    grep -E '^\[m3-test\] world map: |^\[boosters\] defaults' "$LOG" | sed 's/^/[run_headless_mac]   /'
    { grep -oE '^nx: perf: mode 2 n .*\| (wmesh|terrain) .*' "$LOG" | sed -E 's/^(nx: perf: mode 2 n [^|]*).*\| present [^|]*\| (.*)$/\1| \2/;s/^/[run_headless_mac]   /'; } || true
    { grep -hE 'External world mesh|FF7_WORLDMESH' "${LOG%.log}.FFNx.log" | sed 's/^/[run_headless_mac]   /'; } || true
  fi
  if [ "$M3" = worldmap_return ]; then   # S1c Task 28: 17 visits (the menu's is none); a mod's mesh is loaded for the first and for 4 with another key
    local visits loads again f="${LOG%.log}.FFNx.log"
    visits="$(grep -cE '^\[m3-test\] world visit ' "$LOG" || true)"
    [ "$visits" = 17 ] || why+=("$visits world visits, not 17")
    loads="$(grep -cF 'FF7_WORLDMESH_KEEP: loaded: ' "$f" || true)"; again="$(grep -cF 'FF7_WORLDMESH_KEEP: used again: ' "$f" || true)"
    if grep -qF 'FF7_WORLDMESH_KEEP=1' "$f" && [ "$loads" != 0 ] && [ -z "${FF7_TEST_HEAP_MB:-}" ]; then
      [ "$loads/$again" = "${FF7_WORLDMAP_LOADS:-5/11}" ] || why+=("the mesh was loaded/used again $loads/$again times, not ${FF7_WORLDMAP_LOADS:-5/11}")
    fi
    { grep -E '^\[m3-test\] world visit ' "$LOG" | sed 's/^/[run_headless_mac]   /'; } || true
  fi
  if [ "$M3" = mods ]; then   # M3 Task 7: the test profile's two mods loaded, the redirect and the delayed hext said so
    grep -qE '^\[mods\] DataTest "M3 data test" 1\.0: ' "$LOG" || why+=("no '[mods] DataTest' line")
    grep -qiE '^\[path\] .*kernel\.bin -> .*/DataTest/data/lang-en/kernel/KERNEL\.BIN \(mod\)' "$LOG" || why+=("no '[path] ... KERNEL.BIN -> .../DataTest/... (mod)' line")
    grep -qF '[hext] delayed 1 write(s) after 3000 ms' "$LOG" || why+=("no '[hext] delayed 1 write(s) after 3000 ms' line")
    ! grep -qF '[mods] skipped' "$LOG" || why+=("a mod was skipped")
  fi
  if [ "$M3" = savestate ]; then   # M3-R19: a state with an unknown shim key is refused, nothing committed
    grep -qF '[m3-test] savestate_unknown_shim_key_refused passed' "$LOG" || why+=("savestate_unknown_shim_key_refused did not pass")
    grep -qF '[m3-test] savestate_camera_refused passed' "$LOG" || why+=("savestate_camera_refused did not pass")
    for t in outside device iro mode long_path; do
      grep -qF "[m3-test] savestate_ffnx_files_${t}_refused passed" "$LOG" || why+=("savestate_ffnx_files_${t}_refused did not pass")
    done
    grep -qF '[savestate] refused: ffnx-files names a path outside the game and save-state folders' "$LOG" || why+=("no ffnx-files refusal line")
    grep -qF '[savestate] refused: unknown shim key' "$LOG" || why+=("no '[savestate] refused: unknown shim key' line")
  fi
  case "$M3" in savestate|savestate_resume|savestate_movie|savestate_lang_resume)
    grep -qE '^\[m3-test\] savemap checksum after the load: 0x[0-9A-F]+, at the save 0x[0-9A-F]+: equal$' "$LOG" \
      || why+=("no equal savemap checksum after the load") ;;
  esac
  case "$M3" in savestate_lang_refused|savestate_lang_resume|savestate_mod_refused)   # M4b-R45: the next field loads after it
    grep -qE '^\[m3-test\] field transition: [0-9]+ -> [0-9]+ .*, 5 s there, no crash$' "$LOG" || why+=("no field transition") ;;
  esac
  if [ "$M3" = savestate_lang_refused ]; then   # M4b-R45: refused for the language ($LANG_MADE: the state's), nothing loaded
    grep -qF '[m3-test] savestate_lang_refused passed' "$LOG" || why+=("savestate_lang_refused did not pass")
    grep -qF "[savestate] refused: made in $LANG_MADE (" "$LOG" || why+=("no '[savestate] refused: made in $LANG_MADE (' line")
    grep -qF "[savestate] Cannot load the state: This save state was made with the game in $LANG_MADE. Set the language back to $LANG_MADE to load it." "$LOG" \
      || why+=("no 'Cannot load the state: ... made with the game in $LANG_MADE ...' line")
    ! grep -qF 'unknown shim key' "$LOG" || why+=("an 'unknown shim key' line")
    ! grep -qF '[savestate] State loaded' "$LOG" || why+=("the state was loaded")
    grep -E '^\[savestate\] (refused|Cannot load)' "$LOG" | sed 's/^/[run_headless_mac]   /' || true
  fi
  if [ "$PAIR" = savestate_mod ] && [ "$M3" != savestate_save ]; then
    grep -qF '[battle] set-up code changed (a mod?)' "$LOG" || why+=("the mod did not change the battle set-up's call")
    if [ "$M3" = savestate_mod_refused ]; then
      grep -qF '[savestate] refused: unknown shim key' "$LOG" || why+=("not refused for the calls' host functions")
      [ "$(grep -cE '^\[savestate\] a mod sends the call at 0x(00429B90|0040B308) to code of its own' "$LOG")" = 2 ] || why+=("no line for each of the mod's calls")
      ! grep -qF '[savestate] State loaded' "$LOG" || why+=("the state was loaded")
    fi
    grep -E '^\[savestate\] (a mod|refused|Cannot)' "$LOG" | sed 's/^/[run_headless_mac]   /' || true
  fi
  if [ "$M3" = savestate_resume ]; then
    # the host stack depth the state was saved at (run 1) is the one it is loaded at (run 2)
    local d1 d2
    d1="$(sed -n 's/^\[savestate\] saving at host stack depth \([0-9]*\).*/\1/p' "$SAVE_LOG" | tail -n 1)"
    d2="$(sed -n 's/^\[savestate\] loading at host stack depth \([0-9]*\).*/\1/p' "$LOG" | tail -n 1)"
    echo "[run_headless_mac]   host stack depth: saved at $d1 (run 1), loaded at $d2 (run 2)"
    { [ -n "$d1" ] && [ "$d1" = "$d2" ]; } || why+=("host stack depth differs or is missing between the runs ('$d1' vs '$d2')")
  fi
  grep -E '^\[m3-test\] (mode .* reached|field:|widescreen:|savemap checksum|savestate_unknown)' "$LOG" | sed 's/^/[run_headless_mac]   /'
  if [ ${#why[@]} -ne 0 ]; then echo "[run_headless_mac] FAIL: ${why[*]}"; return 1; fi
  return 0
}

if [ "$FFNX" = 1 ]; then
  BASES=("${FF7_GUEST_BASE:-0x10000000000}")
  [ "$ALL" = 1 ] && BASES=(0x10000000000 0x18000000000 0x10080000000)
  SUMMARY=(); FAILS=0; DIRS=(); PAIR="$M3"
  for b in "${BASES[@]}"; do
    M3="$PAIR"   # the last base's pair left its second run's name
    make_run_dir; DIRS+=("${RUN_ROOT:-$GAME_DIR}")
    if [ "$PAIR" = savestate_mod ]; then   # script|quickboot|the mod
      for spec in 'savestate_save|newgame|none' 'savestate_resume|resume 1|game' 'savestate_resume|resume 1|blank' 'savestate_mod_refused|resume 1|own'; do
        IFS='|' read -r M3 qb kind <<<"$spec"
        call_mod "$kind"
        export FF7_TEST_M3="$M3" FF7_QUICKBOOT="$qb"
        run_one "$b" "$GAME_DIR/savestates" 0 "$@"
        [ "$M3" = savestate_save ] && SAVE_LOG="$LOG"
        if check_m3; then ok=PASS; else ok=FAIL; FAILS=$((FAILS + 1)); fi
        SUMMARY+=("$ok  m3 $M3, mod: $kind, at $b  (exit $RC, $(basename "$LOG"))")
      done
      continue
    fi
    if [ "$PAIR" = savestate_lang ]; then
      # M4b-R45 (see the header): language|script|quickboot|the language the run must name as the state's
      for spec in '1|savestate_save|newgame|' '2|savestate_lang_refused|resume 1|English' '2|savestate_save|newgame|' \
                  '1|savestate_lang_refused|resume 1|Français' '2|savestate_lang_resume|resume 1|'; do
        IFS='|' read -r lang M3 qb LANG_MADE <<<"$spec"
        sed -i.bak -e "s/^game_language = .*/game_language = $lang/" "$GAME_DIR/FFNx.toml"; rm -f "$GAME_DIR/FFNx.toml.bak"
        grep -qx "game_language = $lang" "$GAME_DIR/FFNx.toml" || { echo "error: FFNx.toml: could not set game_language = $lang" >&2; exit 1; }
        echo "[run_headless_mac] FFNx.toml: game_language = $lang (savestate_lang)"
        export FF7_TEST_M3="$M3" FF7_QUICKBOOT="$qb"
        run_one "$b" "$GAME_DIR/savestates" 0 "$@"
        if check_m3; then ok=PASS; else ok=FAIL; FAILS=$((FAILS + 1)); fi
        SUMMARY+=("$ok  m3 $M3, game_language $lang, at $b  (exit $RC, $(basename "$LOG"))")
      done
      continue
    fi
    if [ "$PAIR" = worldmap_camera_setting ]; then   # script|analogue controls|the host's block
      for spec in 'worldmap_camera_off_save|false|48000000-48100000' 'worldmap_camera_off_load|false|5E000000-5E100000' \
                  'worldmap_camera_on|true|48000000-48100000' 'worldmap_camera_off_refused|false|5E000000-5E100000'; do
        IFS='|' read -r M3 val hole <<<"$spec"
        sed -i.bak -e "s/^enable_analogue_controls = .*/enable_analogue_controls = $val/" "$GAME_DIR/FFNx.toml"; rm -f "$GAME_DIR/FFNx.toml.bak"
        grep -qx "enable_analogue_controls = $val" "$GAME_DIR/FFNx.toml" || { echo "error: FFNx.toml: could not set enable_analogue_controls" >&2; exit 1; }
        export FF7_TEST_M3="$M3" FF7_TEST_GUEST_HOLE="$hole"
        run_one "$b" "$GAME_DIR/savestates" 0 "$@"
        if check_m3; then ok=PASS; else ok=FAIL; FAILS=$((FAILS + 1)); fi
        SUMMARY+=("$ok  m3 $M3, analogue controls $val, at $b  (exit $RC, $(basename "$LOG"))")
      done
      continue
    fi
    if [ "$PAIR" = worldmap_camera ]; then   # upstream 2.0.64: see the header
      M3=worldmap_camera_save
      export FF7_TEST_M3="$M3" FF7_TEST_GUEST_HOLE=48000000-48100000
      run_one "$b" "$GAME_DIR/savestates" 0 "$@"
      if check_m3; then ok=PASS; else ok=FAIL; FAILS=$((FAILS + 1)); fi
      SUMMARY+=("$ok  m3 $M3 (pair run 1) at $b  (exit $RC, $(basename "$LOG"))")
      M3=worldmap_camera_load
      export FF7_TEST_M3="$M3" FF7_TEST_GUEST_HOLE=5E000000-5E100000,20000000-20020000
    fi
    # savestate_holes: savestate_resume with a host block in the guest window, at another place in each run (Switch 1)
    [ "$PAIR" = savestate_holes ] && export FF7_TEST_GUEST_HOLE=48000000-48100000
    if [ "$PAIR" = savestate_holes ] || [ "$PAIR" = savestate_resume ] || [ "$PAIR" = savestate_battle_resume ] || [ "$PAIR" = savestate_movie ]; then
      # the cross-launch pair (M3 Task 6): run 1 saves slot 1 (savestate_save; savestate_battle_save: after the first
      # field's battle, M3-R23), run 2 starts in the same run directory with FF7_QUICKBOOT="resume 1" and must load it
      M3=savestate_save; [ "$PAIR" = savestate_battle_resume ] && M3=savestate_battle_save
      export FF7_TEST_M3="$M3" FF7_QUICKBOOT=newgame
      run_one "$b" "$GAME_DIR/savestates" 0 "$@"
      if check_m3; then ok=PASS; else ok=FAIL; FAILS=$((FAILS + 1)); fi
      SUMMARY+=("$ok  m3 $M3 (pair run 1) at $b  (exit $RC, $(basename "$LOG"))")
      grep -E '^\[shims\] made ' "$LOG" | sed 's/^/[run_headless_mac]   run 1: /' || true
      SAVE_LOG="$LOG"
      M3=savestate_resume
      export FF7_TEST_M3=savestate_resume FF7_QUICKBOOT="resume 1"
      [ "$PAIR" = savestate_holes ] && export FF7_TEST_GUEST_HOLE=5E000000-5E100000,20000000-20020000
      if [ "$PAIR" = savestate_movie ]; then   # run 2 presses New Game itself (the opening plays) and loads in it
        M3=savestate_movie
        export FF7_TEST_M3=savestate_movie FF7_QUICKBOOT=off
      fi
    fi
    run_one "$b" "$GAME_DIR/savestates" 0 "$@"
    [ "$M3" = savestate_resume ] && { grep -E '^\[shims\] (made|state:)|refused: unknown shim key' "$LOG" | sed 's/^/[run_headless_mac]   run 2: /' || true; }
    if [ -n "$M3" ]; then
      if check_m3; then ok=PASS; else ok=FAIL; FAILS=$((FAILS + 1)); fi
      SUMMARY+=("$ok  m3 $M3 at $b  (exit $RC, $(basename "$LOG"))")
    else
      if check_ffnx; then ok=PASS; else ok=FAIL; FAILS=$((FAILS + 1)); fi
      SUMMARY+=("$ok  title + cursor + music at $b  (exit $RC, $(basename "$LOG"))")
    fi
  done
  echo
  echo "[run_headless_mac] --ffnx summary:"
  printf '  %s\n' "${SUMMARY[@]}"
  if [ "$FAILS" = 0 ]; then
    rm -rf "${DIRS[@]}"
    echo "[run_headless_mac] --ffnx: all ${#SUMMARY[@]} runs passed"
    exit 0
  fi
  echo "[run_headless_mac] --ffnx: $FAILS of ${#SUMMARY[@]} runs FAILED; run directories kept: ${DIRS[*]}"
  exit 1
fi

if [ "$ALL" = 0 ]; then
  run_one "${FF7_GUEST_BASE:-0x10000000000}" "${FF7_SAVESTATE_DIR:-$BUILD/savestates}" "${FF7_SAVESTATE_TEST:-0}" "$@"
  exit "$RC"
fi

# ---- --all-bases: the regression run ----
A=0x10000000000; C=0x18000000000; B=0x10080000000
SS="$(mktemp -d "$BUILD/allbases.XXXXXX")"    # fresh: a stale slot never turns a save into a load
mkdir "$SS/a" "$SS/b" "$SS/c"
SUMMARY=(); FAILS=0
# expect WHAT LINE [LINE...]: the last run ended at exit 93, logged every LINE and no crash report
expect() {
  local ok=PASS what="$1" l
  shift
  if [ "$RC" != 93 ] || grep -qE 'SIGSEGV|SIGBUS' "$LOG"; then ok=FAIL; fi
  for l in "$@"; do grep -qF -- "$l" "$LOG" || { ok=FAIL; echo "[run_headless_mac] missing: $l"; }; done
  [ "$ok" = PASS ] || FAILS=$((FAILS + 1))
  SUMMARY+=("$ok  $what  (exit $RC, $(basename "$LOG"))")
}
# the load runs also refuse damaged and crafted states first, each committing nothing (M3 Task 6 and its fix
# round 1, src/host/ff7_savestate.c test_refusals), and check the host functions' renumbering by name and by COM
# vtable (#133, test_shims); states made in another language are refused, naming it (M4b-R45, test_language)
REFUSED=('[savestate] test: savestate_refuse_commits_nothing passed'
         '[savestate] test: savestate_cross_build_refused passed'
         '[savestate] refused: made by build'
         '[savestate] test: savestate_free_len4_refused passed'
         '[savestate] refused: R_FREE has a length that is not 8 + 8n'
         '[savestate] test: savestate_vregions_len_refused passed'
         '[savestate] refused: R_VREGIONS has a length that is not a multiple of 8'
         '[savestate] test: savestate_files_plen_overrun_refused passed'
         '[savestate] refused: R_FILES has a path past the record'"'"'s end'
         '[savestate] test: savestate_files_mode_no_nul_refused passed'
         '[savestate] refused: R_FILES has a mode without a NUL'
         '[savestate] test: savestate_files_path_outside_refused passed'
         '[savestate] refused: R_FILES names a path outside the game and save-state folders'
         '[savestate] test: savestate_free_range_outside_refused passed'
         '[savestate] test: savestate_vregions_range_outside_refused passed'
         '[savestate] test: savestate_files_mode_a_refused passed'
         '[savestate] test: savestate_files_mode_rplus_refused passed'
         '[savestate] test: savestate_files_slot_range_refused passed'
         '[savestate] test: savestate_files_dotdot_refused passed'
         '[savestate] test: savestate_files_device_refused passed'
         '[savestate] test: savestate_files_mods_rb_allowed passed'
         '[savestate] test: savestate_files_mods_rbplus_refused passed'
         '[savestate] test: savestate_files_modcache_rb_allowed passed'
         '[savestate] test: savestate_files_modcache_rbplus_refused passed'
         '[savestate] test: savestate_cwd_device_refused passed'
         '[savestate] refused: R_CWD names a path with a device'
         '[savestate] test: savestate_layout_refused passed (it was made with another memory layout'
         '[savestate] test: savestate_graphics_refused passed (saved with other graphics settings'
         '[savestate] test: savestate_free_overlap_refused passed' '[savestate] test: savestate_free_outside_arena_refused passed'
         '[savestate] test: savestate_free_past_end_refused passed' '[savestate] test: savestate_free_falling_refused passed'
         '[savestate] test: savestate_free_empty_range_refused passed' '[savestate] test: savestate_free_unaligned_refused passed'
         '[savestate] test: savestate_regions_overlap_refused passed' '[savestate] test: savestate_regions_falling_refused passed'
         '[savestate] test: savestate_regions_outside_refused passed' '[savestate] test: savestate_regions_empty_refused passed'
         '[savestate] test: savestate_regions_unaligned_refused passed'
         '[savestate] test: savestate_saved_again passed'
         '[savestate] test: savestate_shims_recorded passed'
         '[savestate] test: savestate_shims_by_name passed'
         '[savestate] test: savestate_shims_names_decide passed'
         '[savestate] test: savestate_shims_by_vtable passed'
         '[savestate] test: savestate_lang_fr_refused passed'
         '[savestate] refused: made in Français (menu_fr.lgp), the game runs in English (menu_us.lgp)'
         '[savestate] test: savestate_lang_de_refused passed'
         '[savestate] test: savestate_lang_es_refused passed'
         '[savestate] test: savestate_lang_unknown_refused passed'
         '[savestate] refused: made in another language (menu_xx.lgp), the game runs in English (menu_us.lgp)'
         '[savestate] test: savestate_lang_en_in_fr_refused passed'
         '[savestate] refused: made in English (menu_us.lgp), the game runs in Français (menu_fr.lgp)'
         '[savestate] test: savestate_lang_same_accepted passed')
STOP='[ffnx] STOP: game called gfx::lock'
for b in $A $C $B; do
  run_one $b "$SS/n" 0 "$@";   expect "stop point at $b" "$STOP"
done
run_one $A "$SS/a" 1 "$@";     expect "save slot 99 at $A" "[savestate] saved slot 99"
run_one $B "$SS/b" 1 "$@";     expect "save slot 99 at $B" "[savestate] saved slot 99"
run_one $C "$SS/c" 1 "$@";     expect "save slot 99 at $C" "[savestate] saved slot 99"
run_one $B "$SS/a" 1 "$@";     expect "load slot 99 saved at $A, at $B" "[savestate] loaded slot 99, checksum ok" "${REFUSED[@]}"
run_one $C "$SS/a" 1 "$@";     expect "load slot 99 saved at $A, at $C" "[savestate] loaded slot 99, checksum ok" "${REFUSED[@]}"
for o in b c; do
  other=$B; [ $o = c ] && other=$C
  set +e
  "$PY" -I "$ROOT/tools/ss_compare.py" "$SS/a/slot99.ff7s" "$SS/$o/slot99.ff7s" 2>&1 | tee "$SS/compare-a-$o.txt"
  rc=${PIPESTATUS[0]}
  set -e
  if [ "$rc" = 0 ]; then ok=PASS; else ok=FAIL; FAILS=$((FAILS + 1)); fi
  SUMMARY+=("$ok  ss_compare: state saved at $A vs at $other  ($SS/compare-a-$o.txt)")
done
# a host block in the guest window (Switch 1): in the arena, elsewhere in it, in the VirtualAlloc range, in the unused gap
IN_ARENA=46000000-46100000; IN_ARENA2=52340000-52440000; IN_VM=5E340000-5E440000; IN_GAP=20000000-20100000
HOLE_ARENA=('[savestate] test: savestate_over_hole_refused passed' '[savestate] test: savestate_list_over_hole_refused passed'
            '[savestate] test: savestate_list_across_hole_refused passed'
            '[savestate] test: savestate_beside_hole_accepted passed' '[savestate] test: savestate_around_hole_accepted passed')
HOLE_VM=('[savestate] test: savestate_region_over_hole_refused passed' '[savestate] test: savestate_region_beside_hole_accepted passed')
LOADED=("[savestate] loaded slot 99, checksum ok" '[savestate] test: savestate_saved_again passed')
mkdir "$SS/h"
FF7_TEST_GUEST_HOLE=$IN_ARENA run_one $B "$SS/h" 1 "$@";          expect "save slot 99 at $B, a block at $IN_ARENA" "[savestate] saved slot 99" "the usual layout, 1 in the arena"
FF7_TEST_GUEST_HOLE=$IN_ARENA2 run_one $C "$SS/h" 1 "$@";         expect "load it with one at $IN_ARENA2" "${LOADED[@]}" "${HOLE_ARENA[@]}"
FF7_TEST_GUEST_HOLE=$IN_VM,$IN_GAP run_one $A "$SS/h" 1 "$@";     expect "load it with blocks at $IN_VM,$IN_GAP" "${LOADED[@]}" "${HOLE_VM[@]}"
run_one $A "$SS/h" 1 "$@";                                        expect "load it with none" "${LOADED[@]}"
FF7_TEST_GUEST_HOLE=$IN_ARENA run_one $C "$SS/a" 1 "$@";          expect "load the state saved with none, a block at $IN_ARENA" "${LOADED[@]}" "${HOLE_ARENA[@]}"
set +e
"$PY" -I "$ROOT/tools/ss_compare.py" "$SS/a/slot99.ff7s" "$SS/h/slot99.ff7s" 2>&1 | tee "$SS/compare-a-h.txt"
rc=${PIPESTATUS[0]}
set -e
if [ "$rc" = 0 ]; then ok=PASS; else ok=FAIL; FAILS=$((FAILS + 1)); fi
SUMMARY+=("$ok  ss_compare: state saved with no host block vs with one  ($SS/compare-a-h.txt)")
# a block in the part the game uses: its memory moves, as on another phone. The real load (its stack check too) is refused for that,
# both ways round, before any crafted state is tried
moved_refused() {
  if [ "$RC" = 96 ] && grep -qxF '[savestate] test FAILED: cannot load slot 99: it was made with another memory layout; save it again in this one' "$LOG" &&
     ! grep -qE '^\[savestate\] test: savestate_|SIGSEGV|SIGBUS' "$LOG"; then ok=PASS; else ok=FAIL; FAILS=$((FAILS + 1)); fi
  SUMMARY+=("$ok  $1: refused  (exit $RC, $(basename "$LOG"))")
}
IN_USE=34000000-34100000; mkdir "$SS/m"
FF7_TEST_GUEST_HOLE=$IN_USE run_one $C "$SS/a" 1 "$@";            moved_refused "load the state saved with none where the game's memory moved"
FF7_TEST_GUEST_HOLE=$IN_USE run_one $C "$SS/m" 1 "$@";            expect "save slot 99 where the game's memory moved" "[savestate] saved slot 99" 'game memory moved to'
run_one $A "$SS/m" 1 "$@";                                        moved_refused "load that state in the usual layout"
# after the comparisons: the refusals at the third base too
run_one $A "$SS/c" 1 "$@";     expect "load slot 99 saved at $C, at $A" "[savestate] loaded slot 99, checksum ok" "${REFUSED[@]}"
echo
echo "[run_headless_mac] --all-bases summary (states in $SS):"
printf '  %s\n' "${SUMMARY[@]}"
if [ "$FAILS" = 0 ]; then
  rm -rf "$SS"
  echo "[run_headless_mac] --all-bases: all ${#SUMMARY[@]} checks passed (deleted $SS)"
  exit 0
fi
echo "[run_headless_mac] --all-bases: $FAILS of ${#SUMMARY[@]} checks FAILED; states and comparisons kept in $SS"
exit 1
