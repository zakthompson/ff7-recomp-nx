# The builder

Most people only need the builder's window (see the [README](../README.md#install)). This page lists the builder's files
and the options of the command-line builder, which the window runs for each build.

## Where the builder keeps its files

The builder keeps its work and your choices in a folder of its own, outside the package:

| PC | The builder's folder |
|---|---|
| Windows | `%LOCALAPPDATA%\ff7-recomp-nx` |
| macOS | `~/Library/Application Support/ff7-recomp-nx` |
| Linux | `$XDG_DATA_HOME/ff7-recomp-nx`, else `~/.local/share/ff7-recomp-nx` |

There, the window keeps:

- `out/` (for a Switch 1 `out-switch1/`): the files for the SD card, `builder.log`, and `.pushed.json`, the record of
  what was copied or sent to which card;
- `work/` (for a Switch 1 `work-switch1/`): the caches;
- `last.json`: your choices, saved when you press Build (the text questions of 0.2.x used the same file);
- `window.log`: the window's own log, started anew each time it opens (attach it if the window itself misbehaves, or if
  **Open the log's folder** shows you this one);
- `window.lock`: there while the window is open, so that there is only one.

On the SD card, `ff7-recomp-nx/card-id.txt` holds a random name by which the builder knows the card, so that a new Wi-Fi
address or drive letter doesn't send everything again. If you delete it, the next copy or transfer sends every file
(your settings files are kept). A file gets its real name on the card only once it has arrived whole.

## The command-line builder

It is in the package, beside what the window uses:

| PC | The command-line builder |
|---|---|
| Windows | `files\ff7nx-builder.exe` in the unzipped folder |
| macOS | `ff7-recomp-nx.app/Contents/MacOS/ff7nx-builder` |
| Linux | `files/ff7nx-builder` in the unzipped folder |

Below, `ff7nx-builder` stands for that path. It asks no questions: without options it prints its usage and exits (64).

## Options

`--help` lists them. The usual ones:

For a Switch 1:

```
ff7nx-builder --console switch1 --ff7 "<FF7 folder>" --out out-switch1 --sd <SD card root>
ff7nx-builder --console switch1 --ff7 "<FF7 folder>" --out out-switch1 --ftp <console-ip>:5000
```

For a Switch 2:

```
ff7nx-builder --console switch2 --ff7 "<FF7 folder>" --out out-switch2 --sd <SD card root>
ff7nx-builder --console switch2 --ff7 "<FF7 folder>" --out out-switch2 --ftp <console-ip>:5000
```

To send a finished build again, and to check the PC:

```
ff7nx-builder --push-only --out <the --out folder> --ftp <console-ip>:5000
ff7nx-builder --self-test --console switch1
```

- `--console switch1` or `--console switch2`: the console the files are for. **Without it the builder makes the Switch 2
  files,** and says so in its first and last lines; they are of no use on a Switch 1.
- `--ff7 DIR`: your FINAL FANTASY VII folder. `--kit` defaults to the package's own kit for the console.
- `--out DIR` (default `./ff7nx-out`): where the card's files are laid out. `--work DIR` (default `<out>/.work`): the
  caches; a successful build removes the old unpacked kits and object folders in it. Use the same `--out` each time,
  so later builds reuse the work, and **a folder of its own for each console**: a build for the other console in the
  same folder deletes most of the first one's work, and that build starts over the next time. Run only one builder at
  a time for each work folder: a second one deletes files that the first is still using, and the first one's build
  fails.
- `--sd DIR`: copy the result to a folder laid out as the SD card's root. `--ftp HOST:PORT`: push it to the console's
  FTP server. Both can be given. With neither, copy `out/sd` and `out/sd-seed` to the card's root yourself (the
  `sd-seed` files only where the card has none).
- `--languages en,fr,de,es` (default: all four; English is always included, also when the list leaves it out),
  `--jobs N` (parallel compiles; default `$FF7NX_JOBS`, else 3),
  `--reseed` (overwrite the card's settings files with fresh ones), `--copy` (copy the game files, never link them).
- `--push-only`: send an `--out` folder that a finished build staged, without building (to retry a failed push). It
  refuses a folder that was never fully staged, and then sends nothing.
- `--self-test`: checks that this PC can build, with no FF7 folder needed: the lifter's Python packages, clang
  compiling a sample, ld.lld linking it, the NRO writer, the kit, and the builder running a lift script itself. It
  prints PASS or FAIL for each of its six checks and writes only to a temporary folder.
- `--version`: the builder's version.
- `--progress` (not in `--help`): for a program that runs the builder. Its stdout, in UTF-8, then also has lines
  `@ff7nx {json}`:
  - `{"event": "step", "step": S}`: a step begins. S is `translate`, `build`, `prepare` or `send` (once for each of
    `--sd` and `--ftp`, not at all without one; the only step with `--push-only`).
  - `{"event": "progress", "step": S, "done": n, "total": n}`: how far it is, only good as a share of `total`.
    `translate` counts parts of 1,000 by the time they take: most are the lifter's own count of functions, the rest
    are the ends of its three scripts. `build` counts all objects and the link, and starts at the objects that are there
    already. `prepare` counts bytes, and `send` bytes and more for each file (2 MiB on a card, 512 KiB over FTP), since
    a small file takes longer than its bytes tell; a file that the card has counts whole. With such files there is also
    `"found": n`: how much of `done` they are, which says nothing about the speed. A step whose work is all done already
    may have none.
  - `{"event": "end", "code": n, "kind": K, "message": "..."}`: always the last line, with the exit code and the log's
    failure text (for `blocked`, only what to do about it). K is `ok`, `stopped`, `game`, `package`, `blocked`,
    `disk_full`, `card_full`, `card_gone`, `card_refused`, `unreachable`, `disconnected` or `unknown`.

  Keep the builder's stdin open: its end stops the build, as Ctrl-C does. On macOS and Linux a builder that was started
  in a session of its own, and that is still there 15 seconds later, ends itself and all it started by force. The wording
  of the other lines may change.

Exit codes: 0 done; 1 a build step failed (or a self-test check did); 2 the FF7 folder was refused; 3 the kit or the
compiler was refused; 64 a usage error; 130 the build was stopped with Ctrl-C ("Stopped."). Every step logs a
`[builder] <step>: ...` line, kept in `<out>/builder.log` too.
