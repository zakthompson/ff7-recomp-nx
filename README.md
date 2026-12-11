# ff7-recomp-nx

This fork targets the Nintendo Switch; the Android app lives upstream (bhuiyah/ff7-recomp-android).

**ff7-recomp-nx** is a private fork of [ff7-recomp-android](https://github.com/bhuiyah/ff7-recomp-android)
that ports the FINAL FANTASY VII (1998 PC, Steam) recompilation to run as homebrew on the Nintendo
Switch 2 first, then the Switch 1.

**Status: in development, not playable yet.** The M0-M1 foundation (base-offset guest memory and a
macOS headless runner) is in progress.

- Second-screen/companion features are dropped in this fork.
- Apart from the `tools/env.sh` variables under "Building the APK", the text below is the upstream
  README: the Android build and tools it names (`build_all.sh`, `refresh_manifests.sh`, the APK)
  are removed in this fork.

---

<p align="center"><img src="docs/images/banner.png" alt="FF7Recomp: FINAL FANTASY VII, native Android recomp. The app icon, the Buster Sword planted under a burning sky as a turquoise meteor falls"></p>

# FF7Recomp

FINAL FANTASY VII (PC, the Steam release) statically recompiled to native ARM64 Android, rendered by
[FFNx](https://github.com/julianxhokaxhiu/FFNx) on Vulkan (or OpenGL ES), with a 7th Heaven-style mod launcher.
Built for the AYN Thor (dual screen), and meant to run on other Android handhelds and phones.

> **This repository and the APK contain no game code or data.** You need your own copy of FINAL
> FANTASY VII (the Steam release). The app recompiles **your** `ff7_en.exe` on your device, once;
> nothing derived from the game is ever published here.
> Not affiliated with or endorsed by Square Enix. FINAL FANTASY is a trademark of Square Enix.

![FF7Recomp on the AYN Thor: Cosmo Canyon on the top screen; the party, items, location, playtime and the touch deck on the bottom screen](docs/images/dual-screen-field.jpg)

## Made with AI

**This project was built with AI, start to finish.** I wanted a working way to play a modded
FF7 on my AYN Thor, and over a weekend I directed an AI coding agent (Anthropic's Claude, in
Claude Code) to build it. The AI wrote essentially all of the code here: the recompilation
pipeline, the Android port of FFNx, the launcher, the on-device build and these docs. My part
was deciding what to build, testing every step on the Thor, and saying what worked and what
did not. Commits are credited to Claude for that reason.

I know AI-written code is a real point of contention, so here it is up front:

- **It has not been reviewed line by line by an experienced human developer.** It works on my
  Thor: the game boots, plays and runs mods, but expect rough edges and bugs.
- **The hard parts were built by people.** FFNx, pcrecomp and nfsu2-recompiled, 7th Heaven,
  bgfx, and every mod in the catalogs are human work that this project stands on (see
  [Credits](#credits-and-licenses)). Please support those projects.
- **I am making it public to improve it,** and so people can play it. Bug reports, testing on
  other devices, reviews and fixes are all welcome, from people and from people using AI tools.

If AI-made software is not something you want to run or contribute to, that is a fair choice,
and I would rather you know before you install it.

## What you get

- The game running natively (no emulation, no Wine/FEX), at 30, 60 or 120 FPS, or 60 FPS with
  battles at 30 for devices that slow down in battle.
- A launcher: import your game files, browse and install mods from the 7th Heaven catalogs
  (.iro, .zip, .7z), set mod order and options, settings, save states, achievements. It plays
  FF7's own menu sounds (or your mods' versions of them).
- 16:9 widescreen, controller support (A confirms, B cancels), save states.
- Keyboard support: arrow keys or number pad move; Enter, Space or Z confirm; Backspace or X
  cancel; Tab or C open the menu; V is Square; Q/Page Up and E/Page Down are L1/R1; 1/Home
  and 3/End are L2/R2; Esc or P is Start; Shift or Insert is Select.
- English, French, German or Spanish (**Settings** → **Language**), from the languages
  your Steam copy includes. Mods that replace text stay in their own language (most are English).
- On-screen touch controls for devices with one screen and no controller (D-pad, A/B/X/Y,
  L1/L2/R1/R2, Start/Select); they hide when a controller is used. **Settings** → **On-screen
  controls**: Automatic, Always or Off, their size and place, and which buttons are shown.
- On screens wider than 16:9 (most phones), **Settings** → **Display** → **16:9, stretched to fill** removes the
  black bars at the sides.
- **Everything stretched to fill** (**Settings** → **Display**) stretches the whole 4:3 picture to the screen,
  fields and movies too.
- Frame generation (**Settings** → **Frame generation**): up to 60 frames a second shown while the game
  keeps its own speed, with your own copy of Lossless Scaling (not included). Off by default; it adds
  some delay.
- Button swaps (**Settings** → **Controller**): any controller or keyboard button can work as any other.
- A CRT filter (**Settings** → **Display**): scanlines and a phosphor mask, like an old TV.
- Renderer (**Settings** → **Display**): Vulkan (default) or OpenGL ES, for GPUs whose Vulkan driver
  has trouble with the game.
- Portrait on phones (**Settings** → **Screen**): the game at the top; below it the party, location,
  enemy HP and a touch deck (menu, save/load state, speed), then the on-screen controls.
- One screen held sideways: a button over the game (**Settings** → **Screen** → **Button for the panels**)
  opens the panels described next and closes them again; drag it to move it.
- On the AYN Thor's bottom screen: party status, location, enemy HP in battle, a touch deck
  (menu, save/load state, speed, random battles, battle enhancement); it dims during cutscenes.
  On the world map it shows the map with where the party is, drawn from your own game files.
  **Settings** → **Screen** → **Use the second screen** off leaves the bottom screen to other apps
  (a guide, a browser).
- The book at the bottom screen's top right opens [Pixel Guide](https://pixelguide.app) there,
  over the panels, while the controller keeps playing the game; closing it brings the panels back.
  It reopens where you left it (keep your FF7 guide open in it). Without Pixel Guide, the book
  downloads it from its GitHub releases and Android asks you to confirm the install.
- Game boosters as in the console re-releases (speed, no random battles, battle enhancement).
- Steam achievements on your own Steam account (see [Steam achievements](#steam-achievements)),
  and a local achievement set (RetroAchievements format; offline only).

## Screenshots

On the AYN Thor, with mods from the 7th Heaven catalogs (Tsunamods' Finishing Touch, Enhanced Stock UI and others) and a tester's mid-game save.

| | |
|---|---|
| ![Cosmo Canyon on the top screen; the party, location, playtime, the Pixel Guide book and the touch deck on the bottom screen](docs/images/dual-screen-field.jpg) | ![A battle at 118 FPS with the widescreen battle layout; enemy HP and the touch deck on the bottom screen](docs/images/dual-screen-battle.jpg) |
| **Dual screen: field** | **Dual screen: battle** |
| ![The world map near Wutai on the top screen; the whole world map with the party's position on the bottom screen](docs/images/dual-screen-world-map.jpg) | ![Cosmo Canyon with the CRT filter: scanlines and a phosphor mask](docs/images/crt-filter.jpg) |
| **Dual screen: world map, with where you are** | **CRT filter** |
| ![Get mods: the 7th Heaven catalogs by category, with search](docs/images/launcher-get-mods.jpg) | ![Mods: enable, order, options; the options one mod sets for another are shown](docs/images/launcher-mods.jpg) |
| **Get mods** | **Your mods** |
| ![Building the game on the device from your own copy of FF7](docs/images/launcher-build.jpg) | ![Settings: aspect ratio, frame-rate counter, renderer (Vulkan or OpenGL ES)](docs/images/launcher-settings.jpg) |
| **First run: building the game on the device** | **Settings** |

## Playing

**Recommended device:** 8 GB of RAM or more, with other apps (browser tabs too) closed while you
play. Heavy mod sets need the most memory, above all on Vulkan. On Mali GPUs (most MediaTek and
Exynos phones), **OpenGL ES** (**Settings** → **Renderer**) is usually the steadier choice. Rare
crashes when a battle or scene starts for the first time are most often the phone running low on
memory while the graphics driver prepares that scene's shaders; once a scene has been seen, they
are kept on the device and loaded from there.

1. Download the APK from [Releases](../../releases/latest) and install it (allow installing
   from your browser or file manager when Android asks).
2. Open FF7Recomp → **Game files** → **Download from Steam…**. Sign in once by scanning a QR code
   with the Steam app on your phone (you never type your Steam password into FF7Recomp); the
   launcher downloads the game files your Steam account owns (about 3.3 GB) straight from Steam
   and checks each one. If the download stops, press the button again: it goes on where it was.

   Or, if you already have the game's install folder on the device (`FINAL FANTASY VII Steam
   Edition`, the one with `ff7` inside: internal storage, an SD card or a USB drive), use
   **Find my FF7 folder…** and pick it.
3. The launcher builds the game for your device: it translates your
   `ff7_en.exe` to C, compiles it with the clang it carries and links it with the engine (FFNx,
   the renderer, the runtime). This happens once; on an AYN Thor it takes about 8 minutes and
   carries on in the background (a notification shows the progress). **Quiet build** halves the
   speed to keep the fan low.
4. Press **Play**.

**Repair from Steam** (Game files) checks every game file against Steam's copy and downloads only
the missing or damaged ones.

No patch or older version is needed: FINAL FANTASY VII as Steam installs it today has everything
FF7Recomp uses. Pick its main folder (not `ff7/workingdir`); the launcher checks the game files
when you import and tells you if the folder is not the right one. Patched game files are not
supported.

**Own the 2013 version?** FF7Recomp is built from the new version, and Steam gives it free to
everyone who owns the 2013 one. In your Steam library you'll find both **FINAL FANTASY VII** (the
new one) and **FINAL FANTASY VII – 2013 Edition**: install the first one and pick its folder. The
2013 Edition's folder (the one with `FF7_Launcher.exe`) won't import. The same goes for Android
Steam apps such as DroidDeck or GameNative: download **FINAL FANTASY VII**, not the 2013 Edition.
Your 2013 save files can still come along (see below).

**FF7 from GOG?** Pick the game's main folder: the launcher searches it for the game files and
checks them, so the same release from another store should work if its files are the same. This
is untested; if it says the files are not the ones it needs, please report the names and numbers
it shows.

**Short on space?** With an SD card in the device, **Settings** → **Storage** moves your game
files, mods, saves and save states to it (and back). The built game itself stays in internal
storage, as Android runs no code from SD cards.

**FF7 downloaded with GameNative?** GameNative keeps games in its private internal storage by
default, which other apps cannot read. Turn on GameNative's external storage (SD card) option and
pick `GameNative/Steam/steamapps/common/FINAL FANTASY VII` on the card, or copy the folder from a PC.

### Bringing your saves

**Save states** → **Import saves (PC or PlayStation)…** takes:

- **PC save files** (`save00.ff7`…`save09.ff7`) from the current Steam release (it keeps them in
  `%LOCALAPPDATA%\FINAL FANTASY VII Steam Edition\<SteamID>`; Steam Cloud saves can also bring them
  across, see below), the 2013 Steam release (`Documents\Square Enix\FINAL FANTASY VII Steam\user_…`),
  the original PC release or a 7th Heaven install.
- **PlayStation memory cards**: DuckStation (`.mcd`), ePSXe (`.mcr`), RetroArch (`.srm`), DexDrive
  (`.gme`) or PSP (`.vmp`). DuckStation keeps its cards in
  `Android/data/com.github.stenzek.duckstation/files/memcards`.

Copy the file somewhere you can pick it, such as Download, first. The saves go into a new save file
(Save 2, Save 3… under **Continue**), so none of yours are overwritten.

## Building the APK

The APK is built on **Windows** (Git Bash) and needs no game files.

### 1. Install the tools

| Tool | Notes |
|---|---|
| [Git for Windows](https://git-scm.com/download/win) | provides Git Bash |
| [Python 3](https://www.python.org/downloads/) | |
| [Android Studio](https://developer.android.com/studio) or the command-line SDK | SDK Manager → SDK Tools: **NDK (Side by side) 28.2.13676358**, **CMake 3.30.5**, Android SDK Platform-Tools |
| JDK 17 | Android Studio's bundled JBR works, or [Microsoft OpenJDK 17](https://learn.microsoft.com/java/openjdk/download) |
| [LLVM for Windows](https://github.com/llvm/llvm-project/releases) | clang for build-time host tools |
| [Visual Studio 2022 Build Tools](https://visualstudio.microsoft.com/downloads/) | "Desktop development with C++" (bgfx's shader compiler, LLVM's tablegen) |

`tools/env.sh` finds these in their standard install locations. If yours are elsewhere, set
`LLVM_DIR` or `MSBUILD`.

### 2. Build

In Git Bash:

```bash
git clone <this repository> FF7Recomp
cd FF7Recomp
bash tools/build_all.sh
```

`build_all.sh` runs every step in order: the pinned toolkits (pcrecomp, FFNx, bgfx) and their
patches, the libraries, FFmpeg, shaders, the on-device build kit (clang and lld built for Android,
about 40 minutes the first time; Python for Android; the lifter; the engine's prebuilt archives)
and the APK. If a step fails, fix the cause and run it again; finished steps are skipped.

The APK ends up in `android/app/build/outputs/apk/debug/app-debug.apk`.

`config/catalog.json.gz` (the function boundaries of the game's exe: addresses only) and
`config/ffnx_manifests/` (FFNx's patch sites) come from the game's exe and are made on a PC that
has it, with `tools/run_lift.py catalog` and `tools/refresh_manifests.sh`.

## Mods

**Get mods** lists the Qhimm and Sega 7th Heaven catalogs. Install, then enable and order them
under **Mods** (higher in the list wins). **Auto-sort** orders them as 7th Heaven's Auto-sort
does: by category, then by each mod's own load-order rules (for example Finishing Touch above
Enhanced Stock UI). Those rules, and the option values one mod sets for another for compatibility,
also apply in game whatever the list order, as 7th Heaven applies them at launch. Large mods download and unpack on the device; you
can keep using the launcher meanwhile. You can also add your own `.iro` files or mod folders.

**Frame rate: Settings decides.** Choose it under **Settings > Frame rate** (30 FPS battles, 60 FPS,
60 FPS with battles at 30, or 120 FPS). Frame-rate mods such as **60/30 FPS Gameplay** or **60 FPS
Animations for ChaOS** can stay on, but you don't need them: the game adds the in-between animation
frames itself at every frame rate. Their own copies of those frames are left out (otherwise every
motion would play at half speed), and a frame-rate choice in a mod's options follows your Settings.

## Steam achievements and cloud saves

**Achievements** → **Sign in with the Steam app…** shows a QR code: scan it in the Steam mobile
app (Steam Guard → Scan a QR code) and approve. You never type your Steam password into
FF7Recomp; it keeps only Steam's sign-in token, in its private storage. **Sign out** removes it.

FFNx's own achievement code decides when one is earned, exactly as it does on PC; FF7Recomp
sends it to your Steam account (the FINAL FANTASY VII you own on Steam: the current release or
the 2013 one, each with its own list). Unlocks show in game and as a notification, and are sent
at once when online, or the next time you are. While it talks to Steam, your Steam profile may
briefly show you playing FINAL FANTASY VII.

**Sync my saves with Steam Cloud** (Achievements → Steam Cloud saves, off until you turn it on)
puts your save files (`save00.ff7`…`save09.ff7`) in FINAL FANTASY VII's Steam Cloud before and
after you play, so you pick up where you left off on another device signed in to the same Steam
account:

- **With the PC game too** (the default): Save 1 to Save 10 are the same files as the PC version's
  (FINAL FANTASY VII on Steam, which keeps them in `%LOCALAPPDATA%\FINAL FANTASY VII Steam Edition\<SteamID>`).
  The current PC release writes the same save files as the game FF7Recomp is built from, so they
  go across unchanged. The PC picks them up the next time FINAL FANTASY VII starts there, and its
  own saves reach Steam Cloud when the game (and its launcher) is closed.
- **Android devices only**: the saves go to their own `FF7Recomp` folder in Steam Cloud, and the
  PC game's saves are left alone.

A save changed on one side only goes to the other; changed on both (or different on both sides the
first time), the newer one is kept. Any save about to be replaced is first copied to
`Android/data/com.ff7recomp/files/steam/cloud-backup`.

## Reporting problems

Please open an issue with your device, Android version, the mods you have enabled, and what
happened. Logs are in `Android/data/com.ff7recomp/files/`: `ff7.log`, `build.log` (the first-run
build) and `game/FFNx.log`.

## Known limitations

- Only FINAL FANTASY VII as sold on Steam today is supported, unpatched. It plays in English,
  French, German or Spanish; the Japanese edition is not supported yet.
- Movies decode on the CPU (no hardware decoding yet): upscaled 30 FPS movie mods work on the
  Thor but run warmer.
- The 120 FPS mode is experimental. It runs fields at 120; the world map and battles stay at 60.
- RetroAchievements: offline only, until the port is approved by RetroAchievements.
- Steam achievements: tested with "First Blood" on the current release; the others use FFNx's
  triggers unchanged but have not each been played through here. Steam playtime is not synced.
- Steam Cloud saves with the PC game were tested with the current PC release (a save made on each
  side loaded on the other). Saves from the 2013 Edition can be brought in with Import saves.

## Credits and licenses

FF7Recomp is GPL-3.0 (it links FFNx). It builds on:
[pcrecomp](https://github.com/sp00nznet/pcrecomp) (MIT),
[nfsu2-recompiled](https://github.com/codepdbh/nfsu2-recompiled) (MIT; Android host),
[FFNx](https://github.com/julianxhokaxhiu/FFNx) (GPL-3.0),
[bgfx/bx/bimg](https://github.com/bkaradzic/bgfx) (BSD-2), [SPIRV-Cross](https://github.com/KhronosGroup/SPIRV-Cross) (Apache-2.0),
[7th Heaven](https://github.com/tsunamods-codes/7th-Heaven) (MS-PL; mod formats),
[rcheevos](https://github.com/RetroAchievements/rcheevos) (MIT),
[lsfg-vk-android](https://github.com/FrankBarretta/lsfg-vk-android) and [volk](https://github.com/zeux/volk) (MIT; frame generation),
the [LZMA SDK](https://www.7-zip.org/sdk.html) (public domain),
[Moonlight-Switch](https://github.com/XITRIX/Moonlight-Switch) (GPL-3.0; the Switch launcher's on-screen keyboard is adapted from its keyboard view),
[FFmpeg](https://ffmpeg.org/) (LGPL).
The APK also carries, for the on-device build: [LLVM/clang and lld](https://llvm.org/) (Apache-2.0
with LLVM exceptions), [Python for Android](https://www.python.org/downloads/android/) (PSF),
[Capstone](https://www.capstone-engine.org/) (BSD-3) and [pefile](https://github.com/erocarrera/pefile) (MIT).
For Steam achievements, downloads and cloud saves: [JavaSteam](https://github.com/Longi94/JavaSteam) (MIT)
with its libraries (protobuf, BSD-3; OkHttp, Ktor, Kotlin and kotlinx.coroutines, Apache-2.0;
Commons Lang, Apache-2.0; [Bouncy Castle](https://www.bouncycastle.org/), MIT;
[XZ for Java](https://tukaani.org/xz/java.html), public domain;
[zstd-jni](https://github.com/luben/zstd-jni), BSD-2) and
[ZXing](https://github.com/zxing/zxing) (Apache-2.0) for the QR code.
