"""The builder as a child process of the window: started, read, stopped as a whole, and the computer kept awake for it.

The child's stdout and stderr are one stream: its event lines (events.py) go to on_event, all others, without the
newline, to on_line. on_end gets the end event, exactly once, after the process has ended and the last line is read: the
builder's own, or one made here when it ended without one. All three are called from one thread, the reader's
(but see start()).

No part of a build may stay behind, whichever way it ends:
- stop() asks as Ctrl-C does (POSIX: SIGINT to the build's process group; Windows, where there is no such signal without
  a console: the end of its stdin). What is still there GRACE seconds later is ended by force: the process group, or on
  Windows the job object, which hold the builder and everything it started.
- When the builder has ended, the same is done to what it may have left.
- When the window dies, the system closes its end of the builder's stdin, which stops the builder (events.py). On
  Windows it closes the job too, and with that ends what is in it. Elsewhere a builder that hangs ends itself and all it
  started some seconds later (events.HUNG). Only one that can't run at all, because it was stopped as a whole (SIGSTOP)
  or waits in the system for a drive that doesn't answer, stays until it goes on.
"""
import collections
import contextlib
import ctypes
import os
import re
import shutil
import signal
import subprocess
import sys
import threading
import traceback

from . import events, frozen

GRACE = 5.0   # seconds from the asking to the force: a builder that listens needs under one
AWAKE_GRACE = 2.0   # what keeps the computer awake ends at once; no build's end waits longer for it
CAFFEINATE = "/usr/bin/caffeinate"
STOPPED = {"event": "end", "code": 130, "kind": "stopped", "message": ""}
# the builder's own words for why it fails (ff7nx_build's Log.fail and its usage errors), or those of a program that
# can't start: PyInstaller's loader and Python itself. Any other line only says what it was doing
ERROR = re.compile(r"(?:(?:\[builder\] \w+: (?:failed|refused)|[\w.-]+: error|Fatal Python error): |\[PYI-\d+:ERROR\] )"
                   r"(.+)")
LAST, LAST_WIDTH = 5, 500   # the last lines of a builder without an end, and characters of each, for the window's log


class _Group:
    """The builder and all it started, on POSIX: its process group, which it leads."""
    POPEN = {"start_new_session": True}

    def __init__(self, p):
        self.p = p

    def _signal(self, signum):
        with contextlib.suppress(OSError):   # nobody is left (macOS says "not permitted" when only a zombie is)
            os.killpg(self.p.pid, signum)

    def ask(self):
        self._signal(signal.SIGINT)

    def kill(self):
        self._signal(signal.SIGKILL)

    def close(self):
        pass


class _BasicLimits(ctypes.Structure):   # JOBOBJECT_BASIC_LIMIT_INFORMATION
    _fields_ = [("PerProcessUserTimeLimit", ctypes.c_int64), ("PerJobUserTimeLimit", ctypes.c_int64),
                ("LimitFlags", ctypes.c_uint32), ("MinimumWorkingSetSize", ctypes.c_size_t),
                ("MaximumWorkingSetSize", ctypes.c_size_t), ("ActiveProcessLimit", ctypes.c_uint32),
                ("Affinity", ctypes.c_size_t), ("PriorityClass", ctypes.c_uint32),
                ("SchedulingClass", ctypes.c_uint32)]


class _ExtendedLimits(ctypes.Structure):   # JOBOBJECT_EXTENDED_LIMIT_INFORMATION
    _fields_ = [("BasicLimitInformation", _BasicLimits), ("IoInfo", ctypes.c_uint64 * 6),
                ("ProcessMemoryLimit", ctypes.c_size_t), ("JobMemoryLimit", ctypes.c_size_t),
                ("PeakProcessMemoryUsed", ctypes.c_size_t), ("PeakJobMemoryUsed", ctypes.c_size_t)]


EXTENDED_LIMITS = 9   # JobObjectExtendedLimitInformation
KILL_ON_JOB_CLOSE = 0x2000
ES_CONTINUOUS, ES_SYSTEM_REQUIRED = 0x80000000, 0x00000001


def _kernel32():
    k32 = ctypes.WinDLL("kernel32", use_last_error=True)
    handle, dword, boolean = ctypes.c_void_p, ctypes.c_uint32, ctypes.c_int
    for name, result, *args in (("CreateJobObjectW", handle, handle, ctypes.c_wchar_p),
                                ("SetInformationJobObject", boolean, handle, ctypes.c_int, handle, dword),
                                ("AssignProcessToJobObject", boolean, handle, handle),
                                ("TerminateJobObject", boolean, handle, dword),
                                ("CloseHandle", boolean, handle),
                                ("SetThreadExecutionState", dword, dword)):
        f = getattr(k32, name)
        f.restype, f.argtypes = result, args
    return k32


