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

## Memory spike (Task 9)

`tools/nx/memspike` → `/switch/ff7-recomp-nx/ff7nx-memspike.nro`. Its log is
`/ff7-recomp-nx/logs/memspike.txt`.

### Findings

(Pending Zak's run of the spike.)
