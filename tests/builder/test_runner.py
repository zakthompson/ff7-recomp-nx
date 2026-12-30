"""builder/ff7nx/runner.py: the builder as the window's child process. A small script stands in for the builder: it
starts a program of its own that sleeps (a compiler), which also holds the builder's stdout open, and then ends, or
doesn't, as the test wants. Every process started here is ended by the test's `builds` fixture, also when it fails."""
import ctypes
import os
import signal
import subprocess
import sys
import threading
import time

import pytest

from conftest import ROOT, make_fake_kit
from ff7nx import frozen, runner
from test_cache import _ended
from test_events import DRIVER, SLOW, build, lifter, pids

ODD = "L'été 日本 (x)"
STOPPED = {"event": "end", "code": 130, "kind": "stopped", "message": ""}
OK = {"event": "end", "code": 0, "kind": "ok", "message": ""}
posix = pytest.mark.skipif(os.name == "nt", reason="signals, process groups and shell scripts are POSIX's")

# argv: what to do, the file for the process ids, more. The sleeper goes by itself after a minute, whatever happens
STANDIN = f"""import os, signal, subprocess, sys, time
sys.path.insert(0, {os.path.join(ROOT, 'builder')!r})
from ff7nx import events
how, ids, *more = sys.argv[1:]
for stream in (sys.stdout, sys.stderr):
    stream.reconfigure(encoding="utf-8")
out = events.Events(sys.stdout)
if how in ("stubborn", "late"):
    signal.signal(signal.SIGINT, signal.SIG_IGN)   # the sleeper ignores it too: it is inherited
if how == "hung":
    events.HUNG = float(more[0])
if how in ("polite", "hung"):
    events.stop_at_end_of_input()
sleeper = None
if how in ("stubborn", "polite", "dies", "hung"):
    sleeper = subprocess.Popen([sys.executable, "-c", "import time; time.sleep(60)"], stdin=subprocess.DEVNULL)
with open(ids, "a") as f:
    f.write(f"{{os.getpid()}}\\n" + (f"{{sleeper.pid}}\\n" if sleeper else ""))
out.step("build")
if how == "polite":
    try:
        sleeper.wait()
    except KeyboardInterrupt:
        sleeper.kill()
        sleeper.wait()
        print("stopped as asked", flush=True)
        out.end(130, "stopped", "Stopped.")
        sys.exit(130)
if how == "hung":
    end = time.monotonic() + 60
    while time.monotonic() < end:
        try:
            time.sleep(60)
        except KeyboardInterrupt:   # asked to stop, and it doesn't
            open(ids + ".asked", "w").close()
if how == "stubborn":
    time.sleep(60)
if how == "late":
    time.sleep(1)
    out.end(0, "ok", "")
if how == "dies":
    print("the last words\\n", flush=True)
    os._exit(7)
if how == "says":
    out.progress(1, 2)
    sys.stdout.buffer.write(more[0].encode().decode("unicode_escape").encode("latin-1"))
    sys.stdout.flush()
if how == "long":
    print("x" * 3_000_000, flush=True)
    print("@ff7nx " + "[" * 200_000, flush=True)
    print("after", flush=True)
if how == "lingers":
    out.end(0, "ok", "")
    time.sleep(0.7)
    print("after the end event", file=sys.stderr, flush=True)
if how == "mute":
    null = os.open(os.devnull, os.O_WRONLY)
    os.dup2(null, 1)
    os.dup2(null, 2)
    time.sleep(0.7)
    os._exit(4)
if how == "echo":
    print("said:", *more, flush=True)
    out.end(0, "ok", more[0])
"""


class Build:
    """A Runner on the stand-in and what its callbacks got, in order: ("event" | "line" | "end", it)."""

    def __init__(self, tmp_path, how, *more, cmd=None, raises=None, env=None):
        self.ids, self.got, self.threads = tmp_path / f"{how}.pids", [], set()
        self.raises, self.up, self.at_end = raises, threading.Event(), None
        script = tmp_path / "standin.py"
        script.write_text(STANDIN, encoding="utf-8")
        self.runner = runner.Runner(cmd or [sys.executable, str(script), how, str(self.ids), *more],
                                    self.took("event"), self.took("line"), self.took("end"), env=env)

    def took(self, what):
        def call(it):
            self.got.append((what, it))
            self.threads.add(threading.current_thread())
            if what == "end":
                self.at_end = self.runner.running, [_ended(p, 0) for p in self.pids()]
            if it == {"event": "step", "step": "build"}:
                self.up.set()
            if self.raises:
                raise self.raises
        return call

    def of(self, what):
        return [it for w, it in self.got if w == what]

    def pids(self):
        return [int(x) for x in self.ids.read_text().split()] if self.ids.exists() else []

    def begin(self):
        self.runner.start()
        assert self.up.wait(20), self.got
        return self

    def run(self):
        self.runner.start()
        assert self.runner.wait(20), self.got
        return self


