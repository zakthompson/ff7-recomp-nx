"""The builder's window: draws the rules of form.py, progress.py and outcome.py on the pages of pages.py, and runs the
builder (runner.py) as a process of its own. No rule is made here.

Nothing that reads a disk or the network runs on the window's thread, since a pulled card, a sleeping drive or a console
that is off can hold a call for seconds. It runs on threads that nobody waits for, and its answer comes back to the
window's thread (jobs.py). So do the Runner's calls. An answer to a question that is no longer asked is dropped.

What the window has to say to a developer goes to the log "ff7nx.window", which ff7nx_window.py writes to
<data folder>/window.log.
"""
import collections
import dataclasses
import logging
import os
import subprocess
import sys
import time

from PySide6.QtCore import QDir, QEvent, Qt, QTimer, QUrl
from PySide6.QtGui import QDesktopServices
from PySide6.QtWidgets import QFileDialog, QMessageBox, QStackedWidget, QVBoxLayout, QWidget

from . import consoles, form, frozen, jobs, outcome, pages, progress, settings
from .version import BUILDER_VERSION

TITLE = "ff7-recomp-nx builder"
PROJECT = "https://github.com/zakthompson/ff7-recomp-nx"
TYPING = 300        # ms without a change before what is typed is checked
TICK = 200          # ms between two looks at the log's new lines and the time left
LOOK_AGAIN = 2000   # ms between two looks for a card: putting one in or taking it out may not activate the window
DIALOG_WAIT = 1000  # ms for finding out where a folder dialog starts; then it opens anywhere
STOP_SECONDS = 10   # a build that is still there this long after its stop doesn't hold the window any longer
LINE = 2000         # characters of a log line shown in the details
WINDOWS_DRIVES = "clsid:0AC0837C-BBF8-452A-850D-79D08E667CA7"   # "This PC", as Qt takes a folder without a path

LOOKING = "Looking for the game in Steam…"
CHECKING = "Checking…"
NO_CONSOLE = "Choose your console."
SPACE = "Checking the free space…"
CONNECTING = "Trying to reach the console…"
GO_BACK, ANYWAY = "Go back", "Build anyway"
SHORT_TITLE = "There may not be enough space"
SILENT_TITLE = "The console doesn't answer"
SILENT = " You can also build now: the files are sent at the end."
NO_FOLDER_TITLE = "The build can't start"
NOT_FORESEEN = "Something went wrong. Try it again; if it happens again, the log has the details for a bug report."
STOP_SEND = {"sd": "Stop copying?", "ftp": "Stop sending?"}
CLOSE_TITLE = "Stop the build and close?"
PARTLY = "The SD card will be incomplete until all the files are on it."
KEPT = "The finished work is kept: the next build goes on from there."

log = logging.getLogger("ff7nx.window")


def open_url(url: QUrl):
    """url in the browser, or a folder in the system's file window."""
    if frozen.is_frozen() and sys.platform.startswith("linux"):   # Qt would start it with this app's libraries
        subprocess.Popen(["xdg-open", bytes(url.toEncoded()).decode()], env=frozen.system_env(os.environ),
                         start_new_session=True, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                         stderr=subprocess.DEVNULL)
    else:
        QDesktopServices.openUrl(url)


@dataclasses.dataclass(eq=False)
class Run:
    """One run of the builder. Its calls name it, so that nothing late of an older one counts."""
    answers: form.Answers
    out: str
    bar: progress.Bar
    lines: collections.deque = dataclasses.field(default_factory=lambda: collections.deque(maxlen=pages.LOG_LINES))
    told: bool = True   # the builder told its end itself: builder.log is this run's, and has the reason


