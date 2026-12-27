# Changes since the last release

What the next release carries, for its notes (`docs/RELEASING.md`, "The release", step 4). The notes are for players: short, and without
technical detail or figures. Empty this list after the release.

## 0.2.2

New:
- **Faster loads with mods.** Most mod files are now read straight from the mod itself instead of from an unpacked copy.
- **Mods need less room on the SD card.** Only mods with compressed files are still unpacked.

Fixed:
- **Your saves are always your own.** A mod that brings its own save file no longer takes the place of yours. Progress that went into a mod's save file comes back to your save list; if all ten save files are taken, it is in the folder `save-trash`. Only for a mod that is a folder (not an .iro file) does such progress stay where it is, in the mod's folder.

Good to know:
- The first time you press Play after this update, the old unpacked copies are removed. This happens once and can take a while. Press B to skip it: the game starts, and the rest is removed the next time you press Play.
- If you go back to 0.2.1, it unpacks your mods again, which can take a while.
- Save states made with 0.2.1 do not load in 0.2.2; make them again. Normal saves are not affected.
