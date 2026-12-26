# Upstream sync log

Upstream: <https://github.com/bhuiyah/ff7-recomp-android> (remote `upstream`).

Last upstream commit reviewed: `49fc394` (2.0.74).

## Classes

- **engine**: changes under `src/hle`, `src/host`, `src/interp`, `src/mods`, `src/ffnx_*`, `patches` (including `patches/pcrecomp`), and the lifter in `external/pcrecomp/tools/lift` (changed through `patches/pcrecomp`, there is no top-level `tools/lift`). Cherry-pick.
- **launcher**: changes to the Android Kotlin/Java launcher app. Port by hand to the Switch launcher.
- **server**: the community-setups server (Cloudflare Worker + D1). Review separately.
- **android-only**: Gradle, Android platform glue, companion/second-screen features, Play-store bits. Skip.

Second-screen/companion functionality is dropped entirely in this fork.
So are touch controls for it and the launcher's Steam sign-in, for good (the maintainer, 2026-12-26): the Switch has no second screen, and
the game is built on a PC from the player's own files, so a sign-in on the console would have nothing to do. Skip such commits without asking.

## Procedure

1. `git fetch upstream`
2. `git log 617385b..upstream/main --stat` (replace `617385b` with the last reviewed commit)
   For non-main branches: `git log --stat upstream/community-server` (it is an orphan branch, so there is no `617385b..` range).
3. Classify each commit into the table below. A commit that touches several classes gets one row per class.
4. Cherry-pick engine commits, port launcher commits by hand, skip android-only ones.
   - **Part of a mixed commit**: `git cherry-pick -n <commit>`, then drop the paths you don't
     want with `git restore --staged --worktree <paths>`, then `git commit -c <commit>` (keep
     upstream's message and name the upstream commit in it).
   - **Audio**: upstream's AAudio code lives in `src/hle/ff7_dsound.c`. This fork has no AAudio
     output (`src/hle/ff7_audio_out_aaudio.c` was removed with Android, M4a Task 7): skip upstream
     hunks to the AAudio parts of `ff7_dsound.c`; pick the mixer's other hunks as usual.
   - **Android removed** (M4a Task 7): `android/`, `src/android/`, `companion.cpp`/`companion_render.cpp`
     and upstream's Android tools (`build_all.sh`, `make_device_kit.py`, `build_headless.sh`, the
     adb/NDK scripts) are not in this fork.
     - To read the launcher's Java/Kotlin for a launcher item, use `git show upstream/main:android/<path>`
       or the read-only upstream checkout `~/repos/ff7-recomp-android`.
     - `tests/ff7_text/ff7_text_test.py` reads `android/app/src/main/java/com/ff7recomp/GameFont.java`:
       run it in an upstream checkout (`~/repos/ff7-recomp-android`), not here.
     - An upstream commit that touches a deleted file shows as a modify/delete conflict on a pick:
       resolve it by keeping the file deleted (`git rm <path>`).
   - **pcrecomp patch naming** (R15): `patches/pcrecomp` holds upstream's numbered patches
     (`NNNN-<slug>.patch`, upstream's names, unchanged) and ours (`nx-NNNN-<slug>.patch`).
     `tools/setup.sh` applies all upstream numbered patches first, in order, then ours, in
     order, and refuses any other name. Our changes always go in a new `nx-NNNN` patch (the
     next free number), never into an upstream one. If a new upstream patch conflicts with one
     of ours, fix ours.
   - **bgfx and FFNx patch naming**: `patches/bgfx` and `patches/ffnx` follow the same rule as pcrecomp:
     upstream's `NNNN-<slug>.patch` in order, then ours, `nx-NNNN-<slug>.patch`, in order. (Our bgfx patches
     were renamed `nx-0001`/`nx-0002` when upstream added its own `0010` in 2.0.18.)
   - **FFNx patch changes** (`tools/ffnx_edit_android.py`, `patches/ffnx`): rebuild the FFNx headless build
     (`bash tools/build_headless_mac.sh --ffnx`), then `bash tools/refresh_manifests_mac.sh --check`. On a
     difference, refresh (no `--check`), commit `config/ffnx_manifests/` naming the cause, re-lift
     (`bash tools/lift_local.sh "<install>"`) and rebuild. `--check` masks the host-shim hook targets (a shim VA
     is a hash that includes the build id, so every rebuild moves it): a refresh is needed only when the masked
     compare differs (`--exact` is the old every-byte rule), and after a refresh `--check` gives 10 of 10 equal.
   - **Lifter changes** (upstream patches that touch `external/pcrecomp/tools/lift`):
     `bash tools/setup.sh`, then re-lift with
     `bash tools/lift_local.sh "<FINAL FANTASY VII install dir>"`, then the full check below.
     `tools/setup.sh` refuses to reset an `external/<repo>` that holds unexported work: export
     it first (`git add -N` new files, then `git -C external/<repo> diff --binary HEAD > patches/...`),
     or pass `--force` to discard it.
   - **After any engine pick**: run the lint (must exit 0)
     `"$PY" tools/lint_guest_casts.py external/pcrecomp/runtime/win32hle external/pcrecomp/runtime/recomp32 src/hle src/host src/mods src/interp src/ffnx_bridge`,
     then `bash tools/nx_check.sh --full` (its fast tier runs the same lint). Both must pass
     before the pick is pushed.
