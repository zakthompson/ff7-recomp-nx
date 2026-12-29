"""The window's three pages, as widgets that know nothing but their places: the form, the running build and its end.
window.py fills them and answers their signals. They use the system's own look: no style sheets, no fixed colours, and
sizes that follow the font.

Every page scrolls when the window is smaller than what it holds (a small screen, very large text), and no path, however
long, makes one wider: a field shows a part of it, and Words breaks it over lines.
"""
import re

from PySide6.QtCore import Qt
from PySide6.QtGui import QFontDatabase, QKeySequence, QShortcut
from PySide6.QtWidgets import (QApplication, QButtonGroup, QCheckBox, QFrame, QGridLayout, QHBoxLayout, QLabel,
                               QLineEdit, QPlainTextEdit, QProgressBar, QPushButton, QRadioButton, QScrollArea,
                               QSizePolicy, QVBoxLayout, QWidget)

from . import consoles

LANGUAGES = (("en", "English (always)"), ("fr", "&French"), ("de", "Ger&man"), ("es", "S&panish"))
LOG_LINES = 5000   # what the details keep: thousands of lines may come in a second
CANCEL, STOPPING = "&Cancel", "Stopping…"
BAR = 1000         # the bar's steps: fine enough to move on a wide window


def breakable(text) -> str:
    """text with places to break its long words (paths) at: a label is never narrower than its longest word. They are
    zero-width spaces, so they are for showing only."""
    return re.sub(r"\S{25,}", lambda m: re.sub(r"([/\\_-]|[^/\\_-]{16})(?=.)", "\\1\u200b", m[0]), text)


class Words(QLabel):
    """A text over as many lines as it needs, shown as it is (a path may hold what looks like HTML)."""

    def __init__(self, name, heading=False):
        super().__init__(objectName=name, wordWrap=True, textFormat=Qt.TextFormat.PlainText)
        self.setSizePolicy(QSizePolicy.Policy.Expanding, QSizePolicy.Policy.Preferred)
        if heading:
            font = self.font()
            font.setBold(True)
            font.setPointSizeF(font.pointSizeF() * 1.2)
            self.setFont(font)

    def say(self, text):
        self.setText(breakable(text))
        self.setAccessibleName(text)


class Note(Words):
    """What is said under a field; it takes no room when there is nothing to say."""

    def say(self, text):
        super().say(text)
        self.setVisible(bool(text))


def button(text, name) -> QPushButton:
    return QPushButton(text, objectName=name)   # Return presses it when it has the focus: Page


def link(text, name) -> QPushButton:
    """A button that looks like a link. No label with a link in it: Return couldn't tell it from the page around it."""
    b = button(text, name)
    b.setFlat(True)
    font = b.font()
    font.setUnderline(True)
    b.setFont(font)
    b.setCursor(Qt.CursorShape.PointingHandCursor)
    return b


def path_field(name, says) -> QLineEdit:
    field = QLineEdit(objectName=name, accessibleName=says)
    em = field.fontMetrics()
    field.setMinimumSize(em.averageCharWidth() * 16, em.height() + 6)   # a Mac's is no taller for a large font
    field.textChanged.connect(field.setToolTip)
    return field


def _row(*items) -> QHBoxLayout:
    """Widgets in a row; None is the space that grows."""
    row = QHBoxLayout()
    for w in items:
        row.addStretch() if w is None else row.addWidget(w)
    return row


class Page(QScrollArea):
    """default: the button that Return presses from any place but another button, None for none. The system draws it as
    that; were it left to Qt's own default buttons, one with the focus would look the same beside it."""
    default = None

    def __init__(self, name):
        super().__init__(objectName=name, widgetResizable=True)
        self.setFrameShape(QFrame.Shape.NoFrame)
        self.setFocusPolicy(Qt.FocusPolicy.NoFocus)   # its controls take it
        self.body = QWidget()
        self.box = QVBoxLayout(self.body)
        self.setWidget(self.body)
        for key in (Qt.Key.Key_Return, Qt.Key.Key_Enter):
            QShortcut(QKeySequence(key), self, self._return, context=Qt.ShortcutContext.WidgetWithChildrenShortcut,
                      autoRepeat=False)   # held down, it would start a build that fails at once again and again

    def _return(self):
        focus = QApplication.focusWidget()
        pressed = focus if isinstance(focus, QPushButton) else self.default
        if pressed:
            pressed.click()   # does nothing to one that is off

    def set_default(self, chosen):
        for b in self.body.findChildren(QPushButton):
            b.setDefault(b is chosen)
        self.default = chosen

    def needed(self, width) -> int:
        """The height that shows all of the page at this width."""
        return max(self.box.totalHeightForWidth(width), self.box.totalMinimumSize().height())