# ---- the window --------------------------------------------------------------------------------------------------
class MainWindow(QWidget):
    """dd: the data folder. platform: sys.platform's. find_copies() -> [steam.Copy]. make_runner(argv, on_event,
    on_line, on_end) -> a runner.Runner, not started; argv: form.argv's. check_update() -> updates.Release or None."""

    def __init__(self, dd: str, platform: str, find_copies, make_runner, check_update):
        super().__init__(windowTitle=TITLE)
        self._dd, self._platform = dd, platform
        self._find_copies, self._make_runner = find_copies, make_runner
        self._copies = None                 # Steam's, once they are known
        self._game = self._target = None    # the fields' form.Field; None while one is being checked
        self._prep = None       # while Build gets ready: its token
        self._run = self._runner = None     # the last run
        self._question = None   # the open one
        self._dialog = None     # the open folder dialog; a token while it is about to open
        self._searching = False   # Steam is being looked through
        self._release = None
        self._stopping = self._closing = self._leaving = False
        self._lent = False      # Back has the focus only until Try again is on
        self._size = None       # the size the window gave itself last
        self._post = jobs.Post()
        self._game_checks = jobs.Checks(self._post, self._game_told, jobs.DRIVE_SILENT)
        self._target_checks = jobs.Checks(self._post, self._target_told, jobs.CARD_SILENT)
        self._ticks = QTimer(self, interval=TICK, timeout=self._tick)
        self._looks = QTimer(self, interval=LOOK_AGAIN, timeout=self._look_for_card)
        self._ending = QTimer(self, interval=50, timeout=self._wait_for_end)

        self.target = pages.TargetBox()
        self.form = pages.FormPage(self.target, BUILDER_VERSION)
        self.building = pages.BuildPage()
        self.end = pages.EndPage()
        self.stack = QStackedWidget()
        for page in (self.form, self.building, self.end):
            self.stack.addWidget(page)
        layout = QVBoxLayout(self)
        layout.setContentsMargins(0, 0, 0, 0)
        layout.addWidget(self.stack)
        self._connect()
        self.form.game_note.say(LOOKING)
        self._console_changed()
        em = self.fontMetrics().averageCharWidth()
        self._set_minimum()
        self.resize(max(em * 90, self.minimumWidth()), 1)
        self._fit(first=True)

        self._looks.start()
        jobs.off_thread(self._post, lambda: settings.load(dd), self._fill)
        jobs.off_thread(self._post, check_update, self._offer)

    def _connect(self):
        f, t = self.form, self.target
        f.game.textChanged.connect(self._game_changed)
        for field, radio in ((t.sd, t.to_sd), (t.ftp, t.to_ftp)):
            field.textChanged.connect(lambda: self._target_changed(anew=True))
            field.textEdited.connect(lambda _, radio=radio: radio.setChecked(True))   # who types there means it
        t.to_sd.toggled.connect(lambda: self._target_changed(anew=False))
        for radio in f.consoles.values():
            radio.toggled.connect(self._console_changed)
        f.game_browse.clicked.connect(self._browse_game)
        t.sd_browse.clicked.connect(self._browse_card)
        f.build.clicked.connect(self._build)
        f.download.clicked.connect(lambda: open_url(QUrl(self._release.url)))
        f.project.clicked.connect(lambda: open_url(QUrl(PROJECT)))
        f.licences.clicked.connect(lambda: open_url(QUrl.fromLocalFile(frozen.app_dir())))
        self.building.cancel.clicked.connect(self._cancel)
        self.end.retry.clicked.connect(self._retry)
        self.end.build_again.clicked.connect(self._build_again)
        self.end.back.clicked.connect(self._back)
        self.end.open_log.clicked.connect(self._open_log)

    # ---- the answers and their checks ----
    def answers(self) -> form.Answers:
        f, t = self.form, self.target
        return form.Answers(
            ff7=f.game.text(), console=next((key for key, radio in f.consoles.items() if radio.isChecked()), ""),
            target="sd" if t.to_sd.isChecked() else "ftp", sd=t.sd.text(), ftp=t.ftp.text(),
            languages=tuple(key for key, tick in f.languages.items() if tick.isChecked()))

    def _fill(self, saved):
        """Last time's answers, then the look into Steam. The player may have been faster: what is touched stays."""
        saved, now = saved or {}, self.answers()
        a, was = form.first_answers(saved, []), ""   # was: the game's field as it is left here; "" also when touched
        if a.console and not now.console:
            self.form.consoles[a.console].setChecked(True)
        if a.target == "ftp" and not now.sd:   # who has typed a card's folder means the card
            self.target.to_ftp.setChecked(True)
        for field, text in ((self.target.sd, a.sd), (self.target.ftp, a.ftp)):
            if not field.text():
                field.setText(text)
        for key in a.languages:
            self.form.languages[key].setChecked(True)
        if not now.ff7:
            self.form.game.setText(a.ff7)
            was = self.form.game.text()
        self._search_steam(saved, was)

    def _search_steam(self, saved, was):
        self._searching = True

        def look():
            copies = self._find_copies()
            return copies, form.first_answers(saved, copies).ff7

        jobs.off_thread(self._post, look, lambda found: self._steam_searched(was, *(found or ([], was))))

    def _steam_searched(self, was, copies, path):
        self._searching, self._copies = False, copies
        log.info("Steam has %s", [(c.path, c.reason or "usable") for c in copies] or "no copy")
        if self.form.game.text() == was != path:   # else the player has chosen one meanwhile
            self.form.game.setText(path)
        else:
            self._check_game()

    def _game_changed(self):
        self._game = None
        known = self._copies is not None or self.form.game.text().strip()
        self.form.game_note.say(CHECKING if known else LOOKING)
        if known:
            self._check_game(TYPING, anew=True)
        else:   # nothing to say before Steam's copies are known
            self._game_checks.drop()
        self._refresh()

    def _check_game(self, wait=0, anew=False):
        """What was said of the game stands until the answer is there. anew: the player's question (jobs.Checks)."""
        path, copies = self.form.game.text(), self._copies or []
        self._game_checks.ask(path, lambda: form.check_game(path, copies), wait, anew)

    def _come_back_to_game(self):
        """The player may have put right what was wrong with the game, here or in Steam. A usable one isn't read again
        each time: that is the whole exe."""
        if self._game is None or self._game.ok:
            return
        if self.form.game.text().strip() or any(c.install for c in self._copies or []):
            self._check_game()
        elif not self._searching:
            self._search_steam({}, self.form.game.text())

    def _game_told(self, field):
        self._game = field
        self.form.game_note.say(field.text)
        self._refresh()

    def _target_changed(self, anew):
        self._target = None
        self.target.note.say(CHECKING if self.target.to_sd.isChecked() else "")
        self._check_target(TYPING if self.target.sd.hasFocus() else 0, anew)
        self._refresh()

    def _check_target(self, wait=0, anew=False):
        """What was said of the target stands until the answer is there."""
        a = self.answers()
        if a.target == "ftp":   # its form only: said while typing
            self._target_checks.drop()
            self._target_told(form.check_target(a, ""))
        else:
            out, _ = settings.folders(self._dd, a.console or consoles.DEFAULT)
            self._target_checks.ask(a.sd, lambda: form.check_target(a, out), wait, anew)

    def _target_told(self, field):
        self._target = field
        self.target.note.say(field.text)
        self._refresh()

    def _look_for_card(self):
        """One that isn't there may be put in. On the end page also one that is there may be taken out: Try again is for
        a card that is in. Not while a run goes on or gets ready, which has the card to itself."""
        if (self.target.isVisible() and self.target.to_sd.isChecked() and self.target.sd.text()
                and self._target and not self._target_checks.busy and not self._prep and not self._runs
                and (not self._target.ok or self.stack.currentWidget() is self.end)):
            self._check_target()

    def _console_changed(self):
        self.form.console_note.say("" if self.answers().console else NO_CONSOLE)
        self._check_target()   # the builder's own folder is the console's
        self._refresh()

    def _refresh(self):
        """What may be pressed now."""
        idle, no = self._prep is None, form.Field(False)
        self.form.fields.setEnabled(idle)
        self.target.setEnabled(idle)
        self.form.build.setEnabled(idle and form.ready(self.answers(), self._game or no, self._target or no))
        self.end.build_again.setEnabled(idle)
        self.end.back.setEnabled(idle)
        self._turn_retry(idle, (self._target or no).ok)
        self._post.later(0, self._fit)   # the notes may have grown

    def _turn_retry(self, idle, ok):
        """Try again on or off. When it goes off with the focus (the card is out), Back gets it, not whatever comes next
        on the page, and gives it back; but nobody takes it from where the player has gone."""
        retry, back, at = self.end.retry, self.end.back, self.focusWidget()
        lent = self._lent and at is back
        if idle and not ok and at is retry:
            back.setFocus()
            lent = True
        retry.setEnabled(idle and ok)
        if lent and retry.isEnabled():
            retry.setFocus()
            lent = False
        self._lent = lent and idle

    # ---- choosing a folder ----
    def _browse_game(self):
        copies = self._copies or []
        self._browse("Choose the game's folder", self.form.game, lambda: jobs.game_places(self._platform, copies))

    def _browse_card(self):
        self._browse("Choose the SD card", self.target.sd, lambda: jobs.card_places(self._platform),
                     WINDOWS_DRIVES if self._platform == "win32" else "")

    def _browse(self, title, field, places, anywhere=""):
        if self._dialog:
            return
        typed, about_to = field.text(), object()
        self._dialog = about_to

        def show(folder):   # once, by whichever comes first: the answer or the end of the patience
            if self._dialog is about_to:
                self._choose(title, field, folder or anywhere)

        jobs.off_thread(self._post, lambda: jobs.first_folder(typed, places()), show)
        self._post.later(DIALOG_WAIT, lambda: show(""))

    def _choose(self, title, field, start):
        dialog = self._dialog = QFileDialog(self, title)
        dialog.setFileMode(QFileDialog.FileMode.Directory)
        dialog.setOption(QFileDialog.Option.ShowDirsOnly)
        if start.startswith("clsid:"):
            dialog.setDirectoryUrl(QUrl(start))
        elif start:
            dialog.setDirectory(start)

        def chosen(path):
            if field is self.target.sd:
                self.target.to_sd.setChecked(True)
            was = field.text()
            field.setText(QDir.toNativeSeparators(path))
            if field.text() == was:   # it says nothing then, but the folder may be another one than before
                field.textChanged.emit(was)

        def finished(_):
            self._dialog = None
            dialog.deleteLater()

        dialog.fileSelected.connect(chosen)
        dialog.finished.connect(finished)
        dialog.open()

    # ---- before a run ----
    def _build(self):
        self._prepare(self.answers(), False)

    def _build_again(self):
        self._prepare(self._run.answers, False)

    def _retry(self):
        """Only the send again, of what the last run built, to where the fields say now."""
        now = self.answers()
        self._prepare(dataclasses.replace(self._run.answers, target=now.target, sd=now.sd, ftp=now.ftp), True)

    def _prepare(self, a, send_only):
        if self._prep:
            return
        if not isinstance(self._dialog, QFileDialog):
            self._dialog = None   # one that is about to open would open over the build
        prep = self._prep = object()
        self._say_busy("" if send_only else SPACE)
        if send_only:   # which reads nothing of the game
            silent = jobs.SEND_SILENT_FTP if a.target == "ftp" else jobs.CARD_SILENT
        else:
            silent = jobs.READY_SILENT_FTP if a.target == "ftp" else jobs.READY_SILENT_SD
        jobs.off_thread(self._post, lambda: jobs.get_ready(self._dd, a, send_only),
                        lambda got: self._ready(prep, a, send_only, *(got or (NOT_FORESEEN, "", []))),
                        lambda: self._ready(prep, a, send_only, silent, "", []), jobs.READY_GIVE_UP)

    def _ready(self, prep, a, send_only, trouble, short, argv):
        if prep is not self._prep:
            return
        self._prep = object()   # what comes after the end of the patience is dropped
        if trouble:
            self._idle()
            self._check_target()   # their notes say which drive it is
            self._check_game()
            self._ask(NO_FOLDER_TITLE, trouble, None, "OK")
        elif short:
            self._say_busy("")
            self._ask(SHORT_TITLE, short, ANYWAY, GO_BACK, lambda: self._connect_first(a, argv), self._idle)
        elif send_only:   # the send itself says at once that the console doesn't answer
            self._start(a, True, argv)
        else:
            self._connect_first(a, argv)

    def _connect_first(self, a, argv):
        if a.target != "ftp":
            self._start(a, False, argv)
            return
        prep = self._prep
        self._say_busy(CONNECTING)
        address = settings.clean_address(a.ftp)
        jobs.off_thread(self._post, lambda: jobs.answers(address), lambda there: self._connected(prep, a, argv, there),
                        lambda: self._connected(prep, a, argv, False))

    def _connected(self, prep, a, argv, there):
        if prep is not self._prep:
            return
        self._prep = object()
        if there:
            self._start(a, False, argv)
            return
        self._say_busy("")
        why = outcome.TEXTS["unreachable"].removeprefix(f"{SILENT_TITLE}. ")   # the question's title says it
        if self._platform == "darwin":
            why += outcome.MAC_NETWORK
        self._ask(SILENT_TITLE, why + SILENT, ANYWAY, GO_BACK, lambda: self._start(a, False, argv), self._idle)

    def _say_busy(self, text):
        self.form.busy.say(text)
        self.end.busy.say(text)
        self._refresh()

    def _idle(self):
        """Nothing runs and nothing gets ready: the page is the player's again."""
        self._prep = None
        self._say_busy("")
        self.stack.currentWidget().default.setFocus()

    # ---- the run ----
    def _start(self, a, send_only, argv):
        self._prep = None
        self._stopping = False
        out, _ = settings.folders(self._dd, a.console)
        run = self._run = Run(a, out, progress.Bar(send_only=send_only, console=a.console, target=a.target))
        page = self.building
        page.details.clear()
        page.show_bar(run.bar)
        page.cancel.setText(pages.CANCEL)
        page.cancel.setEnabled(True)
        self._show(page)
        page.setFocus()   # no button has it: not Cancel, which a second Return would press, and no ring on another
        self.form.busy.say("")
        self.end.busy.say("")
        self._runner = self._make_runner(argv, lambda event: self._post(self._event, run, event), run.lines.append,
                                         lambda end: self._post(self._ended, run, end))
        self._runner.start()
        self._ticks.start()

    @property
    def _runs(self) -> bool:
        return self._runner is not None and self._runner.running

    def _event(self, run, event):
        if run is self._run:
            cost = self._cost_of_stop
            run.bar.feed(event)
            self.building.show_bar(run.bar)
            if self._cost_of_stop != cost and self._question and self._question.text() == CLOSE_TITLE:
                self._ask_to_close()   # anew: it costs something else now, and a system's own question can't change

    def _tick(self):
        """The log's lines in one go: thousands a second would keep the window from anything else."""
        run, new = self._run, []
        while run.lines and len(new) < pages.LOG_LINES:
            new.append(run.lines.popleft()[:LINE])
        if new:
            self.building.details.appendPlainText("\n".join(new))
        self.building.show_bar(run.bar)

    def _ended(self, run, end):
        if run is not self._run:
            return
        self._tick()
        log.info("the builder ended: %s", end)
        self._drop_question()   # whatever it asked was about the run
        if not self._closing:
            self._show_end(run, end)

    def _show_end(self, run, end):
        self._ticks.stop()
        run.told = end.get("code") not in (None, 64) and "last" not in end   # 64: refused before it opened a log
        said = outcome.describe(end, run.bar.step, run.answers.target, self._platform)
        self.end.title.say(said.title)
        self.end.text.say(said.text)
        self.end.retry.setVisible(said.retry)
        self.end.build_again.setVisible(said.again)
        self.end.open_log.setVisible(said.log)
        self._move_target(self.end if said.retry else self.form)
        default = self.end.retry if said.retry else self.end.build_again if said.again else self.end.back
        self.end.set_default(default)
        self._show(self.end)
        (default if default.isEnabled() else self.end.back).setFocus()
        self._lent = not default.isEnabled()

    def _back(self):
        self._move_target(self.form)
        self._check_game()   # a build may have ended because of it
        self._show(self.form)
        self.form.build.setFocus()

    def _move_target(self, page):
        if self.target.parentWidget() is not page.target_place.parentWidget():
            page.target_place.addWidget(self.target)
            self.target.show()
        self._check_target()

    def _open_log(self):
        """The folder with builder.log. Or the data folder, with window.log, when there is none, or when only the
        window knows what the builder said last: a builder.log may be an earlier run's then."""
        out, told = self._run.out, self._run.told
        jobs.off_thread(self._post,
                        lambda: out if told and os.path.isfile(os.path.join(out, "builder.log")) else self._dd,
                        lambda folder: open_url(QUrl.fromLocalFile(folder or self._dd)))

    # ---- stopping and closing ----
    def _cancel(self):
        if self._run.bar.step == "send":
            self._ask(STOP_SEND[self._run.answers.target], PARTLY, "Yes", "No", self._stop)
        else:
            self._stop()

    def _stop(self):
        if self._stopping:
            return
        self._stopping = True
        self.building.cancel.setText(pages.STOPPING)
        self.building.cancel.setEnabled(False)
        self._runner.stop()

    def closeEvent(self, event):
        """Also the system's own quit: Qt closes the windows first, and a window that stays stops it."""
        if self._leaving or not self._runs:
            self._post.close()
            for timer in (self._ticks, self._looks, self._ending):
                timer.stop()
            event.accept()
            return
        event.ignore()
        if self._closing:
            return
        if self._stopping:
            self._stop_and_close()
        else:
            self._ask_to_close()

    @property
    def _cost_of_stop(self) -> str:
        step = self._run.bar.step
        return PARTLY if step == "send" else outcome.STARTS_OVER if step == "translate" else KEPT

    def _ask_to_close(self):
        self._ask(CLOSE_TITLE, self._cost_of_stop, "Yes", "No", self._stop_and_close)

    def _stop_and_close(self):
        self._closing = True
        self._stop()
        self._until = time.monotonic() + STOP_SECONDS
        self._ending.start()

    def _wait_for_end(self):
        if self._runner.wait(0) or time.monotonic() > self._until:
            self._leaving = True
            self.close()

    def session_ends(self, manager):
        """The computer is shut down or the player logs out (Windows, Linux; macOS quits the app instead)."""
        if self._runs:
            if manager.allowsInteraction():
                manager.cancel()
                manager.release()
                self.close()
            else:   # no time for a question
                self._stop()

    def recover(self, message):
        """After an error nobody foresaw (ff7nx_window.py's excepthook): never stay on a page that nothing ends."""
        if self._runs or self._closing:
            return   # the run goes on, and its end comes
        if self.stack.currentWidget() is self.building:
            self._show_end(self._run, {"event": "end", "code": None, "kind": "unknown", "message": message})
        elif self._prep and not self._question:
            self._idle()

    # ---- questions, the banner, the size ----
    def _ask(self, text, more, yes, no, then=None, otherwise=None):
        """A question in the system's look. no is the button for Return and Escape; yes None: only something to say."""
        self._drop_question()
        box = self._question = QMessageBox(self, windowTitle=TITLE, textFormat=Qt.TextFormat.PlainText)
        box.setText(text)
        box.setInformativeText(pages.breakable(more))
        go = box.addButton(yes, QMessageBox.ButtonRole.AcceptRole) if yes else None
        stay = box.addButton(no, QMessageBox.ButtonRole.RejectRole)
        box.setDefaultButton(stay)
        box.setEscapeButton(stay)

        def finished(_):
            box.deleteLater()
            if self._question is not box:   # dropped
                return
            self._question = None
            act = then if go is not None and box.clickedButton() == go else otherwise
            if act:
                act()

        box.finished.connect(finished)
        box.open()

    def _drop_question(self):
        box, self._question = self._question, None
        if box:
            box.close()

    def _offer(self, release):
        self._release = release
        if release:
            self.form.banner.say(f"Version {release.version} is available.")
            self.form.offer.show()
            self._fit()

    def _show(self, page):
        self.stack.setCurrentWidget(page)
        self._refresh()

    def _set_minimum(self):
        """Never narrower than what the pages hold (as far as the screen allows); less height only means scrolling."""
        hold = max(page.body.minimumSizeHint().width() for page in (self.form, self.building, self.end))
        bar = self.form.verticalScrollBar().sizeHint().width()
        self.setMinimumSize(min(hold + bar, self.screen().availableGeometry().width()),
                            self.fontMetrics().lineSpacing() * 10)

    def _fit(self, first=False):
        """Tall enough for the page, as far as the screen allows, unless the player gave the window a size."""
        if not first and (self.size() != self._size or self.isMaximized() or self.isFullScreen()):
            return
        need = self.stack.currentWidget().needed(self.width())
        room = self.screen().availableGeometry().height() * 9 // 10
        if need > self.height() or first:
            self.resize(self.width(), min(need, room))
        self._size = self.size()

    def changeEvent(self, event):
        super().changeEvent(event)
        if event.type() == QEvent.Type.ActivationChange and self.isActiveWindow():
            if self.target.isVisible():
                self._check_target()   # the card may have been put in or taken out
            if self.form.isVisible():
                self._come_back_to_game()
        elif event.type() == QEvent.Type.FontChange:
            self.form.align()
            self._set_minimum()
