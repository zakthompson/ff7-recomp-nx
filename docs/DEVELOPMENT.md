# Development

How to build ff7-recomp-nx from source, run its tests, make the engine kit and the player packages, and test on a
console. Players don't need any of this: the packages on the Releases page carry everything (see `README.md`).

The development host is an Apple-silicon Mac: the headless test runner, the engine kit and `tools/nx_check.sh` are
built and run there. The builder and the release tools (`builder/`, `tools/release/`, their tests) also run on Linux
and Windows; CI tests them there. The scripts are bash: run them as `bash tools/<name>.sh`, not from zsh.

How the pieces fit:

- **The engine kits** (one per console: `kit-switch1-<version>.zip` and `kit-switch2-<version>.zip`, built on the Mac with devkitPro by `build_kit.sh --console switch1` and `build_kit.sh`) hold everything but the game: the
  engine, FFNx, the launcher and their libraries, linked into one relocatable object (`link/runtime.o`), the lifter,
  the headers, the compile flags and the files staged beside the game. It holds no game code or data.
- **The builder** (`builder/ff7nx_build.py`; frozen as `ff7nx-builder` for players) lifts the player's `ff7_en.exe` to
  C with the kit's lifter, compiles it with LLVM clang, links it with ld.lld against the kit's `runtime.o`, writes
  the NRO in Python, and stages, copies or pushes the SD card's files. It needs no devkitPro.
- **The window** (`builder/ff7nx_window.py`; frozen as `ff7-recomp-nx`, the app players open) asks for the game, the
  console and where to send, and runs the builder as a process of its own. It is Qt (PySide6).
- **The packages** (one zip per PC OS) hold the window, the frozen builder, Qt, the LLVM it runs and both kits.

The design is `docs/superpowers/specs/2026-12-14-nx-release-mvp-design.md`; `docs/NX_NOTES.md` is the record of what
the console has shown, and why things are as they are.

## Set-up

### The workspace and `FF7_NX_STORE`

The big outputs (the cloned dependencies, builds, the lift, logs) live outside the repo, in a folder of your choice,
named by `FF7_NX_STORE`. It has no default. `tools/env.sh`, which every script sources, reads it from the environment
or from `tools/env.local.sh`: a file of this machine's settings, gitignored (it names your folders and your console's
address), that `tools/env.sh` sources when present. Make it from the template before running anything:

```
cp tools/env.local.sh.example tools/env.local.sh
# edit it: FF7_NX_STORE=<store> (a folder on a disk with tens of GB free); FF7_INSTALL and FF7NX_CONSOLE as you need
bash tools/nx_workspace.sh
```

