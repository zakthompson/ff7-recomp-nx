"""--progress: the `@ff7nx {json}` lines a window reads (builder/ff7nx/events.py) in a build on a fake kit, install and
LLVM: the steps, how far they are, and at the end why it ended. What stops a build (the end of stdin, a reader that is
gone) is tested on the builder as a program of its own: it signals its own process."""
import ctypes
import errno
import ftplib
import os
import shutil
import subprocess
import sys
import threading
import time
import types

import pytest

import ff7nx_build
from conftest import (FAKE_EXE, FAKE_LIFT_SOURCES, FAKE_RUN_LIFT, ROOT, fake_ld, fakecc_calls, make_fake_kit,
                      make_fake_llvm, sha1, write)
from ff7nx import check, events, frozen, ftp, lift, outcome, sdcopy
from ff7nx.check import check_install
from ff7nx.compile import CompileError, CompilerBlocked, compile_guest
from ff7nx.kit import open_kit
from ff7nx.kitformat import KitError
from ff7nx.lift import LiftError, ensure_lift
from ff7nx.link import LinkError, LinkerBlocked
from ff7nx.toolchain import ToolBlocked, ToolchainError, find_toolchain
from test_cache import _ended

ODD = "L'été 日本 (x)"


def oserror(code):
    return OSError(code, os.strerror(code))


# ---- why a build ended ----
@pytest.mark.parametrize("step,exc,kind", [
    ("check", check.InputError("no game"), "game"),
    ("check", oserror(errno.EIO), "unknown"),
    ("kit", KitError("damaged"), "package"),
    ("kit", oserror(errno.ENOSPC), "disk_full"),
    ("toolchain", ToolchainError("no clang"), "package"),
    ("toolchain", ToolBlocked("clang could not be run"), "blocked"),
    ("lift", KitError("no manifests"), "package"),
    ("lift", ToolchainError("no capstone"), "unknown"),   # a source run's Python, not llvm/
    ("lift", LiftError("exit 1"), "unknown"),
    ("lift", oserror(errno.ENOSPC), "disk_full"),
    ("compile", CompilerBlocked("signal 9"), "blocked"),
    ("compile", CompileError("exit 1"), "unknown"),
    ("compile", oserror(errno.ENOSPC), "disk_full"),
    ("link", oserror(errno.ENOSPC), "disk_full"),
    ("link", LinkError("the link failed (exit 1)"), "unknown"),
    ("link", LinkerBlocked("the link failed (signal 9)"), "blocked"),
    ("stage", oserror(errno.ENOSPC), "disk_full"),
    ("stage", oserror(errno.ENOENT), "unknown"),
    ("stage", oserror(errno.EACCES), "unknown"),
    ("sd", oserror(errno.ENOSPC), "card_full"),
    ("sd", oserror(errno.ENOENT), "card_gone"),
    ("sd", oserror(errno.EIO), "card_gone"),
    ("sd", oserror(errno.ENXIO), "card_gone"),
    ("sd", oserror(errno.ENODEV), "card_gone"),
    ("sd", sdcopy.FolderGone("not there"), "card_gone"),
    ("sd", sdcopy.SdCopyError("inside the build's own folder"), "unknown"),
    ("sd", oserror(errno.EPERM), "card_refused"),
    ("sd", oserror(errno.EACCES), "card_refused"),
    ("ftp", ftp.ConnectFailed("Connection refused"), "unreachable"),
    ("ftp", ftplib.error_temp("452 Insufficient storage space"), "card_full"),
    ("ftp", ftplib.error_perm("552 Exceeded storage allocation"), "card_full"),
    ("ftp", oserror(errno.ENOSPC), "disk_full"),   # .pushed.json, on this computer
    ("ftp", EOFError(), "disconnected"),
    ("ftp", oserror(errno.ECONNRESET), "disconnected"),
    ("ftp", oserror(errno.EPIPE), "disconnected"),
    ("ftp", TimeoutError("timed out"), "disconnected"),
    ("ftp", oserror(errno.EHOSTUNREACH), "disconnected"),
    ("ftp", oserror(errno.ENETDOWN), "disconnected"),
    ("ftp", ftplib.error_temp("421 Service not available, closing the connection"), "disconnected"),
    ("ftp", ftplib.error_perm("550 Permission denied"), "unknown"),
    ("ftp", ftp.FtpToolError("nothing staged"), "unknown"),
    ("compile", EOFError(), "unknown"),
    ("compile", KeyboardInterrupt(), "stopped"),
    ("", ValueError("a bug"), "unknown"),
])
def test_kind(step, exc, kind):
    assert events.kind(step, exc) == kind
    assert kind in events.KINDS


# ---- the lines ----
class Clock:
    now = 100.0

    def __call__(self):
        return self.now


class Lines(list):
    """A stream that keeps what is written, one entry for each write that is flushed."""
    buf = ""

    def write(self, s):
        self.buf += s

    def flush(self):
        self.append(self.buf)
        self.buf = ""


def test_write_and_read():
    out = Lines()
    obj = {"event": "end", "code": 1, "kind": "unknown", "message": f"{ODD}\n  | two lines \udce9"}
    events.write(out, obj)
    (line,) = out
    assert line.startswith("@ff7nx {") and line.endswith("}\n") and line.count("\n") == 1
    line.encode("utf-8")   # a name that isn't valid text (Linux) must not stop the line
    assert events.read(line) == obj
    assert events.read(line.rstrip("\n") + "\r\n") == obj
    for other in ("[builder] check: fine", "", "@ff7nx", "@ff7nx {", "@ff7nx [1]", "@ff7nx 3", "@ff7nxt {}",
                  "[builder] lift: | @ff7nx {}"):
        assert events.read(other) is None, other


