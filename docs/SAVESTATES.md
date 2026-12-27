# Save states

Save the whole running game at any moment and go back to it later, like an emulator's save
states: mid-battle, mid-scene, in a menu. They are separate from the game's own saves.

## Using them

There are 10 slots. The in-game buttons use the *current* slot.

| | Thor buttons | Launcher |
|---|---|---|
| Save to the current slot | **Select + L1** | |
| Load the current slot | **Select + R1** | |
| Pick the previous / next slot | **Select + Left / Right** | *Save states* > Make current |
| Start the game at a slot | | *Save states* > Play from here |
| Start every launch at the current slot | | Settings > Start > *Resume the save state* |
| Delete a slot | | *Save states* > Delete |

- Picking a slot shows what it holds, e.g. `Slot 3: Platform - 0:00:07 - saved 08 Nov 01:03`
  (the place name the game's menu shows, the play time, when), or `Slot 3: empty`.
- Saving shows `Saving state...`, then `State saved (31 MB, 0.1 s)`. Loading shows `State loaded`.
- Saving pauses the game for about a tenth of a second, and the file is written in the
  background.
- A load takes effect at the next frame where the game can be swapped, which is usually the
  next frame. During a loading screen or transition it waits up to 10 s for the game's own
  frame loop. If it still cannot load, it says why.
- *Play from here* and *Resume* skip the credits and title: they continue the first save
  (or start a new game when there is none) and load the slot once the field is up. If the
  slot is empty, the game simply continues or starts. (Before 1.1.24 they tried to load during
  the credits, where a state cannot be loaded.)
- A state is not loaded over the title screen or the opening credits (`Cannot load the state:
  the title screen is up`): the game has not set up a game in progress there, and loading
  crashed (#21). Start or continue a game, then load.
- A state from another version of FF7Recomp usually cannot be loaded: the message says so.
  Save it again in the current version.
- The launcher's *Save states* page lists every slot with its location, play time and save
  date.
- The game does not see Select+L1 / R1 / Left / Right. Those combinations are reserved for
  save states.
- Saving is refused while a movie plays and between scenes (`Cannot save now: ...`).
- A state only loads under the graphics settings it was saved with (frame rate, battle frame
  rate, aspect ratio/widescreen): FFNx patches code and data differently for each, and a
  mismatched load would crash. Otherwise the game says
  `Cannot load the state: saved with other graphics settings (...)` and plays on.
  States from before format version 3 are refused (save them again).
- A state only loads with the game in the language it was made in (M4b-R45): it holds the
  LGP archives' tables of contents, but the archives open are the running language's, and the
  next field load crashed. The menu archive's name in the state's `.data` (0x7BAA84) is
  compared with the running game's right after the build check (before
  the other checks), and a mismatch says
  `Cannot load the state: This save state was made with the game in English. Set the language
  back to English to load it.` and plays on (ff7.log: `[savestate] refused: made in English
  (menu_us.lgp), the game runs in Français (menu_fr.lgp)`).

- A state names the game's memory by address, so it only loads where that memory lies at the same place. On both consoles it always does, but
  for two cases, each with its own message: `it was made with another memory layout` (a console whose memory leaves no room for the usual
  one), and on Switch 1 `it needs memory that is taken in this session; close the software, start it again and load it` (a game that used more than
  300 MB of its own memory).

Files:
- Slots are `files/savestates/slot01.ff7s` .. `slot10.ff7s`, about 3 MB each (deflated).
- The previous version of a slot is kept as `slotNN.ff7s.bak`.
- `current.txt` holds the current slot number.
- A `quick.ff7s` from before slots existed becomes slot 1.
- Save states are game data, as personal and copyrighted as the game itself: never share or
  commit them.
- **A save state is as trusted as a program: load only states you made.** A state is the
  game's memory, and that memory holds host objects, not just game data: FFNx keeps native
  host pointers inside the guest heap (an `lgp_file`'s `FILE*`, a texture set's `std::map`s of
  host nodes), and the game's own data steers what the host does with them. A load checks the
  state's shape (below) and refuses what it can see is wrong, but it cannot tell a crafted
  state's memory from a real one. A state from someone else can do anything this app can.

Scripts and tests:
- `bash tools/ss_cmd.sh save|load [slot]` asks the running game to save or load. The slot can
  be a number, `current`, or any name (`save battle`).
- `FF7_QUICKBOOT=resume [N]` in env.txt does the same as the launcher's start options.

## What has been checked (on the Thor)

- Same scene: save, play on, load -- the scene rewinds and plays on.
- Another launch: save, restart the app, load -- 39 texture sets rebuilt, picture right.
- Another mode: load a field state from the opening credits -- field, widescreen layout and
  field music come back (music 95 -> 2).
- Battle: save mid-battle, win a turn, then load. Both enemies come back, and the battle plays
  on with its effects and damage numbers.
- Slots:
  - The launcher page lists them (an old v1 slot shows as "from an older version").
  - *Play from here* opened slot 2 in 16:9.
  - Select+Right moved to slot 2 and showed its note.
  - Select+L1 saved there, and Select+R1 loaded it.

## How it works

`src/host/ff7_savestate.c`; the FFNx side in `src/ffnx_port/savestate_ffnx.cpp`.

- **When**: at the driver's flip (`common_flip`), once per frame after the mode's loop has
  returned, so no game-mode code is on the host stack. A state records the host stack depth
  and the guest `esp` there and is only applied where both match (the same call chain), which
  is what lets it load across modes and launches. Where the platform records the game thread's
  entry frame (`ff7_savestate_set_stack_top`: the Switch's `game_thread`, the headless runner's
  `main`) the depth is measured from it, so it is the same in every launch; Android measures from
  the thread's stack end, as before.
- **What**: the guest registers, flags and x87 stack; the exe's .data/.bss, FFNx's static
  block, every allocated range of the guest heap (the guest stack is one) and the VirtualAlloc
  regions; and the host-side bookkeeping that memory depends on: the heap's free list
  (pcrecomp patch 0020), the VirtualAlloc table, the DirectSound voices, the open file handles
  (path, mode, position: reopened on load), the guest working directory.
- **FFNx** (hooks): texture sets live in guest memory but carry host state (GPU handles,
  std::maps of host nodes). Every set is registered when FFNx creates it; a state lists them;
  a load deletes the running game's GPU textures first, then gives every restored set fresh
  maps and uploads each palette it had again from the image data in guest memory
  (`common_load_texture`). The music track and FFNx's per-field caches and widescreen layout
  (set on scene entry, which a load skips) are put back too.
- **Format**: a header and deflated tagged records. The header (version 3, 216 bytes) holds the
  version, build, time, mode, label, location and play time. The launcher reads it in
  `SaveStates.java`. On Android a state from another build loads with a note; one whose
  layout differs is refused before anything is touched. Elsewhere (the Switch, the Mac's
  headless runs) the header's build id is the version (git describe) and a hash of the running
  code, and a state from another build is refused (`[savestate] refused: made by build ...`;
  `FF7_SAVESTATE_ANY_BUILD=1` turns that check off, but it does not admit another build's shim
  keys: a key `off:<hex>@<build id>` embeds the build id, so such a state is still refused at
  its first FFNx function, `[savestate] refused: unknown shim key ...`).
- **Loading** (M3 Task 6): `validate` checks the header and every record and touches nothing,
  so a refused state leaves the running game as it was. Besides the build, settings and stack
  it checks each record's shape: the free list (`R_FREE`, 8 + 8n bytes) and the VirtualAlloc
  table (`R_VREGIONS`, 8n bytes) hold only ranges inside guest memory; the open files (`R_FILES`
  and FFNx's `ffnx-files`) are whole entries, with a mode the game or FFNx opens files with
  (HLE `rb`/`rb+`/`wb+`, FFNx `rb`/`r`/`wb`/`w+b`/`r+b`; a `w` mode reopens as `r+`, never
  emptying the file) and a path under the game folder or the save-state folder. The path is
  checked as written and as the game's path mapping turns it into a host path (the mapping
  FFNx's reopen goes through; FFNx records guest paths such as `C:\FF7\data\sound\audio.dat`):
  both must lie under one of the two folders; a read-only mode (`rb`, `r`) may also name a file
  under `mods/` or `modcache/` beside `game/` (M3-R26/R28: the HLE records the host path after mod
  redirection, so a state saved while a modded file is open names `<files>/mods/<mod>/...`, or
  `<files>/modcache/<mod>/...` for an `.iro` archive's extracted entry; writable modes stay
  limited to the game folder and `savestates/`). A mod's file read from its archive in place is
  named `iro:/<mod>/...` (0.2.2): only to read, only in that plain form, and only when the mods
  loaded now have it, else "it uses a file of the mod "<mod>", which is off, gone or changed (or
  the SD card is full)" (or "whose path is too long as a copy on the SD card"). Either name opens
  what the mods give for that file now: its archive, or its copy, which the check unpacks if it is
  missing; with neither, a copy's own path is tried. FFNx's list never holds such a name: it
  has the game's, which FFNx's reopen maps anew. No `..`, and no `:` but a drive letter or a
  device prefix such as `sdmc:/` (`C:\FF7\sdmc:\x` would name the SD card). The guest working
  directory (`R_CWD`) passes the same check. The mapping itself never turns a guest path into a
  device path: a part holding `:` makes it open nothing (`[path] refused: ...`), for the game's
  own opens too.
  A refusal says `[savestate] refused: <record> <reason>`. These checks catch damage, not
  malice (see the trust note under Files); only then are the state's guest ranges
  committed (`commit_ranges`) and the state applied. The save or load runs on a thread that
  the next request joins; the exit waits up to 8 s for a save still being written, then joins
  it.
- **Switch shim keys:** FFNx's host functions get stable guest VAs from their offset to
  `__start__` and the build id (`src/ffnx_port/shim_ids.cpp`, `FF7_SHIM_BASE_SYMBOL`; the Mac's
  headless build uses `_mh_execute_header` so the same code is tested there). Android keys them by
  symbol name. A state file is untrusted input (M3-R19): a key is resolved only among the functions
  this run has made (Android: or by name in the library's own symbol table), never from the
  file's offset, and a key the run does not know refuses the whole state at validation
  (`[savestate] refused: unknown shim key ...`). So on the Switch a state loads only once the run
  has made every host function it uses.
- **Host functions in game memory (the HLE's shims, `0x7F000000 + 16 * n`):** their numbers
  depend on the order the run first used them, so a load pairs the state's with the running game's
  (GitHub #74). Since upstream 2.0.37 (#133) a state also records their names (`R_SHIMS`), and a
  load renumbers by name first: a state saved in one language crashed on its first sound when
  loaded in another (the two heaps differ, so the address pairing missed the sound buffers'
  vtable). A state without names has its COM vtables recognised by their length, and after a load
  new sound buffers get the state's vtable.
- **Slots for menus:** `ff7_savestate_slot_info`, `ff7_savestate_current_slot` and
  `ff7_savestate_set_slot` (slots 1-10). `FF7_QUICKBOOT=resume N` looks for slot N where loads
  read it (`ff7_savestate_path`, `FF7_SAVESTATE_DIR` included).

## Not done yet

- No thumbnails or undo.
- The place name is the one the field script last set (opcode MPNAM, savemap +0xF0C). Before
  the first one, and in fields that set none, the field's internal name is shown. On the world
  map the slot says `World map`. States saved before this change keep the internal name.
- Checked in fields and battles; world map, menus and the minigames are untested.
- Mid-effect battle states: FFNx keeps per-effect interpolation state on the host side; a load
  in the middle of a spell may show its first frames oddly.
