# M4b design: the borealis launcher

Date: 2026-12-04. Status: approved by Zak, 2026-12-04.

Parent spec: `docs/superpowers/specs/2026-12-02-ff7-recomp-nx-design.md`:
- §6.4 is the process model;
- §6.7 is the launcher;
- §7's M4b row is the milestone.

This document narrows and settles §6.7 for M4b. Where the two differ, this one wins, and the parent spec gets a one-line note pointing here.

Reference map, read but not changed: `/Volumes/Overflow/ff7-recomp-nx/analysis/m4-map-launcher.md`, called "the map" below.
- Section A is the Android launcher page by page.
- Section B is catalog to install.
- Section C is settings to files.
- Section D is borealis on Switch 2.
- Section E is menu sounds.

## 1. Intent

The launcher is how Zak will use the port day to day: picking and installing mods, setting the game up, managing saves, then playing.
- M2 to M4a did the hard platform work: the guest memory, the renderer, the relaunch model, HTTPS and the builder.
- M4b turns "the game runs on the Switch" into "my setup runs on the Switch".
- Most of M4b is porting the Android launcher's plain logic (Java) to C++, with a Switch-native UI on top.

Zak accepts that M4b is a large step. He prefers few, batched console tests over many small ones.

## 2. Goals

M4b replaces the stub launcher (`src/nx/nx_stub_launcher.c`) with a borealis launcher behind the same entry point, `nx_next nx_launcher_run(void)` (`src/nx/nx_launcher.h`). Its pages:

1. **Home:** Play / Continue, and the start option. Quickboot is `newgame`, `continue` or `resume N`, written to `quickboot.txt` (map C.4).
2. **Game files:**
   - status from `nx_first_missing` (`src/nx/nx_files.c`), with Play refused while a file is missing and the file named;
   - the language, offered only where `data/lang-xx` exists;
   - verifying against Steam is M6.
