# Builder Window (0.3.0) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** A window that a player opens with a double-click, which finds the game, builds, and puts the files on the card or console.

**Architecture:** The window (PySide6) is a second program beside today's command-line builder and runs that builder as a child process. The builder prints machine-readable event lines for it (`--progress`). Everything but the widgets is plain Python without Qt, tested on its own.

**Tech Stack:** Python 3.12, PySide6-Essentials 6.8.3, certifi 2026.11.20, PyInstaller 6.22.3, pytest, pyftpdlib.

**Spec:** `docs/superpowers/specs/2026-12-29-nx-setup-gui-design.md`

## Global Constraints

- The build's steps and output do not change: the NRO from the window is byte-identical to the command line's.
- Qt is **6.8.3** on all systems (Windows 10 and 11 x64, macOS 14 or later on Apple silicon, Ubuntu 22.04 or newer). Only QtCore, QtGui and QtWidgets are imported.
- All command-line options and exit codes stay (0, 1, 2, 3, 64, 130). New ones only add.
- No console window appears on Windows, neither the builder's nor a compiler's.
- Nothing about the player or their PC is sent anywhere. The update check sends one GET to GitHub with the User-Agent `ff7-recomp-nx`.
- Player texts: plain words, no command names, no "Terminal", "Switch" and "Switch 2" for the consoles.
- Nothing is written beside the app: it may run from a read-only place (macOS runs downloaded apps from one).
- Public repository: no LAN address (examples use `192.0.2.20:5000`), no `/Volumes` or home path, no personal name, no game bytes. `python3 tools/release/public_scan.py tree` says 0 hits before each commit.
- Commits: explicit paths, no attribution lines. No pushes from tasks.
- Tests never touch the real data folder: every test passes its own `home`/`env` or sets `HOME`, `LOCALAPPDATA` and `XDG_DATA_HOME` to `tmp_path`.
- Python for tests: `$FF7_NX_STORE/venv/bin/python3` (3.14, no Qt) and, for the window's tests, `$FF7_NX_STORE/venv-gui/bin/python3` (3.12 with Qt, made in Task 8). One heavy build at a time.

## Review Focus

1. A game path or user name with spaces, apostrophes, accents or Japanese: everything works and shows it correctly (Tasks 3 and 6).
2. The remembered SD card isn't in when the window opens, and is put in afterwards: the field says so, and Build turns on by itself when the window is used again (Tasks 4 and 8).
3. Answers saved by 0.2.x, with French only, no console, or a broken file: the window opens with what is usable (Task 4).
4. The console falls asleep or the card is pulled out in the middle of a transfer: a plain reason within a minute, and Try again sends only the rest (Tasks 2, 3 and 8).
5. The window is killed or the PC logs off during a build: no compiler keeps running, and the next build goes on (Task 6).

## Files

| File | Purpose |
|---|---|
| `builder/ff7nx_window.py` | the window program's entry |
| `builder/ff7nx/settings.py` | data folder, `last.json`, path clean-up (from `guided.py`) |
| `builder/ff7nx/form.py` | the page's rules: what is valid, the messages, the options they make |
| `builder/ff7nx/events.py` | the event lines: written by the builder, read by the window |
| `builder/ff7nx/progress.py` | the bar and the time left |
| `builder/ff7nx/outcome.py` | a failure's kind to the player's sentence |
| `builder/ff7nx/runner.py` | runs, reads and stops the builder process; keeps the PC awake |
| `builder/ff7nx/updates.py` | the update check |
| `builder/ff7nx/window.py` | the widgets (the only file that imports Qt) |
| `builder/ff7nx/guided.py`, `tests/builder/test_guided.py` | deleted (Task 9) |

---

### Task 1: The builder's inputs

**Files:** Modify `builder/ff7nx/check.py`, `builder/ff7nx/steam.py`, `builder/ff7nx_build.py`. Test: `tests/builder/test_check.py`, `test_steam.py`, `test_cli.py`.

**Interfaces — Produces:**
- `check.Install.cfg: str` (the path of `ff7input.cfg`); `check.check_install` raises `InputError` when it is missing, with today's text from `_build`.
- `steam.Copy(path: str, install: check.Install | None, reason: str)` (dataclass) and `steam.find_copies(roots: list) -> list[Copy]`, usable ones first. `find_ff7(roots)` returns the usable ones' paths.
- `ff7nx_build.languages("fr") == ("en", "fr")`.

- [ ] **Step 1: Write the failing tests**

```python
def test_missing_pad_configuration_is_refused(steam_install):       # test_check.py
    os.unlink(steam_install / "ff7" / "workingdir" / "ff7input.cfg")
    with pytest.raises(check.InputError, match="ff7input.cfg"):
        check.check_install(str(steam_install))

def test_find_copies_names_an_unusable_copy(tmp_path):              # test_steam.py: two libraries, one with the 2013 exe
    good, bad = steam.find_copies(roots)
    assert (good.install is not None, good.reason) == (True, "")
    assert bad.install is None and "2013 Edition" in bad.reason
    assert steam.find_ff7(roots) == [good.path]

def test_english_is_always_built(capsys):                           # test_cli.py
    assert ff7nx_build.languages("fr,de") == ("en", "fr", "de")
    assert ff7nx_build.languages("de,en") == ("en", "de")
```

