"""--progress: what a program that runs the builder (the window) reads from it. Beside the log's lines, whose wording
is no interface, stdout then carries lines `@ff7nx {json}`:
  {"event": "step", "step": S}                             S: "translate", "build", "prepare" or "send"
  {"event": "progress", "step": S, "done": n, "total": n}  how far it is: only good as a share, for each
                                                           step counts something else (docs/BUILDER.md);
                                                           with "found": n, so much of done was there already
  {"event": "end", "code": n, "kind": K, "message": text}  the last line, whichever way the builder ends
K (KINDS, kind()) is why it ended, and message the log's failure text; for "blocked" only its hint (toolchain.Blocked).

The program that reads them also holds the builder's stdin open: its end means stop, as Ctrl-C does
(stop_at_end_of_input), so that a window that dies leaves no build behind. A stdout that can't be written means the same
(reader_gone). On macOS and Linux a builder that the window started and that hangs then ends itself by force (_watch).
"""
import errno
import ftplib
import json
import os
import signal
import threading
import time

from . import check, ftp, sdcopy
from .kitformat import KitError
from .toolchain import Blocked, ToolchainError

OPTION = "--progress"
PREFIX = "@ff7nx "
KINDS = ("ok", "stopped", "game", "package", "blocked", "disk_full", "card_full", "card_gone", "card_refused",
         "unreachable", "disconnected", "unknown")
INTERVAL = 0.2   # between two progress lines of a step: five a second
# Seconds that a builder without its window gets for a clean stop. One takes well under a second, but it may have to
# wait for a disk that sleeps (some 10 s to spin up) or a slow card. Longer helps nobody: what the force leaves behind
# (a .part, an x.o.tmp) the next build replaces, and until then a hung builder keeps the computer awake
HUNG = 15.0

# what a system says when the card went during the copy, and when it doesn't let the builder write there
CARD_ERRORS = {errno.ENOSPC: "card_full", errno.ENOENT: "card_gone", errno.EIO: "card_gone", errno.ENXIO: "card_gone",
               errno.ENODEV: "card_gone", errno.EPERM: "card_refused", errno.EACCES: "card_refused"}
# the FTP server's reply codes: no room on the card (452, 552), or it closes the connection (421)
REPLIES = {"452": "card_full", "552": "card_full", "421": "disconnected"}
# a network that went, where Python has no exception class of its own (ConnectionError, TimeoutError)
LOST = (errno.ENETDOWN, errno.ENETUNREACH, errno.ENETRESET, errno.EHOSTDOWN, errno.EHOSTUNREACH, errno.ENOTCONN)

# the steps whose work is done in child processes, and a child's words for a full disk (Windows has its own, but in the
# system's language: ff7nx_build looks at the free space too)
CHILD_STEPS = ("lift", "compile", "link")
DISK_FULL_WORDS = ("no space left on device", "not enough space on the disk")


def write(stream, obj: dict) -> None:
    """obj as one line of stream. The JSON is plain ASCII: whatever the stream's encoding, a path arrives unharmed, also
    one that is no valid text (Linux)."""
    stream.write(PREFIX + json.dumps(obj) + "\n")
    stream.flush()


def read(line: str):
    """The event in a line of the builder's output; None for a log line, or one that is broken."""
    if not line.startswith(PREFIX):
        return None
    try:
        obj = json.loads(line[len(PREFIX):])
    except ValueError:
        return None
    return obj if isinstance(obj, dict) else None


def _says_disk_full(exc):
    said = f"{exc}\n{getattr(exc, 'output', '')}".casefold()   # output: a LiftError's, which its message doesn't hold
    return any(words in said for words in DISK_FULL_WORDS)