def test_progress_five_a_second_and_the_last():
    clock, out = Clock(), Lines()
    ev = events.Events(out, clock=clock)
    ev.step("build")
    for i in range(1001):   # 10 s, 100 a second
        clock.now = 100 + i / 100
        ev.progress(i, 1000)
    ev.progress(1000, 1000)   # said already
    got = [events.read(line) for line in out]
    assert got[:2] == [{"event": "step", "step": "build"},
                       {"event": "progress", "step": "build", "done": 0, "total": 1000}]
    assert got[-1] == {"event": "progress", "step": "build", "done": 1000, "total": 1000}
    assert 40 <= len(got) <= 53, len(got)
    ev.step("prepare")
    ev.progress(1, 1, found=1)   # a new step's first is written at once
    assert events.read(out[-1]) == {"event": "progress", "step": "prepare", "done": 1, "total": 1, "found": 1}


def test_events_off_do_nothing():
    ev = events.Events()
    ev.step("build")
    ev.progress(1, 2)
    ev.end(0, "ok", "")
    assert not ev.on


# ---- a build in this process ----
def run(capfd, argv, **env):
    """main(argv + --progress): (exit code, the events, the other lines of stdout, stderr)."""
    code = ff7nx_build.main([*map(str, argv), "--progress"], env=env)
    cap = capfd.readouterr()
    lines = cap.out.splitlines()
    ev = [e for e in map(events.read, lines) if e]
    assert events.read(lines[-1]) == ev[-1] and ev[-1]["event"] == "end", lines[-3:]
    assert [e["event"] for e in ev].count("end") == 1
    assert ev[-1]["code"] == code and ev[-1]["kind"] in events.KINDS
    return code, ev, [x for x in lines if not events.read(x)], cap.err


def build(kit, ff7, llvm, out, *extra):
    return ["--kit", kit, "--ff7", ff7, "--llvm", llvm, "--out", out, *extra]


def steps(ev):
    return [e["step"] for e in ev if e["event"] == "step"]


def progress(ev, step):
    return [(e["done"], e["total"]) for e in ev if e["event"] == "progress" and e["step"] == step]


def size_of(*folders):
    return sum(os.path.getsize(os.path.join(dp, n)) for d in folders for dp, _, ns in os.walk(d) for n in ns)


def size_of_input(out):
    """The one seed file that the stage takes from the game as it is."""
    return os.path.getsize(out / "sd-seed" / "ff7-recomp-nx" / "game" / "ff7input.cfg")


def work_of(*folders):
    """What a copy to a folder counts: a file's bytes and what a file costs."""
    return size_of(*folders) + sdcopy.FolderConn.file_cost * sum(len(ns) for d in folders for _, _, ns in os.walk(d))


def end(code, kind, message):
    return {"event": "end", "code": code, "kind": kind, "message": message}


@pytest.fixture
def card(tmp_path):
    d = tmp_path / "card"
    d.mkdir()
    return d


def test_build_events_in_order(steam_install, kit_dir, llvm_dir, tmp_path, card, capfd):
    out = tmp_path / "out"
    argv = build(kit_dir, steam_install, llvm_dir, out, "--sd", card)
    code, ev, _, err = run(capfd, argv)
    assert code == 0 and err == ""
    assert steps(ev) == ["translate", "build", "prepare", "send"]
    assert ev[-1] == end(0, "ok", "")
    n = len(FAKE_LIFT_SOURCES) + 1   # and the link
    totals = {"translate": lift.WHOLE, "build": n, "prepare": size_of(out / "sd") + size_of_input(out),
              "send": work_of(out / "sd", out / "sd-seed")}
    for s, total in totals.items():
        p = progress(ev, s)
        assert p[0] == (0, total) and p[-1] == (total, total) and p == sorted(set(p)), (s, p)
    # each step's progress comes after its own step event
    order = [e["step"] for e in ev[:-1]]
    assert order == sorted(order, key=["translate", "build", "prepare", "send"].index)

    code, ev, _, _ = run(capfd, argv)   # everything cached, staged and on the card
    assert code == 0 and steps(ev) == ["translate", "build", "prepare", "send"]
    assert progress(ev, "translate") == [] and progress(ev, "build") == [(n - 1, n), (n, n)]
    assert progress(ev, "prepare")[-1] == (totals["prepare"],) * 2 and progress(ev, "send")[-1] == (totals["send"],) * 2


def test_no_send_step_without_a_target(steam_install, kit_dir, llvm_dir, tmp_path, capfd):
    code, ev, _, _ = run(capfd, build(kit_dir, steam_install, llvm_dir, tmp_path / "out"))
    assert code == 0 and steps(ev) == ["translate", "build", "prepare"]


def test_what_the_card_has_is_said(steam_install, kit_dir, llvm_dir, tmp_path, card, capfd):
    """The window measures the speed without it."""
    out = tmp_path / "out"
    argv = build(kit_dir, steam_install, llvm_dir, out, "--sd", card)
    sends = lambda ev: [e for e in ev if e["event"] == "progress" and e["step"] == "send"]   # noqa: E731
    _, ev, _, _ = run(capfd, argv)
    assert not any("found" in e for e in sends(ev))   # an empty card
    _, ev, _, _ = run(capfd, argv)
    assert all(e.get("found", 0) == e["done"] for e in sends(ev)) and sends(ev)[-1]["found"] == sends(ev)[-1]["total"]


