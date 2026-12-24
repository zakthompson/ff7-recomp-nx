# Changes since the last release

What the next release carries, for its notes (`docs/RELEASING.md`, "The release", step 4). The notes are for players: short, and without
technical detail or figures. Empty this list after the release.

## 0.2.0

### New

- **Switch 1 support** (original, Lite and OLED), at up to 60 FPS, with the same launcher, mods and save states as on Switch 2. The builder asks which console you have.
- **Mods are unpacked before you play** on Switch 1, to avoid stutter. On Switch 2 you can turn this on in Settings > Mod cache.
- **Quick Launch:** skip the launcher and go straight into the game (Settings > Start).
- **Mods over 4 GB** can be installed on a FAT32 card.
- **Debug mode** (Settings > Troubleshooting) records more detail, to help us find the cause of a crash.

### Better

- Shorter pauses while the game loads, most of all with large mods.
- Mods that replace the world map run faster, and the map comes back sooner after a battle.
- Updating the app no longer means unpacking your mods again.
- Large mods are removed in the background.
- 120 FPS mode keeps the game at its normal speed more reliably.

### Fixed

- Starting the app several times from the same homebrew menu could end in an error.
- Some mods' sounds played wrong.
- Mods that replace the movies now show them.
- Echo-S with Day Night on, and other mods with a day and night cycle, crashed when you pressed Play.

## For testers

Not for the notes, or only as one line.

- The log of a crashed game run is kept as `logs/ff7.crash.log`, that of a run closed from HOME as `logs/ff7.closed.log`. nx.log begins anew once it is over 4 MB; the old one is `nx.prev.log`.
- `FF7_TRAIL=1` in `config/env.txt` (Debug mode sets it too) records what each thread is doing; after a crash it is kept as `logs/trail.crash.txt`, or `logs/trail.abort.txt`.
- "Cannot reserve the guest window" now gives its reason in nx.log.
- With `FF7_WATCHDOG`, `FF7_MEMDIFF` or `FF7_WATCH` set, Quit works again.
- A mod's archive can no longer write outside its own folder in the cache.

## If 0.1.1 is published first

It is a draft, for Switch 2 only. Take these off the lists above, since it has them: Debug mode, the Day Night fix, and the first four points under "For testers" except nx.log's new size limit.