def until(what, seconds=20):
    end = time.monotonic() + seconds
    while not what() and time.monotonic() < end:
        time.sleep(0.05)
    return what()


def end_process(pid):
    if not _ended(pid, 0):
        try:
            os.kill(pid, signal.SIGTERM if os.name == "nt" else signal.SIGKILL)   # Windows: TerminateProcess
        except OSError:
            pass


@pytest.fixture
def builds(tmp_path):
    made = []

    def build(*a, **kw):
        made.append(Build(tmp_path, *a, **kw))
        return made[-1]

    yield build
    for b in made:
        b.runner.stop()
    for ids in tmp_path.glob("*.pids"):
        for pid in ids.read_text().split():
            end_process(int(pid))
    for b in made:
        if b.runner.running:
            b.runner.wait(10)


# ---- what the builder says ----
def test_events_and_lines_are_separated(builds):
    b = builds("says", r"[builder] one\n\n@ff7nx {broken\n@ff7nx 3\nbad \xff\xc3( text\r\n"
                       r"@ff7nx {\"event\": \"step\", \"step\": \"send\"}\nno newline").run()
    assert b.of("event") == [{"event": "step", "step": "build"},
                             {"event": "progress", "step": "build", "done": 1, "total": 2},
                             {"event": "step", "step": "send"}]
    assert b.of("line") == ["[builder] one", "", "@ff7nx {broken", "@ff7nx 3", "bad \ufffd\ufffd( text", "no newline"]
    assert b.of("end") == [{"event": "end", "code": 0, "kind": "unknown", "message": "",
                             "last": ["[builder] one", *b.of("line")[2:]]}]
    assert b.got[-1][0] == "end"
    assert len(b.threads) == 1 and threading.main_thread() not in b.threads


def test_a_very_long_line(builds):
    lines = builds("long").run().of("line")
    assert [len(x) for x in lines] == [3_000_000, 200_007, 5] and lines[-1] == "after"


def test_the_end_comes_after_everything_else(builds):
    b = builds("lingers").run()
    assert b.got[-2:] == [("line", "after the end event"), ("end", OK)]
    assert b.at_end == (False, [True])   # the process has ended by then
    assert b.of("event") == [{"event": "step", "step": "build"}]


def test_the_end_waits_for_a_builder_that_closed_its_output(builds, monkeypatch):
    monkeypatch.setattr(runner, "AWAKE_GRACE", 0)   # caffeinate waits for the builder too: that would hide it
    b = builds("mute").run()
    assert b.of("end") == [{"event": "end", "code": 4, "kind": "unknown", "message": "", "last": []}]
    assert b.at_end == (False, [True])


def test_any_path_in_the_arguments(builds, tmp_path):
    odd = str(tmp_path / ODD)
    b = builds("echo", odd, 'a "quoted" one\\', "").run()
    assert b.of("line") == [f'said: {odd} a "quoted" one\\ ']
    assert b.of("end") == [{**OK, "message": odd}]


def test_a_callback_that_raises(builds, capfd):
    for error in (RuntimeError("the window's mistake"), SystemExit(3)):
        b = builds("echo", "x", raises=error).run()
        assert [w for w, _ in b.got] == ["event", "line", "end"] and b.of("end") == [{**OK, "message": "x"}]
        assert not b.runner.running
    assert "the window's mistake" in capfd.readouterr().err


# ---- how it ends ----
def test_end_comes_once_when_the_builder_dies(builds):
    """What it started goes too: it would hold the output open for as long as it runs."""
    t0 = time.monotonic()
    b = builds("dies").run()
    assert time.monotonic() - t0 < 10
    assert b.of("end") == [{"event": "end", "code": 7, "kind": "unknown", "message": "",
                            "last": ["the last words"]}]   # what it was doing is no reason: only for the window's log
    assert len(b.pids()) == 2 and all(_ended(p) for p in b.pids())