def test_push_only_has_only_send_once_for_each_target(tmp_path, card, capfd, monkeypatch):
    out = tmp_path / "out"
    write(str(out / "sd" / "x.bin"), b"12345")
    write(str(out / ".staged"), b"kit: v1\nconsole: switch1\nstaged: t\n")

    def push(out, host, port, reseed=False, on_progress=None):
        on_progress(0, 7)
        on_progress(7, 7)
        return ftp.SyncReport(uploaded=1)

    monkeypatch.setattr(ff7nx_build.ftp, "push", push)
    code, ev, _, _ = run(capfd, ["--push-only", "--out", out, "--sd", card, "--ftp", "192.0.2.20:5000"])
    one = 5 + sdcopy.FolderConn.file_cost
    assert code == 0 and steps(ev) == ["send", "send"]
    assert progress(ev, "send") == [(0, one), (one, one), (0, 7), (7, 7)]


def test_without_progress_output_is_unchanged(steam_install, kit_dir, llvm_dir, tmp_path, card, capfd):
    """Not an event line, and with --progress the same lines beside the events, on the screen and in the log."""
    import re
    out = tmp_path / "out"
    argv = build(kit_dir, steam_install, llvm_dir, out, "--sd", card)
    same = lambda text: re.sub(r"\b\d+s\b", "Ns", text).splitlines()   # noqa: E731  (how long a step took)

    def clean():
        shutil.rmtree(out)
        shutil.rmtree(card)
        card.mkdir()

    assert ff7nx_build.main([str(x) for x in argv], env={}) == 0
    plain, plain_log = capfd.readouterr(), (out / "builder.log").read_text()
    assert "@ff7nx" not in plain.out + plain.err + plain_log
    clean()
    _, _, lines, err = run(capfd, argv)
    assert same("\n".join(lines)) == same(plain.out) and err == plain.err
    assert same((out / "builder.log").read_text()) == same(plain_log)


def test_progress_is_hidden_and_shortens_nothing(capfd):
    assert ff7nx_build.main(["--help"], env={}) == 0
    text = capfd.readouterr().out
    assert "--progress" not in text and "English is always included" in " ".join(text.split())
    a = ff7nx_build.parse_args(["--p", "--out", "o", "--ftp", "192.0.2.20:5000"], {})   # as before: --push-only
    assert a.push_only
    code, ev, _, _ = run(capfd, ["--version"])
    assert (code, ev) == (0, [end(0, "ok", "")])


# ---- the end, for each way out ----
def failure(log_text):
    """The log's failure text: from the `failed:` or `refused:` line on, without the prefixes."""
    lines = log_text.splitlines()
    i, sep = next((i, s) for i, x in enumerate(lines) for s in (": failed: ", ": refused: ") if s in x)
    return "\n".join([lines[i].split(sep, 1)[1]] + [x.removeprefix("[builder] ") for x in lines[i + 1:]])


def test_end_of_a_refused_folder(kit_dir, llvm_dir, tmp_path, capfd):
    ff7 = tmp_path / ODD
    ff7.mkdir()
    code, ev, _, err = run(capfd, build(kit_dir, ff7, llvm_dir, tmp_path / "out"))
    assert code == 2 and ev == [end(2, "game", failure(err))] and str(ff7) in ev[0]["message"]


def test_end_without_llvm(steam_install, kit_dir, tmp_path, capfd):
    code, ev, _, err = run(capfd, build(kit_dir, steam_install, tmp_path / "nope", tmp_path / "out"))
    assert ev == [end(3, "package", failure(err))]


def test_end_of_a_failed_compile_keeps_its_lines(steam_install, llvm_dir, tmp_path, capfd):
    kit = make_fake_kit(tmp_path, lift_error=True)
    code, ev, _, err = run(capfd, build(kit, steam_install, llvm_dir, tmp_path / "out"))
    assert steps(ev) == ["translate", "build"] and ev[-1] == end(1, "unknown", failure(err))
    message = ev[-1]["message"].splitlines()
    assert message[0].startswith("recomp_0001.c failed (exit 1)") and len(message) > 20
    assert ev[-1]["message"] == failure((tmp_path / "out" / "builder.log").read_text())


@pytest.mark.skipif(sys.platform == "win32", reason="a signal kill (SIGKILL) is POSIX's")
def test_end_of_a_killed_compiler(steam_install, llvm_dir, tmp_path, capfd):
    kit = make_fake_kit(tmp_path, extra={"lift/tools/run_lift.py": lifter("#sigkill")})
    out = tmp_path / "out"
    code, ev, _, _ = run(capfd, build(kit, steam_install, llvm_dir, out))
    log = (out / "builder.log").read_text()
    assert "was killed by signal 9" in log and "objects were compiled before it stopped" in log
    assert ev[-1] == end(1, "blocked", killed_hint(llvm_dir))


def killed_hint(llvm_dir):
    """What the end event says of a tool killed in the middle of the build: the hint alone (macOS: the log's)."""
    from ff7nx import toolchain
    return toolchain.MIDRUN_HINT.format(folder=llvm_dir) if sys.platform == "darwin" else toolchain.PLAYER_MIDRUN_HINT


# Windows plays only itself: its tools have other names (bin/clang.exe). Nothing is "killed" there: Windows has no
# signals, and a program that another one ended has an exit code like a failed one's
BLOCKED = ([("win32", "denied"), ("win32", "virus")] if sys.platform == "win32" else
           [(p, how) for p in ("darwin", "linux") for how in ("denied", "killed")])


def refusal(how):
    """The error of a program that the system refuses to start, on Windows in Windows' own words."""
    if sys.platform == "win32":
        return ctypes.WinError({"denied": 5, "virus": 225}[how])   # ERROR_ACCESS_DENIED, ERROR_VIRUS_INFECTED
    return PermissionError(errno.EPERM, "Operation not permitted")


