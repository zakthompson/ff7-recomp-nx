# Changes since the last release

What the next release carries, for its notes (`docs/RELEASING.md`, "The release", step 4). The notes are for players: short, and without
technical detail or figures. Empty this list after the release.

## 0.2.1

New:
- **Auto battle** in the quick menu: the party attacks by itself and uses its Limits. Your own buttons always come first, and it is off again at every start. It does not heal, so keep an eye on your HP.
- **Hotkeys** (Settings > Hotkeys): press the left or right stick for speed, slow motion, random battles, battle enhancement, auto battle, or saving or loading a state. Loading asks first: press twice.
- The speed button can switch 3x on and off (Settings, Speed button).
- The battle menu's Limit list shows only the Limits a character has learned.

Fixed:
- A save whose disc number is ahead of its story no longer crashes at a movie.
- After a battle that was left during a scripted scene, the gauges of the next battles move again.
- After loading a save state made in a battle, the camera stands where it stood.
- Mods: patches that write to the game's header, that jump back with push and ret, or that sit in a switch's jump table now take effect. A mod's setting written as a list, such as `[dds, png]`, no longer makes FFNx drop its whole settings file.

Good to know:
- Save states made with 0.2.0 do not load in 0.2.1; make them again. Normal saves are not affected.
- A state made in battle with "Analog stick" on loads only while it is on.
- The first build after this update takes about as long as a first build.