@pytest.mark.parametrize("said, why", [
    (r"[builder] link: failed: no room\n[builder] ld.lld: more\n", "no room"),
    (r"[builder] kit: refused: it is damaged\n", "it is damaged"),
    (r"usage: x\nff7nx-builder: error: --jobs: 0 is not a positive number\n", "--jobs: 0 is not a positive number"),
    (r"[builder] sd: put /a: failed: b (5 bytes)\n", ""), (r"[builder] lift: | x: failed: y\n", ""),
    # a program that can't start: PyInstaller's loader, and Python before it runs anything
    (r"[PYI-1234:ERROR] Failed to load Python shared library '/x/Python': dlopen: no\n",
     "Failed to load Python shared library '/x/Python': dlopen: no"),
    (r"Fatal Python error: init_fs_encoding: no codec\nPython runtime state: core initialized\n",
     "init_fs_encoding: no codec"),
    (r"[PYI-1234:WARNING] odd\n", ""), (r"[builder] lift: | Fatal Python error: x\n", ""),
])
def test_an_error_that_the_builder_printed_is_the_reason(said, why, builds):
    (end,) = builds("says", said).run().of("end")
    assert (end["kind"], end["message"], end["last"]) == ("unknown", why, said[:-2].split(r"\n"))


def test_the_last_lines_for_the_windows_log(builds):
    """What a program that broke off said, for a developer: a few lines, and none without end."""
    said = r"\n".join(["one", "", "two", "three", "four", " ", "x" * 5000, "six", ""])
    (end,) = builds("says", said).run().of("end")
    assert end["last"] == ["two", "three", "four", "x" * runner.LAST_WIDTH, "six"]


def test_stop_ends_the_whole_tree(builds):
    b = builds("stubborn").begin()
    t0 = time.monotonic()
    b.runner.stop()
    assert time.monotonic() - t0 < 1 and b.runner.running   # it only asks
    assert b.runner.wait(8)
    assert b.of("end") == [STOPPED] and not b.runner.running
    assert len(b.pids()) == 2 and all(_ended(p, 1) for p in b.pids())


def test_stop_lets_the_builder_end_by_itself(builds):
    b = builds("polite").begin()
    t0 = time.monotonic()
    b.runner.stop()
    assert b.runner.wait(8)
    if os.name != "nt":   # Windows: its main thread waits for the sleeper and isn't woken
        assert time.monotonic() - t0 < runner.GRACE - 1
        assert b.of("end") == [{**STOPPED, "message": "Stopped."}] and b.of("line") == ["stopped as asked"]
    assert [e["kind"] for e in b.of("end")] == ["stopped"]
    assert len(b.pids()) == 2 and all(_ended(p, 1) for p in b.pids())


def test_a_stop_that_comes_too_late(builds):
    b = builds("late").begin()
    b.runner.stop()
    assert b.runner.wait(8) and b.of("end") == [OK]


def test_stop_at_any_time(builds):
    b = builds("stubborn")
    b.runner.stop()   # before the start: there is nothing to stop
    assert not b.runner.running and not b.runner.wait(0)
    b.runner.start()
    assert b.runner.running
    b.runner.stop()   # the process isn't up yet
    b.runner.stop()
    assert b.runner.wait(8)
    b.runner.stop()
    assert b.of("end") == [STOPPED] and b.runner.wait(0) and not b.runner.running
    assert all(_ended(p, 1) for p in b.pids())
    with pytest.raises(RuntimeError):
        b.runner.start()


def test_wait_covers_on_end(tmp_path):
    inside, go = threading.Event(), threading.Event()

    def on_end(end):
        inside.set()
        go.wait(10)

    r = runner.Runner([str(tmp_path / "missing")], print, print, on_end)
    r.start()
    assert inside.wait(10) and not r.running
    assert not r.wait(0.1)
    go.set()
    assert r.wait(10)