class TargetBox(QWidget):
    """Where the files go: the SD card's folder or the console's address. One for the form and for the end of a run
    that can be tried again, since the target may be changed first: it moves between the two pages."""

    def __init__(self):
        super().__init__()
        self.label = QLabel("Send to")
        self.to_sd = QRadioButton("S&D card", objectName="toSd", accessibleName="Send to the SD card", checked=True)
        self.sd = path_field("sd", "The SD card's folder")
        self.sd_browse = button("Br&owse…", "sdBrowse")
        self.sd_browse.setAccessibleName("Browse for the SD card")
        self.to_ftp = QRadioButton("&Wi-Fi (FTP)", objectName="toFtp", accessibleName="Send over Wi-Fi (FTP)")
        self.ftp = path_field("ftp", "The console's address")
        self.ftp.setPlaceholderText("192.0.2.20:5000")
        self.note = Note("targetNote")
        self._group = QButtonGroup(self)
        grid = self.grid = QGridLayout(self)
        grid.setContentsMargins(0, 0, 0, 0)
        for row, radio, *rest in ((0, self.to_sd, self.sd, self.sd_browse), (2, self.to_ftp, self.ftp)):
            self._group.addButton(radio)
            for column, w in enumerate((radio, *rest), 1):
                grid.addWidget(w, row, column)
        grid.addWidget(self.label, 0, 0)
        grid.setColumnStretch(2, 1)
        self.to_sd.toggled.connect(self._place_note)
        self._place_note()

    def _place_note(self):
        """The note stands under the target it is about."""
        self.grid.removeWidget(self.note)
        self.grid.addWidget(self.note, 1 if self.to_sd.isChecked() else 3, 2, 1, 2)


