#!/usr/bin/env bash
# Builds and runs tests/nx/test_nx_pure.c on the host: src/nx/nx_pure.c, nx_pad_map.c, nx_display.c, nx_display_target.c, nx_files.c, nx_exit_handoff.c, nx_thread_reg.c and nx_frames.c, nx_rumble.c (heap split, launch check and refusal, boot-failure messages, env.txt
# loader, pad/keyboard mapping, display/focus steps, the window size per console, the game files check, the exit hand-off, the thread registry, the exit decision, the HD rumble mapping, the way back to the loader, the process modes with their next load and the TLS spike's verdict (M4a); no Horizon includes), and src/host/ff7_pad_capture.h (the quick
# menu's open combo and its hold on the pad: header only). Output goes to build/test_nx_pure.
# usage: bash tools/test_nx_pure.sh
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
O="$ROOT/build/test_nx_pure"; mkdir -p "$O"
CC="${CC:-clang}"
"$CC" -O1 -g -Wall -Werror -I"$ROOT/src/nx" -I"$ROOT/src/host" "$ROOT/src/nx/nx_pure.c" "$ROOT/src/nx/nx_pad_map.c" "$ROOT/src/nx/nx_display.c" "$ROOT/src/nx/nx_display_target.c" "$ROOT/src/nx/nx_files.c" "$ROOT/src/nx/nx_exit_handoff.c" "$ROOT/src/nx/nx_thread_reg.c" "$ROOT/src/nx/nx_frames.c" "$ROOT/src/nx/nx_rumble.c" "$ROOT/tests/nx/test_nx_pure.c" -o "$O/test_nx_pure"
"$O/test_nx_pure"
# src/nx/nx_perf.c (FF7_PERF=1's aggregator, S1c): mode slots, the frame split, the interpreter's top functions, the lines
"$CC" -O1 -g -Wall -Werror -I"$ROOT/src/nx" "$ROOT/src/nx/nx_perf.c" "$ROOT/tests/nx/test_nx_perf.c" -o "$O/test_nx_perf"
"$O/test_nx_perf"
# src/host/ff7_perf.c's hitch lines end to end (its own clock): nested spans, file calls, the game frame to render frame
# pairing, the next render frames' maxima and command split
"$CC" -O1 -g -Wall -Werror -DFF7_PERF_TEST_CLOCK=1 -I"$ROOT/src/nx" -I"$ROOT/src/host" -I"$ROOT/src/hle" "$ROOT/src/host/ff7_perf.c" "$ROOT/src/host/ff7_refresh.c" "$ROOT/src/host/ff7_shown.c" "$ROOT/src/host/ff7_pace.c" "$ROOT/src/nx/nx_perf.c" "$ROOT/src/hle/ff7_path_index.c" "$ROOT/tests/nx/test_ff7_perf_hitch.c" -lpthread -o "$O/test_ff7_perf_hitch"
"$O/test_ff7_perf_hitch"
# FF7_GPU_PASSES and FF7_SCENE_FORMAT through src/host/ff7_perf.c: the views' roles, results two frames late, a full queue, the windows
"$CC" -O1 -g -Wall -Werror -DFF7_PERF_TEST_CLOCK=1 -DFF7_PERF_PROBES=1 -I"$ROOT/src/nx" -I"$ROOT/src/host" -I"$ROOT/src/hle" "$ROOT/src/host/ff7_perf.c" "$ROOT/src/host/ff7_refresh.c" "$ROOT/src/host/ff7_shown.c" "$ROOT/src/host/ff7_pace.c" "$ROOT/src/nx/nx_perf.c" "$ROOT/src/hle/ff7_path_index.c" "$ROOT/tests/nx/test_ff7_perf_passes.c" -lpthread -o "$O/test_ff7_perf_passes"
"$O/test_ff7_perf_passes"
# src/host/ff7_scene_format.h (FF7_SCENE_FORMAT, patches/ffnx/nx-0047): the setting, alt's turns, when the target may change; and
# FF7_GPU_PASSES' setting
"$CC" -O1 -g -Wall -Werror -I"$ROOT/src/host" "$ROOT/tests/nx/test_scene_format.c" -o "$O/test_scene_format"
"$O/test_scene_format"
# the format without the setting: RGB10A2 on Switch 1 alone
scene_default() {   # scene_default <format> [the console's defines]
  local want="$1"; shift
  printf '#include "ff7_scene_format.h"\n_Static_assert(FF7_SCENE_DEFAULT == %s, "FF7_SCENE_FORMAT unset");\n' "$want" |
    "$CC" -Wall -Werror -Wno-unused-function "$@" -I"$ROOT/src/host" -fsyntax-only -x c -
}
scene_default FF7_SCENE_RGB10A2 -D__SWITCH__
scene_default FF7_SCENE_ASIS -D__SWITCH__ -D__SWITCH2__
scene_default FF7_SCENE_ASIS
scene_default FF7_SCENE_RGB10A2 -DFF7_SCENE_DEFAULT=FF7_SCENE_RGB10A2   # a test build's own: Switch 1's path on the Mac
# src/host/ff7_battle_res.h (FF7_BATTLE_RES, patches/ffnx/nx-0048): the setting, which size a battle is drawn at, when the target changes, alt's
# turns, a scissor's edges; the size without the setting: the screen's on Switch 1 alone
"$CC" -O1 -g -Wall -Werror -I"$ROOT/src/host" "$ROOT/tests/nx/test_battle_res.c" -o "$O/test_battle_res"
"$O/test_battle_res"
battle_default() {   # battle_default <size> [the console's defines]
  local want="$1"; shift
  printf '#include "ff7_battle_res.h"\n_Static_assert(FF7_BATTLE_DEFAULT == %s, "FF7_BATTLE_RES unset");\n' "$want" |
    "$CC" -Wall -Werror -Wno-unused-function "$@" -I"$ROOT/src/host" -fsyntax-only -x c -
}
battle_default FF7_BATTLE_SCREEN -D__SWITCH__
battle_default FF7_BATTLE_FULL -D__SWITCH__ -D__SWITCH2__
battle_default FF7_BATTLE_FULL
# src/host/ff7_rename.h (rename that replaces: Horizon's does not overwrite): with a failing-over-target hook and the real rename
"$CC" -O1 -g -Wall -Werror -I"$ROOT/src/host" "$ROOT/tests/nx/test_rename.c" -o "$O/test_rename"
"$O/test_rename"
# src/host/ff7_font_width.h (the built-in m/w/M/W width fix: the step-aside decision and the table states)
"$CC" -O1 -g -Wall -Werror -I"$ROOT/src/host" "$ROOT/tests/nx/test_font_width.c" -o "$O/test_font_width"
"$O/test_font_width"
# src/host/ff7_fb_keep.h (FF7_SWIRL_KEEP, patches/ffnx/nx-0023: framebuffer capture textures kept between captures):
# battles against a fake renderer (made once, taken again, black where the blit does not write), resizes, HDR, more
# captures than slots, double frees, shutdown; the uncovered areas tile the texture with the copy for every placement
"$CC" -O1 -g -Wall -Werror -I"$ROOT/src/host" "$ROOT/tests/nx/test_fb_keep.c" -o "$O/test_fb_keep"
"$O/test_fb_keep"
# src/host/ff7_tex_keep.h (FF7_TEXKEEP_MB, patches/ffnx/nx-0024: mod textures kept on the GPU after the game frees
# them): battle ends and field returns against a fake bgfx and mod overlay (made once, taken again), the exact key, the
# budget's order, a texture freed twice in one unload, one still held, the shutdown, off, a full table, a stale handle
"$CC" -O1 -g -Wall -Werror -I"$ROOT/src/host" "$ROOT/tests/nx/test_tex_keep.c" -o "$O/test_tex_keep"
"$O/test_tex_keep"
# src/host/ff7_pfile_mem.h (FF7_PFILES_RAM, patches/ffnx/nx-0025: the game's generated .p files kept in memory): the
# battle's 16 files made, closed and read back three times, the knob's text and the keys, "w+b" semantics, a reader
# that outlives a replacement, a dropped copy, and threads on one shared name (the table's lock)
"$CC" -O1 -g -Wall -Werror -I"$ROOT/src/host" "$ROOT/tests/nx/test_pfile_mem.c" -lpthread -o "$O/test_pfile_mem"
"$O/test_pfile_mem"
# src/host/ff7_world_cull.h (FF7_WORLDMESH_CULL, patches/ffnx/nx-0026: which copies of an external world mesh the camera
# and the light can see): the bend's bounds against the shaders' own formula, boxes inside, outside and touching each
# plane, around the camera, behind it and bent into view, the 3x3 grid, 120,000 random boxes (nothing seen is dropped)
"$CC" -O1 -g -Wall -Werror -I"$ROOT/src/host" "$ROOT/tests/nx/test_world_cull.c" -o "$O/test_world_cull"
# ... whose arithmetic must stay the shaders': the bend's radius and form, and no bend in the shadow map's pass
M="$ROOT/external/FFNx/misc"
if [ -f "$M/FFNx.common.sh" ]; then
  for l in 'float rp = -250000 * radiusScale;' 'cplx circle = rp * cplx_exp(cplx_scale(plane, 1.0 / rp)) - cplx_new(rp, 0);' \
           '#define cplx_exp(z) (exp(z.x) * cplx_new(cos(z.y), sin(z.y)))'; do
    grep -qF "$l" "$M/FFNx.common.sh" || { echo "error: FFNx.common.sh's ApplySphericalWorld changed (no '$l'): check src/host/ff7_world_cull.h against it" >&2; exit 1; }
  done
  grep -qF 'pos = mul(mul(lightViewProjMatrix, worldView), vec4(pos.xyz, 1.0));' "$M/FFNx.shadowmap.vert" && ! grep -q ApplySphericalWorld "$M/FFNx.shadowmap.vert" \
    || { echo "error: FFNx.shadowmap.vert's position changed: check src/host/ff7_world_cull.h's light test against it" >&2; exit 1; }
  # the lean lit program (nx-0028) bends the same way, and looks the shadow up from the unbent position too
  if [ -f "$M/FFNx.lighting.lite.vert" ]; then
    for l in 'if (WMFlags.x > 0.0) pos.xyz = ApplySphericalWorld(viewPos.xyz, WMFlags.x);' \
             'v_shadow0 = mul(liteShadowMatrix, vec4(viewPos.xyz + unit * liteShadow.z, 1.0));'; do
      grep -qF "$l" "$M/FFNx.lighting.lite.vert" || { echo "error: FFNx.lighting.lite.vert's position or shadow lookup changed (no '$l'): check src/host/ff7_world_cull.h and ff7_light.h against it" >&2; exit 1; }
    done
  else
    echo "error: FFNx.lighting.lite.vert is missing (patches/ffnx/nx-0028)" >&2; exit 1
  fi
  echo "test_world_cull: the shaders' bend is the one it was written for"