def test_a_program_that_cannot_be_started(builds, tmp_path):
    b = builds("x", cmd=[str(tmp_path / "ff7nx-builder"), "--version"]).run()
    (end,) = b.of("end")
    assert end["kind"] == "package" and end["message"] and b.got == [("end", end)]
    refused = tmp_path / "ff7nx-builder.exe"
    refused.write_bytes(b"not a program\n")
    refused.chmod(0o600)
    b = builds("x", cmd=[str(refused)]).run()
    (end,) = b.of("end")
    assert end["kind"] == "blocked" and end["message"]
    (end,) = builds("x", cmd=[sys.executable, "a\0b"]).run().of("end")
    assert end["kind"] == "blocked" and "null" in end["message"]


@pytest.mark.parametrize("stopped", [False, True])
def test_a_system_that_gives_no_thread(builds, monkeypatch, stopped):
    """An ending like that of a program that can't be started, told by start() itself."""
    b = builds("echo", "x")

    def refuse(self):
        if stopped:
            b.runner.stop()
        raise RuntimeError("can't start new thread")

    monkeypatch.setattr(threading.Thread, "start", refuse)
    b.runner.start()
    assert not b.runner.running and b.runner.wait(0)
    assert b.got == [("end", STOPPED if stopped else {"event": "end", "code": None, "kind": "blocked",
                                                      "message": "can't start new thread"})]
    assert b.at_end == (False, [])


@pytest.mark.parametrize("stopped", [False, True])
@pytest.mark.parametrize("refused", ["the tree", "the guard"])
def test_a_builder_that_cannot_be_watched_is_ended(refused, stopped, builds, monkeypatch):
    """It has started, but the system has no more handles or threads for what would end it: it must not run on."""
    b, started, real, start = builds("stubborn"), [], subprocess.Popen, threading.Thread.start

    def popen(*a, **kw):
        started.append(real(*a, **kw))
        return started[-1]

    def refuse(*a):
        if stopped:
            b.runner.stop()
        raise OSError(12, "no more of them")

    monkeypatch.setattr(runner.subprocess, "Popen", popen)
    if refused == "the tree":
        monkeypatch.setattr(runner._Tree, "__init__", refuse)
    else:
        monkeypatch.setattr(threading.Thread, "start",
                            lambda self: refuse() if self.name == "builder's end" else start(self))
    try:
        b.run()
        assert started and all(p.returncode is not None for p in started)   # caffeinate too; and waited for
        (end,) = b.of("end")
        assert end == STOPPED if stopped else (end["kind"], end["message"]) == ("unknown", "[Errno 12] no more of them")
        assert all(p.stdin.closed for p in started)
        assert b.runner._tree is None and not (b.runner._force and b.runner._force.is_alive())
    finally:
        for p in started:
            p.kill()
            p.wait()


# a window: it starts the build and does nothing more
WINDOW = f"""import sys, time
sys.path.insert(0, {os.path.join(ROOT, 'builder')!r})
from ff7nx import runner
r = runner.Runner(sys.argv[1:], lambda e: print("up", flush=True), print, print)
r.start()
time.sleep(60)
"""


def test_a_dead_window_stops_the_build(builds, tmp_path):
    b = builds("polite")   # never started here: the window's process runs its command
    window = subprocess.Popen([sys.executable, "-c", WINDOW, *b.runner.cmd], stdin=subprocess.DEVNULL,
                              stdout=subprocess.PIPE)
    try:
        assert window.stdout.readline().strip() == b"up"
        running = b.pids()
        assert len(running) == 2 and not any(_ended(p, 0) for p in running)
        awake = caffeinates(running[0])
        assert len(awake) == (sys.platform == "darwin")
    finally:
        window.kill()
        window.wait()
        window.stdout.close()
    t0 = time.monotonic()
    assert all(_ended(p, 10) for p in running + awake) and time.monotonic() - t0 < 10


