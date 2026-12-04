# Upstream sync log

Upstream: <https://github.com/bhuiyah/ff7-recomp-android> (remote `upstream`).

Last upstream commit reviewed: `5e7234a` (2.0.21).

## Classes

- **engine**: changes under `src/hle`, `src/host`, `src/interp`, `src/mods`, `src/ffnx_*`, `patches` (including `patches/pcrecomp`), and the lifter in `external/pcrecomp/tools/lift` (changed through `patches/pcrecomp`, there is no top-level `tools/lift`). Cherry-pick.
- **launcher**: changes to the Android Kotlin/Java launcher app. Port by hand to the Switch launcher.
- **server**: the community-setups server (Cloudflare Worker + D1). Review separately.
- **android-only**: Gradle, Android platform glue, companion/second-screen features, Play-store bits. Skip.

Second-screen/companion functionality is dropped entirely in this fork.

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

## Non-main upstream branches

| Branch | Commits | What it is | Class | Status | Relevance |
|---|---|---|---|---|---|
| `upstream/community-server` | 6 (a634fb9..65476d8) | Orphan branch (no merge-base) holding a Cloudflare Worker + D1 community-setups server for the FF7/FF8/FF9 Recomp apps (`deploy.sh`, `schema.sql`, `src`, `wrangler.toml`) | server | pending, unreviewed | Our own community server on Zak's Cloudflare account (design Decision 7) |