3. **Get mods.** All of map A.3 and A.4 except Setups and Community:
   - **Catalogs:** the default catalogs (Qhimm, Sega) and user subscriptions (iros:// URLs). There is a 24 h cache, and a refresh can be forced.
   - **Browsing:** the lists All, Latest, Installed and Updates (when any exist), and the categories with counts. Search covers what the Java searches: name, author, category, tags and description (plan M4b-R26).
   - **The mod page:** previews are cached and downscaled.
   - **Installing:**
     - install, update and remove;
     - "Update all (n)";
     - dependencies installed first, to a depth of at most 8;
     - the conflict check before an install;
     - the free-space check: at least 2 × DownloadSize + 64 MB.
   - **The download queue:**
     - one worker thread, with pause, cancel, reorder, retry and clear finished;
     - persistence through `queue.txt` and `.part` files, which resume after a relaunch;
     - a progress line on Get mods and a Downloads page.
   - **Links:** Url and GDrive, with GDrive's confirm step. Any other link type shows "can't be downloaded here".
   - **Unpacking:** `.iro` (placed as-is), `.zip`, `.7z`, and `Rar!` refused with a message.
   - **Placement** follows map B.5. `mods/catalog_installed.json` is kept.
4. **Mods.** All of map A.2:
   - the list, with enable / disable and order;
   - auto-sort (`CATEGORY_ORDER`);
   - a mod's options dialog, with option preview pictures;
   - the conflict report;
   - remove;
   - hext status (`hext_status.txt`);
   - named profiles: switch, new and delete, as `profiles/<name>.xml` plus `active.txt`;
   - the Mod Trimmer (upstream `c5209b6`; its native part goes to `src/launcher/`).
5. **Settings.** Every row map A.5 marks "Keep":
   - **Menu sounds** and **Language.**
   - **Frame rate:** Original, Original fixed, 30 FPS battles, 60 FPS with battles at 30, 60 FPS, and 120 FPS on Switch 2.
   - **Boosters:**
     - speed, speed steps, encounters, battle enhancement, save anywhere;
     - the gil, exp and ap multipliers;
     - frameskip, autofire, always run, rumble.
   - **Display:** aspect (4:3, 16:9, all stretched), show FPS, resolution, the CRT filter and its settings (upstream `1c4d5bc`, `15bc9d8`).
   - **Controller:** the button layout (a full button map, see §6.5), analog controls, always run and rumble.
   - **Sound and game options:** the `FfnxOptions.SOUND` and `.GAME` rows.
   - **The start option.**
   - **Catalog subscriptions.**
   - **The mod cache:** size, clear, the limit, and the cache refresh keyed on the kit version (upstream `562e903`).
6. **Save states and saves.**
   - The slots, with "resume from slot" (quickboot `resume N`).
   - Save files: move, swap and delete Save 1-10 (upstream `7d44826`).
   - The PC and PSX save import: the `PsxSaves` logic ported to C++, with files picked from a file browser on the SD card.
7. **Menu sounds:** FF7's own cursor, OK, error and cancel sounds.
   - The stock sounds are decoded from the player's `audio.fmt` + `audio.dat` (MS-ADPCM).
   - The active mods' `sfx/<id>.ogg` take priority.
   - The pref `menu_sounds` turns them off (map E.1).
8. **Exit:**
   - Quit to hbmenu, and the system's exit request (HOME, then Close) handled like game mode does it, so the next boot doesn't report an unclean exit. That is the open item from Q-M4a-1 step 9.
   - Every thread the launcher made has ended before the exit.

Play writes every engine file from the launcher's settings, as `play()` does on Android (map A.1 and C.1-C.7), then relaunches into the game (§6.4).

## 3. Non-goals

- **Setups, Community and Report a problem, deferred indefinitely.** They assume servers that aren't Zak's, and setups made for Android. Zak may never take them on.
- **Achievements, Steam sign-in and Steam Cloud saves:** M6.
- **The FF7 window look** (blue gradient windows, glove cursor, FF7 font): later, as a styling step of its own. M4b uses stock borealis components. FF7's menu sounds are in M4b.
- **Frame generation:** the NX build uses `framegen_off.cpp`, because lsfg-vk's path is Android-specific. The Settings row appears only once the engine has frame generation, which is separate later work.
- **Switch 1:** M5.
- **Dropped by the parent spec:** the update check, the renderer choice (always Vulkan), the performance setting, storage, the second screen and touch.

## 4. Anti-goals

These would make M4b a failure even if every page works:
- A launcher that leaves the console in a state where the next boot reports an unclean exit, or a crash in launcher mode.
- Engine files the game reads differently from the Android launcher's output for the same choices. The writers port `GameInstall.writeFfnxToml`, `writeBoosters`, `writeQuickboot` and `ModLibrary.writeMods` line for line, and keep their names so upstream launcher changes stay diffable (map A.10).
- A download that can corrupt `mods/` when it is interrupted at any point. Placing goes through temporary names and renames, and a stale `.installing` marker means the download failed.
- Settings that a rebuild by the builder silently undoes. `config/launcher.json` holds the player's choices, and the builder never writes it.
- More console rounds than needed: Zak prefers few, batched tests.

## 5. Constraints

Carried from M4a; each is binding:
- **No game bytes** in the repo, the kit or test fixtures.
- **The repo is Switch-only.**
- **Exits:** homebrew must exit cleanly, with no new `svcExitProcess` paths.
- **Parallel work:** every parallel pool reads `FF7NX_JOBS`, and builds run at background QoS.
- **FFNx changes** go only through `patches/ffnx/nx-NNNN-*.patch`. No upstream PRs.
- **Commits** carry no attribution trailers. Claude may push `nx` to origin after reviewed work, never to upstream.
- **Toggles:** every behaviour change has a toggle or a stated reason for none.

Fixed by earlier milestones:
- **Process model (§6.4):** launcher and game are separate launches of one NRO (`--launcher` / `--play` through `envSetNextLoad`). Borealis never hands the GPU to the game in-process, so map D.5's main risk does not apply. Borealis starts once per process.
- **TLS (Q-M4a-2):** PL1 switch-curl 7.69.1 over libnx `ssl` and the system CA store, with no CA bundle. Check that each curl option used exists in 7.69.1 ("TLS (M4a)" in `docs/NX_NOTES.md`).
- **The kit:** the launcher is engine-side code with no game bytes. It goes into the kit and is linked by the builder:
  - borealis and SDL3, built from source, go into the kit's `rt/` and `link.args`. PL1's curl and minizip go into the `TOOLCHAIN` pins. The romfs goes into the kit's `romfs/`;
  - the builder adds the romfs to the NRO (`elf2nro --romfsdir`).
- **The guest window** is reserved before `main` even in launcher mode (FFNx's guest static block). Borealis, NanoVG and a 7z dictionary of up to 256 MB must fit beside it.

## 6. Approach

### 6.1 Approaches considered

1. **Logic first, then screens. Chosen.**
   - Port the plain launcher logic to a C++ library, `src/launcher/core/`, tested on the Mac like the rest of the engine. Then put a thin borealis page layer on top, `src/launcher/ui/`.
   - Most of the porting is checked with no console. Each page is mostly wiring, and console rounds test only what the Switch alone can show: borealis itself, the real network, memory and exit.
2. **Page by page, logic and screen together.** Screens reach the Switch sooner, but most bugs then surface only on the console, and each fix costs a console round. Rejected, because Zak prefers few batched console tests.
3. **Separate launcher NRO.** Rejected: the parent spec (§6.4) and M4a's relaunch contract keep one NRO with two modes.

### 6.2 Order of work

1. **Before the launcher:**
   - Q-M4b-1, the intermittent logo-movie data abort. Look for a Mac repro: `--ffmpeg` logo playback in a loop, under ASan and TSan. Read the movie-start code for races and uninitialised reads, and fix what is found.
   - I3: put the FFmpeg movie scripts into `nx_check --full`.
   - Q-M4b-1 was deferred by Zak on 2026-12-04 (plan M4b-R18): only I3 is done before the launcher. A repeat on the console is reported, with no dedicated run.
   - If no cause is found after a bounded effort, record what was ruled out and move on. Q-M4b-1 keeps collecting console data.
2. **Borealis spike, the first console round.** Build borealis (Zak's fork) into the NRO's launcher mode and show one page with a list, a toggle and a dialog on the Switch 2. It retires:
   - the link: FFNx's stub SDL symbols (`src/ffnx_port/input_android.cpp`) against borealis' real SDL3, and the game's `pthread_create` and `threadCreate` wraps seeing borealis' threads (map D.5 and D.7);
   - memory: the heap in launcher mode at idle, logged with `svcGetInfo`;
   - exit: a clean Quit to hbmenu and HOME → Close from the launcher; and Play relaunching into the game with the game unaffected, with the services borealis needs opened by launcher-only init and exit calls (borealis' link-time `userAppInit` is not used, since in one NRO it would also run in game mode; plan M4b-R4);
   - swkbd under HEN on Switch 2 (map F.2 risk 6). Update (2026-12-10, Q-M4b-3): text input is the launcher's own in-app keyboard (`ff7l::open_text_keyboard`, adapted from Moonlight-Switch, M4b-R21), not swkbd. swkbd is a library applet, and any focus loss under borealis + SDL3 can kill the next NRO load before its main (3 to 5 of 8 keyboard Plays); with no focus loss the launcher was clean (16/16, 8/8). `FF7NX_L_KBD=system` keeps swkbd for a later look.

   If the spike shows the plan is wrong, the design is revisited before the library work.
3. **The logic library** (`src/launcher/core/`), Mac-tested. Names stay close to the Java classes (`ModCatalog`, `ModDownloader`, `DownloadQueue`, `ModLibrary`, `ConflictChecker`, `GameInstall`, `PsxSaves`, `SaveFiles`, `ModTrimmer`, `Sfx`):
   - catalogs: fetch, cache, parse, merge, search, categories and the update check;
   - link resolving: Url, GDrive and its confirm step;
   - downloading with resume and redirects, through curl;
   - the queue, with persistence and restore;
   - sniffing, placing and unpacking: zip through minizip and zlib from PL1, and 7z through `src/launcher/un7z.c` ported off `mmap` (map B.5);
   - the mod library and profiles, auto-sort and `profile.xml`;
   - the conflict checks: the Java heuristic before an install, plus the native conflicts JSON;
   - mod info JSON (`mod_json`) and reading one file out of a mod;
   - the engine-file writers: `FFNx.toml` from `game/FFNx.template.toml` with the stager's NX overrides re-applied, the lighting config, `boosters.txt`, `quickboot.txt`, `modcache.txt`, `env.txt` (only the launcher's keys rewritten, the rest kept) and `profile.xml`;
   - the save import and save files;
   - menu-sound decoding.
4. **The pages** (`src/launcher/ui/`), one per §2 item, in a borealis `TabFrame`. Background work runs on worker threads through `brls::async` / `brls::sync`.
5. **The second console round:** the full launcher. It covers the downloads that only the real network shows (GDrive, a large 7z), the menu sounds, memory during a 7z unpack, and the exit test (§7).

### 6.3 Settings store

Launcher-only choices live in `sdmc:/ff7-recomp-nx/config/launcher.json`: menu sounds, the fps choice, aspect, the button map, catalog view state and the like. The file is launcher-owned and the builder never writes it. The engine files are written from it at Play.

### 6.3a Who owns the engine files (Zak, 2026-12-04)

The launcher behaves as upstream's does. Every Play rebuilds `game/FFNx.toml` from `game/FFNx.template.toml` (plus the launcher's settings, the enabled mods' FFNx settings and the stager's NX overrides). It also rewrites `boosters.txt`, `quickboot.txt`, `modcache.txt`, the lighting config and the launcher's keys in `env.txt`.
- Hand edits to those files don't survive a Play. Under normal use, nobody edits them by hand.
- M4a's seed-only treatment of `FFNx.toml` and `boosters.txt` (M4a-R6) was a convenience for testing, not a long-term decision.
  - The builder may keep staging them seed-only, which is harmless: the launcher overwrites them at Play.
  - `config/launcher.json` is the file whose survival across rebuilds matters.
- **Console test setups:** Claude sets a test's options by editing `config/launcher.json` over FTP (the launcher's source of truth), or through the launcher's pages. Tests that skip the launcher (`FF7NX_RELAUNCH=0`, or starting with `--play`) keep using the engine files directly.
- **No first-run import:** a fresh `launcher.json` starts from the Android launcher's defaults.

### 6.4 120 FPS on Switch 2

The game sets `nwindowSetFrameRates(60, 60, vrr)` itself (`src/nx/nx_platform.c:52`). The 120 FPS mode needs the game side to ask for 120 when FFNx's limiter is in the 120 mode. This is a small engine change in M4b, logged, with a toggle, and checked on the console in the second round.

### 6.5 Button map

Android's `ButtonMap` is a full per-button permutation. NX has only the Nintendo/Xbox swap (`FF7NX_PAD_LAYOUT` in `env.txt`).

M4b adds an engine file, `config/buttons.txt`, applied as a pure remap step just before `nx_pad_to_xinput` (`src/nx/nx_pad_map.h`) and tested on the Mac. The launcher writes it. The quick-menu combo reads the physical buttons, so a map can never lock the player out of the quick menu (a departure from Android, plan M4b-R12).

### 6.6 Upstream

Upstream was reviewed to `5e7234a` in M4a, and its "port in M4b" rows are in §2. M4b reviews upstream from `5e7234a` to its head at the time for launcher changes and ports them by hand, recording each in `docs/UPSTREAM_SYNC.md`. Engine changes in that range follow M4a's cherry-pick rules.

## 7. Exit test

From a clean SD card on Switch 2:
1. the builder's output is copied by the builder over FTP;
2. the launcher starts;
3. it refreshes the catalogs;
4. it installs a `.7z` catalog mod with a Url link, which proves the unpack path (Jessie Mod or a similar small one, picked at implementation);
5. it changes a setting the game visibly reflects (the FPS counter or the aspect);
6. Play: the game shows the mod's change and the setting;
7. Quit to launcher, where the mod is listed as installed and enabled;
8. Quit to hbmenu, which is clean.

Also in the same round:
- a GDrive-link install;
- resuming a download across a relaunch;
- a PSX or PC save import;
- HOME → Close from the launcher with a clean next boot;
- menu sounds audible.

## 8. Left to the builder

- Borealis is pinned to Zak's fork (`zakthompson/borealis`, `switch2-network`) the way Moonlight pins it; the mechanism (submodule or fetch script) is the builder's call.
- The page layouts within stock borealis components.
- The exact file names for the button map and the launcher's caches.
- How the queue worker reports progress to the UI.
- Whether a Mac desktop build of the launcher UI is cheap enough to add to the dev loop. It is welcome, because it saves console rounds, but it is not required.
- The exit-test mod's exact choice, within §7's constraints.
- How the kit carries the romfs resources: borealis XML views, i18n, catalog defaults.