@pytest.mark.parametrize("platform,how", BLOCKED)
@pytest.mark.parametrize("tool", ["clang", "ld.lld"])
def test_a_blocked_tool_ends_with_the_hint_alone(platform, tool, how, steam_install, kit_dir, llvm_dir, tmp_path, capfd,
                                                 monkeypatch):
    """A compiler or linker that the system refuses to start, or kills, in the frozen app's words: the sentences the
    window shows, without the compiler's output, its "  | " or how many objects there are. The log has all of it."""
    from conftest import tool as path_of
    from ff7nx import toolchain
    real, refused = subprocess.Popen, refusal(how)
    target = path_of(llvm_dir, tool)

    class Popen(real):
        def __init__(self, cmd, **kw):
            blocked = cmd[0] == target and "--version" not in cmd
            if blocked and how != "killed":
                raise refused
            super().__init__([sys.executable, "-c", "print('its output')"] if blocked else cmd, **kw)
            self.blocked = blocked

        def communicate(self, *a, **k):
            out = super().communicate(*a, **k)
            if self.blocked:
                self.returncode = -9
            return out

        def poll(self):
            return -9 if self.blocked and self.returncode is not None else super().poll()

    monkeypatch.setattr(subprocess, "Popen", Popen)
    monkeypatch.setattr(sys, "platform", platform)
    monkeypatch.setattr(ff7nx_build, "PYTHON_CMD", [sys.executable])
    monkeypatch.setattr(sys, "frozen", True, raising=False)
    monkeypatch.setattr(sys, "_MEIPASS", str(tmp_path / "files"), raising=False)
    _, ev, _, _ = run(capfd, build(kit_dir, steam_install, llvm_dir, tmp_path / "out"))
    if how == "killed":
        want = toolchain.PLAYER_MIDRUN_HINT
    elif platform == "darwin":
        want = toolchain.PLAYER_QUARANTINE_HINT
    else:
        want = f"{target} could not be run ({refused.strerror})"
    assert ev[-1] == end(1, "blocked", want)
    if platform == "win32":   # what the window makes of it: Windows' sentence alone
        said = outcome.describe(ev[-1], steps(ev)[-1], "sd", platform)
        assert said.text == outcome.WINDOWS_BLOCKED.replace("{again}", "Build again") and said.log


# ---- a disk that fills up inside a child: the builder sees only its exit code ----
SCRIPT = "lift/tools/run_lift.py"


def failing_build(step, tmp_path):
    """(kit, llvm) of a build that fails in the step's child."""
    if step == "lift":
        return make_fake_kit(tmp_path, extra={SCRIPT: b"import sys\nsys.exit(3)\n"}), make_fake_llvm(tmp_path)
    if step == "compile":
        return make_fake_kit(tmp_path, lift_error=True), make_fake_llvm(tmp_path)
    llvm = make_fake_llvm(tmp_path)
    fake_ld(os.path.join(llvm, "bin", "ld.lld"), exit_code=1, say="ld.lld: error: failed")
    return make_fake_kit(tmp_path), llvm


@pytest.mark.parametrize("step", ["lift", "compile", "link"])
@pytest.mark.parametrize("free,kind", [(0, "disk_full"), (ff7nx_build.DISK_FULL_BELOW - 1, "disk_full"),
                                       (ff7nx_build.DISK_FULL_BELOW, "unknown"), (None, "unknown")])
def test_a_full_disk_in_a_child(step, free, kind, steam_install, tmp_path, capfd, monkeypatch):
    asked = []

    def disk_usage(path):
        asked.append(str(path))
        if free is None:
            raise PermissionError(errno.EACCES, "Permission denied")
        return types.SimpleNamespace(free=free)

    monkeypatch.setattr(ff7nx_build.shutil, "disk_usage", disk_usage)
    kit, llvm = failing_build(step, tmp_path)
    work = tmp_path / "another drive"
    code, ev, _, err = run(capfd, build(kit, steam_install, llvm, tmp_path / "out", "--work", work))
    assert (code, ev[-1]["kind"]) == (1, kind) and asked == [str(work)]
    assert ev[-1]["message"] == failure(err)


def test_a_full_disk_is_not_looked_for_elsewhere(steam_install, kit_dir, llvm_dir, tmp_path, capfd, monkeypatch):
    """Not after a stop, nor in a step whose errors say it themselves."""
    monkeypatch.setattr(ff7nx_build.shutil, "disk_usage", lambda path: pytest.fail("asked"))
    argv = build(kit_dir, steam_install, llvm_dir, tmp_path / "out")
    for module, name, exc, kind in ((ff7nx_build.guest, "compile_guest", KeyboardInterrupt(), "stopped"),
                                    (ff7nx_build.stage, "stage_sd", ff7nx_build.stage.StageError("x"), "unknown")):
        with monkeypatch.context() as m:
            m.setattr(module, name, lambda *a, exc=exc, **k: (_ for _ in ()).throw(exc))
            assert run(capfd, argv)[1][-1]["kind"] == kind


@pytest.mark.parametrize("said", ["OSError: [Errno 28] No space left on device",
                                  "error: There is not enough space on the disk."])
@pytest.mark.parametrize("step", ["lift", "link"])
def test_a_child_that_says_the_disk_is_full(step, said, steam_install, tmp_path, capfd):
    """Its file may be gone by the time the builder looks at the free space."""
    kit, llvm = failing_build(step, tmp_path)
    if step == "lift":
        shutil.rmtree(kit)
        kit = make_fake_kit(tmp_path, extra={SCRIPT: f"print({said!r})\nraise SystemExit(1)\n".encode()})
    else:
        fake_ld(os.path.join(llvm, "bin", "ld.lld"), exit_code=1, say=said)
    _, ev, _, _ = run(capfd, build(kit, steam_install, llvm, tmp_path / "out"))
    assert ev[-1]["kind"] == "disk_full"