@posix
def test_a_hung_builder_does_not_outlive_its_window(builds, tmp_path):
    """It is asked, and it doesn't stop: after a while it ends itself, with its compilers and what keeps the Mac awake.
    The group that gets the signal is the builder's own, looked at before the window goes."""
    b = builds("hung", "1.5")   # never started here: the window's process runs its command
    window = subprocess.Popen([sys.executable, "-c", WINDOW, *b.runner.cmd], stdin=subprocess.DEVNULL,
                              stdout=subprocess.PIPE)
    try:
        assert window.stdout.readline().strip() == b"up"
        running = b.pids()
        assert len(running) == 2 and running[0] not in (os.getpgrp(), os.getsid(0))
        assert [os.getpgid(p) for p in running] == [os.getsid(p) for p in running] == [running[0]] * 2
        awake = caffeinates(running[0])
        assert len(awake) == (sys.platform == "darwin")
    finally:
        window.kill()
        window.wait()
        window.stdout.close()
    assert until(lambda: os.path.exists(f"{b.ids}.asked"))
    assert not any(_ended(p, 0) for p in running)   # it gets the time for a clean stop
    assert all(_ended(p, 10) for p in running + awake)


# a command line: a shell that leads a session, and the builder that it runs in its own group, or as a job with one
SHELL = """import subprocess, sys, time
job, *cmd = sys.argv[1:]
p = subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE, process_group=0 if job == "job" else None)
p.stdout.readline()
time.sleep(0.3)
p.stdin.close()
p.wait()
"""


@posix
@pytest.mark.parametrize("job", ["job", "no job"])
def test_a_command_lines_builder_never_kills_its_group(job, builds):
    """Its group may be the shell's, or hold the other programs of its command line."""
    b = builds("hung", "0.3")
    shell = subprocess.Popen([sys.executable, "-c", SHELL, job, *b.runner.cmd], stdin=subprocess.DEVNULL,
                             stdout=subprocess.DEVNULL, start_new_session=True)
    try:
        assert os.getsid(shell.pid) == shell.pid != os.getsid(0)
        assert until(lambda: os.path.exists(f"{b.ids}.asked"))
        running = b.pids()
        assert {os.getsid(p) for p in running} == {shell.pid}
        assert {os.getpgid(p) for p in running} == {running[0] if job == "job" else shell.pid}
        time.sleep(1.5)
        assert not any(_ended(p, 0) for p in [*running, shell.pid])
    finally:
        shell.kill()
        shell.wait()


# ---- the computer stays awake ----
def caffeinates(pid):
    """The processes that keep a Mac awake for the process pid."""
    if sys.platform != "darwin":
        return []
    r = subprocess.run(["/usr/bin/pgrep", "-f", f"^/usr/bin/caffeinate -i -w {pid}$"], capture_output=True, text=True)
    return [int(x) for x in r.stdout.split()]


@pytest.mark.skipif(sys.platform != "darwin", reason="caffeinate is macOS's")
def test_a_mac_stays_awake_while_it_builds(builds):
    b = builds("polite").begin()
    (awake,) = caffeinates(b.pids()[0])
    b.runner.stop()
    assert b.runner.wait(8) and _ended(awake, 1)


INHIBIT = """#!/bin/sh
echo $$ >> "$AWAKE_PIDS"
printf '%s\\n' "$@" "LD=${LD_LIBRARY_PATH-none}" > "$AWAKE_ARGS"
while [ "${1#--}" != "$1" ]; do shift; done
"$@"
"""


@posix
def test_linux_stays_awake_while_it_builds(builds, tmp_path, monkeypatch):
    """systemd-inhibit, here a script that runs its command as the real one does. It doesn't get the app's libraries."""
    monkeypatch.setattr(sys, "platform", "linux")
    monkeypatch.setattr(sys, "frozen", True, raising=False)
    tool = tmp_path / "bin" / "systemd-inhibit"
    tool.parent.mkdir()
    tool.write_text(INHIBIT)
    tool.chmod(0o755)
    args, ids = tmp_path / "args", tmp_path / "awake.pids"
    b = builds("polite", env={**os.environ, "PATH": f"{tool.parent}{os.pathsep}{os.environ['PATH']}",
                              "AWAKE_ARGS": str(args), "AWAKE_PIDS": str(ids), "LD_LIBRARY_PATH": "/app"}).begin()
    deadline = time.monotonic() + 10
    while not (args.exists() and args.read_text().endswith("\n")) and time.monotonic() < deadline:
        time.sleep(0.05)
    said = args.read_text().splitlines()
    assert said[0] == "--what=idle:sleep" and said[-2:] == ["cat", "LD=none"]
    (awake,) = map(int, ids.read_text().split())
    assert not _ended(awake, 0)
    b.runner.stop()
    assert b.runner.wait(8) and _ended(awake, 1)


