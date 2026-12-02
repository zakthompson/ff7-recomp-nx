# Switch notes

What the console has shown us, newest first. Each entry names where it came from: a log, a run,
a header. `docs/NOTES.md` keeps the Windows/Android history.

## Console setup

- **FTP** (2026-12-02, `tools/nx/ftp.py` against the console): the Switch 2 runs an ftpd at
  `192.168.1.27:1337` that takes an anonymous login. FEAT lists MDTM, MLST
  (`Type*;Size*;Modify*;Perm*;UNIX.mode;`), PASV, SIZE, TVFS and UTF8, but not MFMT. It reports
  mtimes in UTC but can't set them, so `ftp.py sync` counts a file as unchanged when its size
  matches and the remote copy is no older than the local one. A missing file gives
  `450 failed to open file` on RETR. The console's clock was about 7 s ahead of the Mac's.
- **Test loop**: Claude builds the program, uploads it with `tools/nx/ftp.py`, and says what to
  test. Zak launches it from the homebrew menu (in title takeover) and says when FTP is back
  up. Claude then reads the logs from `/ff7-recomp-nx/logs/`.

## Testing

One entry point, `bash tools/nx_check.sh [--fast | --full]`. It runs every step of its tier
(it doesn't stop at the first failure), writes each step's output to
`logs/nx_check-<time>/<step>.log`, prints a pass/fail table and exits nonzero if any step
failed.

- **fast** (the default; a few minutes): the guest-cast lint
  (`tools/lint_guest_casts.py` over `external/pcrecomp/runtime/{win32hle,recomp32}` and
  `src/{hle,host,mods,interp,ffnx_bridge}`; it must report 0 findings, so the tree is held to
  it, not only the tool), pytest on `tests/lint` and `tests/nx`, `tools/test_guest_mem.sh`,
  `tools/run_pcrecomp_selftests.sh`, `tools/test_mods.sh` and `tests/nx/test_setup_guard.sh`
  (`tools/setup.sh`'s unexported-work guard, on scratch repos).
- **full** (every engine change and every upstream pick; long): fast, then
  `tools/build_headless_mac.sh`, `tools/run_headless_mac.sh --all-bases` (window bases
  0x10000000000, 0x18000000000 and 0x10080000000, plus the save-state cycle),
  `tools/interp_difftest.sh 6000 4` and `tools/build_headless_android_flat.sh` (the flat,
  Android arm64 NDK build of the headless runner: a link check, it doesn't run on the Mac).

Prerequisites, checked before anything runs (a missing one is listed and the check exits 2):
the repo venv's python (`$FF7_NX_STORE/venv/bin/python3`, which `tools/env.sh` sets as
`$PY`; a system-python fallback doesn't count) with pytest, and Docker running (the flat-memory
runs use the `gcc:14` image). For full also `game/ff7_en.exe`, cmake and ninja, and an Android
NDK under `~/Library/Android/sdk/ndk/` (the newest is used; `FF7_FLAT_NDK` overrides).

The scripts are bash: run them as `bash tools/<name>.sh`, not from zsh. `tools/env.sh` can be
sourced from zsh as well (to get `$PY` and `$HOST_CC` in an interactive shell).
`tools/test_guest_mem.sh --no-docker` skips its Docker runs explicitly (logged); without the
flag, a missing Docker is a failure.

## Memory spike (Task 9)

`tools/nx/memspike` → `/switch/ff7-recomp-nx/ff7nx-memspike.nro`. Its log is
`/ff7-recomp-nx/logs/memspike.txt`.

### Findings

(Pending Zak's run of the spike.)
