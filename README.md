# ff7-recomp-nx

![FINAL FANTASY VII running in battle on a Nintendo Switch 2](docs/images/switch2-battle.jpg)

[![Support me on Ko-fi](https://ko-fi.com/img/githubbutton_sm.svg)](https://ko-fi.com/zakthompson)

A fork of [bhuiyah's excellent ff7-recomp-android](https://github.com/bhuiyah/ff7-recomp-android) targeting Switch 1 and Switch 2.

FINAL FANTASY VII (the PC release sold on Steam) recompiled to run natively on the Nintendo Switch (original, Lite or OLED)
and the Nintendo Switch 2, as homebrew.

This isn't an emulator. A builder on your PC turns your own copy of the game into an app for your console. A launcher in
the same app lets you install mods from the 7th Heaven catalogs, change settings and manage save states.

> **This repository and its releases contain no game code or data.** You need your own, legally obtained copy of
> FINAL FANTASY VII from Steam. The builder turns **your** copy into the files for your console, on your PC. Nothing
> made from the game is ever published here.
>
> **Not affiliated with or endorsed by Square Enix or Nintendo.** FINAL FANTASY is a registered trademark of Square
> Enix. Nintendo Switch is a trademark of Nintendo.

## What you need

- **FINAL FANTASY VII from Steam**: the current release, not the older "2013 Edition".
- **A Switch 1 or Switch 2 that runs homebrew.**
- **A PC** to run the builder:

  | PC | Package | Status |
  |---|---|---|
  | Windows 10 or 11 (x64) | `ff7-recomp-nx-<version>-windows-x64.zip` | tested |
  | macOS 14 or later (Apple silicon) | `ff7-recomp-nx-<version>-macos-arm64.zip` | tested |
  | Linux x64 (Ubuntu 22.04 or newer) | `ff7-recomp-nx-<version>-linux-x64.zip` | **untested** |

- **Space on the SD card:** about 3 GB for the game, plus your mods. On Switch 1, leave extra
  room: mods with compressed files are unpacked, and that can take up more space than the mods themselves.
- **Space on your PC:** several GB.

There's nothing else to install.

## Install

1. Download the package for your PC from the [Releases page](https://github.com/zakthompson/ff7-recomp-nx/releases) and
   unzip it. Unzip it first: don't start anything from inside the zip.
2. Open `ff7-recomp-nx`:
   - **Windows:** double-click `ff7-recomp-nx.exe`. If you see "Windows protected your PC", choose More info, then Run
     anyway.
   - **macOS:** double-click the app. If macOS asks to let it use your local network or a removable drive, choose Allow.
   - **Linux:** double-click `ff7-recomp-nx`, or run `./ff7-recomp-nx` in a terminal from the unzipped folder.
3. Fill in the window:
   - **Your game:** it is usually found in Steam. If not, press **Browse…**.
   - **Console:** Switch or Switch 2.
   - **Send to:** **SD card** (press **Browse…** and choose the card), or **Wi-Fi (FTP)** (type the address that an FTP
     app on your console, such as ftpd, shows).
   - **Languages:** English is always included.
4. Press **Build**. The first build takes about 20 minutes, or longer on a slower PC. Later ones take a few minutes.

<img src="docs/images/builder.png" alt="The builder's window, filled in" width="600">

The builder can also be run from the command line, for scripts: see [docs/BUILDER.md](docs/BUILDER.md).

### Play

Open the homebrew menu by **holding R while you start a game** (not from the album), choose ff7-recomp-nx, and press Play.

### Updating

Download the new version, open it and press **Build**: your choices are remembered. Your saves, mods and settings stay.
The builder tells you when a new version is out.

**Save states don't carry over to a new version,** so save in the game before you update.

## Mods

Install mods from **Get mods**, then turn them on, order them and set their options in **Mods**.

**On Switch 1, mods with compressed files are unpacked once before you play.** This avoids stutter from loading them
during the game. The first time can take an hour or more with large mods, so keep the console charging. After that, only
new or changed ones are unpacked. You can press B to skip it: the game starts, and the rest is unpacked as you play or
the next time you press Play. Other mods need no unpacking.

## Switch 1

The game runs at up to 60 FPS on Switch 1, with a number of optimizations to keep it smooth even with large mods. Some
things differ from Switch 2:

- There is no 120 FPS mode.
- With Advanced lighting on, shadows are softer and some modded models look a little plainer.
- With many heavy mods on at once, the frame rate can dip in battles, and loading a battle or a new area can take a few
  seconds longer.

## Controls

A confirms and B cancels, as in the official Switch release. You can change the buttons in Settings > Controller.

| Buttons | What they do |
|---|---|
| Hold −, press + | Quick menu: save states, game speed, boosters, quit |
| − and L | Save a state |
| − and R | Load a state |
| − and Left / Right | Choose another save-state slot |
| L3, then R or L | Speed the game up or slow it down (only while L3 has no hotkey) |
| L3 or R3 | A hotkey of your choice (Settings > Hotkeys) |

**Auto battle** (quick menu): the party attacks by itself and uses its Limits. Your own buttons always come first, and it is off again at every start. Keep an eye on your HP: it does not heal.

The quick menu's Speed line and the Speed hotkey can also switch 3x on and off (Settings > Game boosters > Speed button).

**Hotkeys** (Settings > Hotkeys): press the left or right stick for one thing of your choice: speed, slow motion, random battles, battle enhancement, auto battle, or saving or loading a state. A stick with a hotkey does nothing else in the game when you press it. Loading asks first: press twice.

## Known issues

- **The game sometimes doesn't start after you press HOME in the launcher.** Start it again and it works.
- **The game can crash in its first few seconds.** This is rare. Start it again.
- **120 FPS mode (Switch 2)** is experimental, and battles stay at 60 FPS.
- **Movies stutter** at 2x and 3x speed.
- **Save states** only load in the version and language they were made in.
- **Docking with the quick menu open** turns the picture behind it black until you close the menu.
- **Mods over 4 GB** may look like folders when you open the SD card on a PC. Leave them as they are.
- **Online achievements** aren't supported yet.

## Roadmap

1. ~~Switch 1 support~~ (done)
2. ~~A setup GUI~~ (done)

## Reporting a problem

Please [open an issue](https://github.com/zakthompson/ff7-recomp-nx/issues/new?template=bug_report.yml). Say which
console you have, what happened and which mods you use, and attach the `/ff7-recomp-nx/logs` folder from your SD card. If
the build failed, attach `builder.log` instead (or `window.log`, if that is the one you find): if the builder shows
**Open the log's folder**, press it; else see
[where the builder keeps its files](docs/BUILDER.md#where-the-builder-keeps-its-files).

If the game crashes, turn on Debug mode first (Settings > Troubleshooting), and play until it happens again.

Please don't attach game files.

## Building from source

See [docs/DEVELOPMENT.md](docs/DEVELOPMENT.md) and [CONTRIBUTING.md](CONTRIBUTING.md).

## AI-assisted development

The maintainer is a software engineer by trade, but ff7-recomp-nx was created with extensive use of agentic AI: AI
coding agents wrote much of its code, tests and documentation, working under the maintainer's direction. Each release
candidate is checked on both consoles before it is released.

## Credits and licences

ff7-recomp-nx is free software under the GNU General Public License, version 3 (`LICENSE`). It stands on:

- [ff7-recomp-android](https://github.com/bhuiyah/ff7-recomp-android), the upstream recompilation this port is forked
  from: the recompiled engine, the FFNx port, the launcher's design and the mod support;
- [FFNx](https://github.com/julianxhokaxhiu/FFNx) (GPL-3.0): the renderer, audio and modding layer;
- [pcrecomp](https://github.com/sp00nznet/pcrecomp) (MIT): the lifter and its runtime;
- [borealis](https://github.com/natinusala/borealis) (Apache-2.0): the launcher's UI, at the commit
  [Moonlight-Switch](https://github.com/XITRIX/Moonlight-Switch) runs;
- Moonlight-Switch's keyboard (GPL-3.0), which the launcher's on-screen keyboard is adapted from;
- [7th Heaven](https://github.com/tsunamods-codes/7th-Heaven) (MS-PL): its mod formats and catalogs;
- LLVM (clang and lld), Python, Qt with PySide6 (LGPL-3.0), capstone and pefile in the builder, and the libraries the
  engine links.

`THIRD-PARTY-NOTICES.md` in each package (and in `tools/release/`) lists every bundled component with its licence,
version and source, and each package carries every licence text.