class _Job:
    """The builder and all it started, on Windows: a job object. Closing its last handle ends what is in it, and the
    system does that for a window that dies. The window itself may be in a job already: jobs nest since Windows 8.

    The builder is put in after its start, not started suspended: Python keeps no handle to resume it with. Only what it
    starts inside the gap is left out. A package's builder starts its first program (the compiler's version check) after
    it has loaded Python and checked the game and the kit, which takes far longer. From source in a venv, python.exe is
    a launcher that starts the real Python at once, perhaps inside the gap: that one ends with its launcher all the
    same, but a compiler that it runs then only ends with its one file.

    Should Windows refuse the job, the builder alone is ended by force; a compiler then ends with its one file."""
    POPEN = {"creationflags": getattr(subprocess, "CREATE_NO_WINDOW", 0)}   # what it starts shares its hidden console

    def __init__(self, p):
        self.p, self.k32 = p, _kernel32()
        self.job = self.k32.CreateJobObjectW(None, None)
        limits = _ExtendedLimits()
        limits.BasicLimitInformation.LimitFlags = KILL_ON_JOB_CLOSE
        if self.job and not (
                self.k32.SetInformationJobObject(self.job, EXTENDED_LIMITS, ctypes.byref(limits), ctypes.sizeof(limits))
                and self.k32.AssignProcessToJobObject(self.job, int(p._handle))):
            self.close()

    def ask(self):
        with contextlib.suppress(OSError):
            self.p.stdin.close()

    def kill(self):
        if not (self.job and self.k32.TerminateJobObject(self.job, 1)):
            with contextlib.suppress(OSError):
                self.p.kill()

    def close(self):
        if self.job:
            self.k32.CloseHandle(self.job)
            self.job = None


_Tree = _Job if os.name == "nt" else _Group


class _Awake:
    """Keeps the computer awake (its screen may turn off) from now to end(), as far as the system lets it: whatever goes
    wrong here, the build doesn't notice. Nothing of it outlives the build, also when the window dies: caffeinate -w
    ends with the builder; systemd-inhibit ends with its command, a cat that waits for the end of a pipe the window
    holds; and what a thread asks of Windows ends with the thread (so both calls come from the reader's)."""

    def __init__(self, pid, env):
        self.p = None
        with contextlib.suppress(Exception):
            if sys.platform == "win32":
                _kernel32().SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED)
            elif sys.platform == "darwin":
                self._start([CAFFEINATE, "-i", "-w", str(pid)], env)
            else:
                tool = shutil.which("systemd-inhibit", path=env.get("PATH"))
                if tool:
                    self._start([tool, "--what=idle:sleep", "--who=ff7-recomp-nx", "--why=Building the game", "cat"],
                                env)

    def _start(self, cmd, env):
        self.p = subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                                  env=env, start_new_session=True)   # no terminal: it can't ask for a password there

    def end(self):
        with contextlib.suppress(Exception):
            if sys.platform == "win32":
                _kernel32().SetThreadExecutionState(ES_CONTINUOUS)
            elif self.p:
                self.p.stdin.close()
                try:
                    self.p.wait(AWAKE_GRACE)
                except subprocess.TimeoutExpired:
                    self.p.kill()
                    self.p.wait()


def _event(line):
    try:
        return events.read(line)
    except RecursionError:   # JSON nested without end: a broken line
        return None