A value in the environment wins over the file's (`export FF7_NX_STORE=<store>` works too). The other settings it
holds: `FF7_INSTALL`, the FF7 Steam install (`nx_check.sh --full` and `tools/nx/builder_e2e.sh` build from it), and
`FF7NX_CONSOLE`, the console's FTP server as `<console-ip>:<port>` (`tools/nx/ftp.py` and `tools/nx/stage_sd.py
push` use it when `--host`/`--port` are not given). None of them has a default in the tracked tree; a script that
needs one says so.

`tools/nx_workspace.sh` (safe to re-run) makes `external/`, `build/`, `generated/`, `analysis/`, `logs/` and
`game/data` symlinks into the store, and a Python venv at `<store>/venv` with the pinned lifter packages (capstone
5.0.7, pefile 2024.8.26), pytest, pyftpdlib and py7zr. `tools/env.sh` sets `$PY` to that venv's python; the
commands below use it, so source it in your shell first (from bash or zsh, at the repo root): `. tools/env.sh`.

Also needed on the Mac: Xcode's command-line tools (Apple clang), cmake and ninja (`brew install cmake ninja`), and
Docker running (the flat-memory guest tests run in the `gcc:14` image).

### devkitPro

The Switch builds and the engine kit need devkitPro with libounce, the Switch 2 runtime. Install devkitPro's pacman
([devkitPro's instructions](https://devkitpro.org/wiki/Getting_Started)), then:

```
sudo dkp-pacman -S devkitA64 libounce ouncevk switch-zlib switch-curl switch-tools
```

The scripts find it at `$DEVKITPRO` (default `/opt/devkitpro`). Only developers need devkitPro: the player's builder
links with LLVM.

### The dependencies and the patches

```
bash tools/setup.sh
bash tools/fetch_deps.sh
```

`tools/setup.sh` clones the pinned toolkits into `external/` (pcrecomp, FFNx, bx, bimg, bgfx, borealis, SDL3 and
nfsu2-recompiled), resets each to its pin and applies this repo's patches in order: upstream's numbered patches
(`NNNN-*.patch`), then ours (`nx-NNNN-*.patch`). FFNx's `nx-*` patches go on after the edit scripts
(`tools/ffnx_port.py`, `tools/ffnx_edit_android.py`), in a commit of their own. Each applied patch is committed inside
the external repo, so `git -C external/<name> diff --binary HEAD` shows only new work. `tools/fetch_deps.sh` fetches the
libraries FFNx builds with (`external/deps/`), the LZMA SDK and rcheevos, at their pinned commits.

**Changing FFNx, borealis or another external repo** goes through a patch, never an edit left in `external/`:

1. make the change in `external/<name>` (on top of what `setup.sh` applied);
2. export it as the next patch: `git -C external/FFNx diff --binary HEAD > patches/ffnx/nx-NNNN-<slug>.patch` (for
   borealis, `patches/borealis/nx-NNNN-<slug>.patch`; `git add -N` new files first);
3. run `bash tools/setup.sh` again and check that the tree it makes is the one you tested.

`setup.sh` refuses to reset a repo that holds work not exported to `patches/` (uncommitted changes, or commits that
are not its own); `--force` discards that work.

### The game, for the tests

Several tests run the real game, so they need your own FF7 (Steam) in `game/`. Nothing in `game/` but its README is
ever committed:

```
"$PY" -I tools/import_game.py "<FF7 Steam folder>"
```

copies the 1.02 `ff7_en` exe to `game/ff7_en.exe` and links `game/data` to the install's data folder (see
`game/README.md`). `bash tools/lift_local.sh "<FF7 Steam folder>"` lifts it into `generated/recomp` (`--full` needs
that, and `FF7_INSTALL` set to the same folder).

### The shaders

```
bash tools/build_shaderc.sh       # once: bgfx's shader compiler
bash tools/compile_shaders.sh     # build/shaders: FFNx's shaders for Vulkan
```

## The Mac test runner

The game runs headless on the Mac, in the same base-offset guest memory as on the console:

```
bash tools/build_headless_mac.sh            # build/headless-mac
bash tools/run_headless_mac.sh --all-bases  # the regression run for every engine change
bash tools/build_headless_mac.sh --ffnx     # build/headless-mac-ffnx, with FFNx (bgfx Noop, null audio)
bash tools/run_headless_mac.sh --ffnx --all-bases   # boot through FFNx to the title, at three guest-window bases
```

`--all-bases` runs at three window bases (0x10000000000, 0x18000000000 and 0x10080000000, the last with non-zero low
32 bits, so a host address truncated to 32 bits fails there) and cycles a save state across them. `--m3 <script>`
runs a scripted scene (`field`, `savestate`, `quickmenu`, ...); the headers of `tools/run_headless_mac.sh` and
`tools/build_headless_mac.sh` list every option. The launcher's core has its own Mac harness,
`bash tools/test_launcher.sh` (ASan and UBSan).

## The checks: `tools/nx_check.sh`

One entry point runs every check of a tier, never stops at the first failure, writes each step's log to
`logs/nx_check-<time>/` and prints a pass/fail table:

```
taskpolicy -b bash tools/nx_check.sh --fast   # a few minutes: every pull request
taskpolicy -b bash tools/nx_check.sh --full   # long: engine changes, upstream picks, releases
```

- **`--fast`** (the default): the guest-cast lint (0 findings), pytest on `tests/lint`, `tests/nx`, `tests/builder`,
  `tests/release` and `tests/launcher`, the window's tests (`tests/builder/gui`, in `venv-gui`), the guest-memory, path,
  audio, FFNx ABI, launcher-core, pcrecomp and mod tests, `tools/setup.sh`'s guard, the launcher's XML names, FFNx's
  cast census, then the FFNx headless build (only what changed is compiled) and on it the SDL name check, a scripted
  field scene, the native functions against the lifted ones and the day/night clock; and the movie-skip test.
- **`--full`**: `--fast`, then the shaders, the headless runs at all bases, the interpreter difftest, the Switch builds
  (`tools/nx/build_switch2.sh --core`, `--bringup`, `--game`, and `build_switch1.sh`), both engine kits, the builder end to
  end on each (`tools/nx/builder_e2e.sh`, which builds the real game twice from `FF7_INSTALL`), and the save-state, movie
  and world map scripts. The world map ones need a save that starts there (`FF7_WORLDMAP_SAVE=<save00.ff7>` in the
  environment) and, for a mod's world mesh, that mod's profile (`FF7_WORLDMAP_PROFILE=<profile.xml>`).

Missing prerequisites are listed before anything runs (exit 2). A step whose material is not on this machine is `SKIPPED`
with the reason; the last line counts those apart, and lists the tests pytest skipped. The builds run back-burner by default
(`tools/caps.sh`: 3 jobs at background QoS); `FF7NX_FOREGROUND=1 FF7NX_JOBS=10` gives full speed. Run one heavy job at
a time.

On Linux or Windows, the builder's and release tools' tests run on their own, as CI runs them:

```
python -m pip install pytest==9.2.0 pyftpdlib==2.2.0 capstone==5.0.7 pefile==2024.8.26 distlib==0.4.5
python -m pytest -q tests/builder tests/release