@posix
@pytest.mark.parametrize("platform", ["darwin", "linux"])
@pytest.mark.parametrize("tool", ["missing", "refused", "fails"])
def test_a_build_does_not_need_to_stay_awake(platform, tool, builds, tmp_path, monkeypatch):
    path = tmp_path / "bin" / "systemd-inhibit"
    path.parent.mkdir()
    if tool != "missing":
        path.write_text("#!/bin/sh\nexit 1\n" if tool == "fails" else "\0no program")
        path.chmod(0o755)
    monkeypatch.setattr(sys, "platform", platform)
    monkeypatch.setattr(runner, "CAFFEINATE", str(path))
    b = builds("echo", "x", env={**os.environ, "PATH": str(path.parent)}).run()
    assert b.of("end") == [{**OK, "message": "x"}]


def test_the_job_objects_structure():
    """JOBOBJECT_EXTENDED_LIMIT_INFORMATION is 144 bytes on 64-bit Windows; Windows refuses any other size."""
    assert ctypes.sizeof(runner._ExtendedLimits) == 144
    assert runner._BasicLimits.LimitFlags.offset == 16


@pytest.mark.parametrize("refused", [None, "CreateJobObjectW", "SetInformationJobObject", "AssignProcessToJobObject"])
def test_the_job_object_and_a_windows_that_refuses_it(refused, monkeypatch):
    """The calls alone, on every system: what they do is seen on Windows, in the tests that stop a build."""
    calls = []

    class Function:
        def __init__(self, name):
            self.name = name

        def __call__(self, *args):
            assert len(args) == len(self.argtypes)
            calls.append((self.name, args[0]))
            return 0 if self.name == refused else 77

    class Library:
        def __getattr__(self, name):
            setattr(self, name, Function(name))
            return getattr(self, name)

    class Process:
        _handle = 5

        def kill(self):
            calls.append(("kill", None))

    monkeypatch.setattr(ctypes, "WinDLL", lambda name, use_last_error: Library(), raising=False)
    job = runner._Job(Process())
    job.kill()
    job.close()
    job.close()
    names = [n for n, _ in calls]
    if refused:   # the builder alone is ended, and no handle is left open
        assert names[-1] == "kill" and names.count("CloseHandle") == (refused != "CreateJobObjectW")
        assert "TerminateJobObject" not in names
    else:
        assert calls == [("CreateJobObjectW", None), ("SetInformationJobObject", 77), ("AssignProcessToJobObject", 77),
                         ("TerminateJobObject", 77), ("CloseHandle", 77)]


# ---- the real builder, and the frozen programs' environment ----
def test_the_real_builder(builds, tmp_path):
    b = builds("x", cmd=[*frozen.builder_cmd(), "--version", "--progress"]).run()
    assert b.of("end") == [OK] and len(b.of("line")) == 1
    b = builds("x", cmd=[*frozen.builder_cmd(), "--console", "switch2", "--ff7", str(tmp_path / ODD), "--out",
                         str(tmp_path / "out"), "--kit", str(tmp_path / "kit"), "--progress"]).run()
    (end,) = b.of("end")
    assert (end["code"], end["kind"]) == (2, "game") and ODD in end["message"]


@pytest.mark.parametrize("step", ["lift", "compile"])
def test_the_real_builder_is_stopped(step, builds, steam_install, llvm_dir, tmp_path):
    """On a fake kit, whose lift script or compilers sleep. The group's SIGINT reaches them too: the builder must still
    say that it was stopped, and not that they failed."""
    script = lifter("", before=SLOW) if step == "lift" else lifter("#sleep")
    kit, ids = make_fake_kit(tmp_path, extra={"lift/tools/run_lift.py": script}), tmp_path / "lift.pids"
    argv = build(kit, steam_install, llvm_dir, tmp_path / "out", "--jobs", "2")
    b = builds("x", cmd=[sys.executable, "-c", DRIVER, *map(str, argv), "--progress"],
               env={**os.environ, "LIFT_PID": str(ids), "QUIET": "1"})
    b.runner.start()
    running = pids(ids if step == "lift" else os.path.join(llvm_dir, "fakecc.log.sleeping"))
    (tmp_path / "more.pids").write_text(" ".join(map(str, running)))   # for the clean-up
    b.runner.stop()
    assert b.runner.wait(8)
    if os.name != "nt":
        assert b.of("end") == [{**STOPPED, "message": "Stopped."}], b.got
        assert (tmp_path / "out" / "builder.log").read_text().splitlines()[-1] == f"[builder] {step}: stopped (Ctrl-C)"
    assert [e["kind"] for e in b.of("end")] == ["stopped"]
    assert all(_ended(p, 1) for p in running)