class FormPage(Page):
    def __init__(self, target: TargetBox, version: str):
        super().__init__("form")
        self.banner = Words("banner")
        self.download = button("Down&load page", "download")
        self.offer = QWidget(visible=False)
        offer = _row(self.banner, self.download)
        offer.setContentsMargins(0, 0, 0, 0)
        self.offer.setLayout(offer)

        self.fields = QWidget()   # all that is to be left alone while Build gets ready
        self.game = path_field("game", "Your game's folder")
        self.game_browse = button("B&rowse…", "gameBrowse")
        self.game_browse.setAccessibleName("Browse for your game")
        self.game_note = Note("gameNote")
        self.game_label = QLabel("Your &game")
        self.game_label.setBuddy(self.game)
        self.consoles = {
            "switch1": QRadioButton("&Switch", objectName="switch1"),
            "switch2": QRadioButton("Switch &2", objectName="switch2")}
        self._group = QButtonGroup(self)
        for key, radio in self.consoles.items():
            radio.setAccessibleName(f"Console: {consoles.get(key).player}")
            self._group.addButton(radio)
        self.console_note = Note("consoleNote")
        self.languages = {key: QCheckBox(text, objectName=key) for key, text in LANGUAGES}
        self.languages["en"].setChecked(True)
        self.languages["en"].setEnabled(False)   # the game doesn't start without its files

        self.target_place = QVBoxLayout()
        self.target_place.addWidget(target)
        self._labels = (self.game_label, QLabel("Console"), target.label, QLabel("Languages"))
        self._target = target
        grid = self._grid = QGridLayout(self.fields)
        grid.setContentsMargins(0, 0, 0, 0)
        grid.addWidget(self.game_label, 0, 0)
        grid.addWidget(self.game, 0, 1)
        grid.addWidget(self.game_browse, 0, 2)
        grid.addWidget(self.game_note, 1, 1, 1, 2)
        grid.addWidget(self._labels[1], 2, 0)
        grid.addLayout(_row(*self.consoles.values(), None), 2, 1, 1, 2)
        grid.addWidget(self.console_note, 3, 1, 1, 2)
        grid.addLayout(self.target_place, 4, 0, 1, 3)
        grid.addWidget(self._labels[3], 5, 0)
        ticks = QGridLayout()
        for n, tick in enumerate(self.languages.values()):
            ticks.addWidget(tick, n // 2, n % 2)
        ticks.setColumnStretch(2, 1)
        grid.addLayout(ticks, 5, 1, 2, 2)
        grid.setColumnStretch(1, 1)

        self.busy = Words("busy")
        self.build = button("&Build", "build")
        self.project = link("Project page", "projectPage")
        self.licences = link("Licences", "licences")
        self.box.addWidget(self.offer)
        self.box.addWidget(self.fields)
        self.box.addStretch()   # here, so that Build stays where it is while notes come and go
        self.box.addLayout(_row(self.busy, self.build))
        self.box.addLayout(_row(QLabel(f"Version {version}", objectName="version"), None, self.project, self.licences))
        self.set_default(self.build)
        for w in (target.to_sd, target.to_ftp, *self.consoles.values(), *self.languages.values()):
            w.setAttribute(Qt.WidgetAttribute.WA_LayoutUsesWidgetRect)   # else a Mac puts them on two edges
        self.align()

    def align(self):
        """The labels' column is as wide on the target's own grid as on the page's."""
        width = max(label.sizeHint().width() for label in self._labels)
        for grid in (self._grid, self._target.grid):
            grid.setColumnMinimumWidth(0, width)


class BuildPage(Page):
    def __init__(self):
        super().__init__("building")
        self.title = Words("stepTitle", heading=True)
        self.bar = QProgressBar(objectName="bar", accessibleName="Progress", maximum=BAR, textVisible=False)
        self.percent = QLabel(objectName="percent")   # beside the bar: not every system writes it on it
        self.percent.setMinimumWidth(self.percent.fontMetrics().horizontalAdvance("100%"))
        self.percent.setAlignment(Qt.AlignmentFlag.AlignRight | Qt.AlignmentFlag.AlignVCenter)
        self.time_left = Words("timeLeft")
        self.show_details = button("", "showDetails")
        self.show_details.setFlat(True)
        self.cancel = button(CANCEL, "cancel")
        em = self.cancel.fontMetrics()
        self.cancel.setMinimumWidth(em.horizontalAdvance(STOPPING) + 4 * em.averageCharWidth())   # it says both
        self.details = QPlainTextEdit(objectName="details", accessibleName="Details", readOnly=True,
                                      undoRedoEnabled=False, tabChangesFocus=True)
        self.details.setLineWrapMode(QPlainTextEdit.LineWrapMode.NoWrap)
        self.details.setMaximumBlockCount(LOG_LINES)
        self.details.setFont(QFontDatabase.systemFont(QFontDatabase.SystemFont.FixedFont))
        self.details.setMinimumHeight(self.details.fontMetrics().lineSpacing() * 10)
        self.box.addWidget(self.title)
        self.box.addLayout(_row(self.bar, self.percent))
        self.box.addWidget(self.time_left)
        self.box.addLayout(_row(self.show_details, None, self.cancel))
        self.box.addWidget(self.details, 1)
        self.box.addStretch()
        self.show_details.clicked.connect(lambda: self._show_details(self.details.isHidden()))
        self._show_details(False)

    def _show_details(self, on):
        self.details.setVisible(on)
        text = "Hide details" if on else "Show details"
        self.show_details.setText(("▾ " if on else "▸ ") + text)
        self.show_details.setAccessibleName(text)

    def show_bar(self, bar):
        """bar: the progress.Bar."""
        self.title.say(bar.title)
        self.bar.setValue(int(bar.fraction * BAR))
        self.percent.setText(f"{int(bar.fraction * 100)}%")   # cut: 100% is said when all is done
        self.time_left.say(bar.time_text)


class EndPage(Page):
    def __init__(self):
        super().__init__("end")
        self.title = Words("endTitle", heading=True)
        self.text = Words("endText")
        self.target_place = QVBoxLayout()   # the TargetBox, when the run can be tried again
        self.open_log = button("Open the &log's folder", "openLog")
        self.back = button("B&ack", "back")
        self.build_again = button("&Build again", "buildAgain")
        self.retry = button("&Try again", "retry")
        self.retry.hide()   # one of the two at most: the window's least width counts what is not hidden
        self.busy = Note("endBusy")   # under the buttons, so that they stay where they are
        self.box.addWidget(self.title)
        self.box.addWidget(self.text)
        self.box.addLayout(self.target_place)
        self.box.addLayout(_row(self.open_log, None, self.back, self.build_again, self.retry))
        self.box.addWidget(self.busy)
        self.box.addStretch()