def kind(step: str, exc: BaseException) -> str:
    """Why the builder ended (one of KINDS): exc, in the builder's own step (check, kit, toolchain, lift, compile, link,
    stage, sd, ftp). The step is needed because the same error means another thing in the copy to the card."""
    if isinstance(exc, KeyboardInterrupt):
        return "stopped"
    if isinstance(exc, check.InputError):
        return "game"
    if isinstance(exc, Blocked):
        return "blocked"
    if isinstance(exc, KitError) or (step == "toolchain" and isinstance(exc, ToolchainError)):
        return "package"   # the lift's ToolchainError is a source run's Python without capstone or pefile
    if isinstance(exc, ftp.ConnectFailed):
        return "unreachable"
    if isinstance(exc, sdcopy.FolderGone):
        return "card_gone"
    code = exc.errno if isinstance(exc, OSError) else None
    if step == "sd" and code in CARD_ERRORS:
        return CARD_ERRORS[code]
    if code == errno.ENOSPC or (step in CHILD_STEPS and _says_disk_full(exc)):
        return "disk_full"
    if step == "ftp":
        if isinstance(exc, ftplib.Error):
            return REPLIES.get(str(exc)[:3], "unknown")
        if isinstance(exc, (EOFError, ConnectionError, TimeoutError)) or code in LOST:
            return "disconnected"
    return "unknown"


class Events:
    """The event lines of one run, written to stream; without a stream (no --progress) every call does nothing."""

    def __init__(self, stream=None, clock=time.monotonic):
        self.stream, self.clock = stream, clock
        self.current = self._said = self._at = None

    @property
    def on(self):
        return self.stream is not None

    def _write(self, obj):
        if self.on:
            try:
                write(self.stream, obj)
            except OSError:
                reader_gone()

    def step(self, name):
        """The window's step name begins."""
        self.current, self._said, self._at = name, None, None
        self._write({"event": "step", "step": name})

    def progress(self, done, total, found=0):
        """How far the step is, and how much of done was found done. Written at most every INTERVAL
        seconds, but always when it is complete."""
        now = self.clock()
        if (done, total) == self._said or (done < total and self._at is not None and now - self._at < INTERVAL):
            return
        self._said, self._at = (done, total), now
        self._write({"event": "progress", "step": self.current, "done": done, "total": total,
                     **({"found": found} if found else {})})

    def end(self, code, why, message):
        self._write({"event": "end", "code": code, "kind": why, "message": message})


def reader_gone():
    """stdout or stderr can't be written: whoever read them is gone, so the build stops as with Ctrl-C. What is still
    said goes nowhere, so that the way out (and Python's own flush at the exit) doesn't fail again at each line. It is
    the only stop: the end of stdin, which a window that dies brings too, would break into the end of the compilers."""
    no_more_stops()
    null = os.open(os.devnull, os.O_WRONLY)
    for fd in (1, 2):
        os.dup2(null, fd)
    os.close(null)
    raise KeyboardInterrupt


def stop_at_end_of_input():
    """From now on the end of stdin stops the builder as Ctrl-C does. Only the first of several stops counts: another
    would break into the killing of the compilers. For the builder's own process only, never in a test's."""
    def once(signum, frame):
        no_more_stops()
        raise KeyboardInterrupt

    signal.signal(signal.SIGINT, once)
    try:   # no child may get this pipe (each is started with stdin=DEVNULL): on Windows one that starts with a pipe
        fd = os.dup(0)   # that is being read here can hang until the read ends
    except OSError:   # no stdin at all: nothing to watch
        return
    threading.Thread(target=_watch, args=(fd,), daemon=True).start()


def no_more_stops():
    signal.signal(signal.SIGINT, signal.SIG_IGN)


def _watch(fd):
    """Waits for the end of stdin, then stops the builder. On macOS and Linux one that is still there HUNG seconds later
    hangs, and nobody is left to end it: it kills its process group, itself and all it started. What the window started
    to keep the computer awake ends by itself then (runner._Awake). Only when it leads its session, as the window starts
    it: on a command line its group may be the shell's, or hold the command line's other programs.
    A builder that is stopped as a whole (SIGSTOP) can do nothing of this before it goes on."""
    try:
        while os.read(fd, 4096):   # not sys.stdin: its lock, held here, would break Python's exit
            pass
    except OSError:
        pass
    if os.name == "nt":   # os.kill would end the process there. The main thread sees this once it runs Python again
        signal.raise_signal(signal.SIGINT)
    else:                 # a signal from outside wakes a main thread that waits for the compilers
        os.kill(os.getpid(), signal.SIGINT)
        time.sleep(HUNG)
        if os.getsid(0) == os.getpid():   # so its group is its own, too
            os.killpg(os.getpid(), signal.SIGKILL)
