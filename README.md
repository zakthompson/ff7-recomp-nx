# ff7-recomp-nx

![FINAL FANTASY VII running in battle on a Nintendo Switch 2](docs/images/switch2-battle.jpg)

[![Support me on Ko-fi](https://ko-fi.com/img/githubbutton_sm.svg)](https://ko-fi.com/zakthompson)

A fork of [bhuiyah's excellent ff7-recomp-android](https://github.com/bhuiyah/ff7-recomp-android) targeting Switch 1 and Switch 2.

FINAL FANTASY VII (the PC release sold on Steam) recompiled to run natively on the Nintendo Switch (original, Lite or OLED) and the Nintendo Switch 2, as homebrew.

This is a static recompilation, not an emulator: the game's 32-bit x86 code is translated to C and compiled for the
console's ARM64 CPU, on your own PC, from your own copy of the game. The graphics go through
[FFNx](https://github.com/julianxhokaxhiu/FFNx) on Vulkan (Switch 2) or OpenGL ES (Switch 1). A launcher in the same app installs mods from the
7th Heaven catalogs, changes settings and manages save states before you play.

> **This repository and its releases contain no game code or data.** You need your own, legally obtained copy of
> FINAL FANTASY VII from Steam. The builder turns **your** copy into the files for your console, on your PC. Nothing
> made from the game is ever published here.
>
> **Not affiliated with or endorsed by Square Enix or Nintendo.** FINAL FANTASY is a registered trademark of Square
> Enix. Nintendo Switch is a trademark of Nintendo.

## What you need

- **FINAL FANTASY VII from Steam**, installed (or its folder copied) on your PC. The builder accepts the current Steam
  release's 1.02 `ff7_en` exe only. The older "2013 Edition" is refused, with a message saying so.
- **A Nintendo Switch or a Nintendo Switch 2 that runs homebrew**, with the homebrew menu (hbmenu). On a Switch 1 (any
  model that runs homebrew with hbmenu), hbmenu must be started in title takeover (see "Play"). Each package carries
  the files for both consoles, and the builder asks which one you are building for.
- **A PC** to run the builder:

  | PC | Package | Status |
  |---|---|---|
  | Windows 10 or 11, x64 | `ff7-recomp-nx-<version>-windows-x64.zip` | tested |
  | macOS 14 or later on Apple silicon | `ff7-recomp-nx-<version>-macos-arm64.zip` | tested |
  | Linux x64 (glibc 2.35 or later, as in Ubuntu 22.04) | `ff7-recomp-nx-<version>-linux-x64.zip` | **untested** |

  The Linux package passes the same automatic self-test as the others, but nobody has built the game with it yet.
  Intel Macs are not supported.
- **Free space:** about 3 GB on the SD card for the game, plus your mods; on a Switch 1 also room for the mods' unpacked
  files, which can be more than the mods themselves (see "Mods on Switch 1: the first Play"). On the PC, several GB for
  the builder's work (see "The first build").
- To send the files over Wi-Fi instead of moving the SD card: an FTP server app on the console, such as ftpd.

Nothing else: the package carries its own Python, compiler (LLVM's clang and lld) and engine kit. There is no
devkitPro, Python or anything else to install.

## Install

1. **Download** the package for your PC from the
   [Releases page](https://github.com/zakthompson/ff7-recomp-nx/releases). `SHA256SUMS.txt` beside it lists each
   file's checksum.
2. **Unzip it** anywhere you like. On Windows, right-click it, then Extract All; don't run it from inside the zip.
3. **macOS only:** the builder and its compiler are signed and notarized by Apple, so there's nothing to clear before
   the first start (step 5 says how to start it). The first start can take a few seconds while macOS checks it online
   (so be online the first time). If macOS still refuses it (it says "Python.framework" or another file "is damaged",
   say), press **Cancel**, not Move to Trash: the download is fine. Clear the quarantine on the unzipped folder once,
   in Terminal, then start the builder again:

   ```
   xattr -dr com.apple.quarantine <folder>
   ```

   where `<folder>` is the unzipped `ff7-recomp-nx-<version>-macos-arm64` folder. You can type
   `xattr -dr com.apple.quarantine ` and then drag the folder into the Terminal window.
4. **Windows only:** Windows may say "Windows protected your PC" for a downloaded app. Choose More info, then Run
   anyway.
5. **Start the builder:**
   - Windows: double-click `ff7nx-builder.exe` (it opens a console window), or run it from a terminal.
   - macOS: in Terminal, type `cd ` (with the space), drag the unzipped folder into the window and press Return, then
     run `./ff7nx-builder`. Double-clicking `ff7nx-builder` works too (it opens in Terminal), but the first time macOS
     says it "could not verify" it: choose Done, then System Settings → Privacy & Security → Open Anyway. macOS only
     asks this for a double-click; a start from Terminal is checked as notarized and needs no approval.
   - Linux: run `./ff7nx-builder` in a terminal from the folder.

### The guided start

Started with no options (a double-click, or no arguments in a terminal), the builder asks four questions:

1. **The console:** Switch 1 or Switch 2. The builder remembers the last answer.
2. **The game.** It looks for FINAL FANTASY VII in Steam's libraries and shows what it found. Press Enter to use it
   (or type its number when there are several), or paste another folder. If it finds nothing, it says how to find the
   folder in Steam (right-click the game, then Manage > Browse local files). A pasted folder may have quotes around
   it.
3. **Where the files go:**
   - `1`: a folder, such as your SD card's root, with the card in your PC's reader. On Windows, type its drive (such
     as `E:\`); on macOS, drag the card from Finder's sidebar into the window.
   - `2`: straight to the console over Wi-Fi. Start the FTP server app on the console first, then type the address
     it shows, such as `<console-ip>:5000`.
4. **The game languages:** press Enter for English, or type the ones you want, with commas (such as `en,fr`). The
   choices are `en` (English), `fr` (French), `de` (German) and `es` (Spanish).

It then shows the command it runs (`Starting: ...`), builds, and ends with what to do next:

- "All done. If that folder is your SD card, eject it safely, put it in your console and start ff7-recomp-nx from the
  homebrew menu." (over FTP: "All done. On your console, start ff7-recomp-nx from the
  homebrew menu."; the builder says Switch 1 or Switch 2);
- or "The build stopped: the lines above say why. Fix that, then start the builder again: your answers are kept.",
  with where the whole log is.

On Windows, the window then waits for Enter before it closes. Ctrl-C stops a build ("Stopped."). While the files go to
the card, a line every few seconds says how many have gone so far; `builder.log` lists every file.

The answers are saved, so the next run first shows them and asks "Use the same settings as last time?" (Enter: yes).
If the game folder or the SD card's folder is no longer there, it asks for that one again.

The builder keeps its work and your answers in a folder of its own, outside the package:

| PC | The builder's folder |
|---|---|
| Windows | `%LOCALAPPDATA%\ff7-recomp-nx` |
| macOS | `~/Library/Application Support/ff7-recomp-nx` |
| Linux | `$XDG_DATA_HOME/ff7-recomp-nx`, else `~/.local/share/ff7-recomp-nx` |

There, `out/` (for a Switch 1 `out-switch1/`) holds the files for the SD card and `builder.log`, `work/` (for a Switch 1
`work-switch1/`) holds the caches, and `last.json` your answers.

### The first build

The first build lifts the game's code to C (about 7 minutes) and compiles it (about 13 minutes on a recent Mac), so
expect about 20 minutes, longer on a slower PC. It needs several GB free in the builder's folder: the caches, plus the
game files laid out for the card (about 3 GB; copies, or links to your game folder where the disk allows them). Later
builds reuse that work and take a few minutes.

What goes on the card:

- `/switch/ff7-recomp-nx/ff7-recomp-nx.nro`, the app the homebrew menu lists;
- `/ff7-recomp-nx/`: the game files, the settings, mods, save states and logs.

The settings files the launcher edits (`FFNx.toml`, `boosters.txt`, the lighting config) are only
written where the card has none, so a rebuild never overwrites your settings. FTP and the SD copy send only the files
that changed since last time.

### Play

On either console, open the homebrew menu **in title takeover** (hold R while you start a game) and choose ff7-recomp-nx.
The launcher opens: press Play. Started from the album (applet mode), it stops with a message instead, because that
mode leaves too little memory for the game.

### Mods on Switch 1: the first Play

On a Switch 1, Play first unpacks the files of the mods you have turned on, so that the game doesn't have to stop for them
later. You see "Unpacking mods" with how much is done and how long is left.

- **It can take long,** with big voice and texture packs an hour or more. In our tests 370 MB took 3 to 4 minutes, and six
  large mods (21 GB unpacked) 54 minutes. The console doesn't fall asleep while it works; keep it charging. It happens
  once: after that, Play unpacks only what is new, when you add or update mods or change their options.
- **It needs room.** The unpacked files stay on the SD card beside the mods. The last 1 GB of the card is left free. What
  doesn't fit is unpacked while you play, as it is needed, with short stops.
- **You can skip it.** Press B: the game starts and unpacks the rest when it first needs it. The next Play carries on where
  it stopped.
- **The setting** is Settings > Mod cache > Prepare mods before playing: "Everything that fits" on Switch 1, or a smaller
  amount, or Off. "Clear the mod cache" there gives the room back (the next Play then unpacks again, unless it is Off).

On a Switch 2 this is off: files are unpacked when the game first needs them. You can turn it on there too.

### Updating

Download the new package and unzip it (the old folder can go). Run it and answer yes to "Use the same settings as last
time?". It reuses the work it can, rebuilds the rest and sends only what changed. Your FF7 saves, mods and settings
on the card stay.

**Save states don't carry across versions.** A state is tied to the exact build that made it, so after an update the
new build refuses the old ones. Your FF7 saves are not affected: save in the game before you update.

### The command line

The same app takes options, for scripts and for anyone who prefers them (`--help` lists them all). The usual ones:

For a Switch 1:

```
ff7nx-builder --console switch1 --ff7 "<FF7 folder>" --out out-switch1 --sd <SD card root>
ff7nx-builder --console switch1 --ff7 "<FF7 folder>" --out out-switch1 --ftp <console-ip>:5000
```

For a Switch 2:

```
ff7nx-builder --console switch2 --ff7 "<FF7 folder>" --out out-switch2 --sd <SD card root>
ff7nx-builder --console switch2 --ff7 "<FF7 folder>" --out out-switch2 --ftp <console-ip>:5000
```

To send a finished build again, and to check the PC:

```
ff7nx-builder --push-only --out <the --out folder> --ftp <console-ip>:5000
ff7nx-builder --self-test --console switch1
```

- `--console switch1` or `--console switch2`: the console the files are for. **Without it the builder makes the Switch 2
  files,** and says so in its first and last lines; they are of no use on a Switch 1.
- `--ff7 DIR`: your FINAL FANTASY VII folder. `--kit` defaults to the package's own kit for the console.
- `--out DIR` (default `./ff7nx-out`): where the card's files are laid out. `--work DIR` (default `<out>/.work`): the
  caches; a successful build removes the old unpacked kits and object folders in it. Use the same `--out` each time,
  so later builds reuse the work, and **a folder of its own for each console**: a build for the other console in the
  same folder deletes most of the first one's work, and that build starts over the next time.
- `--sd DIR`: copy the result to a folder laid out as the SD card's root. `--ftp HOST:PORT`: push it to the console's
  FTP server. Both can be given. With neither, copy `out/sd` and `out/sd-seed` to the card's root yourself (the
  `sd-seed` files only where the card has none).
- `--languages en,fr,de,es` (default: all four), `--jobs N` (parallel compiles; default `$FF7NX_JOBS`, else 3),
  `--reseed` (overwrite the card's settings files with fresh ones), `--copy` (copy the game files, never link them).
- `--push-only`: send an `--out` folder that a finished build staged, without building (to retry a failed push). It
  refuses a folder that was never fully staged, and then sends nothing.
- `--self-test`: checks that this PC can build, with no FF7 folder needed: the lifter's Python packages, clang
  compiling a sample, ld.lld linking it, the NRO writer, the kit, and the builder running a lift script itself. It
  prints PASS or FAIL for each of its six checks and writes only to a temporary folder.
- `--version`: the builder's version.

Exit codes: 0 done; 1 a build step failed (or a self-test check did); 2 the FF7 folder was refused; 3 the kit or the
compiler was refused; 64 a usage error; 130 the build was stopped with Ctrl-C ("Stopped."). Every step logs a
`[builder] <step>: ...` line, kept in `<out>/builder.log` too.

## Controls

**In the launcher:** the D-pad or the left stick moves, A chooses, B goes back, and the touch screen works too. Plus
quits to the homebrew menu. Text (names, searches) is typed on the launcher's own keyboard.

**In the game,** A confirms and B cancels by default (Nintendo positions), as in the official Switch release.
Settings > Controller has the Xbox positions, a full button remap, the analog stick, always run and rumble.

| Buttons | What they do |
|---|---|
| Hold −, press + | The quick menu (below) |
| − and L | Save a state to the current slot |
| − and R | Load the current slot's state |
| − and Left / Right | Choose another save-state slot |
| L3 (press the left stick), then R or L | Step the game speed up or down (FFNx's shortcut mode) |

The quick menu pauses the game. It has Save state and Load state (with a slot picker), the game speed, random battles
on or off, battle enhancement on or off, the game's own menu, Quit to launcher and Quit to hbmenu.

## The launcher

- **Home:** Play; Continue (skips the credits and loads the first save); how the game starts (normally, straight into
  a new game, continue, or resume the current save-state slot); the version; the downloads' progress.
- **Game files:** whether every game file is on the card, and the game's language.
- **Get mods:** browse, search and install mods from the 7th Heaven catalogs (`.iro`, `.zip`, `.7z`), with previews.
  Downloads carry on after a restart.
- **Mods:** turn mods on and off, set their order and options, see their conflicts, remove them, and trim large `.iro`
  mods (leave out the parts you don't use, to save room). Removing or trimming a mod also deletes its unpacked files. That
  can take a few minutes for a big one; stop it with "Finish later" (or Cancel after a trim), and the next Play deletes the
  rest.
- **Save states:** ten save-state slots ("Play from here" starts the game at that moment), your FF7 save files, and
  saves imported from the PC or PlayStation versions.
- **Settings:** the language (English, French, German or Spanish, from the languages you built); the frame rate (the
  original, 60 FPS, or 120 FPS, experimental); game boosters (speed, no random battles, battle enhancement, save
  anywhere, more gil, EXP and AP); the display (4:3, 16:9 or stretched, resolution, sharpen, a CRT filter); the
  controller; how the game starts; mod catalogs and the mod cache.
- FF7's own menu sounds (or your mods' versions of them) as you move around.

## Known issues

- **HOME in the launcher:** after you press HOME in the launcher (then come back, or close it), the app's next load
  (pressing Play, or starting it again) can fail with an error. Starting it again works. The cause is in the UI's
  libraries (borealis and SDL3); it is also why the launcher has its own keyboard instead of the system's.
- **A rare crash at start:** a crash (error 2168-0002) in the first seconds of a game start, during the logo movie
  or while loading a save, has been seen a few times. Start the app again if it happens.
- **120 FPS mode (Switch 2 only):** fields run at 120 FPS; battles stay at 60, as upstream.
- **Game speed:** movies stutter at 2x and 3x speed.
- **Switch 1: no 120 FPS.** The frame-rate setting offers the original and 60 FPS only.
- **Switch 1: frame rate.** The target is 60 FPS. In our handheld tests, fields and battles mostly hold it with large
  texture packs and Echo-S, and so do the world map and a town with a 3D world map mod and Advanced lighting. All of these
  at once has not been measured yet. <!-- I3: final numbers (the test with all 15 mods replaces the sentence before this) -->
  What still dips: short stops when a battle starts or the place changes (0.2 s, up to about 0.7 s with heavy mods), about 6
  seconds the first time a mod's 3D world map is loaded, single slower frames in the largest battle effects, and, rarely, a
  stop of a second or so whose cause is not known. Docked has been tested much less than handheld.
- **Switch 1: Advanced lighting looks a little plainer.** To hold the frame rate, the Switch 1 uses a smaller shadow map,
  with softer shadow edges (Settings > Game options > Shadow detail has larger ones, which cost speed), and leaves out the
  normal and PBR maps that some mods bring for their models: metal, cloth and skin look flatter than on a PC or a Switch 2.
  The mods work all the same.
- **Switch 1: the GPU clock.** In handheld mode the game raises the GPU clock in battles, and on the world map while
  Advanced lighting is on. It uses only the console's own official clock settings, and sets the normal one back afterwards.
  Docked, it changes nothing.
- **Switch 1: less memory.** The original Switch has less memory than the Switch 2. A mod that runs out of it ends the
  game with an error message, back to the launcher. In our tests Echo-S together with four large texture packs fit with
  most of the memory still free.
- **Switch 1 and 2: large mods on the SD card.** A mod over 4 GB installs on a FAT32 card too: the launcher works around
  its 4 GB file limit. On a PC such a mod looks like a folder named after the mod (`....iro`) with numbered parts in it.
  A small mod can look like that too, when its download didn't say how big it is. Leave the folder as it is: the console
  reads it as one file.
- **Save states:** load only states you made with this build. A state from another version of the app is refused, and
  so is one made with the game in another language (set the language back to load it).
- **The quick menu:** docking or undocking while it is open blacks out the picture behind it until it closes. A state
  load asked for during a scene transition is refused after 10 seconds: close the menu and load again.
- **Large `.7z` mods:** an uncompressed ("stored") `.7z` over 256 MB is refused, and cancelling a `.7z` install can
  take a while to finish the block being unpacked.
- **Online achievements:** RetroAchievements online and Steam achievements are not supported yet.

## Roadmap

1. ~~Switch 1 support~~ (done)
2. A setup GUI

## Reporting a problem

Please [open an issue](https://github.com/zakthompson/ff7-recomp-nx/issues/new?template=bug_report.yml): the form asks
for your console, what you did, what happened, the version (on the launcher's Home) and your mods. The logs help most:

- on the SD card, in `/ff7-recomp-nx/logs/`: `nx.log` (and `nx.prev.log`, if there is one: older runs), `ff7.log` and
  `ff7.prev.log` (the run before, which keeps a crash's log after you start the app again), `launcher.log`, and
  `crash.txt` when there was a crash; and `/ff7-recomp-nx/game/FFNx.log`;
- your settings and mods: `/ff7-recomp-nx/config/launcher.json` and `/ff7-recomp-nx/mods/profile.xml`;
- for a build problem, `builder.log` in the builder's `out/` folder (for a Switch 1 `out-switch1/`; see "The guided
  start"), and what `ff7nx-builder --self-test` prints.

Please don't attach game files.

## Building from source

[docs/DEVELOPMENT.md](docs/DEVELOPMENT.md) covers the development set-up: devkitPro, the patched dependencies, the
tests, the engine kit and the packages. [CONTRIBUTING.md](CONTRIBUTING.md) says what a pull request needs.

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
- LLVM (clang and lld), Python, capstone and pefile in the builder, and the libraries the engine links.

`THIRD-PARTY-NOTICES.md` in each package (and in `tools/release/`) lists every bundled component with its licence,
version and source, and each package carries every licence text.
