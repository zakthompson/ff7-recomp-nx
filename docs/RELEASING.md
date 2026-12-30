# Releasing

How a version of ff7-recomp-nx is released: a release candidate (`-rc1`, `-rc2`, ...) that is tested, then the
release. Every outward step (a tag pushed, a draft made, the workflow run, the release published, the repo's
visibility) waits for the maintainer's go. No GitHub issue is opened without the maintainer's explicit approval of
that issue.

Names (spec `docs/superpowers/specs/2026-12-14-nx-release-mvp-design.md` §6.7):

- the version `<V>` is semver, `0.1.0` first; the first release with Switch 1 is `0.2.0` (any release before it is a
  bugfix and bumps only the patch version); a candidate is `<V>-rc<N>`;
- the tag is `nx-v<V>` (`nx-v0.1.0-rc1`, `nx-v0.1.0`), so that `git describe` skips upstream's `v2.0.x` tags. The kit's
  VERSION, the NACP and the builder's version all come from it;
- the kits are `kit-switch1-<V>.zip` and `kit-switch2-<V>.zip` (one per console); the packages are
  `ff7-recomp-nx-<V>-<os>.zip`, with `<os>` one of `windows-x64`, `macos-arm64` and `linux-x64`;
  the checksums are `SHA256SUMS.txt`.

The kits are built locally on a Mac with devkitPro (each needs the whole engine build). The three packages, each
carrying both kits, are built by `.github/workflows/release.yml` on GitHub's runners, from the kits on the draft
release.

Every `gh` command below names the repository (`-R zakthompson/ff7-recomp-nx`): a checkout with both `origin` (this
fork) and `upstream` remotes and no `gh` default sends a non-interactive `gh` to the upstream project.

## Before the first candidate

0. **Point `gh` at this fork,** once per checkout, as a second guard beside the `-R` on every command below:

   ```
   gh repo set-default zakthompson/ff7-recomp-nx
   gh repo set-default --view   # zakthompson/ff7-recomp-nx
   ```

1. **The leftover minors are decided.** `docs/release/minors-for-zak.md` lists the minors not fixed yet; the
   maintainer decides each (fix before the release, track, or drop). The fixes land before the candidate.
2. **The tree is ready:** everything merged on `nx`, the whole-branch review done and its fixes in, then
   `taskpolicy -b bash tools/nx_check.sh --full` green (run it alone). Read its last line and every `SKIPPED` in the
   table: with `FF7_WORLDMAP_SAVE` and `FF7_WORLDMAP_PROFILE` in the environment (the script's header says what they
   name) and `build/ffmpeg-mac` there, no step is skipped.
