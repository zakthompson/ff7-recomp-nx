# ff7-recomp-nx: the public MVP release (design)

Date: 2026-12-14. Status: approved by Zak, 2026-12-14 (Q1 and Q2 settled in section 10).
Parent spec: `docs/superpowers/specs/2026-12-02-ff7-recomp-nx-design.md`. Follows M4b (passed 2026-12-14, Q-M4b-4 run 6).
Evidence: `docs/NX_CONSOLE_QUEUE.md` Q-REL-1 (the compiler test).

## 1. Intent

M4b left a playable Switch 2 port: the launcher, the game, mods and a clean exit, all tested on the console. Zak wants
to release it to the public soon, as an MVP. The repo goes public, and releases are published as GitHub Releases in it.
The aim is that a player only has to provide their own FINAL FANTASY VII (Steam) files: they download one package for
their PC, point it at the game, and get files ready for the console's SD card (or pushed over FTP).

Zak also wants outside contributions: the repo needs development instructions and contribution guidelines, and
pull requests are welcome.

## 2. Goals

1. **One self-contained builder package per PC OS:** Windows x64, macOS (Apple silicon) and Linux x64. Each holds
   everything the build needs except the player's game files: the builder, Python, the compiler, the linker and the
   engine kit. The player installs nothing else: no devkitPro, no Python, no pip.
