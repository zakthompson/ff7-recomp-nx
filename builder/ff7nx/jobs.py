"""What the window (window.py) does off its own thread, and how the answers come back: whatever reads a disk or the
network, since a pulled card, a sleeping drive or a console that is off can hold a call for seconds, or for good. The
threads are daemons that nobody waits for: a call that never returns is given up, and doesn't hold the window's end.
"""
import dataclasses
import logging
import os
import sys
import threading

from PySide6.QtCore import QObject, Qt, QTimer, Signal

from . import check, form, ftp, settings, steam

CONNECT_SECONDS = 5
GIVE_UP = 15_000   # ms that an answer may take: a sleeping drive needs some ten seconds
# ms for getting ready: it reads the exe and the sizes of thousands of files, and a hard disk may have to wake up first
READY_GIVE_UP = 60_000
NO_CHECK = "This folder can't be checked. Choose another one."
DRIVE_SILENT = "This drive doesn't answer. Choose another folder, or connect it again."
CARD_SILENT = "The SD card doesn't answer. Take it out and put it back in, or choose another one."
# getting ready reads more than one drive: which of them hangs is not known
READY_SILENT_SD = ("The drive with the game, or the SD card, doesn't answer. Connect it again, or choose another "
                   "folder.")
READY_SILENT_FTP = "The drive with the game doesn't answer. Connect it again, or choose another folder."
# sending again over Wi-Fi reads neither the game nor a card: only the builder's own folder
SEND_SILENT_FTP = "This computer's drive doesn't answer. Try again in a moment."
NO_FOLDER = "The builder can't make its folder {path} ({why}). Make sure that the disk isn't full or write-protected."

log = logging.getLogger("ff7nx.window")


class Post(QObject):
    """Has the window's thread make a call, from any thread. After close() nothing is called any more."""
    _calls = Signal(object)

    def __init__(self):
        super().__init__()
        self._open, self._lock = True, threading.Lock()
        self._calls.connect(self._call, Qt.ConnectionType.QueuedConnection)
        self._timers = QObject(self)   # singleShot's context. Not self: PySide never makes the call for a callable one

    def __call__(self, what, *args):
        with self._lock:   # so that no thread is in Qt once close() is back
            if self._open:
                self._calls.emit((what, args))

    def _call(self, call):
        if self._open:
            call[0](*call[1])

    def later(self, ms, what):
        """what() in ms, from the window's thread. An error in a QTimer.singleShot call reaches no hook, and PySide
        loses the queued call that comes after it: so it is caught here and handed to the hook."""
        def call():
            if self._open:
                try:
                    what()
                except Exception:
                    sys.excepthook(*sys.exc_info())

        QTimer.singleShot(ms, self._timers, call)

    @property
    def is_open(self) -> bool:
        return self._open

    def close(self):
        with self._lock:
            self._open = False


def off_thread(post, work, then, late=None, patience=None):
    """then(work()) with work on a thread of its own; None when it failed in a way nobody foresaw (the log says how).
    late() comes when the answer isn't there after patience ms (GIVE_UP); the answer may still follow, for then to
    know it by."""
    answered = []

    def run():
        try:
            answer = work()
        except Exception:
            log.exception("a job of the window failed")
            answer = None
        post(came, answer)

    def came(answer):
        answered.append(True)
        then(answer)

    if late:
        post.later(patience or GIVE_UP, lambda: answered or late())
    try:
        threading.Thread(target=run, name="window's job", daemon=True).start()
    except RuntimeError:   # the system gives no more threads
        log.exception("a job of the window could not start")
        post(came, None)


@dataclasses.dataclass(eq=False)
class Question:
    about: str     # the path
    work: object
    anew: bool     # the player asks, not the window by itself