3. **CI is green on `nx`** (`.github/workflows/ci.yml`: the builder's, the window's and the release tools' tests on
   `ubuntu-22.04` and `windows-latest`). Until the first `windows-latest` run has passed, those tests have never run on
   Windows: that first run is the real Windows test check, so read its log, not only its status.
   For a pull request `ci.yml` also makes the three packages as step 5 below does, with the kits of the latest
   published release and that release's version, runs their self-tests and keeps each for a week as an artifact
   (`trial-package-<os>`, a zip that holds the package's zip): for a try on a real PC before there is a candidate. The
   macOS app among them has no Developer ID and no ticket from Apple, so macOS won't open a downloaded copy with a
   double-click; its self-tests show that the app is put together right and that its window opens. Never publish one.
   To try the Windows one before there is a tag:
   `gh run download <run> -R zakthompson/ff7-recomp-nx -n trial-package-windows-x64`. With the published kits, it tries
   the window and the builder, not changes to the engine.
4. **The public-readiness scan:** `tools/release/public_scan.py tree` finds no home path, external-volume path, LAN
   address or secret in the tracked files, no tracked file under `.superpowers/`, and none of the former in the messages
   of commits not pushed yet (run it before the push: after it they are history); `history` finds no game data or
   secret. The report, and the allow markers
   in use, are in `docs/release/public-scan.md`.
5. **The macOS signing secrets are set** (`gh secret list -R zakthompson/ff7-recomp-nx`): `MACOS_CERT_P12` (the
   maintainer's Developer ID Application certificate and key, a `.p12` in base64), `MACOS_CERT_PASSWORD` (its export
   password), and the App Store Connect API key that notarizes, `APPLE_API_KEY_P8` (the `.p8` in base64),
   `APPLE_API_KEY_ID` and `APPLE_API_ISSUER_ID`. `release.yml` refuses to make a macOS package without them. The
   maintainer sets them in their own terminal, never through an agent's session. A certificate expires after five
   years; a new one means a new `.p12` in `MACOS_CERT_P12`.

## A release candidate

With `<V>` the version and `<N>` the candidate's number:

1. **Tag and push the tag.** The tag must exist on GitHub before the draft release: `release.yml` checks it first.
   Every tag this list makes is annotated (`git tag -a`; see "The release", step 1, for why):

   ```
   git tag -a nx-v<V>-rc<N> -m "ff7-recomp-nx <V>-rc<N>"
   git push origin nx-v<V>-rc<N>
   ```

2. **Build both kits at the tag**, from a clean tree, as release kits:

   ```
   git checkout nx-v<V>-rc<N>
   bash tools/setup.sh     # only if patches/ changed since the last setup
   taskpolicy -b bash tools/nx/build_kit.sh --release
   taskpolicy -b bash tools/nx/build_kit.sh --console switch1 --release
   ```

   Expect `build/kit/kit-switch2-<V>-rc<N>.zip`, `build/kit/kit-switch1-<V>-rc<N>.zip` and each build's `gate: PASS`
   line. `--release` refuses an unfinished licence list; each kit's `VERSION` must be `<V>-rc<N>` (`release.yml`
   refuses any other), so build from the tag,
   with no uncommitted change and no `--allow-dirty`.
3. **Make the draft release with both kits on it first:**

   ```
   gh release create -R zakthompson/ff7-recomp-nx nx-v<V>-rc<N> --draft --prerelease --verify-tag \
     --title "ff7-recomp-nx <V>-rc<N>" --notes "Release candidate." \
     build/kit/kit-switch1-<V>-rc<N>.zip build/kit/kit-switch2-<V>-rc<N>.zip
   ```

