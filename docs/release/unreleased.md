# Changes since the last release

What the next release carries, for its notes (`docs/RELEASING.md`, "The release", step 4). The notes are for players: short, and without
technical detail or figures. Empty this list after the release.

- **The builder now has a window.** Unzip the download and open `ff7-recomp-nx` with a double-click: nothing to type
  but, for Wi-Fi, your console's address. It finds your game in Steam (or you choose the folder), and you pick your
  console, the SD card or Wi-Fi, and your languages.
- It shows how far it is and has a Cancel button; the finished work is kept for the next build. If copying or sending
  fails, **Try again** sends only what is missing.
- It remembers your choices, also the ones you gave 0.2.x, and tells you when a new version is out.
- Your button settings from the game's own menu are kept when you update.
- English is now always included: the game doesn't start without it.
- **Better over Wi-Fi:** if a transfer breaks off, a half-written file is never taken for a finished one. Once 0.3.0
  has sent to a card, only what changed is sent, also when your console's address has changed.
- If you build from two computers, don't send to the same card with 0.2.x from one and 0.3.0 from the other.
- **The command line** no longer asks questions. The builder with its options is still there for scripts, in a new place:
  see [the builder's page](https://github.com/zakthompson/ff7-recomp-nx/blob/nx/docs/BUILDER.md).