class Runner:
    """One run of cmd (the builder's command line, with events.OPTION). env: its whole environment (None: this
    process's)."""

    def __init__(self, cmd: list, on_event, on_line, on_end, env=None):
        self.cmd, self.on_event, self.on_line, self.on_end = list(cmd), on_event, on_line, on_end
        self._env = frozen.system_env(os.environ if env is None else env)
        self._lock = threading.Lock()   # for the five below; never held while a callback runs
        self._started = self._running = self._stopping = False
        self._tree = None    # the build's processes, while the builder runs
        self._force = None   # the Timer that ends them after a stop
        self._done = threading.Event()

    @property
    def running(self) -> bool:
        """From start() until on_end is about to be called."""
        return self._running

    def start(self) -> None:
        """Returns at once. A program that can't be started is an ending like any other: on_end says why (before this
        returns, and from this thread, when there is no thread for the build)."""
        with self._lock:
            if self._started:
                raise RuntimeError("a Runner runs one build")
            self._started = self._running = True
        try:
            threading.Thread(target=self._run, name="builder", daemon=True).start()
        except RuntimeError as e:   # the system gives no more threads
            self._over(self._ending(None, "blocked", str(e)))

    def stop(self) -> None:
        """Stops the build. Returns at once, on_end follows; does nothing when there is no build to stop."""
        with self._lock:
            if self._running and not self._stopping:
                self._stopping = True
                if self._tree:   # else the reader's thread, which is starting it, sees _stopping
                    self._ask()

    def wait(self, timeout: float) -> bool:
        """Whether the build has ended and on_end has returned, waiting up to timeout seconds for that."""
        return self._done.wait(timeout)

    def _ask(self):   # with the lock
        self._tree.ask()
        self._force = threading.Timer(GRACE, self._kill)
        self._force.daemon = True
        self._force.start()

    def _kill(self):
        with self._lock:
            if self._tree:
                self._tree.kill()

    def _call(self, callback, it):
        try:
            callback(it)
        except BaseException:   # the window's mistake: the build goes on, and its end is still told
            with contextlib.suppress(Exception):   # a windowed program may have no stderr
                traceback.print_exc()

    def _run(self):
        try:
            end = self._build()
        except Exception as e:   # not foreseen
            self._kill()
            end = self._ending(None, "unknown", str(e) or type(e).__name__)
        self._over(end)

    def _over(self, end):
        with self._lock:
            self._running = False
        self._call(self.on_end, end)
        self._done.set()

    def _ending(self, code, kind, message, **more):
        """The end of a builder that didn't tell its own: code is None when it never ran, else there is a "last"."""
        return dict(STOPPED) if self._stopping else {"event": "end", "code": code, "kind": kind, "message": message,
                                                     **more}

    def _build(self):
        if self._stopping:
            return dict(STOPPED)
        env = dict(self._env)
        if frozen.is_frozen():   # the builder is a PyInstaller program of its own, no worker of this one. Its loader
            env["PYINSTALLER_RESET_ENVIRONMENT"] = "1"   # removes this again: its --run-script children are its workers
        try:
            p = subprocess.Popen(self.cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                 env=env, **_Tree.POPEN)
        except (FileNotFoundError, NotADirectoryError) as e:
            return self._ending(None, "package", e.strerror)
        except (OSError, ValueError) as e:   # ValueError: an argument no program can get (a NUL)
            return self._ending(None, "blocked", getattr(e, "strerror", None) or str(e))
        tree = awake = None
        try:
            tree = _Tree(p)
            with self._lock:
                self._tree = tree
                if self._stopping:
                    self._ask()
            awake = _Awake(p.pid, self._env)   # before the guard: until that has waited for it, the id is the builder's
            guard = threading.Thread(target=self._guard, args=(p, tree), name="builder's end", daemon=True)
            guard.start()
        except BaseException:   # the system has no more threads or handles: no builder without what ends it
            p.kill()
            self._guard(p, tree)
            self._close(p, tree, awake)
            raise
        try:
            end, why, last = self._read(p.stdout)
            guard.join()
        finally:
            self._close(p, tree, awake)
        return end or self._ending(p.returncode, "unknown", why, last=last)   # last: for the window's log

    def _close(self, p, tree, awake):
        """Once the builder has ended. tree and awake: None when there was none yet."""
        if self._force:
            self._force.cancel()
        if tree:
            tree.close()
        for f in (p.stdin, p.stdout):
            with contextlib.suppress(OSError):
                f.close()
        if awake:
            awake.end()

    def _guard(self, p, tree):
        """Waits for the builder's end, then ends what it left: a compiler that still runs, and that could hold the
        output open, so that _read would never come back. tree: None when there was none yet."""
        p.wait()
        # The system may give the builder's id away now, but not while a process of its group is left (POSIX). With none
        # left this one signal, at once after the end, finds nobody; a later one might find another program's group
        with self._lock:
            if tree:
                tree.kill()
            self._tree = None

    def _read(self, stream):
        """Hands out the lines up to the stream's end. Returns the end event, None without one, the last error that the
        builder printed as one, "" without one, and the last lines that say something."""
        end, why, last = None, "", collections.deque(maxlen=LAST)
        for raw in stream:
            line = raw.decode("utf-8", errors="replace").removesuffix("\n").removesuffix("\r")
            event = _event(line)
            if event is None:
                if line.strip():
                    last.append(line[:LAST_WIDTH])
                error = ERROR.match(line)
                why = error[1] if error else why
                self._call(self.on_line, line)
            elif event.get("event") == "end":
                end = event
            else:
                self._call(self.on_event, event)
        return end, why, list(last)