else
  echo "test_world_cull: external/FFNx not here: the shaders' text was not checked"
fi
"$O/test_world_cull"
# src/host/ff7_world_horizon.h (FF7_WORLDMESH_HORIZON, patches/ffnx/nx-0029: which pieces of an external world mesh are behind
# the world's bend): the rooms for flat triangles and a GPU's sine, closed ground from five sides, and 600 random cameras with 60
# boxes each, every point of a dropped box followed back along its sight line through the shaders' formula (checked above)
"$CC" -O1 -g -Wall -Werror -I"$ROOT/src/host" "$ROOT/tests/nx/test_world_horizon.c" -o "$O/test_world_horizon"
"$O/test_world_horizon"
# src/host/ff7_tex_alpha.h (nx-0029: does a texture let anything through): every block format's alpha, packed by hand
"$CC" -O1 -g -Wall -Werror -I"$ROOT/src/host" "$ROOT/tests/nx/test_tex_alpha.c" -o "$O/test_tex_alpha"
"$O/test_tex_alpha"
# src/host/ff7_world_merge.h (FF7_WORLDMESH_MERGE, patches/ffnx/nx-0030: neighbouring pieces of an external world mesh as one
# draw): the sorted index buffer holds every triangle once, and which pieces a run may join, case by case and on 20,000 random lists
"$CC" -O1 -g -Wall -Werror -I"$ROOT/src/host" "$ROOT/tests/nx/test_world_merge.c" -o "$O/test_world_merge"
"$O/test_world_merge"
# src/host/ff7_world_keep.h (FF7_WORLDMESH_KEEP, patches/ffnx/nx-0031: an external world mesh stays loaded between visits): the
# files each map and story step asks for, every pair of them the same or not, the memory and texture numbers to the byte, when to look
"$CC" -O1 -g -Wall -Werror -I"$ROOT/src/host" "$ROOT/tests/nx/test_world_keep.c" -o "$O/test_world_keep"
"$O/test_world_keep"
# src/host/ff7_load_drain.h (FF7_GL_LOAD_DRAIN, patches/ffnx/nx-0032: a load's texture uploads end inside the load frame): the
# threshold and the stop to the unit, never held, in a movie or after a save state, and the limit on frames that load for ever
"$CC" -O1 -g -Wall -Werror -I"$ROOT/src/host" "$ROOT/tests/nx/test_load_drain.c" -o "$O/test_load_drain"
"$O/test_load_drain"
# src/host/ff7_refresh.h and ff7_refresh.c (FF7_PERF's "shown" part, patches/bgfx/nx-0011 and nx-0012): when the display refreshes, from a few
# samples of its signal at 60 Hz and other rates, silent and jumping; the GPU's stamps on the CPU's counter, results that come late or
# never; the refresh each picture is seen at; threads
"$CC" -O1 -g -Wall -Werror -DFF7_PERF_TEST_CLOCK=1 -I"$ROOT/src/host" "$ROOT/src/host/ff7_refresh.c" "$ROOT/tests/nx/test_refresh.c" -lpthread -o "$O/test_refresh"
"$O/test_refresh"
# src/nx/nx_refresh.c on stand-ins for libnx (tests/nx/refresh_host): nothing with FF7_PACE=0 and no FF7_PERF, the event through a vi session
# of its own (vi:u, else vi:s) or the window's by display id, each refused or silent, all of it closed once and in order, the
# waiting in its budget; HOME, a dock change to 50 Hz and back, a stop, the teardown; the GPU's counter read, refused, slow, moved;
# the default of each console
"$CC" -O1 -g -Wall -Werror -DFF7_PERF_TEST_CLOCK=1 -I"$ROOT/tests/nx/refresh_host" -I"$ROOT/src/nx" -I"$ROOT/src/host" "$ROOT/src/nx/nx_refresh.c" "$ROOT/src/host/ff7_refresh.c" "$ROOT/src/host/ff7_pace.c" "$ROOT/tests/nx/test_nx_refresh.c" -o "$O/test_nx_refresh"
"$O/test_nx_refresh"
for how in system display event ownsilent ids rate refused silent leave pace gpu default; do "$O/test_nx_refresh" "$how"; done
"$CC" -O1 -g -Wall -Werror -D__SWITCH2__=1 -I"$ROOT/src/nx" "$ROOT/src/nx/nx_refresh.c" "$ROOT/tests/nx/test_nx_refresh_switch2.c" -o "$O/test_nx_refresh_switch2"
"$O/test_nx_refresh_switch2"
# src/host/ff7_pace.h and ff7_pace.c (FF7_PACE, patches/ffnx/nx-0036: the frame limiter keeps its distance from the refreshes): from every
# place, slow frames, stops, other rates and paces, a queue call that does not follow; a model of the way to the screen with late
# frames replaced by the next; the knob, its turns and the label
"$CC" -O1 -g -Wall -Werror -DFF7_PERF_PROBES=1 -DFF7_PERF_TEST_CLOCK=1 -I"$ROOT/src/host" "$ROOT/src/host/ff7_pace.c" "$ROOT/src/host/ff7_shown.c" "$ROOT/src/host/ff7_refresh.c" "$ROOT/tests/nx/test_pace.c" -o "$O/test_pace"
"$O/test_pace"
# FF7_PACE=1 against 0 in play: loads, hitches, frames not drawn, a GPU time that wanders, a full queue, a TV at 59.94 Hz
"$CC" -O1 -g -Wall -Werror -DFF7_PERF_PROBES=1 -DFF7_PERF_TEST_CLOCK=1 -I"$ROOT/src/host" "$ROOT/src/host/ff7_pace.c" "$ROOT/src/host/ff7_shown.c" "$ROOT/src/host/ff7_refresh.c" "$ROOT/tests/nx/test_pace_scenes.c" -lpthread -o "$O/test_pace_scenes"
"$O/test_pace_scenes"
# src/nx/nx_freeze_rules.h (FF7_PERF's freeze watcher, S1c Task 27): when a counter that stands still is worth a picture, the two budgets,
# HOME and a program held from outside; the walk up a paused thread's stack: its bounds, a broken chain, a loop; the lines
"$CC" -O1 -g -Wall -Werror -fsanitize=address,undefined -I"$ROOT/src/nx" "$ROOT/tests/nx/test_freeze.c" -o "$O/test_freeze"
"$O/test_freeze"
# src/nx/nx_freeze.c on a made-up kernel (tests/nx/freeze_host): its pictures, the stop from any thread at any moment, each call refused in
# turn (the resume too, for a while and for ever), a fault in the watcher: no thread is ever left paused, and nothing but the
# registers and the stack is touched while one is
for s in address,undefined thread; do
  "$CC" -O1 -g -Wall -Werror -fsanitize=$s -I"$ROOT/tests/nx/freeze_host" -I"$ROOT/src/nx" -I"$ROOT/src/host" "$ROOT/src/nx/nx_freeze.c" "$ROOT/tests/nx/test_nx_freeze.c" -lpthread -o "$O/test_nx_freeze"
  for m in "" off pause context resume never fault closed budget stuck; do "$O/test_nx_freeze" $m; done