# ---- no child reads the builder's stdin ----
def test_every_child_gets_an_empty_stdin():
    """With --progress a thread waits for the end of the stdin pipe. On Windows a child that starts with that pipe can
    hang until the wait is over, so each start in the builder's code says stdin=subprocess.DEVNULL. runner.py is the
    window's side: it holds the other end of that pipe."""
    import ast
    import glob
    starts = []
    for path in glob.glob(os.path.join(ROOT, "builder", "**", "*.py"), recursive=True):
        if os.path.basename(path) == "runner.py":
            continue
        with open(path, encoding="utf-8") as f:
            tree = ast.parse(f.read())
        for n in ast.walk(tree):
            if isinstance(n, ast.Call) and ast.unparse(n.func) in (
                    "subprocess.run", "subprocess.Popen", "subprocess.Popen.__init__", "subprocess.call",
                    "subprocess.check_call", "subprocess.check_output", "os.system", "os.popen"):
                stdin = next((ast.unparse(k.value) for k in n.keywords if k.arg == "stdin"), None)
                starts.append((f"{os.path.basename(path)}:{n.lineno}", stdin))
    assert len(starts) >= 8, starts
    assert [s for s in starts if s[1] != "subprocess.DEVNULL"] == []


def test_a_build_starts_no_child_on_its_stdin(steam_install, kit_dir, llvm_dir, tmp_path, capfd, monkeypatch):
    seen, real = [], subprocess.Popen

    class Popen(real):
        def __init__(self, cmd, **kw):
            seen.append((os.path.basename(cmd[0]), kw.get("stdin")))
            super().__init__(cmd, **kw)

    monkeypatch.setattr(subprocess, "Popen", Popen)
    assert run(capfd, build(kit_dir, steam_install, llvm_dir, tmp_path / "out"))[0] == 0
    # the lift's package probe and three scripts, two version checks, the compiles, the link
    assert len(seen) == 4 + 2 + len(FAKE_LIFT_SOURCES) + 1, seen
    assert {stdin for _, stdin in seen} == {subprocess.DEVNULL}, seen


@pytest.mark.parametrize("argv,said,kind", [
    ([], "the following arguments are required: ", "unknown"),
    (["--nonsense"], "", "unknown"),
    (["--out", "o", "--sd", "{gone}"], "--sd {gone}: no such folder (is the SD card in?)", "card_gone"),
    (["--push-only", "--out", "o", "--sd", "{gone}"], "--sd {gone}: no such folder (is the SD card in?)", "card_gone"),
    (["--push-only", "--out", "o"], "--push-only pushes a staged --out folder", "unknown"),
])
def test_end_of_a_usage_error(argv, said, kind, tmp_path, capfd):
    gone = str(tmp_path / "gone")
    code, ev, _, err = run(capfd, [x.replace("{gone}", gone) for x in argv])
    assert code == 64 and len(ev) == 1 and ev[0]["kind"] == kind
    assert ev[0]["message"].startswith(said.replace("{gone}", gone))
    assert err.endswith(f"error: {ev[0]['message']}\n")   # the line that is printed, without the program's name


def test_end_of_an_unexpected_error(steam_install, kit_dir, llvm_dir, tmp_path, capfd, monkeypatch):
    def broken(*a, **k):
        raise ValueError("a bug")

    monkeypatch.setattr(ff7nx_build.link, "link_nro", broken)
    code, ev, _, err = run(capfd, build(kit_dir, steam_install, llvm_dir, tmp_path / "out"))
    assert ev[-1] == end(1, "unknown", "ValueError: a bug")
    assert "Traceback" in err and "Traceback" in (tmp_path / "out" / "builder.log").read_text()
    with pytest.raises(ValueError, match="a bug"):   # without --progress: Python's own, as before
        ff7nx_build.main([str(x) for x in build(kit_dir, steam_install, llvm_dir, tmp_path / "out")], env={})


def test_end_when_the_log_cannot_be_written(steam_install, kit_dir, llvm_dir, tmp_path, capfd, monkeypatch):
    """The disk is full, and so for builder.log too: the failure can't be logged, but the end event comes."""
    def full(self, line):
        if "compile: " in line:
            raise oserror(errno.ENOSPC)

    monkeypatch.setattr(ff7nx_build.Log, "file_only", full)
    code, ev, _, _ = run(capfd, build(kit_dir, steam_install, llvm_dir, tmp_path / "out"))
    assert ev[-1] == end(1, "disk_full", os.strerror(errno.ENOSPC))


@pytest.mark.parametrize("where, computer, card_, kind", [
    ("record", 0, 1 << 30, "disk_full"), ("card", 1 << 30, 0, "card_full"),
    ("card", 0, 0, "card_full"), ("card", None, 0, "card_full"),
    ("card", 500 << 20, 800 << 20, "card_full"),   # a big file didn't fit; its .part is gone by now
])
@pytest.mark.parametrize("push_only", [False, True])
def test_end_when_there_is_no_room_in_the_copy(where, computer, card_, kind, push_only, steam_install, kit_dir,
                                               llvm_dir, tmp_path, card, capfd, monkeypatch):
    """The card, or this computer's own disk, where the copy's record and the log are."""
    out = tmp_path / "out"
    if push_only:
        write(str(out / "sd" / "x.bin"), b"12345")
        write(str(out / ".staged"), b"kit: v1\nconsole: switch1\nstaged: t\n")

    def full(self, *a, **k):
        raise oserror(errno.ENOSPC)

    def disk_usage(path):
        free = {str(out): computer, str(card): card_}[str(path)]
        if free is None:
            raise oserror(errno.EIO)
        return types.SimpleNamespace(free=free)

    monkeypatch.setattr(*{"record": (ftp.Pushed, "save"), "card": (sdcopy.FolderConn, "put")}[where], full)
    monkeypatch.setattr(ff7nx_build.shutil, "disk_usage", disk_usage)
    code, ev, _, _ = run(capfd, ["--push-only", "--out", out, "--sd", card] if push_only else
                         build(kit_dir, steam_install, llvm_dir, out, "--sd", card))
    assert steps(ev)[-1] == "send" and (code, ev[-1]["kind"]) == (1, kind)