4. **Attach the third-party source archive** to the draft: FFNx, Highly Experimental, borealis and FFmpeg at the
   commits this release pins (`tools/setup.sh`, `tools/fetch_deps.sh` and `tools/build_ffmpeg_switch2.sh`), so the
   sources of the GPL, LGPL-2.1 (FFmpeg, linked into `runtime.o`) and Apache code in the kit ship beside it, and
   qtbase, qtwayland (Linux's window) and PySide6 with Shiboken at the version `tools/release/requirements-release.in`
   pins (LGPL-3.0, in the packages). With the pins of 0.1.0, and Qt's of 0.3.0:

   ```
   mkdir -p build/sources
   git -C external/FFNx archive --prefix=FFNx-0adf0b32/ -o "$PWD/build/sources/FFNx-0adf0b32.tar.gz" 0adf0b32
   git -C external/deps/highly_experimental archive --prefix=highly_experimental-8a045a86/ \
     -o "$PWD/build/sources/highly_experimental-8a045a86.tar.gz" 8a045a8619116ce2b4c11387f527cc48636ef7a9
   git -C external/borealis archive --prefix=borealis-6bd27895/ \
     -o "$PWD/build/sources/borealis-6bd27895.tar.gz" 6bd27895d190bf9ae1f34b9fc9da367c195f4edf
   git -C external/deps/ffmpeg describe --tags   # n9.0.2: the clone tools/build_ffmpeg_switch2.sh made
   git -C external/deps/ffmpeg archive --prefix=ffmpeg-n9.0.2/ -o "$PWD/build/sources/ffmpeg-n9.0.2.tar.gz" HEAD
   QT=https://download.qt.io
   curl -fL --output-dir build/sources --remote-name-all \
     $QT/archive/qt/6.8/6.8.3/submodules/qtbase-everywhere-src-6.8.3.tar.xz \
     $QT/archive/qt/6.8/6.8.3/submodules/qtwayland-everywhere-src-6.8.3.tar.xz \
     $QT/official_releases/QtForPython/pyside6/PySide6-6.8.3-src/pyside-setup-everywhere-src-6.8.3.tar.xz
   (cd build/sources && shasum -a 256 -c ../../tools/release/qt-sources.sha256)
   tar -C build/sources -czf build/ff7-recomp-nx-<V>-rc<N>-third-party-sources.tar.gz \
     FFNx-0adf0b32.tar.gz highly_experimental-8a045a86.tar.gz borealis-6bd27895.tar.gz ffmpeg-n9.0.2.tar.gz \
     qtbase-everywhere-src-6.8.3.tar.xz qtwayland-everywhere-src-6.8.3.tar.xz \
     pyside-setup-everywhere-src-6.8.3.tar.xz
   gh release upload -R zakthompson/ff7-recomp-nx nx-v<V>-rc<N> \
     build/ff7-recomp-nx-<V>-rc<N>-third-party-sources.tar.gz
   ```

   Each checksum line must say OK; the sums are those Qt publishes beside each archive (`.sha256`).
   Take the pins from the tag's `tools/setup.sh` and `tools/fetch_deps.sh` if they changed. With a new Qt version, also
   change `tools/release/qt-sources.sha256`, run `tools/release/qt_licenses.py` on the unpacked qtbase and qtwayland,
   and read what changed. The list of what is packed (`tools/release/qt_parts.py`) and the table of what the plugins
   link (`test_no_plugin_is_packed_without_what_it_links` in `tests/release/test_qt_parts.py`) were made by hand from
   the wheels. Make them again from the new Linux wheel (any system will do):

   ```
   python -m pip download --no-deps --only-binary=:all: --python-version 3.12 --platform manylinux_2_28_x86_64 \
     -d build/qt-linux PySide6-Essentials==<version>
   unzip -q build/qt-linux/*.whl -d build/qt-linux/x
   for f in build/qt-linux/x/PySide6/Qt/plugins/*/*.so; do echo "$f"; objdump -p "$f" | grep 'NEEDED *libQt6'; done
   ```

   For each plugin that `qt_parts.py` packs, every `libQt6<name>` in this list must be in its `LIBRARIES`: add the
   library (and look the same way at what it links itself, in `Qt/lib/`), or leave the plugin out. Look at the plugins
   with new names too: where `PLUGINS` says `None`, every plugin of that kind is packed; elsewhere only those named.
   For Windows take `--platform win_amd64`, `PySide6/plugins/*/*.dll` and `grep 'DLL Name: Qt6'`.
   This repository's own patches to the kit's sources are in the tag's `patches/`.
5. **Run the release workflow** for the tag: Actions > release > Run workflow, or

   ```
   gh workflow run -R zakthompson/ff7-recomp-nx release.yml --ref nx -f tag=nx-v<V>-rc<N>
   ```

   Each OS freezes the window and the builder and fetches LLVM (the step "freeze": `.github/actions/freeze`, from the
   tag). On Windows and Linux the step "package" (`.github/actions/package`) packs them with both kits, unzips the
   package as a player would, runs the builder's `--self-test` once per console (`--console switch1`, `--console
   switch2`) and the window's, and the job uploads the zip to the draft. On macOS the job `macos-sign` does this, with
   the signing between. The last job adds `SHA256SUMS.txt`, and fails if step 4's archive is not on the draft. Expect
   the five checksummed assets (the two kits and three packages) and `SHA256SUMS.txt` on the draft, and every self-test
   PASS. The workflow only ever adds to a draft.
   To run only the signing job again more than a day later, run the macOS package job again too: the unsigned app that
   it hands over is kept for one day.
6. **Check the run's logs** (the first, third, fourth and fifth are inside the step "freeze"):
   - **"the bundle's native libraries"** (each OS): every library listed (`.so`, `.dll`, `.pyd`; on macOS every program
     and library, whatever its name) is covered by `tools/release/THIRD-PARTY-NOTICES.md`'s "The builder app" entries. A
     library that isn't (a new dependency, a different Python build) gets its entry and licence text
     (`tools/release/licenses/package/`) before the release;
   - **"the app's and LLVM's minos"** (macOS): every program and library of the app, Qt's too, and `llvm/bin`'s clang
     and lld, with a minos of 14.0 or older (README.md's "macOS 14 or later"; LLVM 23.1.5's clang and lld are built for
     14.0). The step fails on a newer one, and on a file whose minos it cannot read;
   - **"LLVM's DLLs are Windows' own"** (Windows): `clang.exe` and `ld.lld.exe` import only Windows' DLLs, and no
     Visual C++ runtime (`VCRUNTIME140`, `MSVCP140`), which a clean PC may lack (the step fails if one does); and
     **"the bundle's DLLs are its own or Windows'"**: Python and Qt need that runtime, and the package brings it;
   - **"the libraries for X11 windows are bundled"** (Linux): every xcb and xkbcommon library that Qt's X11 plugin asks
     for, `libxcb-cursor` above all, is in the package (the step fails if one is not);
   - **"capstone's native library is bundled"** passed on each OS;
   - **the window's `--self-test`**: its first line names the system's own platform, `(windows)`, `(xcb)` or `(cocoa)`;
   - the **macos-sign** job (the only job that sees the signing secrets; it runs no pip, PyInstaller or fetch_llvm):
     **"sign the app (Developer ID)"**, **"notarize the app"**, **"staple the ticket to the app"** and **"Gatekeeper
     accepts a downloaded copy"**: the files signed, Apple's `"status": "Accepted"` with `"issues": null`, `The validate
     action worked!`, and `source=Notarized Developer ID` for the app, clang and lld in a quarantined copy;
7. **Test the candidate:**
   - on the Switch 2, the release build's check (the launcher, Play, both quits, HOME → Close, a battle and a save, a
     mod install, 120 FPS; `docs/NX_CONSOLE_QUEUE.md` holds the current card), with nx.log read for clean exits;
   - **by the maintainer, before publishing:** the Windows package on a Windows PC and the macOS package on a Mac,
     each from the zip downloaded from the draft with a browser: open the app with a double-click, choose, build and
     play, once to an SD card and once over Wi-Fi with one transfer cancelled and tried again (Try again). The workflow
     can't test a first normal opening (Windows shows "Windows protected your PC"; macOS asks whether to open an app
     from the internet, and may run it from a read-only copy elsewhere);
   - Linux: the workflow's self-test stands for it (the README labels Linux untested);
   - a release that carries Switch 1 (0.2.0 first) must also pass "Both consoles before publishing" (below) before it
     is published.

   A problem is fixed on `nx`, and the next candidate (`rc<N+1>`) starts again at step 1 with a new tag, kits and
   draft. Delete the old candidate's draft when it is no longer needed.

## Both consoles before publishing

A release that carries Switch 1 (0.2.0 first) is published only when both consoles have passed:

1. **Q-S1-G1 passed** (it has, 2026-12-23): the heap-backend gate on Switch 2, before the `switch1` branch is rebased onto
   `nx`.
2. **After the rebase, the checks on the Mac:** `tools/setup.sh` on a clean `external/`, then `nx_check.sh --full` green on
   the rebased tree, read as "Before the first candidate", step 2, says. A run from before the rebase does not count: the
   rebase joins two lines of work in the log, the threads and the way out of the program.
3. **After the rebase, the exit test on both consoles,** on cards from the rebased kits, for the same reason: from the
   launcher and from the game, Quit to hbmenu, Quit to launcher, and HOME, then Close; then another homebrew app started
   from the same hbmenu; then ff7-recomp-nx again. Pass: no error screen, no new crash report, and nx.log says at each
   next start that the previous run ended cleanly (after HOME, then Close: as an unclean one, which is expected). On
   Switch 1 this comes before its longer test (step 5).
4. **After the rebase, a Switch 2 regression card from the same kit build,** with the maintainer's short pass (the
   Switch 1 design, `docs/superpowers/specs/2026-12-16-nx-switch1-design.md` §6.7): boot, a battle, a save state, the
   launcher, and the 120 FPS catch-up checks (the catch-up keeps the game's speed when a frame runs long):
   - handheld: a field walk, the on-screen frame counter near 120, no stuck skipping;
   - docked, in 120 FPS mode with catch-up on: no stuck skipping.
5. **The Switch 1 release test (the same design's "exit test", §7),** from a clean SD with the release-style package,
   built with the window for Switch 1 and sent over Wi-Fi. All eight steps:
   1. the window's build for Switch 1 is sent over Wi-Fi (FTP);
   2. the launcher installs a catalog mod, changes settings and plays;
   3. unmodded frame times meet the frame-time target recorded in the design's §10 (the Switch 1 checkpoint);
   4. a save state is made, loaded, and loaded again after a relaunch;
   5. the quick menu works and pauses the game;
   6. Quit to launcher and Quit to hbmenu are both clean;
   7. a 30-minute soak shows a flat heap;
   8. an applet-mode launch is refused with the message.
6. **README's Switch 1 section is true:** the test with all 15 mods has been run, and what the section says about the frame rate, the
   pauses and the unpacking agrees with it.

## The release

With the maintainer's go, once a candidate has passed (and, for a release that carries Switch 1, once the section above,
"Both consoles before publishing", has passed):

1. Tag `nx-v<V>` on the candidate's commit (or the fixed one), annotated, and push the tag:

   ```
   git tag -a nx-v<V> -m "ff7-recomp-nx <V>"
   git push origin nx-v<V>
   ```

   Annotated, never lightweight: on the candidate's commit the release tag sits beside the annotated `nx-v<V>-rc<N>`,
   and `git describe` prefers an annotated tag to a lightweight one, and of two annotated tags the newer. The kit's
   version (`cmake/ff7nx_version.cmake`) takes a release tag on the commit itself before any candidate's whatever
   the dates, and `release.yml` refuses a kit whose `VERSION` is not `<V>`; the annotated tag keeps `git describe`
   saying the same everywhere else.
2. Build both kits at the tag: `taskpolicy -b bash tools/nx/build_kit.sh --release` and
   `taskpolicy -b bash tools/nx/build_kit.sh --console switch1 --release` (their VERSION is `<V>`).
3. Make the draft release `nx-v<V>` with both kits (step 3 above, without `--prerelease`), attach the source archive
   (step 4), and run `release.yml` for `nx-v<V>` (steps 5 and 6).
4. Write the release notes on the draft, with the maintainer's Ko-fi badge at the top (as in README.md):

   ```
   [![Support me on Ko-fi](https://ko-fi.com/img/githubbutton_sm.svg)](https://ko-fi.com/zakthompson)
   ```

   - what it is: FINAL FANTASY VII recompiled for the Switch 1 and Switch 2, built on your PC from your own copy of FF7 (Steam);
   - which package to download for which PC, and that the README's install steps apply (on macOS the package is notarized: no Terminal step);
   - the known issues (the README's list);
   - what changed since the last release (`docs/release/unreleased.md`, then empty the list);
   - the checksums (`SHA256SUMS.txt`);
   - that the release holds no game code or data: build your own from your copy of FF7.
5. **Publishing is the maintainer's step**, and so is changing the repository's visibility. For a release that carries
   Switch 1, publish only after "Both consoles before publishing" has passed. The workflow never publishes.
   Don't rename the repository: the update notice of the versions already released accepts only pages under this
   repository's address, so it would tell their players of no new version any more.

Afterwards: record the release in `docs/NX_CONSOLE_QUEUE.md` (the console check's result) and `docs/NX_NOTES.md`.

## Building a package locally

For a trial on your own Mac (not for publishing), see `docs/DEVELOPMENT.md`, "Building a package locally". It needs a
relocatable CPython installed outside your home folder, on the system disk: `tools/release/make_package.py`'s scan
reads every file of the package (the PyInstaller executable's compressed modules too) and refuses one holding those
paths. `builder/ff7nx-builder.spec`'s header says which Pythons work.