5. Update "Last upstream commit reviewed" above.

## Commits after 617385b (reviewed to 5e7234a, M4a Task 5)

Range reviewed: `617385b..5e7234a` (2.0.11–2.0.21), 12 commits. One row per class. Status: **picked** (our
commit), **port in M4b** (a launcher item for the Switch launcher, by hand), **skipped**.

| Upstream commit | Class | What | Status |
|---|---|---|---|
| `562e903` 2.0.11 (#106) | launcher | Cache refresh after app/mod updates (`refreshCaches`, `modcache.stamps`, "Clear it after updates"), keyed on the kit version | port in M4b |
| `562e903` | android-only | Picture-in-picture (`GameActivity`, `AndroidManifest.xml`), version, release image | skipped |
| `c5209b6` 2.0.12 (#106) | engine | `docs/NOTES.md` hunk (Mod Trimmer notes) | picked: `7cac2a9` |
| `c5209b6` | launcher | Mod Trimmer (`ModTrimmer.java`, `LauncherActivity`, `ModLibrary`, native `src/android/mod_trim.cpp`: port to `src/launcher/`) | port in M4b |
| `c5209b6` | android-only | gradle, release images | skipped |
| `09e9e4f` 2.0.13 (#107) | engine | Movie skip no longer soft-locks scenes waiting for a movie frame: `tools/ffnx_edit_android.py`, `tests/movie_skip/` | picked: `5e9e08d` |
| `09e9e4f` | android-only | gradle | skipped |
| `acfbd8f` 2.0.14 (#111) | engine | Accented letters as UTF-8: `src/ffnx_port/ff7_text_utf8.h`, `battle_menu.cpp`, `savestate_ffnx.cpp`, `tests/ff7_text/` | picked: `0f81402` |
| `acfbd8f` | android-only | `src/ffnx_port/companion.cpp` (companion-only, removed by M4a Task 7), gradle, image | skipped |
| `7d44826` 2.0.15 (#112) | launcher | Save files on the Save states page: move, swap, delete Save 1-10 (`SaveFiles.java`, `PsxSaves`, `LauncherActivity`) | port in M4b |
| `7d44826` | android-only | gradle, images | skipped |
| `1c4d5bc` 2.0.16, `15bc9d8` 2.0.17 (#114) | engine | CRT styles, curvature and vignette (`crt_style`, `crt_curvature`, `crt_vignette`): `tools/ffnx_edit_android.py` | picked: `d7a9a61`, `580df20` |
| `1c4d5bc`, `15bc9d8` | launcher | The Display settings for them (`GameInstall`, `LauncherActivity`) | port in M4b |
| `1c4d5bc`, `15bc9d8` | android-only | README, gradle, images, `TestControl` | skipped |
| `df8065e`, `0664cdc` 2.0.18 (#116) | engine | Sound-mod voice limit (64 voices) and channel-6 stream leak: the `audio.cpp` entries of `tools/ffnx_edit_android.py`, ported by hand in upstream's final (`0664cdc`) form (M4a-R13's exception) | picked: `02a6513` |
| `df8065e`, `0664cdc` (#114) | skipped by decision | librashader and RetroArch shader presets: `slang.cpp`, `patches/bgfx/0010-slang-preset-hook.patch`, `src/third_party/librashader/`, `build_librashader.sh`, the `renderer.cpp` slang edit, the `ffnx.cmake`/`ffnx_boot.cpp` lines, `SlangShaders.java`, the launcher page, `make_device_kit.py`/`build_all.sh`/`setup.ps1` lines | skipped |
| `df8065e`, `0664cdc` | android-only | README, gradle, images, `TestControl` | skipped |
| `8dc3450` 2.0.19 (#113) | engine | Long field animations stay visible at 60/120 FPS: `tools/ffnx_edit_android.py` | picked: `5f7f2ce` |
| `8dc3450` | android-only | gradle, image | skipped |
| `932c841` 2.0.20 | engine | `src/ffnx_port/battle_menu.cpp` hunk (all-targets switch, target flags; a shared file, kept per spec §5 decision 6) | picked: `bd8695a` |
| `932c841` | android-only | Second screen: `BattleHud`, `CompanionView`, `GameActivity`; README, images | skipped |
| `5e7234a` 2.0.21 | android-only | Second screen: `CompanionView` button sizes | skipped |

Skipped by decision: **librashader** (RetroArch `.slangp` presets, 2.0.18, #114): Claude's ruling at planning; Zak
OK'd 2026-12-04. It is a Rust library with no Horizon build; revisit if it ever builds for Horizon.

Follow-ups of this sync:
- `patches/bgfx` renamed our two patches `nx-0001-static-vulkan`, `nx-0002-vulkan-startup-traces` (`3d55745`), since
  upstream now uses `0010`.
- The FFNx edits changed FFNx's code patches, so `config/ffnx_manifests/` was refreshed on the Mac and the game
  re-lifted (see NX_NOTES "FFNx patch manifests").
- `tools/nx_check.sh --fast` runs `tests/movie_skip` (needs `game/`; `19f0b29`).
- The movie skip reads FFNx's `movie_frames`, which a build without FFmpeg (the Mac headless builds) did not
  define: `src/ffnx_port/movies_no_ffmpeg.cpp` defines it as 0 (`2cdef73`; upstream's edit unedited).

## Commits after 5e7234a (reviewed to c8202c6, M4b Task 17)

Range reviewed: `5e7234a..c8202c6` (2.0.22–2.0.39), 18 commits. One row per class. Status as above, plus
**ported** (our launcher commit), **needs adaptation** (an engine change that cannot be taken unedited; left out for a
ruling), **adapted** (a fork commit carrying upstream's change in the fork's form, M4b-R33: the picks stay unedited),
**deferred to M5/M6**. Every pick is upstream's lines unedited; where a commit was split inside a file, whole
hunks were left out (named in the row and in the pick's message). Every `docs/NOTES.md` hunk of the range was picked
(the file is upstream's notes and equals upstream's at `c8202c6`); for a commit whose other parts are not taken, that is
its only pick ("docs only").

| Upstream commit | Class | What | Status |
|---|---|---|---|
| `6218a39` 2.0.22 | engine | `boosters.cpp` catch-up at normal speed (#123); `ff7_text_utf8.h` icon glyphs (#121); `mods.cpp`/`mods.h` `ff7_mods_redirect_nth` and the `tools/ffnx_edit_android.py` field model list fallback (#122); the edit script's channel-6 fixes (#116); `battle_menu.cpp` (all but its last hunk); `ff7_headless_main.c` `ff7r_display_hz` (merged beside the fork's `pad_inject`); NOTES | picked: `9f3f5da`; Switch glue `9fb02f9` (`ff7r_display_hz = 0` in `src/nx/nx_platform.c`, as `2cdef73` did for `movie_frames`). Note (M4b-R36): `9fb02f9`'s message cites "upstream 2.0.22 (#123, `7548ff9`)". `7548ff9` is on no branch (a dangling object in a local clone with 2.0.22's subject, not upstream's history): the upstream commit is `6218a39`, and its pick is `9f3f5da`. The message is not reworded (that would rewrite 16 commits whose shas this table cites) |
| `6218a39` | engine | `battle_menu.cpp`'s last hunk, `ff7_bm_filter_pad` (the D-pad follows the bottom screen's battle menu): it writes `0xDC3C94/98/9C` through raw guest casts (3 `lint_guest_casts` findings; the fork reads and writes guest memory through `gva_ptr`) | needs adaptation (only Android's `ff7_android_main.cpp` calls it). S1b Task 5: the remnant, `Steer::move_only` and its two readers in `battle_menu.cpp`, is deleted (spec §6.3.6; nothing set it) |
| `6218a39` | engine | `mods.cpp` #115 (`drop_outdated_field_scripts`), called with `join(base, "../game")`: the fork builds no `..` path (`sibling()`, `ff7_paths_parent_from`); superseded by 2.0.36 | superseded: not taken; #115 is adapted from `b8df688` (`d76fc7e`, see there) |
| `6218a39` | launcher | #118 Quick Launch (start the game when the app is opened, not when the game is left back to the launcher) | ported (S1b Task 4): `nx_launcher_cold_start` (a start with no argument is from hbmenu) and `Play::quick_launch_now`; the host decides about 1 s after the first frame; a last run that ended uncleanly skips it (hold-B dropped 2026-12-19) |
| `6218a39` | android-only | #117 launcher rotation, #119 home-screen profile shortcuts, #120 storage write test (`Storage.probe`, `Reports`), `ff7_android_main.cpp`, `CompanionView`, `GameActivity`, gradle, images | skipped (design §3: storage, Report a problem, touch/second screen) |
| `f2f63f6` 2.0.23 (#124) | engine | Catch-up no longer stuck skipping 3 of 4 frames: `boosters.cpp`, NOTES | picked: `6ba8248` |
| `f2f63f6` | android-only | gradle | skipped |
| `718acda` 2.0.24 | engine | `battle_menu.cpp` `xmax` in `ff7_bm_json` (a shared file, kept per spec §5 decision 6), NOTES | picked: `94373d3` |
| `718acda` | android-only | `CompanionView` (bottom-screen command places), gradle, images | skipped |
| `b40aeed` 2.0.25 | android-only | `CompanionView` big target buttons, gradle, images | skipped (design §3: the second screen; docs only: `bc65cd6`) |
| `a79caa0` 2.0.26 (#124) | engine | Catch-up's own switch (`boosters.txt` `catchup=`) and FFNx's pacing banking owed time: `boosters.cpp`, `tools/ffnx_edit_android.py` | picked: `a171b43` |
| `a79caa0` | launcher | Settings > Frame rate "Skip frames to keep normal speed" (pref `catch_up`, default on), `writeBoosters`' `catchup=` | ported: `e451e9e` |
| `a79caa0` | android-only | `TestControl`, gradle, image | skipped |
| `ca96dfa` 2.0.27 (#124) | engine | An undrawn frame skips FFNx's CPU drawing work: `boosters.cpp`, `tools/ffnx_edit_android.py` (`renderer.cpp`, `gl/gl.cpp`), NOTES | picked: `5d0f1cf` |
| `cf78bf7` 2.0.28 (#125) | skipped by decision | RetroArch presets on OpenGL ES: `slang.cpp`, `patches/bgfx/0011-slang-preset-hook-gl.patch`, the edit script's `#114` block (not in this fork), `build_librashader.sh`, `SlangShaders.java`, the `LauncherActivity` lines; GLES besides (the Switch is Vulkan only) | skipped (librashader, as 2.0.18; docs only: `29457a7`) |
| `cf78bf7` | android-only | README, gradle, images | skipped |
| `fd563eb` 2.0.29 | engine | `rumble.cpp` "battle HP bars drop when the hit lands": `ff7_battle_hp_at_impact` reads the shown HP through a raw guest cast (a lint finding); its users are BattleHud and the bottom screen | needs adaptation (no user in this fork; docs only: `3ee97e5`) |
| `fd563eb` | engine + launcher | #120 Mods folder: `Storage`, `LauncherActivity`, `GameInstall`, `ModCatalog`, `Reports`, and its engine side (`FF7_MODS_DIR`/`FF7_FILES_DIR` in `ff7_boot.c`, `ff7_hext.cpp`, `mods.cpp`; the Switch launcher never sets them, and the `mods.cpp` hunks build `..` paths); `companion.cpp`, `GameActivity`, `TestControl`, gradle, images. The `src/` hunks are engine code, not Android-only | skipped by decision (design §3: storage; the engine side serves only that Android setting) |
| `252eefd` 2.0.30 | android-only | Bottom-screen battle commands, "Always the full view" (`CompanionView`, `GameActivity`, `LauncherActivity`), `TestControl`, gradle, images | skipped (design §3: the second screen; docs only: `6b400c1`) |
| `5ca4432` 2.0.31 (#127) | android-only | Game files copied into `Android/data/com.ff7recomp/files` (`GameInstall`, `LauncherActivity`), gradle, image | skipped (design §3: storage) |
| `a03d64f` 2.0.32 | android-only | Bottom screen's Limit list, gradle, image | skipped (design §3: the second screen) |
| `bdbca30` 2.0.33 (#128) | engine + launcher | RetroAchievements online, Casual: `achievements.cpp` (`ra-set.txt`, field id mirror), `RetroAchievementsLink.java`, `Achievements.java`, `LauncherActivity`, `GameActivity`, README, ROADMAP | deferred to M6 (achievements; M4b-R9 keeps `enable_steam_achievements` and `trace_achievement` false); no engine fix besides |
| `bdbca30` | android-only | gradle, images | skipped |
| `38fdc36` 2.0.34 | engine + launcher | 109 of 207 RA achievements: `achievements.cpp`, `RetroAchievementsLink`, `LauncherActivity` text, README, ROADMAP | deferred to M6 |
| `e0440f7` 2.0.35 (#129) | engine | `ff7_text_utf8.h`: a font code with no letter becomes U+E000 + code in the panels' JSON (the fork's other user, `savestate_ffnx.cpp`, passes `json=false`) | picked: `3ac3bb5` |
| `e0440f7` | android-only | `GameFont`, `BattleHud`, `CompanionView`, `ff7_android_main.cpp`, gradle, image | skipped |
| `b8df688` 2.0.36 (#115) | engine | No grey tiles before Bizarro Sephiroth with New Threat: `mods.cpp` `fix_lastmap_scripts` (+ `read_override`, `patch_lastmap_script`, `Override::host`), `tests/mods/test_mods.cpp`; called as `fix_lastmap_scripts(files)` with 2.0.29's `files = join(base, "..")` | adapted: `d76fc7e` (M4b-R33; docs only before it: `ada69b4`). Upstream's functions, `Override::host` and the redirect's `!o.host` unedited; the call is `fix_lastmap_scripts(sibling(base, ""))` inside the fork's `game_dir` block in `ff7_mods_load`, so the copies go to `<files>/modfix/` with no `..` path; upstream's test plus a check of that place |
| `b8df688` | android-only | gradle, image | skipped |
| `3c8ea04` 2.0.37 | engine | `tools/ffnx_edit_android.py`: #132 Sharpen (FFNx `sharpen`, the post shaders' CAS) and #116 a replayed sound stops its old voice, an exhausted stream has ended; NOTES | picked: `b3ee81a` |
| `3c8ea04` | engine | #133 save states survive a language change: `ff7_com.c`/`.h`, `ff7_dsound.c`, `ff7_hle.h`, `ff7_savestate.c`. `ff7_com_vtable`'s rewrite ends `return (uint32_t)(uintptr_t)vt;` where the fork has `H2G(vt)` (guest base offset): it conflicts and cannot be taken unedited; the save-state half needs `ff7_com_register`/`ff7_com_interface`/`ff7_dsound_register` | adapted: `44705fb` (M4b-R33): upstream's lines in the fork's files, `ff7_com_vtable` ending `return H2G(vt);`; `R_SHIMS` and the by-name and by-vtable renumbering as upstream; `SS_VERSION` stays 3. In-engine tests `savestate_shims_*` on every `--all-bases` load |
| `3c8ea04` | launcher | Settings > Display > Sharpen (pref `sharpen`, 0..10), `GameInstall.sharpen` → FFNx.toml `sharpen` | ported: `e451e9e` |
| `3c8ea04` | android-only | #130 panel font (`GameFont`), #131 shortcut-timed mod cache clear (`LauncherActivity` home-shortcut lifecycle), `companion_render.cpp`, `TestControl`, gradle, images | skipped |
| `82b5e13` 2.0.38 | engine | #132 a shader mod's post shaders give way to ours while Sharpen or the CRT filter is on: `mods.cpp`, `mods.h`, `tests/mods/test_mods.cpp`, the edit script's `renderer.cpp` hunk; NOTES | picked: `67423a9` |
| `82b5e13` | engine | #116 the game's 80 ms sfx timer: the fork already forwards FFNx's `timeKillEvent` of an id it does not own to the game's timers (`win32_compat.cpp` → `ff7_winmm_kill_timer`), the same root fix. Upstream's `win32_compat.cpp` rewrite removes the FFNx timer table that the fork's `ff7_ffnx_teardown` (exit path) stops and joins; it and `ff7_winmm.c`, `ff7_hle.h`, `mmsystem.h` conflict; the edit script's `sfx.cpp` hunks (`ff7_timer_running`, `ff7rSFXLoops`) need an `ff7_timer_running` the fork does not have | needs adaptation (root fix already in the fork; exit-path code not touched) |
| `82b5e13` | android-only | gradle, image | skipped |
| `c8202c6` 2.0.39 | launcher | RA unlocks survive an expired sign-in: `RetroAchievementsLink`, `LauncherActivity` (no engine file) | deferred to M6 (docs only: `60fdab2`) |
| `c8202c6` | android-only | gradle | skipped |

Counts (the review commit's message): **2 launcher ports** (catch-up's switch, Sharpen; one commit, `e451e9e`), **8
engine picks** (`6218a39`, `f2f63f6`, `718acda`, `a79caa0`, `ca96dfa`, `e0440f7`, `3c8ea04`, `82b5e13`), **10 skipped**
(no engine or launcher change taken: `b40aeed`, `cf78bf7`, `fd563eb`, `252eefd`, `5ca4432`, `a03d64f`, `bdbca30`,
`38fdc36`, `b8df688`, `c8202c6`; six of them had their NOTES hunk picked).

Needs adaptation, for a ruling: `ff7_bm_filter_pad` (raw guest casts), #115 (`..` paths), `ff7_battle_hp_at_impact`
(raw guest cast), #133 (`H2G` in `ff7_com_vtable`), #116's `ff7_timer_running` half. Deferred: RetroAchievements online
(M6). Quick Launch is ported on `switch1` (S1b Task 4, without upstream's hold-B gesture).

Rulings on them (M4b-R33, applied in the final-review fix wave): #133 adapted (`44705fb`) and #115 adapted (`d76fc7e`),
each a fork commit of its own; `ff7_bm_filter_pad` skipped (only Android's bottom screen calls it; the dead code its
dropped hunk left in `battle_menu.cpp` was deleted in S1b Task 5 under spec §6.3.6, so those kept hunks no longer match upstream byte for byte; a later upstream sync of `battle_menu.cpp` drops those lines again, M4b-R34);
#116's timer half skipped (the fork has the root fix, and the rewrite touches exit-path code). `ff7_battle_hp_at_impact`
was not ruled on; its row stands (no user in this fork).

Follow-ups of this sync:
- `9fb02f9`: `ff7r_display_hz` (upstream's catch-up reads the screen's refresh) was 0, "unknown", on the Switch: catch-up
  paced against 60 Hz, so at 120 FPS it never skipped. Done in S1b Task 5: `nx_catch_up_hz` sets it every frame step, 120 only
  while the 120 request holds and the console is handheld (docked, the TV stays at 60), else 60.
- The FFNx edits changed (#122, #116, #124, #132): FFNx headless rebuilt and `refresh_manifests_mac.sh --check` run
  (see the Task 17 report).

## Commits after c8202c6 (reviewed to 49fc394, 0.2.1)

Range reviewed: `c8202c6..49fc394` (2.0.40-2.0.74), 41 commits. One row per class; a row may name several commits. Status as above. The fork's
commits are in 0.2.1. Where upstream casts a game address to a pointer, the fork's pick goes through `gva_ptr`.

| Upstream commit | Class | What | Status |
|---|---|---|---|
| `8b48761` 2.0.40 (#134) | engine | Hext files that write the exe header apply in full; patch code that returns with push+ret: `ff7_hext.cpp`, `x86_interp.c` | adapted: `7279798` (the rule of `ret` as upstream; a write that starts in the header page and runs into the image keeps its image part, where upstream and the fork stopped the file). Follow-ups of the fork: `6a8d306` (push+ret goes on where it points; the hext line for such a write), `db169a8` (a call by hand from a callee, `push F; ret` through a call's slot) |
| `8b48761` | android-only | Version, pictures | skipped |
| `924d217` 2.0.41 (#135) | android-only | Stops SoLoud's miniaudio (AAudio) device while the device sleeps: `src/android/ff7_android_main.cpp` | skipped (Android's audio stream) |
| `4cd4de8` 2.0.42 (#136) | engine + launcher | The mod cache in internal storage when the game files are on an SD card: the launcher setting, `Storage`, and the `FF7_MODCACHE_DIR` lines of `ff7_boot.c` | skipped by decision (design §3: storage; the Switch launcher never sets that variable, and the mod cache is where the builder and the fork put it) |
| `7aa9497` 2.0.43, `ad37cd6` 2.0.44, `aeb0dbe` 2.0.45 (#137), `bc3013c` 2.0.49, `eb0dd77` 2.0.62, `56af894` 2.0.66, `e90a9ab` 2.0.67 | engine + android-only | The live area map and the world map panel on the bottom screen: `areamap.cpp`, `companion.cpp`, `ff7_android_main.cpp`, `cmake/ffnx.cmake`, `CompanionView` and its helpers | skipped (design §3: the second screen) |
| `21e6014` 2.0.43 | skipped by decision | librashader built without the build machine's folder names: `tools/build_librashader.sh` | skipped (librashader, as 2.0.18) |
| `1ab16a5` 2.0.46 (#138) | launcher | Quoted lists in a mod's FFNxConfig (`GameInstall.tomlValue`) | ported: `5a4c598` (one difference: a single item with a comma stays a list of one, as the fork wrote it before). Follow-ups: `6a8d306` (a setting that is no TOML no longer loses FFNx's whole settings file), `1bbecc2` (`[dds, png]` is a list, its bad items texts) |
| `1ab16a5` | engine | #139 the area map's flicker (`areamap.cpp`) | skipped (second screen) |
| `f3f203e` 2.0.47 (#140) | engine | A mod's patch in a switch's jump table reaches the function that uses it: `tools/gen_extents.py` | picked: `e74a712` (byte for byte, with a test of its own). The script is part of the lift's key, so the first build after the update lifts and compiles everything again. Follow-up `9a501a9`: the silent limit of 64 functions per code write is 256, and logged when full |
| `b34e57a` 2.0.48 (#108) | engine | A battle left during a scripted scene no longer stops the ATB of later ones: `boosters.cpp` | adapted: `7cc7a35` (guest addresses; where a mod changed the hooked call, the held clock is released outside battles, with one log line). Follow-up `abc25ce`: the hooks are made at every start, so a state made at other reward rates loads; a state from before a mod with its own code at that call stays refused |
| `b34e57a` | launcher + android-only | #141 dimming the panels, `CompanionView`, `GameActivity`, `LauncherActivity`, `TestControl` | skipped (second screen) |
| `3080800` 2.0.50 | engine | `battle_menu.cpp`: the targeting mode's bits (`& 4`, the whole side) and the help line of `ff7_bm_json` | adapted: the bits are in `22eda10` (auto battle's steering needs them); the help line is not taken (`ff7_bm_json` has no caller in the fork) |
| `3080800` | engine + android-only | The DS view (`companion.cpp`, `CompanionView`, the launcher option) | skipped (second screen) |
| `f1cfce0` 2.0.51, `57b0a75` 2.0.52, `e760d65` 2.0.54, `442f586` 2.0.55 | android-only | DS view: default, materia page, the line of what can be missed, the view below the game on one screen (#145) | skipped (second screen) |
| `a546e09` 2.0.53 | engine | #142 enemies above 65,535 HP show their real HP to the rumble (`rumble.cpp`); #144 Neo Bahamut's rising ground (`tools/ffnx_edit_android.py`, unedited) | picked: `13b12aa` (`gva_ptr`; `ff7_battle_hp_at_impact`, the second screen's, is not in the fork) |
| `a546e09` | android-only | #143 one picture for both world map views (`WorldGround`, `CompanionView`) | skipped (second screen) |
| `129593c` 2.0.56 | android-only | #146 the build on devices that refuse `taskset`; #147 the D-pad as a cross or four buttons (touch layouts) | skipped |
| `a8ffbbb` 2.0.57 (#149) | engine + launcher | Hotkeys: one button, one thing (speed, battles, states, panels); #148 on-screen layouts | adapted: `30ce41b` (written anew for the pad's read: only L3 and R3, a string per action, auto battle added, loading asks first; panels and touch layouts left out). Follow-up `d42cdcf`: a bouncing stick or a double click cannot load, a click that waited too long is dropped |
| `529e5db` 2.0.59 (#149, #152) | engine + launcher | Speed button 3x on/off (`boosters.cpp`, the launcher's list); a hotkey for DS view or panels | picked: `1b2c937` (value 4 as upstream; the DS view hotkey has no counterpart); the hotkeys are in `30ce41b` |
| `16c5a1e` 2.0.59 (#149, #153) | launcher | "Hotkey notes" can be turned off; leaving a Quick Launch game can close the app | the notes switch is in `30ce41b`; closing the app skipped (Android) |
| `312d1a0` 2.0.70 (#149) | launcher | Hotkeys can be assigned again (the Java dialog); a Speed hotkey next to Speed button | the behaviour is in `30ce41b`; the dialog does not exist in the fork; the second Speed hotkey row is left out (the group is on one page) |
| `66ceaf9` 2.0.59 | launcher | Speed button choices one per line (Android layout) | skipped (the Switch launcher lists its choices its own way; the choices are in `1b2c937`) |
| `2f9b856` 2.0.58 (#152) | launcher | An interrupted Steam repair no longer hides the game (`GameInstall.java`) | skipped (the builder imports the game on a PC; no Steam download on the console) |
| `b71cb38`, `c7d019f` 2.0.59, `a42e678` 2.0.60 (#156), `4c0557c` 2.0.63 | launcher | The Android launcher redesigned: seven places, a help line, tabs, search; Play rows say why the game can't start; L1 and R1 switch tabs | skipped (the Switch has its own launcher) |
| `084ecbc`, `0bc58ae` 2.0.61 (#155, #158) | android-only | Keeps ART's large objects out of the game's memory (`LosGuard`, `ff7_launcher_jni.cpp`, `docs/LOS_GUARD.md`); Settings tabs scroll to the open one | skipped (Android's runtime); `0bc58ae`'s 3x on/off and hotkey note switch are `1b2c937` and `30ce41b` |
| `e72d0fe` 2.0.64 | engine | The camera after loading a battle's state: `savestate_ffnx.cpp` | picked: `14a0dfa` (a new hook registered last; a state of an older build is refused by the build check). Follow-ups: `abc25ce` (the record holds the formation's own view, so R3 finds it after a load; a getter and a setter in `patches/ffnx/nx-0046`), `5b305df` (a state saved with Analog stick off loads with it on) |
| `e72d0fe` | android-only | The pointer after a battle (`ff7_android_main.cpp`), the `battle_menu.cpp` and `companion_render.cpp` lines, the DS view's battle menu | skipped (touch, second screen) |
| `b488852` 2.0.65 | engine | The battle menu lists only the Limits a character has learned: `limit_learned` in `battle_menu.cpp` | picked: `00d382a` (auto battle needs it) |
| `b488852` | engine + android-only | The same in `ff7_bm_json` (no caller here), the area map's story marker | skipped |
| `4c5f165` 2.0.68 (#154) | engine | Cloud jumps the way he faces on the Great Glacier's ice floes with the analogue stick: `tools/ffnx_edit_android.py` | picked: `d44d6a3` (the three edits unedited) |
| `d928887` 2.0.69 | android-only | The second screen's Guide button; Leave the game from the second screen | skipped (second screen) |
| `9298074` 2.0.71 (#159) | android-only | BOOST among the on-screen controls (touch) | skipped (touch; speed, slow motion, no battles and Battle+ are on hotkeys, `30ce41b`) |
| `c35bda6` 2.0.72 (#161) | engine | Auto battle: `battle_menu.cpp`, `boosters.cpp` | adapted: `22eda10` (its own way into the pad's read, so an injected press never reaches the quick menu or completes a combination; the player's button stops it; a mod that moved the menu's variables turns it off, with a log line). Follow-ups: `b0c2230`, `352a958` (a press belongs to one window and one member; a list the player opens stays his; nobody is attacked when no enemy can be) |
| `c35bda6` | android-only | #160 the DS view fills another shape of second screen; `companion.cpp`, `ff7_android_main.cpp` | skipped (second screen) |
| `d260de8` 2.0.73 (#162) | launcher | Sign in to Steam with a password and a Steam Guard code | skipped (the builder reads the game from a PC; no Steam sign-in on the console) |
| `49fc394` 2.0.74 (#163) | engine | A save whose disc number is ahead of its story no longer crashes at a movie: `boosters.cpp` | picked: `8369a75` (`gva_ptr`) |

Counts: **9 engine commits picked or adapted** (`8b48761`, `f3f203e`, `b34e57a`, `a546e09`, `e72d0fe`, `b488852`, `4c5f165`, `c35bda6`, `49fc394`; `3080800` in part),
**5 launcher commits ported or adapted** (`1ab16a5`, `a8ffbbb`, `529e5db`, with `16c5a1e` and `312d1a0` inside `30ce41b`), the others skipped (second screen, touch,
the Android launcher and runtime, Steam sign-in, storage, librashader).

Follow-ups of this sync, fork commits that are not one upstream commit: `9a501a9`, `6a8d306`, `abc25ce`, `352a958`, `b0c2230`, `d42cdcf`, `db169a8`, `1bbecc2`, `b7e73b3` (a mod that
only takes a hooked call out no longer refuses older states), `5b305df`, and `bcd5906` (`nx_check --full` runs the newer game scripts; quickmenu passes again).

Not done: upstream's `docs/NOTES.md` text of this range was taken only where a pick above carries it, and the file no longer equals upstream's. Known older hole, left for later:
a mod with its own code at a hooked call other than the three made known at every start is wiped by an old state's data section on a load.

## Non-main upstream branches

| Branch | Commits | What it is | Class | Status | Relevance |
|---|---|---|---|---|---|
| `upstream/community-server` | 6 (a634fb9..65476d8) | Orphan branch (no merge-base) holding a Cloudflare Worker + D1 community-setups server for the FF7/FF8/FF9 Recomp apps (`deploy.sh`, `schema.sql`, `src`, `wrangler.toml`) | server | pending, unreviewed | Our own community server on Zak's Cloudflare account (design Decision 7) |