def test_end_when_the_card_goes(steam_install, kit_dir, llvm_dir, tmp_path, card, capfd, monkeypatch):
    """What a system says then differs (macOS: no permission to make the folder again): the folder is looked at."""
    def taken_out(self, *a, **k):
        shutil.rmtree(card)
        raise oserror(errno.EACCES)

    monkeypatch.setattr(sdcopy.FolderConn, "_store", taken_out)
    code, ev, _, _ = run(capfd, build(kit_dir, steam_install, llvm_dir, tmp_path / "out", "--sd", card))
    assert steps(ev)[-1] == "send" and (code, ev[-1]["kind"]) == (1, "card_gone")


@pytest.mark.parametrize("then, kind", [("another device", "card_gone"), ("not ready", "card_gone"),
                                        ("the same", "card_refused")])
@pytest.mark.parametrize("push_only", [False, True])
def test_end_when_the_card_leaves_its_empty_folder(then, kind, push_only, steam_install, kit_dir, llvm_dir, tmp_path,
                                                   card, capfd, monkeypatch):
    """For a moment after an eject macOS still has the folder, on its own disk and not writable. "The same": a folder
    of the computer's own disk that can't be written to."""
    out, real, gone = tmp_path / "out", os.stat, []
    if push_only:
        write(str(out / "sd" / "x.bin"), b"12345")
        write(str(out / ".staged"), b"kit: v1\nconsole: switch1\nstaged: t\n")

    def stat(path, *a, **k):
        st = real(path, *a, **k)
        if gone and path == str(card):
            if then == "not ready":
                raise oserror(errno.EACCES)
            if then == "another device":
                return os.stat_result([st.st_mode, st.st_ino, st.st_dev + 1, *st[3:10]])
        return st

    def taken_out(self, *a, **k):
        gone.append(True)
        raise oserror(errno.EACCES)

    monkeypatch.setattr(os, "stat", stat)
    monkeypatch.setattr(sdcopy.FolderConn, "_store", taken_out)
    code, ev, _, _ = run(capfd, ["--push-only", "--out", out, "--sd", card] if push_only else
                         build(kit_dir, steam_install, llvm_dir, out, "--sd", card))
    assert steps(ev)[-1] == "send" and (code, ev[-1]["kind"]) == (1, kind)


def test_end_when_the_console_does_not_answer(steam_install, kit_dir, llvm_dir, tmp_path, capfd):
    import socket
    with socket.socket() as s:   # a port of this computer that nobody listens on, once this is closed
        s.bind(("127.0.0.1", 0))
        port = s.getsockname()[1]
    code, ev, _, err = run(capfd, build(kit_dir, steam_install, llvm_dir, tmp_path / "out", "--ftp",
                                        f"127.0.0.1:{port}"))
    assert steps(ev)[-1] == "send" and ev[-1] == end(1, "unreachable", failure(err))


def test_end_of_a_stop(steam_install, kit_dir, llvm_dir, tmp_path, capfd, monkeypatch):
    def interrupted(*a, **k):
        raise KeyboardInterrupt

    monkeypatch.setattr(ff7nx_build.guest, "compile_guest", interrupted)
    code, ev, lines, _ = run(capfd, build(kit_dir, steam_install, llvm_dir, tmp_path / "out"))
    assert code == 130 and ev[-1] == end(130, "stopped", "Stopped.") and lines[-1] == "Stopped."


# ---- how far, in the steps' own code ----
def test_lift_counts_its_scripts(kit_dir, steam_install, tmp_path):
    """Each by its time, and in the first one the lifter's own count (the fake one's "3/3")."""
    seen = []
    kit, inst = open_kit(kit_dir, str(tmp_path / "work")), check_install(str(steam_install))
    for _ in range(2):   # the second is cached: nothing to count
        ensure_lift(kit, inst, str(tmp_path / "work"), [sys.executable], log=lambda m: None,
                    on_progress=lambda *a: seen.append(a))
        assert seen == [(n, 1000) for n in (0, 895, 945, 950, 1000)]


@pytest.mark.parametrize("says, counted", [
    (["[*] 1/4 lifted (0s)", "[*] 2/4 lifted (1s)", "[*] 1/4 lifted (1s)", "[*] 3/4 lifted (2s)"], [332, 520, 707]),
    (["[*] 1/4 lifted", "[*] 5/4 lifted (1s)", "[*] 0/0 lifted (1s)", "[*] -1/4 lifted", "[*] lifted 2 of 4 (1s)",
      "2/4 lifted (1s)", "[*] 9" + "9" * 5000 + "/4 lifted (1s)", "[*] 2/4 (1s)"], [332]),
    ([], []),
])
def test_lift_follows_the_lifters_count(says, counted, steam_install, tmp_path):
    """A line in other words changes nothing, and the count never falls. The end of each script counts anyway."""
    script = lifter("", before=f"print({chr(10).join(says)!r})\n").replace(b'print("[*] 3/3 lifted (0s)")', b"")
    kit = open_kit(make_fake_kit(tmp_path, extra={"lift/tools/run_lift.py": script}), str(tmp_path / "work"))
    seen, lines = [], []
    ensure_lift(kit, check_install(str(steam_install)), str(tmp_path / "work"), [sys.executable], log=lines.append,
                on_progress=lambda *a: seen.append(a))
    assert seen == [(n, 1000) for n in (0, *counted, 945, 950, 1000)]
    assert [x for x in lines if x[8:] in says] == ["lift: | " + x for x in says]   # the log has them as they are


