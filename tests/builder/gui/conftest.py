"""The window's tests: a window without a screen, on a made-up game, card and data folder, and a stand-in for the
builder that the test feeds. They need PySide6 (tools/nx/gui_venv.sh); without it test_window.py skips itself."""
import os
import sys
import threading
import time

import pytest

os.environ["QT_QPA_PLATFORM"] = "offscreen"   # no window, whoever uses this computer
if sys.platform == "win32":   # there this platform finds no fonts by itself, and every letter would be the same box
    os.environ.setdefault("QT_QPA_FONTDIR", os.path.join(os.environ.get("SystemRoot", r"C:\Windows"), "Fonts"))

from conftest import FAKE_EXE, make_data, write  # noqa: E402
from ff7nx import check, events, settings, steam  # noqa: E402


class FakeRunner:
    """runner.Runner's outside. feed(), line() and end() come from another thread, as the real one's calls do."""

    def __init__(self, argv, on_event, on_line, on_end):
        self.argv, self.on_event, self.on_line, self.on_end = argv, on_event, on_line, on_end
        self.running, self.stops, self.ended = False, 0, threading.Event()

    def start(self):
        self.running = True

    def stop(self):
        self.stops += 1

    def wait(self, timeout):
        return self.ended.wait(timeout)

    def _call(self, what, *args):
        t = threading.Thread(target=what, args=args)
        t.start()
        t.join()

    def step(self, name, done=None, total=100):
        self._call(self.on_event, {"event": "step", "step": name})
        if done is not None:
            self._call(self.on_event, {"event": "progress", "step": name, "done": done, "total": total})

    def lines(self, *lines):
        self._call(lambda: [self.on_line(line) for line in lines])

    def end(self, kind="ok", message="", code=1):
        assert kind in events.KINDS
        self.running = False
        self._call(self.on_end, {"event": "end", "code": code, "kind": kind, "message": message})
        self.ended.set()


class Opened:
    """A window and what a test does with it."""

    def __init__(self, app, win, runners, urls):
        self.app, self.win, self.runners, self.urls = app, win, runners, urls

    def __getattr__(self, name):
        """The widget with this object name."""
        from PySide6.QtWidgets import QWidget
        found = self.win.findChildren(QWidget, name)
        assert len(found) == 1, (name, found)
        return found[0]

    @property
    def runner(self):
        return self.runners[-1]

    @property
    def page(self):
        return self.win.stack.currentWidget().objectName()

    @property
    def question(self):
        return self.win._question

    def says(self, name):
        """A text as it was given, without the places to break it at."""
        return getattr(self, name).text().replace("\u200b", "")

    def until(self, what, seconds=10):
        end = time.monotonic() + seconds
        while not what():
            assert time.monotonic() < end, "waited in vain"
            self.app.processEvents()
            time.sleep(0.002)

    def settle(self, seconds=0.05):
        """Time for what should not happen."""
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            self.app.processEvents()
            time.sleep(0.002)

    def answer(self, button):
        box = self.question
        next(b for b in box.buttons() if b.text() == button).click()
        self.app.processEvents()

    def activate(self):
        """The player comes back from another program."""
        from PySide6.QtCore import QEvent
        self.win.activateWindow()
        self.until(self.win.isActiveWindow)
        self.app.sendEvent(self.win, QEvent(QEvent.Type.ActivationChange))

    def ready(self):
        self.until(self.build.isEnabled)

    def begin(self):
        """Build pressed, and the builder started."""
        n = len(self.runners)
        self.ready()
        self.build.click()
        self.until(lambda: len(self.runners) > n)
        assert self.page == "building"
        return self.runner

    def finish(self, *a, **kw):
        self.runner.end(*a, **kw)
        self.until(lambda: self.page == "end")


@pytest.fixture(scope="session")
def app():
    from PySide6.QtWidgets import QApplication
    return QApplication.instance() or QApplication(["test"])


class Place:
    """The player's things, all under the test's folder."""

    def __init__(self, tmp_path):
        self.root, self.dd = tmp_path, str(tmp_path / "data folder")
        self.game = str(tmp_path / "FINAL FANTASY VII")
        self.card = str(tmp_path / "card")
        os.makedirs(os.path.join(self.card, "switch"))
        self.make_game(self.game)

    def make_game(self, path):
        write(os.path.join(path, "ff7", "resources", "ff7_1.02", "ff7_en"), FAKE_EXE)
        make_data(os.path.join(path, "ff7", "workingdir", "data"))
        write(os.path.join(path, "ff7", "workingdir", "ff7input.cfg"), b"cfg")

    def copy(self):
        return steam.Copy(self.game, check.check_install(self.game), "")

    def save(self, **answers):
        settings.save(self.dd, answers)

    def filled(self, **more):
        self.save(**{"console": "switch1", "ff7": self.game, "target": "sd", "sd": self.card,
                     "ftp": "192.0.2.20:5000", "languages": "en", **more})


@pytest.fixture
def place(tmp_path, monkeypatch):
    home = tmp_path / "home"
    home.mkdir()
    for name in ("HOME", "USERPROFILE"):
        monkeypatch.setenv(name, str(home))
    monkeypatch.setenv("LOCALAPPDATA", str(home / "Local"))
    monkeypatch.setenv("XDG_DATA_HOME", str(home / "share"))
    return Place(tmp_path)


@pytest.fixture
def opened(app, place, monkeypatch):
    """opened(copies, release, platform) -> Opened. An error in a slot fails the test."""
    from ff7nx import window
    windows, errors = [], []
    monkeypatch.setattr(sys, "excepthook", lambda kind, error, trace: errors.append(error))
    monkeypatch.setattr(window, "TYPING", 20)
    monkeypatch.setattr(window, "TICK", 10)
    urls = []
    monkeypatch.setattr(window, "open_url", lambda url: urls.append(url.toString()))

    def open_(copies=None, release=None, platform="linux", show=True, find=None, check_update=None):
        runners = []
        copies = [place.copy()] if copies is None else copies

        def make(*a):
            runners.append(FakeRunner(*a))
            return runners[-1]

        win = window.MainWindow(place.dd, platform, find or (lambda: copies), make, check_update or (lambda: release))
        windows.append(win)
        if show:
            win.show()
        o = Opened(app, win, runners, urls)
        o.errors = errors
        return o

    yield open_
    for win in windows:
        win._leaving = True
        win.close()
        win.deleteLater()
    app.processEvents()
    assert not errors


@pytest.fixture
def win(opened, place):
    """An open window with everything filled in by last time's answers."""
    place.filled()
    w = opened()
    w.ready()
    return w
