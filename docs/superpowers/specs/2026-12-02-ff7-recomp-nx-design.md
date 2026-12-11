# ff7-recomp-nx: FF7Recomp for Nintendo Switch and Switch 2 (homebrew)

Status: draft for approval, 2026-12-02.
Fork of `bhuiyah/ff7-recomp-android` @ 617385b (2.0.10). Local clone: `~/repos/ff7-recomp-nx`,
branch `nx`. Large outputs live on `/Volumes/Overflow/ff7-recomp-nx/`.

## 1. Intent

FF7Recomp turns the player's own copy of FINAL FANTASY VII (Steam) into a native ARM64 Android
app: the 1.02 `ff7_en.exe` is lifted to C by pcrecomp, compiled, and linked with a Win32 HLE
runtime and a port of FFNx (bgfx renderer, audio, movies, hooks), behind a 7th Heaven-style mod
launcher. Zak wants the same game, with the same features, as homebrew on his Nintendo Switch
and Switch 2. Both consoles are available to him for testing and he will report issues and
logs.

The fork is called **ff7-recomp-nx**.

## 2. Goals, non-goals, anti-goals

**Goals**
- Two homebrew NROs from one codebase: Switch 1 (libnx) and Switch 2 (libounce).
- Feature parity with the Android build (inventory in section 8), minus second-screen features.
- A PC builder (macOS, Linux, Windows) that turns the player's FF7 install into an
  SD-card-ready folder.
- Switch 2 first; Switch 1 after the launcher.

