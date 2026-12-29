#!/usr/bin/env python3
"""Pictures of the builder's window in every state a player can meet, light and dark, at twice the size: for a look at
the layout and the wording, with made-up paths and nothing built.

usage: "$FF7_NX_STORE/venv-gui/bin/python3" tools/nx/window_shots.py OUT      (tools/nx/gui_venv.sh makes that Python)

Writes OUT/NN-<state>-light.png and -dark.png, in the order a player meets them. Nothing appears on the screen: the
widgets are drawn by the system's own style, but their windows are never put up (WA_DontShowOnScreen), and on macOS the
program doesn't become an app with a place in the Dock, so it can't take the focus. Questions are drawn by Qt: a Mac's
own can't be drawn without showing them.
"""
import dataclasses
import os
import sys
import tempfile
import time

os.environ["QT_MAC_DISABLE_FOREGROUND_APPLICATION_TRANSFORM"] = "1"
if sys.platform.startswith("linux"):
    os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")   # there may be no display
ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, "builder"))

from PySide6.QtCore import QPoint, Qt  # noqa: E402
from PySide6.QtGui import QPixmap  # noqa: E402
from PySide6.QtWidgets import QApplication, QMessageBox  # noqa: E402

from ff7nx import check, form, jobs, updates, window  # noqa: E402

GAME = "/Games/Steam/steamapps/common/FINAL FANTASY VII"
CARD = "/Cards/SWITCH SD"
LONG = "/Games/" + "a folder with a long name/" * 6 + "FINAL FANTASY VII"
ADDRESS = "192.0.2.20:5000"
FILLED = form.Answers(ff7=GAME, console="switch1", sd=CARD, ftp=ADDRESS, languages=("en", "fr"))
WIFI = dataclasses.replace(FILLED, target="ftp")
HALF = f"The game's data folder {LONG}/ff7/workingdir/data is incomplete. Missing: {', '.join(check.REQUIRED)}."
LOG = """[builder] translate: 97 scripts
[builder] compile: recomp_0100.c
[builder] compile: recomp_0101.c
[builder] compile: 412 of 806 files, 0 reused""".splitlines() * 6
HINT = ("macOS stopped the compiler. Open System Settings > Privacy & Security, allow it there, then press Build "
        "again.")
SPACE = form._short("this computer", 5 * form.GB, 3.9 * form.GB)
BOTH = f"{SPACE} {form._short('the SD card', 4 * form.GB, 1.2 * form.GB)}"


class Box(QMessageBox):
    def __init__(self, *a, **kw):
        super().__init__(*a, **kw)
        self.setAttribute(Qt.WidgetAttribute.WA_DontShowOnScreen)


class Runner:
    running = False

    def __init__(self, *a):
        pass

    def start(self):
        self.running = True

    def stop(self):
        pass

    def wait(self, timeout):
        return not self.running


