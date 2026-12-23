# The public-readiness scan

`tools/release/public_scan.py` (release Task 16; docs/RELEASING.md, "Before the first release") checks what the repo
would show once it is public. This page is its report, written before the flip. It gives placeholders and counts
only: no path, address, user name or token from the scan appears here, and the scan itself never prints one (each
value is masked: `/Users/<user>/`, `/Volumes/<volume>`, `<private-ipv4>`, `<github token>`, ...).

```
"$PY" -I tools/release/public_scan.py tree      # HEAD's files: exit 1 on any hit
"$PY" -I tools/release/public_scan.py history   # every blob, commit and tag: exit 1 on a secret, game data or a large blob
```

Both take `--json` and `--repo DIR`. `tree` reads HEAD's tree from git (`git ls-tree -r HEAD`, then `git cat-file`),
not the working tree: it checks what a push publishes, so a file deleted, or a leak fixed, only in the working tree is
still scanned as committed (commit the fix, then scan). Its tests are `tests/release/test_public_scan.py`; one of them
runs `tree` on this checkout, so a path or address that comes back into the tracked tree fails the tests.

## What it looks for

| Kind | Pattern | `tree` | `history` |
|---|---|---|---|
| `home` | `/Users/<name>`, `/home/<name>`, `<drive>:\Users\<name>`, ending at a separator, a word boundary or the line's end; `Users` in any case; a Windows name may hold spaces (`C:\Users\<first> <last>\`) | hit | reported, allowed |
| `volume` | `/Volumes/<name>` (a named macOS disk) | hit | reported, allowed |
| `lan-ip` | `10.x.x.x`, `172.16-31.x.x`, `192.168.x.x` | hit | reported, allowed |
| `secret` | GitHub (`ghp_`, `github_pat_`, ...), AWS (`AKIA`), a PEM, OpenSSH or PGP private key (`PRIVATE KEY` or `PRIVATE KEY BLOCK`), Slack (`xoxb-`, ...), Anthropic (`sk-ant-`) | hit | fails |
| `game-data` | `.lgp`, `.fgt`, `.flevel`, the FF7 file names in `builder/ff7nx/check.py` (`REQUIRED`, `EXE_NAMES`), an LGP archive by its magic (`\0\0SQUARESOFT`, whatever its name), a `.exe` or `.dll` with an MZ header, any PE image | - | fails |
| `large` | a blob over 5 MB | - | fails |
| `scratch` | a tracked file under `.superpowers/` (the sessions' working notes), whatever it holds | hit | - |

`tree` also reads the messages of HEAD's commits that are on no remote yet (`git rev-list HEAD --not --remotes`), for
`home`, `volume`, `lan-ip` and `secret`: a push publishes them, and until then they can be reworded. No marker allows
such a hit. Two harmless things can look like one: a web address ending in `/users/<word>` (a home) and a four-part
version number that begins with 10 (a LAN address); reword the message. `history` does not look for `.superpowers/`: a file that came and went is taken out of the branch before
its push.

What it leaves alone, on purpose:

- **Placeholders.** A home whose name is a placeholder (`player`, `someone`, `x`, `dev`, `runner`, `builder`,
  `packer`, `maintainer`, ...: `PLACEHOLDER_USERS`), a variable (`$USER`, `%USERNAME%`) or `<user>`; a bare
  `/Volumes/` with no disk name after it (the package and kit scans' own needle, `make_package.py`'s `ALWAYS` and
  `kit_gate.py`'s `FORBIDDEN`, and the prose that describes them); and the documentation addresses, `192.0.2.x`
  (TEST-NET-1, RFC 5737), which the tests and docs now use.
- **Binary files in `tree`.** Only text files are read (no NUL in the first 8 KiB). The scan targets this
  maintainer's machine, not the build strings third-party binaries carry; `history` covers every blob's bytes with
  the secret, magic, name and size checks.
- **Allowed lines.** On a line holding `public-scan: allow` (in a comment), and in a test file (`tests/**/test_*`)
  with `public-scan: allow-file` in its first 5 lines, the `home`, `volume` and `lan-ip` hits are allowed. A `secret`
  is never allowed, marker or not. These are for the scanners' own needles and fixtures only. Allowed hits are
  counted, never shown.

### The allow markers in the tree

| File | Marker | Hits it allows | Why |
|---|---|---|---|
| `tests/release/test_public_scan.py` | `allow-file` (line 2) | 13 | this scan's tests: the fixtures are the paths and addresses it looks for (its secret-shaped fixtures are put together at run time, so no blob holds one) |
| `tests/release/test_make_package.py` | `allow-file` (line 4) | 3 | the package scan's tests: their fixtures are the disk paths `make_package.py` refuses |
| `tests/nx/test_kit_gate.py` | `allow` (one line, the gate's `/Volumes/` case) | 1 | the kit gate's fixture: a disk path the gate refuses |

## `tree`

| | `home` | `volume` | `lan-ip` | `secret` | Files |
|---|---|---|---|---|---|
| Before (`nx` at 1187576) | 4 | 57 | 48 | 0 | 25 |
| After (this change) | 0 | 0 | 0 | 0 | 0 (17 more allowed by the markers above) |

There is no tracked symlink: the `logs`, `build`, `external`, ... links into the store are made by
`tools/nx_workspace.sh` and are gitignored. (The scan reads a tracked symlink's target and reports it like a line.)

What changed:

- **Docs** (`docs/NX_CONSOLE_QUEUE.md`, `docs/NX_NOTES.md`, the plans and specs under `docs/superpowers/`): the
  store's paths are `<store>`, the game install is `<the FF7 Steam install>`, the checkout is `<repo>` and the console
  is `<console-ip>`. The console queue's `--ftp` command lines take `"$FF7NX_CONSOLE"`.
- **Tools.** `FF7_NX_STORE`, `FF7_INSTALL` and the console have no default in the tracked tree. They come from the
  environment or from `tools/env.local.sh`, which is gitignored and sourced by `tools/env.sh` when present (the
  template is `tools/env.local.sh.example`). A script that needs one and lacks it says so: `tools/nx_workspace.sh`,
  `tools/nx_check.sh` (a missing prerequisite), `tools/nx/builder_e2e.sh`. `tools/nx/ftp.py` and
  `tools/nx/stage_sd.py push` take `--host`/`--port`, else `FF7NX_CONSOLE` (`tools/nx/nx_console.py`), and stop with
  what to do when there is neither. `logs/` is a plain folder when there is no store.
- **Tests.** The made-up LAN addresses in `tests/builder/test_guided.py`, `tests/builder/test_cli.py` and the parse
  comment in `builder/ff7nx/ftp.py` are TEST-NET-1 addresses now. `tests/nx/test_stage_sd.py`'s console test checks
  `FF7NX_CONSOLE` instead of the old default. `tests/builder/test_link.py`'s non-ASCII path is no longer under a home
  folder.

## `history`

Run over `git rev-list --objects --all` with `nx` at 1187576 (this change's own blobs add no hit: its tree scans
clean, and its tests' fixtures are behind the markers): 3691 blobs (102.1 MB), 676 commits, 1 tag, in about 5 seconds.

**No secret, no game data, no blob over 5 MB: exit 0.**

The paths and addresses that the old commits hold stay public, as decided (the release spec, section 10, Q1: the
history is not rewritten):

| Kind | Hits | What they are |
|---|---|---|
| `lan-ip` | 309 | the console's address in the console queue, the notes, the plans and specs, the tools' old default host, and made-up addresses in the builder's tests |
| `volume` | 344 | the store's and the game install's paths in docs and in the tools' old defaults; test fixtures |
| `home` | 13 | the checkout's path in a plan; non-ASCII example paths under a Windows home in a plan and a test |

By file (each count is over every version of the file in the history):

| File | `home` | `volume` | `lan-ip` |
|---|---|---|---|
| `builder/ff7nx/ftp.py` | | | 2 |
| `builder/ff7nx_build.py` | | | 11 |
| `docs/NX_CONSOLE_QUEUE.md` | | 90 | 134 |
| `docs/NX_NOTES.md` | | 33 | 49 |
| `docs/superpowers/plans/2026-12-02-nx-m0-m1-foundation.md` | | 10 | 4 |
| `docs/superpowers/plans/2026-12-02-nx-m2-switch2-boot.md` | | 3 | 1 |
| `docs/superpowers/plans/2026-12-03-nx-m3-switch2-playable.md` | | 6 | |
| `docs/superpowers/plans/2026-12-03-nx-m4a-kit-builder.md` | | 30 | 12 |
| `docs/superpowers/plans/2026-12-04-nx-m4b-launcher.md` | 7 | 21 | 14 |
| `docs/superpowers/plans/2026-12-14-nx-release-mvp.md` | 4 | 22 | 2 |
| `docs/superpowers/specs/2026-12-02-ff7-recomp-nx-design.md` | | 54 | 9 |
| `docs/superpowers/specs/2026-12-04-nx-m4b-launcher-design.md` | | 6 | |
| `docs/superpowers/specs/2026-12-14-nx-release-mvp-design.md` | | 3 | |
| `tests/builder/test_cli.py` | | | 26 |
| `tests/builder/test_guided.py` | | | 36 |
| `tests/builder/test_link.py` | 2 | | |
| `tests/nx/test_kit_gate.py` | | 2 | |
| `tests/nx/test_stage_sd.py` | | | 5 |
| `tests/release/test_make_package.py` | | 5 | |
| `tools/env.sh` | | 5 | |
| `tools/nx/builder_e2e.sh` | | 12 | |
| `tools/nx/ftp.py` | | | 3 |
| `tools/nx/stage_sd.py` | | | 1 |
| `tools/nx_check.sh` | | 16 | |
| `tools/nx_workspace.sh` | | 8 | |
| `tools/setup.sh` | | 18 | |

Also public with the history, and outside what the scan reads: the maintainer's commit email on his commits (Q1).