python -m pip install PySide6-Essentials==6.8.3 certifi==2026.11.20      # the window's tests
python -m pytest -q tests/builder/gui
```

## The Switch builds

`bash tools/nx/build_switch2.sh --game` builds the game NRO the developer way (devkitA64's GCC, the lift in
`generated/recomp`) into `build/nx-game/`; `--core` and `--bringup` build the engine alone and the bring-up NRO. The
movies need FFmpeg built for the Switch 2 first: `bash tools/build_ffmpeg_switch2.sh` (alone: it is heavy).

## The engine kit

```
bash tools/nx/build_kit.sh [--allow-dirty] [--release]
```

builds one kit per console (`build/kit/kit-switch2-<VERSION>.zip`; `--console switch1` builds
`kit-switch1-<VERSION>.zip`) from a clean tree (`--allow-dirty` packs uncommitted work, logged).
`VERSION` comes from `git describe` against the `nx-v` tags (`<V>-<n>-g<hash>` after a tag; `0.0.0-g<hash>` before the
first `nx-v` tag). It configures `build/nx-kit` like the `--game` build without the lift, partially links the runtime
block (`tools/nx/make_runtime_block.py`; refused when it has two versions of one C++ class, `tools/nx/vtable_sizes.py`),
and packs the kit (`tools/nx/make_kit.py`). The gate, `tools/nx/kit_gate.py`,
checks it before the zip is written: no game bytes (no lifted file or function, no game file), no machine paths (the
repo root is mapped to `ff7recomp` in every object), and none of borealis' assets that aren't the project's to ship.
`--release` also refuses an unfinished licence list. It needs devkitPro, `build/ffmpeg-switch2` and `build/shaders`.

## Running the builder from source

The builder needs LLVM 23.1.5, the pinned release (`tools/release/llvm.json`). Fetch the minimum of it once:

```
"$PY" tools/nx/fetch_llvm.py              # into <store>/llvm/23.1.5 (--os, --dest to choose)
```

then build from your FF7 with a kit:

```
"$PY" builder/ff7nx_build.py --kit build/kit/kit-switch2-<VERSION>.zip --ff7 "<FF7 Steam folder>" \
  --out build/<out> --llvm <store>/llvm/23.1.5