def test_compile_counts_all_objects(kit_dir, llvm_dir, tmp_path):
    kit, tc = open_kit(kit_dir, str(tmp_path / "work")), find_toolchain({}, llvm_dir)
    for i in range(5):
        write(str(tmp_path / "gen" / f"recomp_{i:04d}.c"), b"int f;\n")
    seen = []

    def go():
        seen.clear()
        compile_guest(kit, tc, str(tmp_path / "gen"), str(tmp_path / "obj"), 2, False,
                      on_progress=lambda *a: seen.append(a))
        return seen

    assert go() == [(i, 5) for i in range(6)]
    os.remove(tmp_path / "obj" / "recomp_0003.o")
    assert go() == [(4, 5), (5, 5)]   # a build that goes on starts where the last one was
    assert go() == [(5, 5)]


# ---- the builder as a program: what stops it ----
# the real __main__ block, with the checks' hash standing for the fake exe's
DRIVER = f"""import runpy, sys
sys.path.insert(0, {os.path.join(ROOT, 'builder')!r})
from ff7nx import check
check.STEAM_102_SHA1 = {sha1(FAKE_EXE)!r}
sys.argv[0] = {os.path.join(ROOT, 'builder', 'ff7nx_build.py')!r}
runpy.run_path(sys.argv[0], run_name="__main__")
"""


def lifter(line, count=3, only=None, before=""):
    """The fake lift script, whose sources (or only the one numbered) hold line; before: code it runs first."""
    text = FAKE_RUN_LIFT.format(error=False).replace("range(3)", f"range({count})")
    where = "True" if only is None else f"i == {only}"
    mark = "        if ERROR and i == 1:"
    return (before + text.replace(mark, f"        if {where}:\n            f.write({line + chr(10)!r})\n{mark}")).encode()


class Program:
    """The builder run as a window runs it: stdin a pipe that stays open, stdout read line by line."""

    def __init__(self, argv, tmp_path, **env):
        self.err = tmp_path / "stderr.txt"
        with open(self.err, "wb") as err:
            self.p = subprocess.Popen([sys.executable, "-c", DRIVER, *map(str, argv), "--progress"],
                                      stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=err,
                                      env={**os.environ, **env}, start_new_session=True)   # as the window does it
        self.lines = []

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.p.kill()
        self.p.wait()
        for f in (self.p.stdin, self.p.stdout):
            f.close()

    def until(self, wanted):
        """Reads lines until wanted(event) of one."""
        for raw in self.p.stdout:
            self.lines.append(raw.decode("utf-8"))
            e = events.read(self.lines[-1])
            if e and wanted(e):
                return
        pytest.fail(f"the builder ended first: {self.lines[-5:]} {self.err.read_text()}")

    def rest(self):
        self.lines += [raw.decode("utf-8") for raw in self.p.stdout]
        return [e for e in map(events.read, self.lines) if e]

    def ended_within(self, seconds):
        t0 = time.monotonic()
        code = self.p.wait(30)
        assert time.monotonic() - t0 < seconds
        return code


def pids(path, seconds=10):
    """The process ids in path, once there is one."""
    deadline = time.monotonic() + seconds
    while time.monotonic() < deadline:
        try:
            with open(path) as f:
                text = f.read()
            if text.endswith("\n"):
                return [int(x) for x in text.split()]
        except OSError:
            pass
        time.sleep(0.05)
    pytest.fail(f"{path}: nothing was started")


def tmp_objects(out):
    return [n for _, _, ns in os.walk(out / ".work" / "obj") for n in ns if n.endswith(".tmp")]


posix = pytest.mark.skipif(sys.platform == "win32", reason="Windows: a wait isn't woken; the window ends the process")


def test_the_program_with_stdin_open(steam_install, kit_dir, llvm_dir, tmp_path, card):
    with Program(build(kit_dir, steam_install, llvm_dir, tmp_path / "out", "--sd", card), tmp_path) as b:
        ev = b.rest()
        assert b.ended_within(5) == 0
    assert ev[-1] == end(0, "ok", "") and events.read(b.lines[-1]) == ev[-1]
    assert b.err.read_text() == ""


@posix
def test_end_of_input_stops_the_build(steam_install, llvm_dir, tmp_path):
    kit = make_fake_kit(tmp_path, extra={"lift/tools/run_lift.py": lifter("#sleep")})
    out = tmp_path / "out"
    with Program(build(kit, steam_install, llvm_dir, out, "--jobs", "2"), tmp_path) as b:
        b.until(lambda e: e.get("step") == "build")
        running = pids(os.path.join(llvm_dir, "fakecc.log.sleeping"))
        b.p.stdin.close()
        assert b.ended_within(5) == 130
        ev = b.rest()
    assert ev[-1] == end(130, "stopped", "Stopped.") and events.read(b.lines[-1]) == ev[-1]
    assert all(_ended(pid) for pid in running) and tmp_objects(out) == []
    assert b.err.read_text() == ""
    assert (out / "builder.log").read_text().splitlines()[-1] == "[builder] compile: stopped (Ctrl-C)"


# a lift script that works for 30 s; a quiet one doesn't notice by itself that nobody reads it any more
SLOW = """import os, sys, time
with open(os.environ["LIFT_PID"], "w") as f:
    f.write(f"{os.getpid()}\\n")
for i in range(600):
    if not os.environ["QUIET"]:
        print("line", i, flush=True)
    time.sleep(0.05)
"""