**Non-goals (Zak's call)**
- Anything for a second screen: the companion screen and its panels, the battle window on the
  bottom screen, the world-map panel, Pixel Guide, the portrait/side panel layouts, the panel
  button. They are not ported: companion-only files are deleted, and companion code inside shared
  engine files is compiled out (`FF7_COMPANION` off; see decision 6).
- An on-console build: compiler and lifter running on the Switch. Possible follow-up ("B"),
  not in scope.

**Non-goals (my calls, open to correction)**
- On-screen touch controls and the touch deck. A Switch always has a controller attached. The
  deck's actions move to an in-game quick menu (section 7.6).
- The Storage setting (moving files to an SD card). Everything already lives on the SD card.
- Android-only plumbing: foreground services, notifications, PackageInstaller updates, the adb
  TestControl receiver, Android exit records. Their purposes are covered differently (section 8).

**Anti-goals: these would make it a failure even if it runs**
- Any game code or data in what we publish. The NRO with the game in it is made only by the
  player's builder run, from their own files, as on Android. Releases carry the builder and
  the engine kit: no game bytes, nothing derived from them.
- Imitating Nintendo, Square Enix or Steam branding.
- A fork that cannot take upstream fixes. The engine (`src/`, `patches/`, `tools/`) should stay
  close enough to upstream to cherry-pick its fixes. Platform differences sit behind seams,
  not inside rewritten copies of upstream files.
- Silent fallbacks. As upstream's rules say: every behaviour change gets a toggle and is
  logged.

## 3. Constraints and facts found

- **No low memory on the consoles.** The Android build maps the game image at its original
  addresses (0x400000 up) and the guest heaps in a low arena: `RECOMP_FLAT_MEMORY`, guest
  address == host address. Horizon processes (39-bit address spaces, both consoles' homebrew
  hosts) have nothing mappable below 0x8000000. The same is true on macOS arm64, because of
  its 4 GB `__PAGEZERO`. Flat memory is impossible on every new target.
- **pcrecomp already supports a base offset.** Without `RECOMP_FLAT_MEMORY`,
  `ADDR(va) = (uint32_t)va + g_mem_base` (`runtime/recomp32/recomp_types.h`). The generated
  code needs no lifter change.
- **The rest of the runtime is written for flat memory.** That covers win32hle (patch 0015
  `guest_alloc`), the FF7 HLE (`src/hle`), the host glue (`src/host`), the FFNx bridge and port
  (`gptr`/`gfn`, `tools/ffnx_port.py`, `tools/ffnx_edit_android.py`), mods/hext, save states and
  the x86 interpreter. A grep finds about 150 explicit pointer-integer casts in `src/` plus
  about 50 in the FFNx edit script, beyond the `gptr` class itself.
- **No file mmap on Horizon.** IRO archives are read in place by mmap on Android (packs reach
  10+ GB). They need a pread-based reader with a block cache.
- **Files over 4 GB on FAT32 cards** (many Switch users keep FAT32). Horizon's file system
  presents a "concatenation file" (a folder with the archive bit holding 4 GB parts) as one
  file. Downloads and unpacked IROs above 4 GB are created as such through libnx's fs API
  (`FsCreateOption_BigFile`), so reads need no special code. exFAT needs nothing. (My call;
  check that libounce's fs behaves the same on Switch 2.)
- **No POSIX signals on Horizon.** The crash handler (`src/host/ff7_crash.c`) uses signals. libnx
  has its own exception handler hook. libounce is assumed to have the same; check it.
- **Toolchains are already installed** in `/opt/devkitpro`: devkitA64 GCC, libnx, libounce
  (libnx-compatible API for Switch 2), OunceVK (Vulkan, EGL/GL/GLES on Switch 2), libkaihen.
  Switch 1 portlibs are nearly empty. switch-mesa, switch-sdl2, switch-curl, switch-ffmpeg and
  others come from dkp-pacman.
- **Graphics.**
  - Switch 2: Vulkan through OunceVK (`VK_USE_PLATFORM_VI_NN`), proven by Zak's
    Moonlight-Switch port. bgfx has no VI surface support, so it needs a patch.
  - Switch 1: no Vulkan for homebrew. OpenGL ES 3.x/GL 4.x via switch-mesa (nouveau) and EGL.
    The Android GLES path (`shader_gles.cpp`, bgfx ESSL patches) carries over.
- **Frame generation is Vulkan-only** (lsfg-vk). It is available on Switch 2 only.
- **Memory.**
  - Switch 1: about 3.2 GB in title-takeover mode, much less as an applet, so title takeover
    is required.
  - Switch 2: about 12 GB total. The homebrew budget is to be measured.
  - Horizon commits heap memory physically. Unlike Android's lazily backed arena reservation,
    the guest arena's backing must be sized and mapped on demand.
- **Displays.**
  - Switch 1: 1280x720 handheld, 1920x1080 docked, 60 Hz.
  - Switch 2: 1920x1080 handheld at up to 120 Hz with VRR, up to 4K docked.
- **The 1.02 exe exists in Zak's install:**
  `/Volumes/Overflow/FINAL FANTASY VII Steam Edition/ff7/resources/ff7_1.02/ff7_en`.
  The data lives in `ff7/workingdir/data`.
- **Disk space.** `/Volumes/Data` has about 15 GB free and `/Volumes/Overflow` about 275 GB.
  Toolchains, `external/`, `build/`, `generated/` and `analysis/` go on Overflow, with symlinks
  from the repo.
- **Upstream builds on Windows only** (Git Bash, PowerShell `setup.ps1`, MSVC host tools). The
  fork's developer build runs on macOS. The builder must run on all three desktop OSes.

## 4. Approaches considered

**Where the game is compiled (Zak chose A)**
- **A. PC builder (chosen).** A desktop tool lifts and compiles the player's exe and writes the
  SD folder. Fast (minutes), small console-side footprint, and every homebrew user has a PC.
- **B. On the console, as on Android.** Port clang/lld and Python + capstone to Horizon. Months
  of work, an hour or more per build on Switch 1, tight memory. Deferred as a follow-up.
- **C.** A now, B later. This is effectively the plan.

**Guest memory**
- **Base offset (chosen).** All guest memory sits in one reserved virtual window starting at
  `g_mem_base`. Every guest-to-host conversion adds the base, and every host-to-guest
  conversion subtracts it, through one pair of helpers (`G2H`/`H2G`). If the window can be
  4 GB-aligned, host-to-guest becomes truncation again (as today) and only guest-to-host sites
  change. That is a refinement to take when the platform allows it.
- **32-bit address-space process.** Keeps flat memory, but needs a custom NPDM on an installed
  title. Not workable under Switch 2 HEN or hbloader. Rejected.

**Launcher UI**
- **borealis (chosen).** Switch-native look; controller and touch; already running on both
  consoles in Zak's Moonlight-Switch (nanovg-vulkan on Switch 2).
- **Dear ImGui over bgfx.** Already linked and the quickest to build, but it looks like a debug
  tool. Rejected for the launcher; still used for in-game overlays (FFNx already does).
- **Custom UI.** Too much to build. Rejected.

**Steam (download, sign-in, achievements, cloud saves)**
- **Native C++ Steam client library (chosen).** CM over WebSocket, protobuf messages, QR
  sign-in, achievements, Remote Storage, depot download. One library serves the console
  (achievements, cloud) and the builder (download).
- **External tools** (DepotDownloader on PC; no console equivalent). Leaves the console
  without achievements or cloud. Rejected for parity; acceptable as a stopgap in the builder.

## 5. Decisions made with Zak

1. Fork name `ff7-recomp-nx`. Drop all second-screen features. Otherwise feature parity.
2. Approach A: the PC builder compiles. An on-console build is a later follow-up.
3. Switch 2 is the first target.
4. Game files for development: `/Volumes/Overflow/FINAL FANTASY VII Steam Edition/`. Large
   outputs go on `/Volumes/Overflow`.
5. Tools may be installed freely. Ask Zak when he can clear a blocker.
6. **Keep up with upstream.**
   - Engine changes (`src/` outside `src/android`, `patches/`, `tools/`, `config/`) come
     over by cherry-pick.
   - Launcher changes in upstream's Java are ported to the borealis launcher by hand, from
     time to time. `docs/UPSTREAM_SYNC.md` records the last upstream commit reviewed and which
     launcher changes were ported or skipped.
   - So shared engine files keep their companion/second-screen code behind a build switch
     (`FF7_COMPANION`, off on NX) rather than losing it. Only Android-only files
     (`android/`, `src/android/`) and companion-only files are deleted.
   - (Zak, 2026-12-03: the repo is Switch-only.) This also deletes the Android-only tools
     (adb, NDK, APK scripts). The companion code in shared files stays behind `FF7_COMPANION`
     (OFF; ON is a `FATAL_ERROR` on NX, since the companion-only files are gone), so engine
     cherry-picks still apply.
7. **Hosting.**
   - A private GitHub repo `ff7-recomp-nx` under Zak's account (zakthompson), public when
     ready. Releases (builder, engine kits) are published there.
   - The fork uses its own services: `setups/setups.json` is read from the fork.
   - Community setups use upstream's server only if its author agrees. Otherwise a server of
     our own (upstream's `server/` code on Zak's Cloudflare account; Zak creates the
     account). Until one exists, the Community page says it is unavailable.
8. **Test loop.**
   - Claude builds and uploads over FTP (Switch 2: 192.168.1.27:1337) and says what to test.
   - Zak runs the test, describes what he saw when logs aren't enough, and says when the
     FTP server is back up.
   - Claude then reads the logs over FTP.
   - Each round trip is costly, so every test build logs generously, flushes its log to the
     SD card as it goes (a crash must not lose it), and checks as many things per launch as
     it safely can.
9. **Builder.** Command line for now, with FTP upload to the console from the start
   (`--ftp host:port`). Whether to add a GUI is decided at release time (M7).

## 6. Architecture

### 6.1 Repository layout (fork)

```
src/host, src/hle, src/interp, src/mods, src/ffnx_bridge, src/ffnx_port   (shared engine, as upstream)
src/nx/            console platform layer (both consoles): main, window/swapchain, input,
                   audio out, time, filesystem roots, crash handler, quick menu glue
src/launcher/      borealis launcher (C++), replacing android/app/src/main/java
src/steam/         native Steam client library (console + builder)
builder/           the PC builder (Python): lift + compile + link + stage the SD folder
cmake/             + nx toolchain glue (Switch.cmake / Switch2.cmake), per-console targets
patches/           + bgfx VI surface / Horizon GL, pcrecomp & FFNx base-offset seams
android/           removed (kept in git history; upstream remains the Android home)
```

The Android sources (`src/android`, `android/`) and the companion-only files
(`companion*.cpp`, `CompanionView`, `WorldMap`, `Portraits`, `GameFont`, Pixel Guide) are
deleted in the fork. Companion hooks inside shared files (`ffnx_display.cpp`, `boosters.cpp`,
`battle_menu.cpp`, `achievements.cpp`, `tools/ffnx_edit_android.py`) stay, behind `FF7_COMPANION`.

### 6.2 Guest memory (the core change)

- **Configuration.** Build with `RECOMP_FLAT_MEMORY` off on all new targets: the Mac, Switch 1
  and Switch 2. Keep flat as an option where it still works (Linux x86-64 headless), so both
  modes stay testable.
- **Single conversion point.** `guest_mem.h` holds `g_mem_base`, `G2H(u32) -> void*` and
  `H2G(void*) -> u32` (with an assert that the pointer is inside the window).
  - `gptr<T>`/`gfn<>` in the FFNx port, `guest_alloc`, HLE argument readers, hext, runtime
    variables, save states and the interpreter all go through it.
  - Every raw `(T*)(uintptr_t)guest` and `(uint32_t)(uintptr_t)host` cast in `src/`,
    `patches/`, `tools/ffnx_port.py` and `tools/ffnx_edit_android.py` is converted. A lint
    script fails the build if a new raw cast appears.
- **The window.** Reserve virtual address space (`virtmemReserve` / `virtmemFind*`; mmap with
  `PROT_NONE` on the Mac) covering guest 0x0-0x80000000. Within it:
  - the image (0x400000-0xB6F000), mapped once;
  - the guest heap arena and the VirtualAlloc range at the same guest addresses as on Android
    (0x33000000-0x6B000000), so save states and FFNx's address assumptions stay valid;
  - win32hle shim VAs (0x7F000000+).
- **Backing on Horizon.** Physical memory is committed in chunks as the arena grows. The arena
  keeps a high-water mark and maps a further 32 MB at a time with `svcMapPhysicalMemory` in the
  alias region, or with `svcMapMemory` from heap chunks. Which svc is available is the first
  spike on Switch 2 (milestone M1).
- **Cost.** The generated code reloads `g_mem_base` on each access. Measure it, then make the
  base invariant to the compiler (a const-qualified declaration in generated code, or a fixed
  link-time window) if it costs more than about 5% in field and battle frame time on Switch 2.

### 6.3 Platform layer (`src/nx`)

- **One layer for both consoles.** libounce mirrors libnx, so differences are `#ifdef __SWITCH2__`
  in a few files.
- **Window.** `nwindowGetDefault()` (both consoles).
  - Switch 2: a bgfx Vulkan backend with a `VK_NN_vi_surface` patch, modelled on
    Moonlight-Switch's renderer.
  - Switch 1: bgfx GLES through EGL on switch-mesa, reusing the Android GLES shader path.
  - The Renderer setting offers Vulkan or OpenGL ES on Switch 2 (OunceVK has both) and OpenGL
    ES only on Switch 1.
- **Input.** libnx `PadState` (handheld, Pro Controller, Joy-Con pairs) mapped to the game's
  XInput bits (`ff7_pad_remap.h`); USB keyboard through `hidGetKeyboardStates`; rumble through
  HD rumble (`rumble.cpp`'s back end).
- **Button layout.** Default to Nintendo positions: the right face button (A) confirms and the
  bottom (B) cancels, as in the official Switch release. A setting gives the Xbox positions,
  and the existing button-swap settings still apply on top. (My call.)
- **Audio.** `ff7_dsound.c`'s mixer and FFNx/SoLoud output go to `audout` (or `audren`) at
  48 kHz in place of AAudio. The game pauses when it goes to the background
  (`appletGetFocusState`): audio stops and the game thread waits, as on Android's surface loss.
- **Files.**
  - `sdmc:/ff7-recomp-nx/` (as built, M3-R1): `game/` (data, built image, `game/save/` for FF7's
    own saves), `savestates/`, `mods/`, `achievements/`, `logs/`, `config/`, with `boosters.txt`,
    `quickboot.txt` and `modcache.txt` beside `game/`. (`downloads/` and `steam/` arrive with the
    launcher, M4+.)
  - Paths go through `ff7_paths.c` as on Android.
  - The NROs sit in `sdmc:/switch/ff7-recomp-nx/`.
- **Crash handler.** Map the libnx exception handler onto `ff7_crash.c`'s report (guest
  registers, the last lifted function, a host backtrace) and write `logs/crash.txt`.
- **Threads and time.** newlib pthreads and `clock_gettime` (both provided). Thread priorities
  and core pinning are tuned on device. The game thread runs on its own core, and audio runs
  above it.

### 6.4 Launcher and game: one NRO, a new process for each

(Revised 2026-12-03 by Zak for M4: Play relaunches the NRO. This replaces the in-process
tear-down of borealis and hand-over to bgfx.)

- **One NRO holds both, but they never share a process.** A start with no arguments, or with
  `--launcher`, runs the launcher. Pressing Play calls `envSetNextLoad(self, "\"self\" --play")`
  and exits cleanly. The loader then starts the same NRO again, and `--play` runs the game.
  The game always starts in a fresh process: no GPU, SDL or audio hand-over, and nothing left
  behind by the launcher.
- **Leaving the game.** Static state in the lifted game cannot be reset in place, so every way
  back to the launcher is a relaunch: `envSetNextLoad(self, "\"self\" --launcher")`, then the
  clean exit.
  - The quick menu offers **Quit to launcher** first, then **Quit to hbmenu**. Quit to hbmenu
    is M3's clean exit: the teardown, every thread ended, then back to hbloader with no next
    load set.
  - The game's own exit and a boot failure (the boot dialog, once dismissed) go to the
    launcher.
  - A failure in the launcher goes to the homebrew menu, never back into the launcher, so a
    failure cannot loop.
  - If a thread is still running at exit, no relaunch is possible: the process ends
    (`svcExitProcess`, M2's last resort), as in M3. No other exit uses `svcExitProcess`: under
    title takeover it shows the system error dialog.
  - `FF7NX_RELAUNCH=0` in `env.txt` turns all of this off. A start with no arguments then runs
    the game, and every exit goes to the homebrew menu, as in M3.
- **Until the borealis launcher exists (M4a).** The launcher is a stub: a text screen
  (libnx console) with Play and Exit. M4b replaces it behind the same entry point.
- **Quick boot.** Continue straight into the game from a save or save-state slot (`quickboot.cpp`)
  works as on Android.

### 6.5 PC builder (`builder/`)

- **Input.** An FF7 folder: the current Steam release, or GOG files with matching hashes. It
  is checked exactly as `import_game.py`/`check_inputs.py` and the launcher's file check do
  today. Later, the Steam download through `src/steam` (M6).
- **Steps.**
  1. Copy and check `ff7_en`.
  2. Lift with pcrecomp: `run_lift.py`, using the committed `config/catalog.json.gz` and
     `config/ffnx_manifests/`.
  3. Compile the generated C with devkitA64 for the chosen console(s).
  4. Link with the prebuilt engine kit (`libff7_runtime.a`, FFNx, bgfx and the other libraries,
     built without the guest, as the Android device kit is).
  5. `elf2nro` with the icon and NACP.
  6. Stage `game/` data and shaders.
  7. Write `out/sd/` ready to copy. With `--ftp host:port`, upload it to the console,
     skipping files that are already there and the same.
- **The kit.** A versioned archive per console, published with releases. The builder fetches
  the kit matching its version and checks its hash.
- **Toolchain.** The builder uses devkitPro (devkitA64 + libnx or libounce, which the user
  installs with pacman) when present, or a published Docker image (devkitPro's devkita64 +
  ounce-devkit + Python + capstone) otherwise. (Release-time convenience, e.g. bundling a
  toolchain, is left for M7.)
- **Rebuild on update.** The console reads the engine version from the NRO, sees a newer
  release and says "update available: run the builder again". The builder caches the lift, so
  an update only re-links.
- **Builder v1 (M4a; rulings of 2026-12-03).**
  - A command line on the Mac with the native devkitPro and libounce install.
  - The kit is given as a local `--kit <path>`. Fetching it from GitHub, and the Docker image,
    wait for M7.
  - Upload with `--ftp host:port`.
  - Files the launcher or the player edits (`FFNx.toml`, `boosters.txt`,
    `lighting/config.toml`, `mods/profile.xml`) are seed-only: written only when absent on the
    card, never overwritten.
  - A packing gate keeps game bytes out of the kit (an `ar`/`nm` scan for lifted code).
  - The version comes from the kit, not from git on the player's machine.
  - Only the Steam 1.02 exe is accepted. No GOG hash is known yet, so GOG copies are refused
    with a message that asks the player to report the SHA-1.

### 6.6 Native Steam client (`src/steam`, M6)

- **Transport and messages.** C++17, WebSocket to Steam CM servers (TLS by devkitPro's
  switch-curl over the system `ssl` service, §6.7), protobuf messages (SteamDatabase/Protobufs,
  protobuf-lite or nanopb).
- **Features matching Android's JavaSteam use.**
  - QR sign-in, shown on screen, with only the refresh token stored (`steam/`).
  - Achievements set through user stats (from FFNx's achievement triggers, as now).
  - Steam Cloud sync of `save00-09.ff7`. It keeps both modes ("with the PC game" and
    "consoles only", a folder of its own), the rule that the newer save wins, and the backup
    before any save is replaced.
  - App ownership and depot download for the builder.
- **Same behaviour as JavaSteam.** `SteamLink.java`, `SteamFiles.java` and `SteamLog.java` are the
  specification of what is sent and when.

### 6.7 Launcher (`src/launcher`, borealis)

This section is narrowed and settled for M4b by `2026-12-04-nx-m4b-launcher-design.md`; that document wins where they differ.

Every Android launcher page is ported except the ones listed under the non-goals. The pages:

- **Home:** Play / Continue, the quick-boot slot.
- **Game files.** Status, verify against Steam (M6), language. Importing happens in the builder.
- **Get mods.**
  - Browsing: the 7th Heaven catalogs (Qhimm, Sega, user URLs), search, categories and mod
    pages with previews.
  - Installing: install, update and remove, with dependencies installed first.
  - Downloads: a resumable download queue (`.part` files, resumes on relaunch) for iros://
    Url/GDrive links, unpacking .iro, .zip and .7z (`un7z.c`, already native).
  - Checks: the conflict checker and free-space checks.
  - Downloads run on a worker thread while the launcher stays usable. The console has no
    background mode, so downloads pause when the app closes and resume on the next launch.
- **Mods:** profiles, enable, order, auto-sort, options, hext status, Setups (ready-made, from
  `setups.json`) and Community setups (the same server and protocol, with a random install ID).
- **Settings:**
  - frame rate (30, 60, 60 with battles at 30; 120 on Switch 2 only);
  - display (aspect, stretch modes, CRT filter, renderer);
  - controller (button layout, swaps);
  - sound and game options (`FfnxOptions`);
  - language;
  - frame generation (Switch 2);
  - boosters' defaults;
  - catalog subscriptions.
- **Save states / saves:** slots and the PC/PSX save import (`PsxSaves` logic, ported to C++),
  with files picked from a file browser on the SD card.
- **Achievements:** Steam sign-in and status, the local RetroAchievements-format set and its
  unlocks, Steam Cloud saves.
- **Report a problem:** a zip of logs and settings to `sdmc:/ff7-recomp-nx/reports/`, path shown
  on screen.
- **Menu sounds:** FF7's own menu sounds, from the player's data or the active mods, through the
  same lookup as `Sfx.java`.

Network access is libcurl: devkitPro's switch-curl (Switch 1 portlibs) over the system `ssl`
service, verified against the system's CA store, so no CA bundle ships. The M4a TLS spike
chose it (Q-M4a-2): on Switch 2 it fetched the catalog and `setups.json` and refused an
expired certificate, an untrusted root and a wrong host name, and the rule picks it whenever it
passes (curl + mbedTLS with a romfs bundle also passed). The launcher writes `FFNx.toml` and the profile exactly as
`GameInstall.writeFfnxToml` and `ModLibrary` do. It starts each `FFNx.toml` from
`game/FFNx.template.toml`, which the builder stages.

### 6.8 In-game

- **Engine features, unchanged in behaviour:** FFNx renderer, widescreen, frame-rate modes,
  boosters, save states, hext/interpreter, mods, local achievements and Steam achievement
  forwarding, rumble, the CRT filter and movies.
- **Movies:** FFmpeg software decode. switch-ffmpeg exists for Switch 1. FFmpeg for Switch 2 is
  built as Moonlight-Switch does. Hardware decode is a later improvement.
- **In-game quick menu** (replaces the touch deck and panels): opened with a button combo
  (default: hold − then press +; configurable). It is an ImGui overlay drawn by FFNx with:
  - Save state and Load state (slots);
  - the speed booster (1x/2x/3x), random battles on/off, battle enhancement;
  - the game menu;
  - Quit to launcher, then Quit to hbmenu (§6.4).

  The boosters keep their existing pad shortcuts. Booster icons and the achievement banner
  draw in game, through bgfx, since there is no Android view layer to draw them.
- **Frame pacing:** vsync on both consoles. On Switch 2, 120 Hz handheld uses
  `nwindowSetFrameRates` as Moonlight does.

### 6.9 Developer loop

- **Mac headless runner.** The base-offset change makes `ff7_headless_main` run on macOS arm64
  (Apple clang). It runs the lifted game without FFNx's renderer, plus the interpreter
  difftests. This is the first test target and catches memory-model mistakes before any
  console run.
- **Console runs.**
  - Switch 2: the NRO is uploaded over FTP and logs are read back from
    `sdmc:/ff7-recomp-nx/logs/`.
  - Switch 1: nxlink with stdout redirected.
  - Zak runs builds and reports. Where he has the stream set up, Claude can drive the Switch 2
    itself through the `mlpad` skill (Moonlight → capture card → controller relay) and take
    screenshots.
- **Logs** keep upstream's files (`ff7.log`, `FFNx.log`, `APP.LOG`) on the SD card.

## 7. Milestones (each ends with its exit test, a commit and a report to Zak)

| # | Milestone | Exit test |
|---|---|---|
| M0 | Fork and host setup: clone, Overflow symlinks, macOS port of `setup.ps1` and fetch scripts, Switch portlibs installed | Toolkits pinned and patched on the Mac; FFNx edit pipeline applies; lift of Zak's exe completes on the Mac |
| M1 | Base-offset guest memory + Mac headless runner; Switch 2 memory spike NRO | Headless runner reaches the game loop on macOS arm64 (no raw-cast lint hits); interp difftest passes; spike NRO maps a ≥1 GB guest window on Switch 2 and reports the svc used |
| M2 | Switch 2 boot: nx platform layer, bgfx Vulkan on VI, FFNx, input, audio | FF7 title screen with music on Switch 2, controller moves the cursor |
| M3 | Switch 2 playable with engine features | New game to Sector 7 slums on Switch 2; save/load (game and save state), widescreen, 60 FPS, boosters, quick menu, a data mod + a hext mod via a hand-written profile; no crash in 30 min |
| M4a | Engine kit + PC builder v1 (local FF7 folder, Mac) + upstream sync + Android removal + relaunch model with a stub launcher + TLS spike | From a clean SD on Switch 2: the builder, run on the Mac from the kit and the local Steam folder, pushes over FTP. The NRO opens the stub launcher. Play relaunches into the game, which plays (a save state and the quick menu). Quit to launcher and Quit to hbmenu both work. A second builder run keeps the card's edited `FFNx.toml` and `boosters.txt`. An HTTPS GET with certificate checking passes on Switch 2 by the chosen route. Upstream is reviewed to `5e7234a`. `android/` and `src/android/` are gone; the Android-named seams the M4a plan keeps (its ruling R14) stay. `nx_check --full` passes |
| M4b | Launcher (borealis) in place of the stub | From a clean SD: builder output copied, launcher installs a catalog mod, changes settings, plays, quits back to launcher |
| M5 | Switch 1: GLES renderer, memory budget, portlibs, 60 FPS performance work | M3's test on Switch 1 in title-takeover mode, docked and handheld, holding 60 FPS in the base game (frame-time log over a field walk, a world-map run and a battle; no mods) |
| M6 | Native Steam: QR sign-in, achievements, cloud saves, builder download | Achievement unlock reaches Steam; a save round-trips with the PC game; the builder downloads and verifies the game |
| M7 | Release: builder packaging (Docker + native), kit publishing, README, CI | A fresh machine builds SD folders for both consoles from the README alone |

## 8. Android feature → NX mapping

| Android | NX |
|---|---|
| Steam download, Find my FF7 folder, on-device build | PC builder (local folder in M4, Steam download in M6) |
| Repair from Steam | Builder `verify` (M6); launcher shows result of last check |
| Launcher pages (mods, catalogs, settings, saves, achievements, reports, setups, community) | borealis launcher, same features |
| On-screen controls, touch layout editor, haptics | Dropped (always a controller); rumble kept |
| Keyboard support | Kept (USB keyboard via HID) |
| Second screen: companion, battle window, world map, Pixel Guide, panels, portrait layout | Dropped |
| Touch deck actions | In-game quick menu + existing pad shortcuts |
| Booster icons / achievement banner (Android views) | Drawn in game (bgfx/ImGui) |
| Storage (SD card move, custom folder) | Dropped (everything on SD) |
| Foreground services, notifications | Not needed; downloads pause/resume across launches |
| Updater (PackageInstaller) | Update notice; builder re-links with the new kit |
| TestControl (adb) | Command-line args + `config/test.toml` for scripted runs |
| Renderer: Vulkan / GLES | Switch 2: Vulkan / GLES; Switch 1: GLES |
| Frame generation (lsfg-vk, Lossless.dll) | Switch 2 only; Lossless.dll supplied through the builder |
| 120 FPS mode | Switch 2 only |
| Languages EN/FR/DE/ES | Same |
| Save import PC/PSX, Steam Cloud, achievements | Same |

## 9. Risks and unknowns (first retired)

1. **Switch 2 memory mapping.** It is unknown which svc gives a large contiguous window with
   on-demand backing under HEN. Retired by the M1 spike.
2. **Base-offset completeness.** Missed casts show up as crashes far from the cause. Mitigated
   by: the lint; running the Mac headless runner with the window placed above 4 GB, so any
   truncated pointer faults at once; and `H2G` range asserts in debug builds.
3. **Performance on Switch 1** (A57 at 1 GHz, nouveau GL).
   - **Target (Zak, 2026-12-02):** a solid 60 FPS for the base game everywhere: field, world
     map, battle and menus. Heavy mod lists may dip, which is accepted.
   - **Reaching it is part of M5,** not a stretch goal. The work:
     - profile on the console (per-frame CPU time in the lifted code, FFNx and the driver);
     - an `-O2` and possibly LTO build of the generated code if `-O1` is the bottleneck;
     - the `g_mem_base` invariant (section 6.2);
     - CPU boost mode while the game runs (`appletSetCpuBoostMode`) where allowed;
     - the game thread on its own core;
     - pipeline and shader caches warmed on the SD card;
     - GL state-change reduction in the bgfx GLES backend.
   - 120 FPS is not offered on Switch 1.
4. **Memory on Switch 1:** heavy texture mods may not fit. The launcher warns from the
   profile's texture size.
5. **Loader support for relaunch** (`envSetNextLoad`) on Switch 2's HBLauncher. Play and every
   quit to the launcher rest on it (§6.4). Retired 2026-12-03 by M4a's first console check
   (Q-M4a-1): the Switch 2's loader honoured the next load both ways, relaunching in about 3.7 s.
6. **switch-mesa GLES differences** from Android drivers in FFNx's shaders.
7. **Steam protocol drift:** pin to the protobufs JavaSteam's version uses.

## 10. Left to the builder

GCC or clang for the generated code; CMake structure; exact placement of the guest window; thread priorities and cores; ImGui styling of the quick
menu; borealis page layout details; which protobuf library; the Docker image's contents;
whether shared `src/` edits are proposed upstream (they should be, where generic: the
base-offset seam benefits iOS/macOS ports too).