"$PY" builder/ff7nx_build.py --push-only --out build/<out> --ftp <console-ip>:5000
```

- **Reuse the same `--out`** across runs: its lift and compiled objects are cached under `<out>/.work`, keyed so that
  a new kit with the same lifter reuses them. A new folder means a fresh lift and compile (about 20 minutes). A build
  that succeeds removes the unpacked kits (`.work/kit/<VERSION>/`) and object folders (`.work/obj/...`) it did not
  use (`work: removed ...` in the log; `builder/ff7nx/prune.py`), so switching `--guest-debug`, the kit's
  COMPILEVERSION or the LLVM in one `--out` recompiles everything the next time it is switched back.
- `--llvm` can also come from `$FF7NX_LLVM`. Without either, a source run looks for `llvm/` beside the builder.
- `--self-test`, `--guest-debug` (keeps `-g`; it changes no instructions) and the other options are in the
  docstring of `builder/ff7nx_build.py` and in `--help`. With no arguments, it prints its usage and points at the
  window.

## The window

The venv of `tools/nx_workspace.sh` has no Qt, on purpose: everything but the window has to work without it, and there
`tests/builder/gui` skips itself. The window has a venv of its own, `<store>/venv-gui` (Python 3.12, Qt and the other
packages at the release's versions; needs uv and a Python 3.12):

```
bash tools/nx/gui_venv.sh
"$FF7_NX_STORE/venv-gui/bin/python3" -m pytest -q tests/builder/gui     # offscreen: no window appears
"$FF7_NX_STORE/venv-gui/bin/python3" builder/ff7nx_window.py            # open the window
```

The tests set `QT_QPA_PLATFORM=offscreen` themselves. `tools/nx/window_shots.py OUT` draws every state of the window to
pictures, without showing it. A window run from source uses your real builder folder
([where it is](BUILDER.md#where-the-builder-keeps-its-files)); to build from it, put both kits in `kit/` at the repo
root (git doesn't ignore it: don't commit it) and set `FF7NX_LLVM`.

## Building a package locally

The release packages are built by `.github/workflows/release.yml` (see `docs/RELEASING.md`). To build one on the Mac
(`macos-arm64`), the same way:

1. **A relocatable CPython 3.12 installed on the system disk, outside your home folder** (not on an external
   volume either). python.org's installer, or uv's managed CPython copied to the Mac's Shared folder, works. A
   Homebrew-linked Python (asdf, pyenv, brew) is refused: it bundles Homebrew's dylibs built for a newer macOS, and
   its library holds the build machine's paths. `tools/release/make_package.py` reads every file of the package, the
   PyInstaller executable's compressed modules included, and refuses one that holds your home path or an external
   volume's. See `builder/ff7nx-builder.spec`'s header.
2. Into that Python (or a venv beside it, also outside your home folder, since the bundled modules keep their
   paths):
   `python -m pip install --require-hashes --only-binary=:all: -r tools/release/requirements-release.txt`
   (the pinned PyInstaller, capstone, pefile, Qt with PySide6, and certifi).
3. `pyinstaller --noconfirm --distpath <dist> --workpath <pyi-work> builder/ff7nx-builder.spec`
4. `python tools/nx/fetch_llvm.py --os macos-arm64 --dest <llvm>`
5. `python tools/release/make_package.py --os macos-arm64 --assemble --dist <dist>/ff7-recomp-nx.app --llvm <llvm>
   --kit build/kit/kit-switch1-<V>.zip --kit build/kit/kit-switch2-<V>.zip --version <V> --out <app>`
   (both kits, one per console: `build_kit.sh --console switch1` and `build_kit.sh` make them). `<V>` must be what
   `builder/ff7nx/version.py` said in step 3
6. `codesign --force --sign - <app>/ff7-recomp-nx.app`: the app was signed before LLVM and the kits went into it. This
   signature is good for this Mac only; the release's comes from `release.yml`
7. `python tools/release/make_package.py --zip-app <app>/ff7-recomp-nx.app --version <V> --out <out>`
8. Unzip it as a player would (`ditto -x -k <zip> <dir>`: it keeps `llvm/bin/ld.lld` a symlink, which lld needs), and
   run, with `<dir>/ff7-recomp-nx.app/Contents/MacOS` as `<bin>`, `<bin>/ff7nx-builder --self-test --console switch1`,
   the same with `--console switch2`, and `<bin>/ff7-recomp-nx --self-test result.txt`, which shows no window and
   writes a PASS or FAIL line per check. The last check connects to GitHub.

On Windows and Linux one call takes the place of steps 5 to 7, with PyInstaller's whole `<dist>` folder:

```
python tools/release/make_package.py --os linux-x64 --dist <dist> --llvm <llvm> --version <V> --out <out> \
   --kit build/kit/kit-switch1-<V>.zip --kit build/kit/kit-switch2-<V>.zip