2. **A guided start.** Run with no arguments, the builder asks for what it needs:
   - the FF7 folder, found automatically when Steam has it installed;
   - where the files go: a folder (an SD card's root, say) or the console's FTP address;
   - the game languages.

   Then it builds and says what to do next. The existing command-line options stay, for scripts and for developers.
3. **A player README:**
   - what this is, and what the player needs;
   - install and update steps;
   - the controls, the launcher's main features, and the known issues (section 7);
   - the not-affiliated notice and the no-game-data statement.
4. **Developer documentation and CONTRIBUTING:**
   - how to set up devkitPro and the repo's patches;
   - how to build the engine kit, a release package and the Mac test runner;
   - how to run the checks and test on a console;
   - what a pull request needs.
5. **A repo that is safe to make public:**
   - no game bytes, now or in history (already a standing rule; checked once more);
   - no home paths or other machine-specific details in the files.
6. **The leftover minors triaged and cleared** (Zak: "we can do these before release").
7. **A repeatable release process:** a version tag, the engine kit built and checked, the three packages built, and
   a GitHub Release with notes and checksums.

## 3. Non-goals

- Switch 1 support (M5).
- The launcher's FF7-menu styling (deferred by Zak, cosmetic).
- The Q-M4b-1 logo-movie investigation (deferred indefinitely by Zak).
- A graphical builder app. The guided prompt comes first; a GUI can follow later.
- Building on the console.
- macOS on Intel. LLVM publishes no official Intel macOS build to bundle (my call; it can be revisited if asked for).
- Upstream FFNx pull requests or issues (standing rule).

## 4. Anti-goals (what would make this a failure even if it works)

- **Shipping devkitPro's toolchain, or anything presented as theirs.** devkitPro asks that toolchains built from their
  scripts not be distributed by anyone else.
- **Shipping any game code or data**, or anything derived from it. The player's PC compiles the player's own copy;
  the packages and the kit hold none of it.
- **A release whose NRO differs at run time from what was tested on the console.** The new link (section 6.2) has to
  pass a console exit test before it ships.
- **Personal details published:**
  - home paths;
  - the LAN address;
  - private logs.

  This applies to docs and to the files in the packages.
- **A package that needs the player to fix their environment:**
  - PATH edits;
  - installing a compiler;
  - "run pip install".

## 5. Constraints

- **Platform:** Switch-only fork. No upstream FFNx PRs or issues. The upstream recompilation project is only
  approached for something big, and only after asking Zak.
- **Console exit-path safety (standing rule):**
  - no code after the atexit handlers in the NRO's exit path;
  - no new `--wrap` of exit or start-up symbols;
  - no IPC sessions held across `__appExit`;
  - function-local statics constant-initialised and trivially destructible.

  The relink in section 6.2 changes how the NRO is put together, not what runs, and has to show that.
- **The game must be compiled on the player's machine.** The recompiled game code can't be distributed. The packages
  carry the lifter, the compiler and the kit, never their output.
- **Licences:**
  - the repo is GPL-3, inherited from upstream;
  - the in-app keyboard is adapted from Moonlight-Switch (GPL-3);
  - LLVM is Apache-2.0 with the LLVM exception;
  - libgcc and libstdc++ are GPL-3 with the GCC Runtime Library Exception;
  - newlib carries BSD-style licences, and the portlibs (curl, zlib, minizip) carry their own.

  Every package carries the licence texts and a notice of where the sources are.
- **Console checks are batched and need FTP up** (Zak's preference: fewer, batched tests).
- **Push rules:** `nx` may be pushed after reviewed work. Never force-push. Never rewrite old commit messages.

## 6. Approach

### 6.1 Approaches considered (decided with Zak, 2026-12-14)

- **A. Bundle LLVM (clang and lld) and move the link off devkitPro's tools — chosen.**
- **B. Bundle devkitA64 GCC — rejected.** devkitPro's build scripts say toolchains built with them "may not be
  distributed by entities other than devkitPro".
- **C. Install devkitPro for the player — rejected.** It puts devkitPro's installer (msys2 on Windows) in front of
  every player, and fails the "nothing else to install" goal.
- **D. Arm's GNU toolchain (GCC 15.2, redistributable) — tested, not chosen.**

The Q-REL-1 console test compiled the game code three ways: today's devkitA64 GCC, Arm's GCC and clang 23.1.5, with
the same flags and the same link.

| | devkitA64 GCC | Arm GCC | clang |
|---|---|---|---|
| Field at 1x / 120 FPS | identical | identical | identical |
| Field at top speed | 12.8 ms | 12.8 ms | **12.2 ms** (about 5% faster) |
| Compile time | about 26 min | 27 min | **12.6 min** |
| NRO size | 183 MB | 183 MB | **161 MB** |

There were no visible faults in any of the three. Zak picked clang.

### 6.2 The player's link without devkitPro

Today the player's PC links the NRO with devkitA64's g++, using libounce's `switch.specs`. It then packs the NRO with
switch-tools (`nacptool`, `elf2nro`). That needs devkitPro installed. The release does it with LLVM and Python:

1. **The runtime block (built at kit time, on Zak's Mac, with devkitPro).** The kit build partially links, in one
   step, everything except the game code:
   - the engine, launcher and FFNx archives (rt/ today);
   - libounce, newlib, libstdc++ and libgcc;
   - the portlibs (curl, zlib, minizip, libvulkan);
   - the crt objects.

   The result is one relocatable object (`ld -r`) with the same inputs and order as today's link line. It ships in
   the kit in place of rt/'s many archives and devkitPro's library files. This is the code every homebrew NRO already
   contains, combined, not devkitPro's toolchain. The linker script the final link needs is derived from libounce's
   at kit time and ships beside the block.
2. **The player's final link:** `ld.lld` takes the block, the player's game objects and the linker script, with the
   flags that matter at the final link: the `--wrap`s, `--require-defined`s, `-Map`, PIE and `--gc-sections` as
   today. The builder decides which flags apply at the `-r` step and which at the final link. The test is section
   6.4's.
3. **NRO packing in Python:**
   - the kit carries the NACP and the romfs image, both prebuilt at kit time with devkitPro's tools;
   - the builder writes the NRO (the header, the three segments, the asset section with the icon, the NACP and the
     romfs) the way `elf2nro` does;
   - the `.text` hash is computed in Python (today it is `objcopy`).
4. **The game compile:** the bundled clang, with the kit's compile.args minus `-mtp=soft`, which is devkitA64-only.
   The game code has no thread-local storage: 0 of 836 objects have TLS relocations, checked in Q-REL-1. Headers:
   - the kit's include/;
   - newlib's C headers (BSD-style licences), copied into the kit;
   - clang's own built-in headers.

   No devkitPro path is read.

The developer workflow is unchanged: devkitPro still builds the engine, the kit and the Mac tests.
`tools/nx/build_switch2.sh` keeps its GCC link for developers. Only the player path moves to LLVM.

### 6.3 The packages

One zip per OS, `ff7-recomp-nx-<version>-<os>.zip`, unzipped anywhere. It holds:

- the builder, frozen with PyInstaller (Python, capstone and pefile inside). The lift's Python scripts run through
  the frozen builder itself, not a system Python;
- the minimum of LLVM: clang, ld.lld and clang's built-in headers, from the official LLVM release for that OS
  (version pinned; 23.1.5 tested);
- the engine kit zip;
- README, LICENSE, THIRD-PARTY-NOTICES (every bundled component's licence and source location).

Starting it:
- **Windows:** double-click `ff7nx-builder.exe` (a console window), or run it from a terminal.
- **macOS and Linux:** run `ff7nx-builder`. On macOS, the README says how to get past Gatekeeper for an unsigned app,
  because the release is not notarised.

The work folder holds the lift and the objects as today. The first build takes the lift (about 7 minutes) and the
compile (about 13 minutes on Zak's Mac with clang at background priority). The README states this and that later
updates reuse the cache.

The kit is built locally on Zak's Mac, since it needs devkitPro and the whole engine build, and is checked by the gate
(`tools/nx/kit_gate.py`, extended for the block). The three packages are built by a GitHub Actions workflow
(Windows, macOS, Linux runners), started by hand for a version tag. It takes the kit from the draft release.

### 6.4 Testing the new link (the go/no-go)

1. On the Mac, link the same game objects twice: today's GCC link, and the new block + lld link. Compare the two:
   - section sizes;
   - the exit path's code (nx_exit.o and the wrap targets, disassembled): it must match, apart from addresses;
   - the `--wrap` and `--require-defined` resolutions (in the map files).
2. Build a clang + lld + Python-packed NRO with the release builder on the Mac. Zak runs the Q-M4b-4 exit test's core
   on the console, in one batched session:
   - the launcher, then Play, then Quit to launcher;
   - Quit to hbmenu;
   - HOME → Close;
   - a battle and a save;
   - one mod install;
   - 120 FPS.

   With FTP up, Claude reads nx.log for clean exits and the frame lines.
3. Zak runs the Windows package with his own FF7 on his Windows PC (the guided prompt, then the FTP push), then plays
   briefly on the console. Linux gets a CI smoke run only: the builder starts and a self-test compiles and links a
   sample. It is labelled untested in the README.

### 6.5 Making the repo public

Zak's plan is to flip this repo to public. Before that:
- **The current tree is scrubbed.** Home paths, `/Volumes/...` store paths and the LAN address in docs and tools
  become placeholders (`<user>`, `<store>`, `<console-ip>`). Today: 1 file has a home path, 14 name the build store
  and 12 the LAN address.
- **History is scanned:**
  - game bytes (by size and type);
  - secrets (tokens, keys);
  - home paths: 1 commit touches one.

  What is found goes to Zak before the flip (section 10, Q1).
- **The upstream Android leftovers go:** the upstream Android README text and the empty `android/` tree. This is the
  planned Switch-only cleanup (decision 2026-12-03), limited to what a public reader would trip over. Deeper Android
  code removal stays a later cleanup.
- **Internal process docs stay** (`docs/superpowers/`, NX_NOTES, the console queue) as development history, scrubbed
  like the rest (my call; they explain why things are as they are).

### 6.6 The leftover minors

The rulings doc (`docs/superpowers/plans/2026-12-04-nx-m4b-launcher-rulings.md`) lists about 50 deferred minors.
Each one gets a ruling:
- **Fix now:** player-visible behaviour, crash or data-loss windows, wrong log lines a bug report would rely on.
- **Close:** obsolete, or covered by later work.
- **Zak decides:** real but not fixed in the plan. Each goes to Zak, who decides whether it is fixed before
  release, how it is tracked, or dropped. No GitHub issue is opened without his explicit approval (2026-12-14).

The triage is a table in the plan. Fixes are batched by area, and any that touch the launcher or engine ride along
with section 6.4's console session.

### 6.7 Versioning

The fork gets its own version line, starting at **0.1.0** (my call). Releases are tagged `nx-v0.1.0`, so that git
describe skips upstream's `v2.0.x` tags. The kit VERSION, the NACP version and the package names follow it, and the
builder shows it.

## 7. Known issues for the README (from NX_NOTES and the console queue)

- **HOME:** after pressing HOME (or opening the system keyboard) in the launcher, the next start of the NRO can fail
  with an error. Starting it again works (M4b-R21; the borealis/SDL3 stack).
- **Logo movie:** a rare data abort during the opening logo movie (seen once; Q-M4b-1).
- **120 FPS mode:** battles run at 60 (as upstream).
- **Game speed:** movies stutter at 2x and 3x.
- **Switch 1:** not supported yet.
- **Save states:** load only states you made. A state from another language is refused.

The builder confirms each against NX_NOTES before writing, and adds any it finds open there.

## 8. Left to the builder

- Which link flags apply at the `-r` step and which at the final link, how the linker script is derived, and
  how the block handles COMDAT and garbage collection, provided section 6.4's comparisons hold.
- PyInstaller's layout and how the frozen builder runs the lift's scripts.
- The NRO writer's structure. Test it against `elf2nro` output on the same inputs: the bytes must be equal.
- How Steam's library folders are found on each OS.
- The guided prompt's wording and flow.
- The CI workflow's details, the THIRD-PARTY-NOTICES format, and the README's layout.
- The order of work, except that the link (section 6.2) and its Mac comparison come first, since everything else
  depends on it.

## 9. Calls made after the builder check (Claude's; Zak can overrule)

- **The release builder is LLVM-only.**
  - The devkitPro/GCC mode leaves the builder: the kit carries the block, not rt/ and link.args.
  - `--allow-toolchain-mismatch` is accepted and ignored, with one log line (as `--push-only` treats build options).
  - Developers keep the GCC link in `tools/nx/build_switch2.sh`.
  - Console-run cards come from the LLVM builder too, so what is tested is what ships.
- **The linker is swappable.** The builder takes the linker path from the package layout, and section 6.2's link
  line avoids lld-only options where a GNU option does the same job.
  - If section 6.4 fails on lld, the fallback is Arm's GNU `ld` (binutils, redistributable, from the same Arm GNU
    Toolchain release tested in Q-REL-1), with clang kept for the compile.
  - If that fails too, the release holds and the finding goes to Zak.
- **libounce's `--nx-module-name`** (a devkitPro ld option neither lld nor Arm's ld has) is replaced by a small
  object the kit build writes. It holds the same module-name data, so crash reports still name the module. The
  section 6.4 comparison checks that the bytes match.

## 10. Decided with Zak (2026-12-14)

- **Q1. History on the flip: accepted as it is.** `nx` keeps its history when the repo goes public:
  - the LAN address (21 commits);
  - `/Volumes/Overflow` paths (16);
  - one home path (1);
  - and Zak's commit email on his commits (fine to be public).

  None of it is sensitive (the LAN address is private, the rest names a disk and a public username). No rewrite, no
  force-push, no new repo. The scan in section 6.5 still runs for game bytes and secrets, and anything of that kind
  goes to Zak before the flip.
- **Q2. The devkitPro-built runtime in the kit: shipped as designed.** The block holds devkitPro-built libnx
  (ISC), newlib (BSD-style), libstdc++ and libgcc (GPL with the GCC Runtime Library Exception), plus newlib's
  headers and a linker script. Their licences allow redistribution. devkitPro's "may not be distributed" line is
  their policy for the toolchains built from their scripts (compiler, linker, tools), and the package ships none of
  those. THIRD-PARTY-NOTICES carries every licence text and the source location of each exact version. No permission
  is asked; a courtesy heads-up to devkitPro after release stays optional (Zak's call, not blocking).
