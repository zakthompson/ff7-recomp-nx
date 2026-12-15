# Contributing

Pull requests are welcome: fixes, tests, testing on other set-ups, docs. `docs/DEVELOPMENT.md` has the set-up, the
tests and how to try a change on a console.

## What a pull request needs

- **`tools/nx_check.sh --fast` green**: `taskpolicy -b bash tools/nx_check.sh --fast` on an Apple-silicon Mac (see
  `docs/DEVELOPMENT.md`). Without a Mac, run what you can (`python -m pytest -q tests/builder tests/release`, as CI
  does on Linux and Windows) and say in the PR which checks you could not run.
- **Tests for behaviour changes.** A fix comes with a test that fails without it, where the code can be tested off the
  console (the builder, the launcher's core, the engine's pure parts, the Mac runner).
- **A console check for engine or launcher changes.** Anything that runs on the Switch (`src/`, the FFNx and borealis
  patches, the kit) is tried on a Switch 2 before it merges. Say in the PR what you ran and what nx.log showed, or ask
  for a check if you have no console.
- **The exit-path rule** (`docs/DEVELOPMENT.md`, "The exit-path rule"):
  - no code after the atexit handlers in the NRO's exit path;
  - no new `--wrap` of exit or start-up symbols;
  - no IPC sessions held across `__appExit`;
  - function-local statics constant-initialised and trivially destructible.

  Code after the atexit handlers once crashed every start and kept the console's loader from opening the homebrew
  menu until a reboot. `tests/nx/test_exit_path_guard.py` enforces it.
- **Changes to FFNx, borealis and the other external repos go through `patches/`:** FFNx's as
  `patches/ffnx/nx-NNNN-<slug>.patch`, borealis' as `patches/borealis/nx-NNNN-<slug>.patch` (the next free number),
  then `bash tools/setup.sh` again to check that the patches rebuild the tree you tested. Never commit an edit made
  only in `external/`.
- **No game bytes.** No part of FINAL FANTASY VII, or anything made from it (its exe, data archives, the lifted code,
  extracted pictures or text, save files), in a commit, a test fixture or an attachment. Fixtures are synthetic.
- **No personal details.** No home paths, machine names, LAN addresses, private logs or secrets in files, logs you
  quote, or commit messages. Use placeholders such as `<user>`, `<store>` and `<console-ip>`.
- **A description**: what changed and why, how it was tested (the `nx_check` tier, the console check), and anything a
  reviewer should look at closely.

Keep lines within 120 columns, in code and docs. Commits need no particular format, but say what and why.

## Upstream projects

This is a Switch-only fork. **Don't open pull requests or issues on FFNx from this fork**, and don't send its
patches there: they are made for this port, and FFNx's maintainers didn't ask for them. If something here looks
useful upstream, raise it in this repository first. The same goes for the upstream recompilation,
[ff7-recomp-android](https://github.com/bhuiyah/ff7-recomp-android): it is approached only for something big, after
asking here.

## Licence

ff7-recomp-nx is under the GNU General Public License, version 3 (`LICENSE`), inherited from upstream (it links FFNx,
GPL-3.0). By sending a pull request you agree that your contribution is licensed under it. Code adapted from
elsewhere must have a GPL-3.0-compatible licence, and its source and licence go in
`tools/release/THIRD-PARTY-NOTICES.md` if it ships.