class Studio:
    def __init__(self, app, out, dd):
        self.app, self.out, self.dd, self.count = app, out, dd, 0
        self.wins = []

    def settle(self, seconds=0.05):
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            self.app.processEvents()
            time.sleep(0.002)

    def window(self, a=None, game=form.Field(True, form.FOUND), target=form.Field(True), copies=None, release=None,
               size=None):
        """A window with these answers, whose checks say what is given."""
        a = a or form.Answers(ff7=GAME)
        form.check_game = lambda path, copies: game
        form.check_target = lambda answers, out: target
        window.settings.load = lambda dd: {}
        win = window.MainWindow(self.dd, "darwin", lambda: [] if copies is None else copies, Runner, lambda: release)
        self.wins.append(win)
        win.setAttribute(Qt.WidgetAttribute.WA_DontShowOnScreen)
        win.setAttribute(Qt.WidgetAttribute.WA_ShowWithoutActivating)
        win.form.game.setText(a.ff7)
        win.target.sd.setText(a.sd)
        win.target.ftp.setText(a.ftp)
        if a.console:
            win.form.consoles[a.console].setChecked(True)
        for key in a.languages:
            win.form.languages[key].setChecked(True)
        if a.target == "ftp":
            win.target.to_ftp.setChecked(True)
        win.show()
        if size:
            win.resize(*size)
        self.settle(0.4)
        return win

    def shoot(self, name, win, widget=None):
        widget = widget or win
        self.count += 1
        for scheme in ("Light", "Dark"):
            self.app.styleHints().setColorScheme(getattr(Qt.ColorScheme, scheme))
            QApplication.setActiveWindow(widget)   # drawn as the window in use; the system isn't told
            self.settle()
            picture = QPixmap(widget.size() * 2)
            picture.setDevicePixelRatio(2)
            picture.fill(widget.palette().window().color())
            widget.render(picture, QPoint(0, 0))
            picture.save(os.path.join(self.out, f"{self.count:02d}-{name}-{scheme.lower()}.png"))

    def question(self, name, win, ask):
        ask()
        self.settle()
        self.shoot(name, win, win._question)
        win._drop_question()

    def run(self, a, step, part, left="", send_only=False):
        win = self.window(a)
        win._start(a, send_only, [])
        win._ticks.stop()
        bar = win._run.bar
        bar.feed({"event": "step", "step": step})
        bar.feed({"event": "progress", "step": step, "done": part, "total": 100})
        win.building.show_bar(bar)
        if left:   # an estimate takes the bar's own words' place
            win.building.time_left.say(left)
        return win

    def end(self, name, a, kind, message="", step="build", target=form.Field(True)):
        win = self.run(a, step, 40)
        form.check_target = lambda answers, out: target
        win._runner.running = False
        win._ended(win._run, {"event": "end", "code": 1, "kind": kind, "message": message})
        self.settle(0.1)
        self.shoot(name, win)
        return win