done
# src/nx/nx_cardtime.c on a made-up device table: the card's calls per thread and window with the file of the longest, the table put
# back; four threads at work under the thread sanitizer
"$CC" -O1 -g -Wall -Werror -fsanitize=address,undefined -I"$ROOT/tests/nx/freeze_host" -I"$ROOT/src/nx" -I"$ROOT/src/host" -I"$ROOT/src/mods" "$ROOT/src/nx/nx_cardtime.c" "$ROOT/tests/nx/test_nx_cardtime.c" -lpthread -o "$O/test_nx_cardtime"
"$O/test_nx_cardtime"
"$CC" -O1 -g -Wall -Werror -fsanitize=thread -I"$ROOT/tests/nx/freeze_host" -I"$ROOT/src/nx" -I"$ROOT/src/host" -I"$ROOT/src/mods" "$ROOT/src/nx/nx_cardtime.c" "$ROOT/tests/nx/test_nx_cardtime.c" -lpthread -o "$O/test_nx_cardtime_tsan"
"$O/test_nx_cardtime_tsan" threads
# src/nx/libdrm_nouveau/source/nouveau.c (our copy of the OpenGL driver's buffer code) and src/nx/nx_gl_bocache.c
# (FF7_GL_BOCACHE, S1c Task 32) against stand-ins for libnx's nv calls and a small GPU (tests/nx/nv_host): the library's calls
# with the knob at 0; no buffer out before the submission after its last use has passed, numbers that wrap or are missing, a
# second channel; imported, exported and mapped ones; the caps, a full heap, a refusal; random loads whose every texture is
# looked at; nothing left at the end. Then with the address sanitizer, and the threads' part with the thread sanitizer
L="$ROOT/src/nx/libdrm_nouveau"
bocache_build() {   # bocache_build <output> [compiler options]
  local out="$1"; shift
  "$CC" -O1 -g -Wall -Werror -Wno-unused-function "$@" -I"$ROOT/tests/nx/nv_host" -I"$L/include" -I"$L/source" -I"$ROOT/src/nx" -I"$ROOT/src/host" \
    "$L/source/nouveau.c" "$ROOT/src/nx/nx_gl_bocache.c" "$ROOT/tests/nx/test_gl_bocache.c" -lpthread -o "$out"
}
bocache_build "$O/test_gl_bocache" -fsanitize=address,undefined
"$O/test_gl_bocache"
bocache_build "$O/test_gl_bocache_tsan" -fsanitize=thread
"$O/test_gl_bocache_tsan" threads
# src/host/ff7_light.h (patches/ffnx/nx-0027 and nx-0028: FFNx's lights on the CPU side): the world map's model lights under
# an external mesh's camera; FF7_LIGHT_LEAN: the knob, its turns, which draws the lean program takes, its uniforms (the lean
# formula against FFNx's), the light's box (whole texels, growth, what the camera sees)
"$CC" -O1 -g -Wall -Werror -I"$ROOT/src/host" "$ROOT/tests/nx/test_light.c" -o "$O/test_light"
"$O/test_light"
# nx_files.c's Switch 1 variant: the game requires the OpenGL ES shader set (shaders/FFNx.flat.gles.vert), not Vulkan's
"$CC" -O1 -g -Wall -Werror -DNX_FILES_GLES=1 -I"$ROOT/src/nx" "$ROOT/src/nx/nx_files.c" "$ROOT/tests/nx/test_nx_files_gles.c" -o "$O/test_nx_files_gles"
"$O/test_nx_files_gles"
# nx_log.c (tests/nx/nx_log_host/switch.h for libnx): ff7.log's stdio is buffered (no SD write from the printing thread),
# written by nx_log_sync_game (stderr, then stdout), nx_log_close, and the exception handler's no-wait flush; in play (S1c
# Task 27) the syncs: every 5 s, only a file with something new, none under the log's lock, the close after one in progress
"$CC" -O1 -g -Wall -Werror -I"$ROOT/tests/nx/nx_log_host" -I"$ROOT/src/nx" "$ROOT/src/nx/nx_log.c" "$ROOT/src/nx/nx_pure.c" "$ROOT/tests/nx/test_nx_log_stdio.c" -lpthread -o "$O/test_nx_log_stdio"
rm -rf "$O/nx_log_stdio_run"; mkdir -p "$O/nx_log_stdio_run"
"$O/test_nx_log_stdio" "$O/nx_log_stdio_run"
# a start with an nx.log of 4 MB (it goes on) and one over it (kept as nx.prev.log); a card that refuses its rename, a folder that
# refuses every change, a start before that was cut short
for n in "4194304 0" "5242881 0" "5242881 1" "5242881 2" "5242881 3"; do
  rm -rf "$O/nx_log_long_run"; mkdir "$O/nx_log_long_run"
  "$O/test_nx_log_stdio" "$O/nx_log_long_run" $n
done
# a start after an unclean end: the marker's ff7.log line, and the exception handler's line at nx.log's end (in a log that is kept
# as nx.prev.log at this very start too)
for n in "after 0" "crash 0" "after 100000" "crash 100000" "crash 5242881"; do
  rm -rf "$O/nx_log_long_run"; mkdir "$O/nx_log_long_run"
  "$O/test_nx_log_stdio" "$O/nx_log_long_run" $n
done
# ... and as Switch 2 has it: no play rule, since no exception handler writes there what waits
"$CC" -O1 -g -Wall -Werror -D__SWITCH2__=1 -I"$ROOT/tests/nx/nx_log_host" -I"$ROOT/src/nx" "$ROOT/src/nx/nx_log.c" "$ROOT/src/nx/nx_pure.c" "$ROOT/tests/nx/test_nx_log_stdio.c" -lpthread -o "$O/test_nx_log_stdio_s2"
rm -rf "$O/nx_log_stdio_run"; mkdir -p "$O/nx_log_stdio_run"
"$O/test_nx_log_stdio_s2" "$O/nx_log_stdio_run"