- [ ] **Step 2:** Run `"$PY" -m pytest -q tests/builder/test_check.py tests/builder/test_steam.py tests/builder/test_cli.py`. Expected: these three fail.
- [ ] **Step 3: Implement.** The `steam_install` fixture gets an `ff7input.cfg` beside `data`; `_build`'s own test for it goes. When English was added, `_build` logs `stage: English is added to the languages: the game does not start without its files`.
- [ ] **Step 4:** Run `"$PY" -m pytest -q tests/builder`. Expected: all pass.
- [ ] **Step 5: Commit** `builder: the whole folder check in one place, Steam's unusable copies named, English always built`

### Task 2: Transfers that survive a break

**Files:** Modify `builder/ff7nx/ftp.py`, `builder/ff7nx/sdcopy.py`. Test: `tests/builder/test_ftp_push.py`, `test_sdcopy.py`.

**Interfaces — Produces:**
- `Conn.put(local, remote, mtime=None, on_bytes=None)` and `FolderConn.put(...)` alike; `on_bytes(n: int)` is called for each block sent.
- `Conn.read_text(remote) -> str | None` and `FolderConn.read_text`; `Conn.write_text(remote, text)` alike (through `put`'s safe way).
- `ftp.CARD_ID = "/ff7-recomp-nx/card-id.txt"`; `Pushed(out, key, log=print)` stays, and `ftp.open_pushed(conn, out, address_key, log=print) -> Pushed`.
- `ftp.push(out, host, port, reseed=False, on_progress=None)`, `sdcopy.install_to(out, dest, reseed, log, on_progress=None)`; `on_progress(done: int, total: int)` in bytes, over `sd/` and `sd-seed/`, where a skipped or kept file counts as done.

**The card's identity:**

| On the card | Known to this `out/.pushed.json` | What is used |
|---|---|---|
| an id | yes, as `card:<id>` | its entries |
| an id | no (another PC wrote it) | nothing: every file is sent, and a new id is written |
| no id, or not 32 hex digits | – | the entries under the address or folder (as today), moved to a new id |

A new id (`uuid.uuid4().hex`) is written before any other file.

- [ ] **Step 1: Write the failing tests** (pyftpdlib as in the `card` fixture; `cut_after(n)` is a new helper that closes the connection after n bytes of a STOR)

```python
def test_a_cut_upload_leaves_no_file_under_its_name(card, tmp_path):
    out = make_out(tmp_path, seed={"ff7-recomp-nx/boosters.txt": b"x" * 100_000})
    with cut_after(5_000), pytest.raises(Exception): push(out)
    assert not card.exists("ff7-recomp-nx/boosters.txt")
    push(out); assert card.read("ff7-recomp-nx/boosters.txt") == b"x" * 100_000

def test_a_break_between_delete_and_rename_is_repaired(card, tmp_path): ...   # RNTO refused once: next push puts the file back
def test_player_settings_are_never_deleted(card, tmp_path): ...               # an existing seed file: no DELE, no STOR for it (server's command log)
def test_new_address_sends_nothing_again(card, tmp_path):
    push(out, port=A); rep = push(out, port=B)            # the same card folder behind another port
    assert (rep.uploaded, rep.skipped) == (0, N)
def test_wifi_after_sd_sends_nothing_again(card, tmp_path): ...               # install_to(out, folder), then push to the same folder
def test_a_card_another_pc_wrote_is_sent_whole(card, tmp_path): ...           # out A, out B, then A again: A uploads all, id differs each time
def test_a_card_without_id_keeps_todays_entries(card, tmp_path): ...          # .pushed.json with host:port entries: 0 uploaded, id written
def test_progress_counts_bytes_to_the_total(card, tmp_path):
    seen = []; push(out, on_progress=lambda d, t: seen.append((d, t)))
    assert seen[-1][0] == seen[-1][1] == total_size(out) and seen == sorted(seen)
```

- [ ] **Step 2:** Run `"$PY" -m pytest -q tests/builder/test_ftp_push.py tests/builder/test_sdcopy.py`. Expected: the new tests fail.
- [ ] **Step 3: Implement.** `Conn.put`: `STOR <remote>.part`; `DELE <remote>` (a 550 is fine); `RNFR`/`RNTO`; then `MFMT` as today. The delete comes first because the console's file system refuses to rename onto an existing file. A file left out by a break between the two is absent, so the next push sends it.
- [ ] **Step 4:** Run `"$PY" -m pytest -q tests/builder tests/nx`. Expected: all pass (`tools/nx/ftp.py` shares this code).
- [ ] **Step 5: Commit** `builder: a broken transfer leaves no half files, and a card is known again at a new address`

### Task 3: Event lines

**Files:** Create `builder/ff7nx/events.py`. Modify `builder/ff7nx_build.py`, `builder/ff7nx/lift.py`, `compile.py`, `stage.py`, `toolchain.py`. Test: `tests/builder/test_events.py`, `test_cli.py`, `test_toolchain.py`.

**Interfaces — Produces:**
- The option `--progress` (hidden from `--help`, described in `docs/BUILDER.md`). With it, stdout carries the log lines as today and lines `@ff7nx <JSON object>`, UTF-8, flushed:
  - `{"event": "step", "step": S}`, S one of `"translate"`, `"build"`, `"prepare"`, `"send"`
  - `{"event": "progress", "step": S, "done": int, "total": int}`, at most 5 a second plus the last one
  - `{"event": "end", "code": int, "kind": K, "message": str}`, always the last line; `message` is the log's failure text
- `events.write(stream, obj: dict)`; `events.read(line: str) -> dict | None` (None for a log line or broken JSON).
- `events.KINDS = ("ok", "stopped", "game", "package", "blocked", "disk_full", "card_full", "card_gone", "card_refused", "unreachable", "disconnected", "unknown")` and `events.kind(step: str, exc: BaseException) -> str`.
- With `--progress`, end of input on stdin means stop: the same as Ctrl-C (exit 130, kind `"stopped"`).

Kinds: `check.InputError` → game; `KitError`, or `ToolchainError` for a missing or incomplete `llvm/` → package; a compiler that was refused or killed by the system (`compile.blocked`) → blocked; `ENOSPC` → disk_full, in the copy to the card or as FTP 452 or 552 → card_full; `ENOENT`, `EIO`, `ENXIO` or `ENODEV` in the copy, or the folder gone → card_gone; `EPERM` or `EACCES` in the copy → card_refused; a refused, timed out or unroutable connection before login → unreachable; a connection lost later (`EOFError`, reset, timeout) → disconnected; anything else → unknown.

Units: translate counts the lift's three scripts; build counts objects to compile plus one for the link; prepare and send count bytes.

- [ ] **Step 1: Write the failing tests**

```python
@pytest.mark.parametrize("step,exc,kind", [...])        # one row for each case of the paragraph above
def test_kind(step, exc, kind): assert events.kind(step, exc) == kind

def test_build_events_in_order(...):                    # fake kit and compiler, --sd, --progress
    ev = run(...); assert [e["step"] for e in ev if e["event"] == "step"] == ["translate", "build", "prepare", "send"]
    assert ev[-1] == {"event": "end", "code": 0, "kind": "ok", "message": ""}
    for s in ("build", "prepare", "send"): assert last(ev, s)["done"] == last(ev, s)["total"]
def test_without_progress_output_is_unchanged(...): ... # no line starts with "@ff7nx"
def test_end_of_input_stops_the_build(...): ...         # a compiler that sleeps 60 s; stdin closed: exit 130 within 5 s, no *.tmp object left (POSIX)
def test_events_carry_any_path(...): ...                # an FF7 folder named "L'été 日本 (x)": the end message holds it unharmed
def test_player_texts_send_nobody_to_a_terminal(): ...  # frozen: toolchain's hints hold neither "xattr" nor "Terminal"
```

- [ ] **Step 2:** Run `"$PY" -m pytest -q tests/builder/test_events.py tests/builder/test_cli.py`. Expected: the new tests fail.
- [ ] **Step 3: Implement.** stdout is set to UTF-8 with `--progress`. The stdin watcher is a daemon thread; it raises SIGINT with `os.kill(os.getpid(), SIGINT)` on POSIX, which wakes a waiting main thread, and with `signal.raise_signal` on Windows, where the window's hard stop (Task 6) covers a wait that isn't woken. Frozen, the two hints read: `macOS stopped the compiler. Open System Settings > Privacy & Security, allow it there, then press Build again.` and, mid-run, `The system stopped the compiler: it may have run short of memory. Close other programs and press Build again.`
- [ ] **Step 4:** Run `"$PY" -m pytest -q tests/builder`. Expected: all pass.
- [ ] **Step 5: Commit** `builder: --progress prints the steps, how far they are and why a build ended`

### Task 4: Settings and the page's rules

**Files:** Create `builder/ff7nx/settings.py`, `builder/ff7nx/form.py`. Modify `builder/ff7nx/guided.py` (imports what moved). Test: `tests/builder/test_settings.py`, `test_form.py`.

**Interfaces**
- Consumes: Task 1's `steam.Copy`, `check.check_install`; `ftp.parse_target`; `sdcopy.inside`.
- Produces, `settings`: `data_dir(platform, env, home)`, `clean_path(s, platform, home)`, `drive_root(s)`, `folders(dd, console) -> (out, work)` (moved from `guided`, same results); `load(dd) -> dict`, `save(dd, answers: dict)` (atomic). Keys: today's `console`, `ff7`, `target` (`"sd"` or `"ftp"`), `sd`, `ftp`, `languages`; `sd` and `ftp` are now both kept.
- Produces, `form`:

```python
@dataclass
class Field:
    ok: bool
    text: str = ""      # what is said beside the field; "" says nothing
@dataclass
class Answers:
    ff7: str = ""; console: str = ""; target: str = "sd"; sd: str = ""; ftp: str = ""; languages: tuple = ("en",)

def first_answers(saved: dict, copies: list) -> Answers
def check_game(path: str, copies: list) -> Field          # reads the exe: called off the window's thread
def check_target(a: Answers, out: str) -> Field
def check_space(a: Answers, install, out: str, usage=shutil.disk_usage) -> str   # "" or why there is too little
def ready(a: Answers, game: Field) -> bool
def argv(a: Answers, out: str, work: str, send_only: bool = False) -> list[str]  # always holds --progress
```

Texts (exact):

| Case | Text |
|---|---|
| found in Steam | `✓ Found in Steam` |
| chosen and usable | `✓ This is the right version` |
| nothing found | `The game wasn't found. In Steam, right-click FINAL FANTASY VII, choose Manage > Browse local files, then choose that folder here.` |
| the card's folder is empty | `Choose the SD card.` |
| the remembered folder is not there | `The SD card isn't in this computer, or it has another name now.` |
| no `switch` and no `atmosphere` folder | `This doesn't look like a Switch's SD card, but you can use it.` (valid) |
| a bad address | `Type the address the FTP app on your console shows, such as 192.0.2.20:5000.` |
| too little space | `There isn't enough space on <the SD card/this computer>: about <n> GB is needed, <m> GB is free.` |

Space: this computer needs 2 GB when `work/lift` is absent and 1 GB otherwise, plus the game's data when it lies on another drive than `out`. The card needs the game's data plus 200 MB, or 200 MB when it already holds `ff7-recomp-nx/game`. Over Wi-Fi the card isn't measured.

- [ ] **Step 1: Write the failing tests:** one for each row of the table, and

```python
def test_first_time_no_console(): a = form.first_answers({}, [copy]); assert (a.ff7, a.console, a.target, a.languages) == (copy.path, "", "sd", ("en",))
def test_answers_of_02x(): ...      # {"ff7","target":"ftp","ftp","languages":"fr"}: languages ("en","fr"); no console key: "switch2", as guided read it
def test_broken_or_odd_file(): ...  # b"\xff{", "[]", an unknown console, languages 5: usable parts kept, no exception
def test_both_targets_are_kept(): ...            # save with sd and ftp, load: both there
def test_ready_needs_all(): ...                  # each of the game, console, target missing in turn: False
def test_argv_is_the_command_line():
    assert form.argv(Answers(ff7=G, console="switch1", target="ftp", ftp="192.0.2.20:5000", languages=("en","de")), O, W) == [
        "--console","switch1","--ff7",G,"--out",O,"--work",W,"--languages","en,de","--ftp","192.0.2.20:5000","--progress"]
    assert form.argv(same, O, W, send_only=True) == ["--push-only","--console","switch1","--out",O,"--ftp","192.0.2.20:5000","--progress"]
def test_unusable_steam_copy_is_named(): ...     # only a 2013 copy in Steam: check_game's text is its reason
```

- [ ] **Step 2:** Run `"$PY" -m pytest -q tests/builder/test_settings.py tests/builder/test_form.py`. Expected: fail, no such modules.
- [ ] **Step 3: Implement both modules.**
- [ ] **Step 4:** Run `"$PY" -m pytest -q tests/builder`. Expected: all pass, `test_guided.py` too.
- [ ] **Step 5: Commit** `builder: the window's settings and rules`

### Task 5: The bar, the time left and the endings

**Files:** Create `builder/ff7nx/progress.py`, `builder/ff7nx/outcome.py`. Test: `tests/builder/test_progress.py`, `test_outcome.py`.

**Interfaces — Produces:**
- `progress.Bar(send_only=False, console="switch1", target="sd", clock=time.monotonic)` with `feed(event: dict)`, `fraction: float` (0 to 1, never lower than before), `title: str`, `time_left: str`.
- `outcome.Outcome(title: str, text: str, retry: bool, log: bool)` and `outcome.describe(end: dict, target: str, platform: str) -> Outcome`.

Weights: translate 15, build 65, prepare 5, send 15; with `send_only`, send alone. Titles: `Step 1 of 4: Translating the game`, `Step 2 of 4: Building the game for Switch 2`, `Step 3 of 4: Preparing the files`, `Step 4 of 4: Copying to the SD card` or `Step 4 of 4: Sending over Wi-Fi`; with `send_only`, the part after the colon.

Time left: for build and send only, after 20 s and 3% of the step, from the step's own average speed: `About <n> minutes left in this step` (rounded up; from 1 minute down, `Less than a minute left in this step`), otherwise `""`.

`retry` is true for a failure in the send step (the end event follows a `send` step) and for a stop there; `log` is true for every failure except game, unreachable, card_refused on macOS, and stopped.

| Kind | Text |
|---|---|
| ok, SD card | `Eject the SD card and put it in your console. Hold R while you start any game to open the homebrew menu, choose ff7-recomp-nx, and press Play.` |
| ok, Wi-Fi | the same from `Hold R` on |
| game | the message itself |
| package | `Some of this program's files are missing. Unzip the whole download again and start it from there.` |
| blocked | the message's last line; on Windows: `Your antivirus or Windows stopped a part of this program. Allow it there, then press Build again.` |
| disk_full | `This computer's disk is full. Make some space and press Build again: the finished work is kept.` |
| card_full | `The SD card is full. Make some space on it, then press Try again.` |
| card_gone | `The SD card can't be reached any more. Put it back in, then press Try again.` |
| unreachable | `The console doesn't answer. Check that its FTP app is open, that the address is the one it shows, and that both are on the same network.` On macOS also: `If it still fails, look in System Settings > Privacy & Security > Local Network: this app must be allowed there.` |
| disconnected | `The connection to the console was lost. Keep its FTP app open and the console awake, then press Try again.` |
| stopped, in the send step | `The files on the card aren't complete, so the game may not start. Press Try again to send the rest.` |
| stopped, before | `Stopped. The next build goes on from here.` |
| unknown | the message's first line |
| card_refused, on macOS (elsewhere the message's first line) | `macOS doesn't let this app use the SD card. Allow it in System Settings > Privacy & Security > Files and Folders, then press Try again.` |

- [ ] **Step 1: Write the failing tests:** one for each row of the table (both platforms where they differ), and `test_bar_never_goes_back`, `test_cached_build_jumps` (no build progress, then prepare: at least 0.80), `test_no_time_before_20_seconds`, `test_time_left_text` (30% of build after 180 s: `About 7 minutes left in this step`), `test_send_only_is_the_whole_bar`, `test_refused_removable_disk`.
- [ ] **Step 2:** Run them. Expected: fail, no such modules.
- [ ] **Step 3: Implement.**
- [ ] **Step 4:** Run `"$PY" -m pytest -q tests/builder/test_progress.py tests/builder/test_outcome.py`. Expected: pass.
- [ ] **Step 5: Commit** `builder: the progress bar's arithmetic and the endings in plain words`

### Task 6: Running and stopping the builder

**Files:** Create `builder/ff7nx/runner.py`. Modify `builder/ff7nx/frozen.py`. Test: `tests/builder/test_runner.py`.

**Interfaces**
- Consumes: Task 3's lines.
- Produces: `frozen.builder_cmd() -> list[str]` (the command-line builder: beside the window's executable on macOS, in the package's `files/` elsewhere, `[sys.executable, builder/ff7nx_build.py]` from source).
- `runner.Runner(cmd: list, on_event, on_line, on_end, env=None)` with `start()`, `stop()`, `running: bool`. The callbacks come from the reader thread; `on_end(end: dict)` comes exactly once, also when the builder dies without an end event (`{"event": "end", "code": code, "kind": "unknown", "message": <the last log line>}`).

- [ ] **Step 1: Write the failing tests** (a small Python script stands in for the builder and starts a grandchild that sleeps)

```python
def test_events_and_lines_are_separated(...): ...
def test_stop_ends_the_whole_tree(...):        # the script ignores SIGINT: gone within 8 s, the grandchild too; kind "stopped"
def test_a_dead_window_stops_the_build(...):   # a parent process that uses Runner is killed with SIGKILL: script and grandchild gone within 10 s
def test_end_comes_once_when_the_builder_dies(...): ...
def test_any_path_in_the_arguments(...): ...   # "L'été 日本 (x)" arrives unharmed, and in a log line too
```

- [ ] **Step 2:** Run them. Expected: fail, no such module.
- [ ] **Step 3: Implement.** stdin is a pipe kept open, so a dead window closes it (Task 3 stops the build then); stdout is read as UTF-8 with `errors="replace"`, stderr joined to it. POSIX: `start_new_session=True`; `stop()` sends SIGINT to the group, after 5 s SIGKILL. Windows: `CREATE_NO_WINDOW`, and a job object with `JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE` (ctypes); `stop()` closes stdin, after 5 s ends the job. While it runs the PC stays awake: macOS `caffeinate -i -w <pid>`, Windows `SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED)` from the reader thread, Linux `systemd-inhibit --what=idle:sleep` around a waiting child when it exists, else nothing.
- [ ] **Step 4:** Run `"$PY" -m pytest -q tests/builder/test_runner.py`. Expected: pass, in under a minute.
- [ ] **Step 5: Commit** `builder: the window's build process, stopped as a whole`

### Task 7: The update check

**Files:** Create `builder/ff7nx/updates.py`. Test: `tests/builder/test_updates.py`.

**Interfaces — Produces:** `updates.Release(version: str, url: str)`; `updates.check(current: str, fetch=None, log=print) -> Release | None`; `updates.https_context() -> ssl.SSLContext` (the system's certificates and certifi's).

- [ ] **Step 1: Write the failing tests:** newer (`0.3.1` over `0.3.0`, `0.10.0` over `0.9.0`) gives a `Release`; the same, an older one, a draft, a pre-release, `current="dev"` (and `fetch` isn't called), broken JSON, a missing tag, a tag that isn't `nx-v<n.n.n>`, HTTP 403 and a timeout give None, each with one log line except `dev`; a release candidate `0.3.0-rc1` is older than `0.3.0`; an `html_url` not under `https://github.com/zakthompson/ff7-recomp-nx/releases/` gives None; the request has exactly the headers `User-Agent: ff7-recomp-nx` and `Accept: application/vnd.github+json`.
- [ ] **Step 2:** Run them. Expected: fail, no such module.
- [ ] **Step 3: Implement:** `GET https://api.github.com/repos/zakthompson/ff7-recomp-nx/releases/latest`, timeout 10 s, at most 1 MB read.
- [ ] **Step 4:** Run them. Expected: pass.
- [ ] **Step 5: Commit** `builder: the update check`

### Task 8: The window

**Files:** Create `builder/ff7nx/window.py`, `builder/ff7nx_window.py`, `tests/builder/gui/conftest.py`, `tests/builder/gui/test_window.py`, `tools/nx/gui_venv.sh` (makes `$FF7_NX_STORE/venv-gui`: Python 3.12 with the pins of Task 10), `tools/nx/window_shots.py`. Modify `tools/nx_check.sh` (a step `pytest_gui`; without the venv it is a listed skip).

**Interfaces**
- Consumes: Tasks 4 to 7, as their Interfaces blocks give them.
- Produces: `window.MainWindow(dd: str, platform: str, find_copies, make_runner, check_update)`, all injected so that tests need no Steam, builder or network; `ff7nx_window.main(argv) -> int`; the window program's `--self-test FILE` (Task 10 extends the checks): writes `PASS <name>` or `FAIL <name>: <why>` lines to FILE (a windowed program has no console), exit 0 or 1.

What the widgets do is spec section 4; its sketches are the layout. Points it leaves open:
- Object names for the tests: `game`, `gameBrowse`, `gameNote`, `switch1`, `switch2`, `toSd`, `sd`, `sdBrowse`, `toFtp`, `ftp`, `targetNote`, `en`, `fr`, `de`, `es`, `build`, `banner`, `download`, `stepTitle`, `bar`, `timeLeft`, `details`, `cancel`, `endTitle`, `endText`, `retry`, `openLog`, `back`.
- The game's check and the Steam search run on a worker thread; an answer for a path that is no longer in the field is dropped.
- The target is checked again whenever the window becomes active.
- Build creates the data folder and `out` (so `builder.log` always exists), saves the answers, checks the space, and over Wi-Fi tries `ftp.connect(host, port, timeout=5)`. No answer: `The console doesn't answer` with the buttons `Go back` and `Build anyway`.
- The window's own log is `<data folder>/window.log`, started anew each time.
- The line at the bottom: the version, `Project page` (opens the repository) and `Licences` (opens the folder with the texts in `frozen.app_dir()`).
- One window at a time: `QLockFile` on `<data folder>/window.lock`; a second one says `The builder is already open.` and ends.

- [ ] **Step 1: Write the failing tests** (`QT_QPA_PLATFORM=offscreen`; `pytest.importorskip("PySide6")`; a `FakeRunner` whose events the test feeds)

```python
def test_first_start(win): ...                 # game filled in, no console ticked, English ticked and disabled, build disabled
def test_build_turns_on_when_all_is_valid(win): ...
def test_card_put_in_later(win): ...           # the folder appears, the window is activated: build enabled, note gone
def test_slow_check_of_an_old_path_is_dropped(win): ...
def test_whole_run(win): ...                   # events of all four steps, end ok: title "Done", the text of Task 5, no retry
@pytest.mark.parametrize("kind", events.KINDS)
def test_each_ending(win, kind): ...           # retry and openLog visible as outcome.describe says
def test_try_again_sends_only(win): ...        # the address changed first: argv is form.argv(..., send_only=True) with the new one
def test_cancel_while_sending_asks(win): ...   # "No" keeps running; "Yes" calls stop() once; the end says the card isn't complete
def test_close_during_a_build_asks(win): ...
def test_details_show_the_log_lines(win): ...
def test_console_does_not_answer(win): ...     # Go back: no runner; Build anyway: a runner
def test_update_banner(win): ...               # none: hidden; Release: text "Version 0.3.1 is available." and the opened URL
def test_second_window(tmp_path): ...
def test_answers_are_saved_and_come_back(win): ...
```

- [ ] **Step 2:** Run `bash tools/nx/gui_venv.sh`, then `"$FF7_NX_STORE/venv-gui/bin/python3" -m pytest -q tests/builder/gui`. Expected: fail, no such module.
- [ ] **Step 3: Implement** the window, then the entry. No style sheets and no fixed colours; the notes' ✓ and warnings are words, not colours alone.
- [ ] **Step 4:** Run the same command. Expected: all pass, in under a minute.
- [ ] **Step 5: Pictures.** `tools/nx/window_shots.py OUT` renders the page (first time, filled in, unusable game, banner), the build, each kind of ending and the questions, light and dark, as PNGs with made-up paths. Look at each: nothing cut off, nothing overlapping, the longest texts included.
- [ ] **Step 6: Commit** `builder: the window`

**Gate: the pictures go to the maintainer for the look and the wording. Tasks 9 to 11 go on meanwhile.**

### Task 9: The text questions go

**Files:** Delete `builder/ff7nx/guided.py`, `tests/builder/test_guided.py`. Modify `builder/ff7nx_build.py`, `builder/ff7nx/lift.py`, `steam.py`. Test: `tests/builder/test_cli.py`.

- [ ] **Step 1: Write the failing test:** `main([])`, on a terminal or not, prints the short usage and `To build with a window, open ff7-recomp-nx (the app this program came with).` and returns 64; it reads no input.
- [ ] **Step 2:** Run it. Expected: fail.
- [ ] **Step 3: Implement:** `_guided`, `guided_run`, `PushProgress` and `PROGRESS_SECONDS` go. Tests in `test_guided.py` that pin moved functions (`data_dir`, `clean_path`, `drive_root`, `parse_target`) move to `test_settings.py` and `test_ftp_push.py`; the Ctrl-C log test moves to `test_cli.py`.
- [ ] **Step 4:** Run `"$PY" -m pytest -q tests/builder` and `git grep -n guided -- builder tools tests`. Expected: all pass, no hits.
- [ ] **Step 5: Commit** `builder: the questions in the console are gone`

### Task 10: The packages

**Files:** Modify `builder/ff7nx-builder.spec`, `builder/ff7nx/frozen.py`, `builder/ff7nx/selftest.py`, `tools/release/make_package.py`, `tools/release/requirements-release.in` and `.txt`, `tools/release/THIRD-PARTY-NOTICES.md`. Create `builder/icon/ff7-recomp-nx.icns` and `.ico` (made from `docs/images/icon.svg`), licence texts in `tools/release/licenses/package/{qt,pyside6,certifi}/`. Test: `tests/builder/test_frozen.py`, `tests/release/test_make_package.py`.

**Layouts** (tried with a small stand-in on macOS on 2026-12-29: both start, and the inner builder runs):

```
ff7-recomp-nx-<V>-windows-x64/         ff7-recomp-nx.app/Contents/
  ff7-recomp-nx.exe                      MacOS/ff7-recomp-nx, MacOS/ff7nx-builder
  README.md                              Frameworks/          (Python, Qt)
  files/                                 Resources/llvm/  Resources/kit/
    ff7nx-builder.exe  llvm/  kit/       Resources/README.md  LICENSE  THIRD-PARTY-NOTICES.md  licenses/
    LICENSE  THIRD-PARTY-NOTICES.md      Info.plist
    licenses/  (Python, Qt)
```
Linux is as Windows, without `.exe`. The macOS zip's root holds only `ff7-recomp-nx.app`.

**Interfaces — Produces:**
- `frozen.app_dir()`: the folder with `llvm/` and `kit/`: `files/` on Windows and Linux, `Contents/Resources` on macOS, for both programs.
- `make_package.assemble_app(app, llvm, kits, version, out) -> str`: copies the `.app` and puts LLVM, the kits and the texts into it, with all of today's refusals; `make_package.zip_app(app, version, out) -> str`. On the command line: `--assemble` (with `--dist` the `.app`) and `--zip-app APP`. Windows and Linux keep today's call.

- [ ] **Step 1: Write the failing tests:** the arcnames of each layout; the macOS zip has one root; `ld.lld` stays a symlink in the `.app` and in its zip; a needle in a file of the `.app` is refused; a missing window program is refused; `app_dir()` for both programs on each platform.
- [ ] **Step 2:** Run `"$PY" -m pytest -q tests/builder/test_frozen.py tests/release/test_make_package.py`. Expected: the new tests fail.
- [ ] **Step 3: Implement.** Spec: two `Analysis`; the window's `EXE(console=False, contents_directory="files")`; the builder's `EXE(console=True, contents_directory=".")` in a `COLLECT` of its own, moved into `files/` by `make_package.py` (on macOS both in one `COLLECT` with the same `contents_directory`, then `BUNDLE`). The builder's analysis excludes PySide6. From Qt's plugins only `platforms` (the system's own and `offscreen`; on Linux `xcb`, `wayland*`), `styles`, `platformthemes`, `wayland-*` and `xcbglintegrations` stay; Qt's translations and QtNetwork, QtSvg, QtQml, QtQuick, QtPdf and QtVirtualKeyboard go. `Info.plist`: bundle identifier `io.github.zakthompson.ff7-recomp-nx`, `LSMinimumSystemVersion` 14.0, `NSHighResolutionCapable`, the version, `NSRemovableVolumesUsageDescription`: `To copy the game to your SD card.`, `NSLocalNetworkUsageDescription`: `To send the game to your console over Wi-Fi.`
- [ ] **Step 4: The window's self-test** checks: the window opens; the inner builder's `--version` equals its own; `app_dir()` holds LLVM and both kits; an HTTPS request to `api.github.com` with `updates.https_context()` completes its handshake (any HTTP status passes).
- [ ] **Step 5: Licences.** Entries for Qt 6.8.3 (LGPL-3.0; with the third-party parts in the packed libraries), PySide6 and shiboken6 6.8.3 (LGPL-3.0) and certifi (MPL-2.0). `docs/RELEASING.md`'s source archive gains qtbase 6.8.3, qtwayland 6.8.3 (Linux) and pyside-setup 6.8.3.
- [ ] **Step 6:** Build the macOS app here with the current kits, run both self-tests from the unzipped copy, and note the zip's size against 0.2.2's. Expected: every line PASS; at most 40 MB more.
- [ ] **Step 7:** Run `"$PY" -m pytest -q tests/builder tests/release`. Expected: all pass.
- [ ] **Step 8: Commit** `release: packages with the window, on macOS one app`

### Task 11: The workflows

**Files:** Modify `.github/workflows/release.yml`, `.github/workflows/ci.yml`. Test: `tests/release/test_release_workflow.py`.

- [ ] **Step 1: Write the failing tests:** CI installs `PySide6-Essentials==6.8.3` and runs `tests/builder/gui`; every package job runs the window's `--self-test` and prints its file; the macOS job staples and validates before it makes the final zip; the minos step covers Qt.
- [ ] **Step 2:** Run `"$PY" -m pytest -q tests/release/test_release_workflow.py`. Expected: fail.
- [ ] **Step 3: CI:** the pin; on Linux `libegl1 libgl1 libxkbcommon0 libdbus-1-3 libfontconfig1`; `QT_QPA_PLATFORM=offscreen`.
- [ ] **Step 4: Release, Windows and Linux:** the new paths. Linux installs `libxcb-cursor0` and the other xcb libraries before PyInstaller and fails when `libxcb-cursor` isn't in the bundle; the window's self-test runs under `xvfb-run` with `QT_QPA_PLATFORM=xcb`. `pe_imports.py` runs over the bundle too, allowing the runtime DLLs the bundle itself holds.
- [ ] **Step 5: Release, macOS:** the unsigned tar holds `ff7-recomp-nx.app` and `llvm`, and the member check follows. Order: `make_package.py --assemble`; sign every Mach-O file, the deepest first; the frameworks' version folders; `ff7nx-builder`; the app itself last; `codesign --verify --strict --deep`; zip; notarize; `xcrun stapler staple` and `validate` on the app; `make_package.py --zip-app` for the final zip. Gatekeeper on the quarantined copy: `spctl --assess --type execute -vv` on the app says `source=Notarized Developer ID`; clang and lld are checked as today. As today, no pip, PyInstaller or fetch_llvm in this job.
- [ ] **Step 6:** Run `"$PY" -m pytest -q tests/release`. Expected: all pass.
- [ ] **Step 7: Commit** `ci, release: the window tested on each system, the macOS app stapled`

### Task 12: Documents

**Files:** Modify `README.md` (Install, Updating, the roadmap), `docs/BUILDER.md`, `docs/RELEASING.md`, `docs/release/unreleased.md`, `docs/NX_NOTES.md`. Create `docs/images/builder.png` (from Task 8's pictures).

- [ ] **Step 1: README, Install:** download; **unzip it first**; open `ff7-recomp-nx` (Windows: `ff7-recomp-nx.exe`, More info, Run anyway); choose; Build; the picture. The `cd`, `./ff7nx-builder` and `xattr` lines go. Updating: open the new version and press Build. Short and non-technical.
- [ ] **Step 2: `docs/BUILDER.md`:** where the command-line builder is now on each system, `--progress`, English always added, the card's id file. `docs/RELEASING.md`: the new checks and the hand test of Task 13. `docs/release/unreleased.md`: the window, the two fixes, the command line's new place.
- [ ] **Step 3:** Run `"$PY" -m pytest -q tests/release` and `python3 tools/release/public_scan.py tree`. Expected: all pass, 0 hits.
- [ ] **Step 4: Commit** `docs: the builder has a window`

### Task 13: The real thing

No product code; findings go back to their task.

- [ ] **Step 1:** On the Mac, from the packaged app with `HOME` set to a scratch folder and a scratch folder as the SD card: a first build for Switch, cancelled in the middle of compiling (no compiler left after 8 s), then built to the end. The NRO's SHA-256 equals the one from `ff7nx-builder` with the same kit and options. Note each step's time and set Task 5's weights to them when one is off by more than 10 points.
- [ ] **Step 2:** Trouble by hand: the scratch card on a small disk image that fills up, and one that is ejected during the copy; then Try again. Expected: the texts of Task 5, and only the rest is copied.
- [ ] **Step 3:** Queue in `docs/NX_CONSOLE_QUEUE.md`, for each console's FTP app: a transfer cancelled in the middle, Try again, a changed address (nothing sent again), then the game starts with its old settings. Note the time of a full transfer against 0.2.2's: renames may cost at most 10% more.
- [ ] **Step 4:** `bash tools/nx_check.sh --fast`, then the whole-branch review. Expected: all steps pass.
- [ ] **Step 5:** After the maintainer's word on merging: the release candidate as `docs/RELEASING.md` gives it. **By the maintainer, before publishing:** from the downloaded zip on a Mac and on a Windows PC: open, choose, build and play, once to an SD card and once over Wi-Fi with one transfer cancelled and tried again.