class Checks:
    """The checks of one field: one at a time, off the window's thread. Only the answer to the newest question is told;
    a question that comes while a check runs waits for its end, and takes the place of one that waits already.

    A check that takes longer than GIVE_UP is given up: silent is told in place of its answer, and the next one may run.
    Its thread can't be ended, so the window doesn't ask about the same path again by itself until that is back: a drive
    that is gone for good would collect a thread every few seconds."""

    def __init__(self, post, told, silent):
        self._post, self._told, self._silent = post, told, form.Field(False, silent)
        self._newest = self._next = self._running = None
        self._hanging = []   # those given up whose threads aren't back
        self._typing = QTimer(singleShot=True, timeout=self._go)

    def ask(self, about, work, wait=0, anew=False):
        """wait: ms in which a newer question may still come. anew: also when an earlier check of it hangs."""
        waiting = self._next
        anew = anew or (waiting is not None and waiting.about == about and waiting.anew)
        self._newest = self._next = Question(about, work, anew)
        self._typing.start(wait)

    def drop(self):
        self._newest = self._next = None
        self._typing.stop()

    @property
    def busy(self) -> bool:
        return self._running is not None or self._next is not None

    def _go(self):
        if self._running or self._next is None or not self._post.is_open:
            return
        asked, self._next = self._next, None
        if not asked.anew and any(q.about == asked.about for q in self._hanging):
            self._told(self._silent)
            return
        self._running = asked
        off_thread(self._post, asked.work, lambda answer: self._came(asked, answer), lambda: self._give_up(asked))

    def _came(self, asked, answer):
        if asked in self._hanging:
            self._hanging.remove(asked)
        else:
            self._over(asked, answer or form.Field(False, NO_CHECK))

    def _give_up(self, asked):
        log.warning("no answer about %s", asked.about)
        self._hanging.append(asked)
        self._over(asked, self._silent)

    def _over(self, asked, answer):
        self._running = None
        if not self._typing.isActive():
            self._go()
        if asked is self._newest:
            self._told(answer)


# ---- the work ----
def get_ready(dd, a, send_only):
    """Before a run: (why it can't start, why there may be too little space, the builder's command line)."""
    try:
        settings.save(dd, {**dataclasses.asdict(a), "ff7": form.typed_path(a.ff7), "sd": form.typed_path(a.sd),
                           "ftp": settings.clean_address(a.ftp)})
    except (OSError, ValueError) as e:   # only the next start misses them
        log.warning("the answers could not be saved: %s", e)
    out, work = settings.folders(dd, a.console)
    try:
        os.makedirs(out, exist_ok=True)   # dd too. builder.log goes there, whatever happens
    except OSError as e:
        log.warning("%s could not be made: %s", out, e)
        return NO_FOLDER.replace("{path}", out).replace("{why}", e.strerror or str(e)), "", []
    short = ""
    if not send_only:
        try:
            short = form.check_space(a, check.check_install(form.typed_path(a.ff7)), out)
        except (check.InputError, OSError, ValueError) as e:   # the builder will say why
            log.warning("the space was not checked: %s", e)
    return "", short, form.argv(a, out, work, send_only)


def answers(address) -> bool:
    """Whether the console at address (settings.clean_address's) lets the builder in."""
    try:
        ftp.connect(*ftp.parse_target(address), timeout=CONNECT_SECONDS).close()
    except (OSError, EOFError, ftp.ftplib.Error) as e:
        log.info("the console doesn't answer: %s", e)
        return False
    return True


def first_folder(field, places) -> str:
    """Where a folder dialog starts: at the folder in its field, else the first of places that is there."""
    return next((p for p in (form.typed_path(field), *places) if p and os.path.isdir(p)), "")


def game_places(platform, copies) -> list:
    home = os.path.expanduser("~")
    roots = steam.steam_roots(platform, os.environ, home)
    return [*(os.path.dirname(c.path) for c in copies), *(os.path.join(r, "steamapps", "common") for r in roots), home]


def card_places(platform) -> list:
    """Where the system puts its removable drives. Windows has no folder for them: WINDOWS_DRIVES."""
    if platform == "win32":
        return []
    if platform == "darwin":
        return ["/Volumes"]
    user = os.path.basename(os.path.expanduser("~"))
    return [f"/run/media/{user}", f"/media/{user}", "/media", os.path.expanduser("~")]