```

A package made from a dirty tree or a local Python is for testing: delete it afterwards, and never publish it.

## Testing on a console

You need a Switch 2 running homebrew, with an FTP server app (such as ftpd) on it.

1. **Push** a build: `--ftp <console-ip>:5000` on the builder, or `--push-only --out <out> --ftp ...` for a build
   already staged. `tools/nx/ftp.py` (`put`, `get`, `ls`, `mv`, `sync`) does single files.
2. **Run** it from the homebrew menu in title takeover (hold R while starting a game). Applet mode is refused.
3. **Read the logs** back over FTP once the console's FTP server is up again:
   - `sdmc:/ff7-recomp-nx/logs/nx.log`: the platform's lines, fsynced per line. Each start says whether the previous
     run exited cleanly; each exit names the threads it waited for and whether it returned to the loader. Over 4 MB, the
     next start keeps it as `nx.prev.log` and begins a new one;
   - `logs/ff7.log` (the game's output; the previous run's is `ff7.prev.log`), `logs/launcher.log`,
     `logs/crash.txt` (the system's error reports, when there were any) and `logs/ff7.crash.log` (the last crashed
     game run's ff7.log, kept at the next start; a run that ended uncleanly without a crash report, such as one closed
     from HOME, is kept as `logs/ff7.closed.log` instead);
   - `sdmc:/ff7-recomp-nx/game/FFNx.log` (FFNx writes it in the game folder, not in `logs/`).

   For example: `"$PY" tools/nx/ftp.py --host <console-ip> --port 5000 get /ff7-recomp-nx/logs/nx.log logs/nx.log`
   (or, with `FF7NX_CONSOLE` set in `tools/env.local.sh`, without `--host` and `--port`).
4. **Test switches** go in `sdmc:/ff7-recomp-nx/config/env.txt`, one `NAME=value` line each (the launcher keeps lines
   it doesn't own). `docs/NX_NOTES.md` names each one where it is described (`FF7_QUICKMENU=0`,
   `FF7NX_PAD_LAYOUT=xbox`, `FF7NX_120HZ=0`, ...).

Engine and launcher changes need a console check before they merge; `docs/NX_CONSOLE_QUEUE.md` shows how checks are
written (the build, the steps, what to look for, the log lines to read).

## The exit-path rule

The NRO's exit path is fragile, and the rule protecting it is strict:

- **no code after the atexit handlers** in the NRO's exit path;
- **no new `--wrap`** of exit or start-up symbols (the only wraps are `nx_exit.c`'s six: `exit`, `_exit`, `abort`,
  `threadCreate`, `threadClose`, `pthread_create`);
- **no IPC sessions held across `__appExit`**;
- **function-local statics constant-initialised and trivially destructible** (nothing for the exit to run).

A fix that seems to need code in the exit path runs launcher-side or game-side before `exit()` instead, or removes
something.

**Why.** Returning to the homebrew menu has to leave nothing behind: every thread the NRO made has ended, the guest
window is released and the heap is given back to the loader, in a fixed order (`docs/NX_NOTES.md`,
[M2 game NRO and SD staging](NX_NOTES.md#m2-game-nro-and-sd-staging-task-15): "Exits run on the main thread", "Back to
hbmenu with no thread left running" and "Exit order"). During the launcher work, one round put code after the atexit
handlers: `--wrap`s on libounce's own exit calls, an fsp-srv session written through `__appExit`, and stages inside
`__appInit`. Every Play then crashed, and the console's loader could not open the homebrew menu again until a reboot.
The record is Q-M4b-3 try 4 in `docs/NX_CONSOLE_QUEUE.md`.

`tests/nx/test_exit_path_guard.py` (in `nx_check --fast`, and run on every game ELF `build_switch2.sh` and the
builder end to end link) fails when any of it comes back: another `--wrap`, a `__wrap_` function for another symbol,
a definition of libnx's start-up or exit hooks, or a `userAppExit` that does more than release the launcher's exit
lock.
