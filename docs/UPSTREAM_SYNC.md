# Upstream sync log

Upstream: <https://github.com/bhuiyah/ff7-recomp-android> (remote `upstream`).

Last upstream commit reviewed: `617385b` (2.0.10).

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
   - **Audio**: upstream's AAudio code lives in `src/hle/ff7_dsound.c`; ours was split out to
     `src/hle/ff7_audio_out_aaudio.c` (behind `src/hle/ff7_audio_out.h`). Upstream hunks to the
     AAudio parts of `ff7_dsound.c` go to `ff7_audio_out_aaudio.c` by hand.
   - **pcrecomp patch naming** (R15): `patches/pcrecomp` holds upstream's numbered patches
     (`NNNN-<slug>.patch`, upstream's names, unchanged) and ours (`nx-NNNN-<slug>.patch`).
     `tools/setup.sh` applies all upstream numbered patches first, in order, then ours, in
     order, and refuses any other name. Our changes always go in a new `nx-NNNN` patch (the
     next free number), never into an upstream one. If a new upstream patch conflicts with one
     of ours, fix ours.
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

## Commits after 617385b

| Upstream commit | Class | Action | Status |
|---|---|---|---|
| `562e903` 2.0.11: caches cleared after app and mod updates; optional picture-in-picture (#106) | launcher (cache clearing; `LauncherActivity`, `ModLibrary`, `TestControl`) | Port by hand once the Switch launcher has an app/mod update path | pending |
| `562e903` (same commit) | android-only (picture-in-picture; `GameActivity`, `AndroidManifest.xml`, `build.gradle` version bump, release image) | Skip | skipped |

Range reviewed: `617385b..upstream/main` (562e903), 1 commit. The commit touches no engine paths.

## Non-main upstream branches

| Branch | Commits | What it is | Class | Status | Relevance |
|---|---|---|---|---|---|
| `upstream/community-server` | 6 (a634fb9..65476d8) | Orphan branch (no merge-base) holding a Cloudflare Worker + D1 community-setups server for the FF7/FF8/FF9 Recomp apps (`deploy.sh`, `schema.sql`, `src`, `wrangler.toml`) | server | pending, unreviewed | Our own community server on Zak's Cloudflare account (design Decision 7) |