@pytest.mark.parametrize("platform,exe", [("darwin", "ff7nx-builder"), ("linux", "ff7nx-builder"),
                                          ("win32", "ff7nx-builder.exe")])
def test_builder_cmd(platform, exe, tmp_path, monkeypatch):
    monkeypatch.delattr(sys, "frozen", raising=False)
    assert frozen.builder_cmd() == [sys.executable, os.path.join(ROOT, "builder", "ff7nx_build.py")]
    app = os.path.realpath(tmp_path)
    monkeypatch.setattr(sys, "frozen", True, raising=False)
    monkeypatch.setattr(sys, "platform", platform)
    monkeypatch.setattr(sys, "executable", os.path.join(app, "MacOS", "ff7-recomp-nx"))
    monkeypatch.setattr(sys, "_MEIPASS", os.path.join(app, "files"), raising=False)
    assert frozen.builder_cmd() == [os.path.join(app, "MacOS" if platform == "darwin" else "files", exe)]


def test_the_environment_other_programs_get(monkeypatch):
    env = {"A": "1", "LD_LIBRARY_PATH": "/app/files:/mine", "LD_LIBRARY_PATH_ORIG": "/mine"}
    monkeypatch.delattr(sys, "frozen", raising=False)
    monkeypatch.setattr(sys, "platform", "linux")
    assert frozen.system_env(env) == env
    monkeypatch.setattr(sys, "frozen", True, raising=False)
    assert frozen.system_env(env) == {"A": "1", "LD_LIBRARY_PATH": "/mine"}
    assert frozen.system_env({"LD_LIBRARY_PATH": "/app/files"}) == {}
    assert env["LD_LIBRARY_PATH"] == "/app/files:/mine"   # the caller's is left alone
    monkeypatch.setattr(sys, "platform", "darwin")
    assert frozen.system_env(env) == env


def test_other_programs_dont_get_the_packages_qt(tmp_path, monkeypatch):
    """PyInstaller's start of the window (pyi_rth_pyside6.py) writes the package's folders over what the player had set:
    a Qt program that the window opens would load the package's plugins. The system still knows what was there."""
    env = {"A": "1", "QT_PLUGIN_PATH": "/app/files/PySide6/Qt/plugins", "QML2_IMPORT_PATH": "/app/files/PySide6/Qt/qml"}
    start = tmp_path / "environ"
    monkeypatch.setattr(frozen, "START_ENVIRONMENT", str(start))
    monkeypatch.setattr(sys, "platform", "linux")
    monkeypatch.delattr(sys, "frozen", raising=False)
    assert frozen.system_env(env) == env
    monkeypatch.setattr(sys, "frozen", True, raising=False)
    assert frozen.system_env(env) == {"A": "1"}   # it can't be read
    start.write_bytes(b"A=2\0XQT_PLUGIN_PATH=/x\0QT_PLUGIN_PATH=/mine=1:/caf\xc3\xa9\0NAME\0")
    assert frozen.system_env(env) == {"A": "1", "QT_PLUGIN_PATH": "/mine=1:/caf\u00e9"}
    assert len(env) == 3   # the caller's is left alone
    for platform in ("darwin", "win32"):
        monkeypatch.setattr(sys, "platform", platform)
        assert frozen.system_env(env) == env


def test_the_frozen_builder_is_told_that_it_is_its_own_program(builds, monkeypatch):
    cmd = [sys.executable, "-c", "import os; print(os.environ.get('PYINSTALLER_RESET_ENVIRONMENT'))"]
    monkeypatch.delenv("PYINSTALLER_RESET_ENVIRONMENT", raising=False)
    monkeypatch.delattr(sys, "frozen", raising=False)
    assert builds("x", cmd=cmd).run().of("line") == ["None"]
    monkeypatch.setattr(sys, "frozen", True, raising=False)
    assert builds("x", cmd=cmd).run().of("line") == ["1"]
