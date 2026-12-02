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