@posix
@pytest.mark.parametrize("how", ["end of input", "reader gone", "both"])
def test_a_stop_ends_the_lift_too(how, steam_install, llvm_dir, tmp_path):
    kit = make_fake_kit(tmp_path, extra={"lift/tools/run_lift.py": lifter("", before=SLOW)})
    out, pid = tmp_path / "out", tmp_path / "lift.pid"
    with Program(build(kit, steam_install, llvm_dir, out), tmp_path, LIFT_PID=str(pid),
                 QUIET="1" if how == "end of input" else "") as b:
        b.until(lambda e: e.get("step") == "translate")
        running = pids(pid)
        if how != "end of input":
            b.p.stdout.close()
        if how != "reader gone":
            b.p.stdin.close()
        if how == "end of input":
            b.rest()
        assert b.ended_within(5) == 130
    assert all(_ended(p) for p in running)
    assert b.err.read_text() == ""   # no traceback
    assert (out / "builder.log").read_text().splitlines()[-1] == "[builder] lift: stopped (Ctrl-C)"


@posix
def test_a_reader_that_is_gone_stops_the_compilers(steam_install, llvm_dir, tmp_path):
    """One compiler sleeps while the others go on: the next line that can't be written ends them all."""
    kit = make_fake_kit(tmp_path, extra={"lift/tools/run_lift.py": lifter("#sleep", count=60, only=0)})
    out = tmp_path / "out"
    with Program(build(kit, steam_install, llvm_dir, out, "--jobs", "2"), tmp_path) as b:
        b.until(lambda e: e["event"] == "progress" and e["step"] == "build" and e["done"] > 0)
        running = pids(os.path.join(llvm_dir, "fakecc.log.sleeping"))
        b.p.stdout.close()
        assert b.ended_within(5) == 130
    assert all(_ended(pid) for pid in running) and tmp_objects(out) == []
    assert len([c for c in fakecc_calls(llvm_dir, "clang") if "-c" in c]) < 60
    assert b.err.read_text() == ""


@posix
def test_a_stop_by_a_reader_that_is_gone_is_the_only_one(tmp_path):
    """A window that dies takes the output and the input with it: the second must not break into the first one's end."""
    code = f"""if True:
        import os, signal, sys, time
        sys.path.insert(0, {os.path.join(ROOT, 'builder')!r})
        from ff7nx import events
        events.stop_at_end_of_input()
        try:
            events.reader_gone()
        except KeyboardInterrupt:
            try:
                os.kill(os.getpid(), signal.SIGINT)
                time.sleep(0.2)
            except KeyboardInterrupt:
                os._exit(9)
            os._exit(5)
    """
    p = subprocess.Popen([sys.executable, "-c", code], stdin=subprocess.PIPE, stdout=subprocess.DEVNULL,
                         start_new_session=True)
    try:
        assert p.wait(20) == 5
    finally:
        p.kill()
        p.wait()
        p.stdin.close()


def test_a_stop_while_a_lift_script_starts(tmp_path, monkeypatch):
    """It comes when the script runs already, but Popen hasn't returned yet."""
    script, started, real = tmp_path / "gen_extents.py", [], subprocess.Popen._execute_child
    script.write_text("import time\ntime.sleep(60)\n")

    def execute(self, args, *a, **kw):
        real(self, args, *a, **kw)
        if str(script) in args:   # not for what ends it: on Windows that is a program too (taskkill)
            started.append(self)
            raise KeyboardInterrupt

    monkeypatch.setattr(subprocess.Popen, "_execute_child", execute)
    try:
        with pytest.raises(KeyboardInterrupt):
            lift._run([sys.executable], str(script), [], dict(os.environ), lambda m: None, "a script")
        assert len(started) == 1 and _ended(started[0].pid, 5)
    finally:
        for p in started:
            p.kill()
            p.wait()


def test_events_carry_any_path(kit_dir, llvm_dir, tmp_path):
    """Whatever the encoding of the console is (Windows: the ANSI code page)."""
    ff7 = tmp_path / ODD
    ff7.mkdir()
    with Program(build(kit_dir, ff7, llvm_dir, tmp_path / "out"), tmp_path, PYTHONUTF8="0",
                 PYTHONIOENCODING="cp1252") as b:
        (e,) = b.rest()
        assert b.ended_within(5) == 2
    assert e["kind"] == "game" and str(ff7) in e["message"]
    assert e["message"] in b.err.read_text(encoding="utf-8")


def test_main_in_process_leaves_stdin_and_signals_alone(capfd):
    import signal
    before, n = signal.getsignal(signal.SIGINT), threading.active_count()
    run(capfd, ["--version"])
    assert signal.getsignal(signal.SIGINT) is before and threading.active_count() == n


# ---- the hints a player reads ----
def test_player_texts_send_nobody_to_a_terminal(monkeypatch):
    from ff7nx import toolchain
    monkeypatch.setattr(sys, "platform", "darwin")
    monkeypatch.setattr(sys, "frozen", True, raising=False)
    denied = toolchain.blocked("clang", None, PermissionError(1, "Operation not permitted"), "/pkg").splitlines()
    midrun = toolchain.blocked("clang", -9, None, "/pkg", midrun=True).splitlines()
    assert denied[1:] == ["macOS stopped the compiler. Open System Settings > Privacy & Security, allow it there, then "
                          "press Build again."]
    assert midrun[1:] == ["The system stopped the compiler: it may have run short of memory. Close other programs and "
                          "press Build again."]
    assert frozen.is_frozen()
    monkeypatch.delattr(sys, "frozen")   # from source: as before
    assert "xattr" in toolchain.blocked("clang", -9, None, "/pkg", midrun=True)