def pictures(s):
    no_card = form.Field(False, form.NO_CARD)
    s.shoot("first-start", s.window(target=no_card))
    s.shoot("game-not-found", s.window(form.Answers(ff7=""), form.Field(False, form.NOT_FOUND), no_card))
    for name, why in (("old-edition", check.OLD_EDITION), ("incomplete", check.FILES_MISSING),
                      ("other-release", check.OTHER_RELEASE), ("not-here", check.NOT_HERE),
                      ("damaged", check.DAMAGED), ("no-pad-file", check.NO_PAD),
                      ("unreadable", check.UNREADABLE.replace("{why}", "Permission denied")),
                      ("silent-drive", jobs.DRIVE_SILENT)):
        s.shoot(f"game-{name}", s.window(FILLED, form.Field(False, why)))
    s.shoot("game-steams-is-unusable", s.window(form.Answers(), form.Field(False, form.NOT_USABLE.replace(
        "{path}", GAME).replace("{why}", check.FILES_MISSING)), no_card))
    s.shoot("game-steams-is-incomplete", s.window(
        form.Answers(), form.Field(False, form.INCOMPLETE.replace("{path}", GAME)), no_card))
    s.shoot("game-not-chosen", s.window(form.Answers(), form.Field(False, form.NOT_CHOSEN.replace("{path}", GAME)),
                                        no_card))
    s.shoot("card-gone", s.window(FILLED, target=form.Field(False, form.CARD_GONE)))
    s.shoot("card-silent", s.window(FILLED, target=form.Field(False, jobs.CARD_SILENT)))
    s.shoot("card-odd", s.window(FILLED, target=form.Field(True, form.ODD_CARD)))
    s.shoot("address-wrong", s.window(dataclasses.replace(WIFI, ftp="192.0.2"),
                                      target=form.Field(False, form.BAD_ADDRESS)))
    s.shoot("filled-in", s.window(FILLED))
    s.shoot("filled-in-wifi", s.window(WIFI))
    s.shoot("banner", s.window(FILLED, release=updates.Release("0.3.1", "")))
    win = s.window(WIFI)
    win._prep = object()
    win._say_busy(window.SPACE)
    s.shoot("checking-space", win)
    s.question("question-space", win,
               lambda: win._ask(window.SHORT_TITLE, SPACE, window.ANYWAY, window.GO_BACK))
    s.question("question-space-both", win,
               lambda: win._ask(window.SHORT_TITLE, BOTH, window.ANYWAY, window.GO_BACK))
    win._say_busy(window.CONNECTING)
    s.shoot("trying-the-console", win)
    s.question("question-no-answer", win, lambda: win._connected(win._prep, WIFI, [], False))
    s.question("cannot-make-folder", win, lambda: win._ask(
        window.NO_FOLDER_TITLE, jobs.NO_FOLDER.replace("{path}", LONG).replace("{why}", "Permission denied"), None,
        "OK"))
    s.question("cannot-start-silent-drive", win, lambda: win._ask(
        window.NO_FOLDER_TITLE, jobs.READY_SILENT_SD, None, "OK"))
    s.shoot("building-start", s.run(FILLED, "translate", 0))
    win = s.run(dataclasses.replace(FILLED, console="switch2"), "build", 51, "About 10 minutes left in this step")
    s.shoot("building", win)
    win.building.show_details.click()
    win.building.details.appendPlainText("\n".join(LOG))
    s.settle(0.1)
    s.shoot("building-details", win)
    s.question("question-close", win, win.close)
    win._stop()
    s.shoot("stopping", win)
    win = s.run(FILLED, "send", 40, "Less than a minute left in this step")
    s.shoot("copying", win)
    s.question("question-cancel-copy", win, win._cancel)
    win = s.run(WIFI, "send", 40, "About 25 minutes left in this step", send_only=True)
    s.shoot("sending-again", win)
    s.question("question-cancel-send", win, win._cancel)
    s.end("end-done-card", FILLED, "ok", step="send")
    s.end("end-done-wifi", WIFI, "ok", step="send")
    s.end("end-stopped", FILLED, "stopped")
    s.end("end-stopped-copying", FILLED, "stopped", step="send")
    s.end("end-game", FILLED, "game", HALF, step="translate")
    s.end("end-package", FILLED, "package")
    win = s.end("end-disk-full", FILLED, "disk_full")
    win._prep = object()
    win._say_busy(window.SPACE)
    s.settle(0.1)
    s.shoot("end-building-again", win)
    s.end("end-card-gone-early", FILLED, "card_gone", step="translate")
    s.end("end-blocked", FILLED, "blocked", HINT)
    s.end("end-unknown", FILLED, "unknown", f"link: ld.lld failed with exit code 1 on {LONG}/work/obj/recomp_0100.o")
    s.end("end-card-full", FILLED, "card_full", step="send")
    s.end("end-card-gone", FILLED, "card_gone", step="send", target=form.Field(False, form.CARD_GONE))
    s.end("end-card-refused", FILLED, "card_refused", step="send")
    s.end("end-unreachable", WIFI, "unreachable", step="send")
    s.end("end-disconnected", WIFI, "disconnected", step="send")
    s.end("end-unknown-sending", WIFI, "unknown", "ftp: 550 the server's own words", step="send")
    s.shoot("small-window", s.window(FILLED, size=(10, 10)))
    font = s.app.font()
    big = s.app.font()
    big.setPointSizeF(font.pointSizeF() * 2)
    s.app.setFont(big)
    s.shoot("large-text", s.window(FILLED, form.Field(False, check.OLD_EDITION)))
    s.shoot("large-text-building-start", s.run(FILLED, "translate", 0))
    s.shoot("large-text-building", s.run(FILLED, "build", 51, "About 10 minutes left in this step"))
    s.app.setFont(font)


def main(argv):
    if len(argv) != 1:
        print("usage: window_shots.py OUT", file=sys.stderr)
        return 64
    os.makedirs(argv[0], exist_ok=True)
    QApplication.setAttribute(Qt.ApplicationAttribute.AA_DontUseNativeDialogs)
    app = QApplication(["window_shots"])
    window.QMessageBox = Box
    with tempfile.TemporaryDirectory() as dd:
        studio = Studio(app, argv[0], dd)
        pictures(studio)
        for win in studio.wins:
            win._leaving = True
            win.close()
    print(f"{studio.count} states, each light and dark, drawn with Qt's {app.platformName()} platform: {argv[0]}")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
