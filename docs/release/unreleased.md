# Changes since the last release

What the next release carries, for its notes (`docs/RELEASING.md`, step 4 of the release), and the user-facing
documents to update in the docs commit that records the published release (they describe the released build, so
they change when it ships).
Empty this list after the release.

## Since 0.1.0

The next release is 0.2.0, the first with Switch 1. README.md already describes it; what is left to change there and in the issue
form when it ships is named below ("At release").

### New

- **Switch 1 (original, Lite, OLED).** The whole game with the same launcher, mods, save states and quick menu, on OpenGL ES at
  up to 60 FPS. Each package holds the files for both consoles and the builder asks which one it builds for (`--console switch1`
  or `switch2`). What differs from Switch 2 is in README: "Mods on Switch 1: the first Play" and the "Switch 1" known issues.
- **Prepare mods before playing** (Settings > Mod cache): Play unpacks the mods' files before the game starts, with the time left.
  "Everything that fits" on Switch 1; off on Switch 2, where it can be turned on.
- **Quick Launch** (Settings > Start, upstream #118): a start from the homebrew menu goes straight into the game. After a run that
  did not end properly the launcher stays open once.
- **Mods over 4 GB** install on a FAT32 card.

### Better on both consoles

- **Shorter stops while the game loads:** missing files are answered from memory, files are read in larger pieces, and mod textures
  and the battle swirl's pictures stay loaded between uses.
- **A mod's 3D world map** draws only what can be seen, in fewer and larger pieces, and stays loaded between visits.
- **The game's field backgrounds, world map terrain and matrix functions** run as native code.
- **An app update keeps the mod cache.** Before, the first game after an update unpacked the mods again and had stops for it.
- **Removing or trimming a mod** deletes its unpacked files behind the screen, and the console stays awake while mods are prepared.
- **"Skip frames to keep normal speed" at 120 FPS** counts by the display's real rate: 120 in handheld (it was 60), 60 docked.
- **nx.log** begins anew at a start when it is over 4 MB (the old one is `nx.prev.log`).

### Fixed

- **After three starts from one homebrew menu the fourth could fail** (error 2345-0038): each start left a time session open.
- **A mod's archive** can no longer write outside its own folder in the cache.
- **Wrong sound from some mods' audio files** (one stream per channel).

### Also in 0.1.1

A draft of 0.1.1 (Switch 2 only) has these. If it is published before 0.2.0, take them off this list.

- **Echo-S's Day Night (and any mod that turns on FFNx's day/night clock) no longer crashes at Play (2026-12-19).**
  FFNx read the clock's addresses from the mod's config as console addresses; they are game addresses. Notes: a fix
  for players; nothing in README to update.
- **Debug watchers stop at the exit (2026-12-16).** With `FF7_WATCHDOG` (or `FF7_MEMDIFF`, `FF7_WATCH`) in
  `config/env.txt`, every Quit ended at the HOME menu and Quit to launcher did not relaunch: the watcher thread never
  ended. The teardown now stops them. Notes: only for testers who set these switches.
- **A crashed game run's log is kept as `logs/ff7.crash.log` (2026-12-16).** ff7.log keeps one run back, so a crash's
  log was gone after two starts. A run closed from HOME (no crash report) is kept as `logs/ff7.closed.log` instead, so
  it does not replace a crash's. On Switch 1, where the system keeps no report of our crashes, the line that the app's own crash
  handler leaves in nx.log decides. At release, update:
  - `README.md` (the bug-report section's log list): add `ff7.crash.log` (the crashed game run's log) and
    `ff7.closed.log` (a game run closed from HOME, such as after a freeze) beside `crash.txt`, and drop "which keeps
    a crash's log after you start the app again" from `ff7.prev.log`;
  - `.github/ISSUE_TEMPLATE/bug_report.yml` (the logs field): the same.
- **A "could not start: cannot reserve the guest window" now says why in nx.log (2026-12-16).** The reservation's
  reason and the memory region's state are logged, on both consoles (`[ffnx] guest_mem said:`, `[ffnx] at the failure:`), and every
  start logs where the window went. Notes: nothing to update for players; mention it under fixes for testers.
- **Debug mode (2026-12-16).** Settings > Troubleshooting > Debug mode (env.txt `FF7_DEBUG=1`) turns on the crash
  diagnostics below and the watchdog. At release, the README's bug-report section and the issue form: "if the game
  crashes, turn on Debug mode, play until it crashes again, and attach logs/trail.crash.txt too".
- **FF7_TRAIL, a crash flight recorder (2026-12-16).** `FF7_TRAIL=1` in `config/env.txt` records where each
  instrumented thread is (bgfx and Vulkan calls, texture and mod file loads, audio) in `logs/trail.txt`; after a crash
  it is kept as `logs/trail.crash.txt`. Notes: for testers chasing a crash; at release, add `trail.crash.txt` to the
  README's bug-report log list and the issue form, as "if you set FF7_TRAIL".
