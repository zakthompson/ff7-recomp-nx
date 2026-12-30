"""builder/ff7nx/window.py and ff7nx_window.py: the page, a run and its end, driven as a player would."""
import dataclasses
import json
import logging
import os
import shutil
import subprocess
import sys
import threading
import time
import urllib.error

import pytest

pytest.importorskip("PySide6")

from PySide6.QtCore import QEvent, QLockFile, Qt, QUrl  # noqa: E402
from PySide6.QtGui import QShortcut  # noqa: E402
from PySide6.QtTest import QTest  # noqa: E402
from PySide6.QtWidgets import QApplication, QFileDialog, QPushButton  # noqa: E402

import ff7nx_window  # noqa: E402
from conftest import ROOT, write  # noqa: E402
from ff7nx import events, form, frozen, jobs, outcome, pages, runner, settings, steam, updates, window  # noqa: E402

GONE = "The SD card isn't in this computer, or it has another name now."
WINDOW_PY = os.path.join(ROOT, "builder", "ff7nx_window.py")


# ---- the page ------------------------------------------------------------------------------------------------------
def test_first_start(opened, place):
    w = opened()
    w.until(lambda: w.says("gameNote") == "✓ Found in Steam")
    assert w.game.text() == place.game
    assert not w.switch1.isChecked() and not w.switch2.isChecked()
    assert w.says("consoleNote") == "Choose your console."
    assert w.toSd.isChecked() and w.sd.text() == "" and w.says("targetNote") == "Choose the SD card."
    assert w.en.isChecked() and not w.en.isEnabled()
    assert not (w.fr.isChecked() or w.de.isChecked() or w.es.isChecked())
    assert not w.build.isEnabled() and w.page == "form"
    assert not os.path.exists(os.path.join(place.dd, "last.json"))


def test_steam_has_no_game(opened):
    w = opened(copies=[])
    w.until(lambda: w.says("gameNote") == form.NOT_FOUND)
    assert not w.build.isEnabled()


def test_unusable_copy_is_named(opened, place):
    w = opened(copies=[steam.Copy(place.game, None, "the reason")])
    w.until(lambda: w.says("gameNote") == "the reason")
    assert w.game.text() == ""


def test_steam_is_still_looked_through(opened, place):
    go = threading.Event()

    def find():
        go.wait(10)
        return [place.copy()]

    w = opened(find=find)
    w.settle()
    assert w.says("gameNote") == "Looking for the game in Steam…"
    own = str(place.root / "my own copy")
    place.make_game(own)
    w.game.setText(own)   # the player doesn't wait
    w.until(lambda: w.says("gameNote") == form.USABLE)
    go.set()
    w.settle(0.2)
    assert w.game.text() == own and w.says("gameNote") == form.USABLE


def test_a_game_chosen_before_anything_is_known_stays(opened, place):
    own = str(place.root / "my own copy")
    place.make_game(own)
    w = opened()
    w.game.setText(own)   # before the window's first answer
    w.until(lambda: w.win._copies is not None)
    w.until(lambda: w.says("gameNote") == form.USABLE)
    assert w.game.text() == own


@pytest.mark.parametrize("touched", ["game", "switch2", "sd", "toFtp", "de"])
def test_last_times_answers_fill_what_the_player_has_not_touched(opened, place, monkeypatch, touched):
    """A click before last.json is read: the other answers come all the same, and so into the next last.json."""
    place.filled(ftp="192.0.2.20:5000", languages="en,fr", target="sd" if touched == "toFtp" else "ftp")
    go, real = threading.Event(), settings.load
    monkeypatch.setattr(settings, "load", lambda dd: go.wait(20) and real(dd))
    w = opened()
    a = form.Answers(ff7=place.game, console="switch1", target="ftp", sd=place.card, ftp="192.0.2.20:5000",
                     languages=("en", "fr"))
    if touched in ("game", "sd"):
        w.activate()
        QTest.keyClicks(getattr(w, touched), "x")
        a = dataclasses.replace(a, **({"ff7": "x"} if touched == "game" else {"sd": "x", "target": "sd"}))
    else:
        getattr(w, touched).click()
        a = dataclasses.replace(a, console="switch2" if touched == "switch2" else "switch1",
                                languages=("en", "fr", "de") if touched == "de" else ("en", "fr"))
    go.set()
    w.until(lambda: w.win._copies is not None)
    assert w.win.answers() == a


def test_build_turns_on_when_all_is_valid(opened, place):
    w = opened()
    w.until(lambda: w.says("gameNote") == form.FOUND)
    w.switch2.click()
    assert w.says("consoleNote") == ""
    w.settle()
    assert not w.build.isEnabled()
    w.sd.setText(place.card)
    w.ready()
    w.sd.clear()
    assert not w.build.isEnabled()   # at once, not when the check is back
    w.toFtp.click()
    assert w.says("targetNote") == form.BAD_ADDRESS
    w.ftp.setText("192.0.2.20:5000")
    assert w.says("targetNote") == "" and w.build.isEnabled()
    w.ftp.setText("192.0.2.20")
    assert not w.build.isEnabled()


def test_a_game_that_is_none(win, place):
    win.game.setText(place.card)
    assert not win.build.isEnabled() and win.says("gameNote") == "Checking…"
    win.until(lambda: win.says("gameNote").startswith("The game isn't in this folder."))
    assert not win.build.isEnabled()


def test_a_game_put_right_is_seen_on_coming_back(win, place):
    cfg = os.path.join(place.game, "ff7", "workingdir", "ff7input.cfg")
    os.rename(cfg, cfg + "-gone")
    win.game.setText(place.game + os.sep)
    win.until(lambda: "ff7input.cfg" in win.says("gameNote"))
    assert not win.build.isEnabled()
    os.rename(cfg + "-gone", cfg)
    win.activate()
    win.ready()
    assert win.says("gameNote") == form.FOUND


def test_a_usable_game_is_not_read_again_on_coming_back(win, monkeypatch):
    """The whole exe is read each time."""
    seen = []
    monkeypatch.setattr(form, "check_game", lambda path, copies: seen.append(path) or form.Field(True))
    win.activate()
    win.settle()
    assert seen == []


def test_steam_has_repaired_the_game(opened, place):
    """An empty field, since Steam's copy could not be used: what it says is to repair that one and come back."""
    copies = [steam.Copy(place.game, None, "the reason")]
    w = opened(find=lambda: list(copies))
    w.until(lambda: w.says("gameNote") == "the reason")
    copies[:] = [place.copy()]
    w.activate()
    w.until(lambda: w.says("gameNote") == form.FOUND)
    assert w.game.text() == place.game
    w.game.clear()   # the player's own wish, while Steam has a usable one
    w.until(lambda: w.says("gameNote").startswith("Choose the folder"))
    w.activate()
    w.settle()
    assert w.game.text() == ""


def test_back_checks_the_game_again(win, place):
    win.begin()
    os.rename(place.game, place.game + "-moved")
    win.finish("game", "The game is gone.")
    win.back.click()
    win.until(lambda: win.says("gameNote") != form.FOUND)
    assert not win.build.isEnabled()


def test_typing_an_address_chooses_wifi(win):
    win.ftp.clear()
    win.activate()
    QTest.keyClicks(win.ftp, "192.0.2.21:5000")
    assert win.toFtp.isChecked() and win.build.isEnabled()


def test_card_put_in_later(opened, place):
    os.rename(place.card, place.card + "-out")
    place.filled()
    w = opened()
    w.until(lambda: w.says("targetNote") == GONE)
    assert not w.build.isEnabled()
    os.rename(place.card + "-out", place.card)
    w.activate()
    w.ready()
    assert w.says("targetNote") == ""


def test_card_put_in_while_the_window_stays_active(opened, place, monkeypatch):
    monkeypatch.setattr(window, "LOOK_AGAIN", 20)
    os.rename(place.card, place.card + "-out")
    place.filled()
    w = opened()
    w.until(lambda: w.says("targetNote") == GONE)
    os.rename(place.card + "-out", place.card)
    w.ready()


def test_card_taken_out(win, place):
    shutil.rmtree(place.card)
    win.activate()
    win.until(lambda: win.says("targetNote") == GONE)
    assert not win.build.isEnabled()


def test_slow_check_of_an_old_path_is_dropped(win, place, monkeypatch):
    go, seen, real = threading.Event(), [], form.check_game

    def slow(path, copies):
        seen.append(path)
        if path == "old":
            go.wait(10)
            return form.Field(True, "the old answer")
        return real(path, copies)

    monkeypatch.setattr(form, "check_game", slow)
    win.game.setText("old")
    win.until(lambda: seen == ["old"])
    win.game.setText("newer")
    win.settle()
    win.game.setText(place.game)
    win.settle()
    assert seen == ["old"]   # one at a time
    said = []
    win.gameNote.say = lambda text: said.append(text)
    go.set()
    win.ready()
    assert seen == ["old", place.game]   # and the newest only
    assert said == [form.FOUND]


DEAD_DRIVE = "This drive doesn't answer. Choose another folder, or connect it again."
DEAD_CARD = "The SD card doesn't answer. Take it out and put it back in, or choose another one."


@pytest.fixture
def hangs(win, monkeypatch):
    """hangs(name) -> (the paths form's check was asked for, an event): a check of the path "dead" waits for it."""
    monkeypatch.setattr(jobs, "GIVE_UP", 300)
    events_ = []

    def hang(name):
        go, seen, real = threading.Event(), [], getattr(form, name)
        events_.append(go)

        def check(a, more):
            path = a if name == "check_game" else a.sd
            seen.append(path)
            if path == "dead":
                go.wait(20)
                return form.Field(True, "the late answer")
            return real(a, more)

        monkeypatch.setattr(form, name, check)
        return seen, go

    yield hang
    for go in events_:
        go.set()


def test_a_drive_that_never_answers(win, place, hangs):
    seen, go = hangs("check_game")
    win.game.setText("dead")
    win.until(lambda: win.says("gameNote") == DEAD_DRIVE)
    assert not win.build.isEnabled()
    win.game.setText(place.game)   # while the first check hangs still
    win.ready()
    go.set()
    win.settle()
    assert win.says("gameNote") == form.FOUND and win.build.isEnabled() and seen == ["dead", place.game]


def test_a_path_typed_while_a_check_hangs(win, place, hangs):
    seen, go = hangs("check_game")
    win.game.setText("dead")
    win.until(lambda: seen)
    said = []
    real = win.gameNote.say
    win.gameNote.say = lambda text: (said.append(text), real(text))
    win.game.setText(place.game)
    win.ready()
    assert seen == ["dead", place.game] and set(said) == {"Checking…", form.FOUND}


def test_a_dead_card_is_not_asked_again_by_itself(win, place, hangs):
    seen, go = hangs("check_target")
    win.win._looks.setInterval(20)
    win.sd.setText("dead")
    win.until(lambda: win.says("targetNote") == DEAD_CARD)
    win.activate()
    win.switch2.click()
    win.settle(0.4)
    assert seen == ["dead"] and win.says("targetNote") == DEAD_CARD and not win.build.isEnabled()
    win.sd.setText(place.card)
    win.ready()
    win.sd.setText("dead")   # the player asks
    win.until(lambda: seen.count("dead") == 2)
    win.until(lambda: win.says("targetNote") == DEAD_CARD)
    go.set()   # the card is back: it is asked again by itself
    win.until(lambda: win.says("targetNote") == "the late answer")
    assert seen.count("dead") == 3 and win.build.isEnabled()


NOT_READY_SD = ("The drive with the game, or the SD card, doesn't answer. Connect it again, or choose another "
                "folder.")
NOT_READY_FTP = "The drive with the game doesn't answer. Connect it again, or choose another folder."
NOT_READY_PC = "This computer's drive doesn't answer. Try again in a moment."


@pytest.mark.parametrize("target, send_only, said", [
    ("sd", False, NOT_READY_SD), ("ftp", False, NOT_READY_FTP),
    ("sd", True, DEAD_CARD), ("ftp", True, NOT_READY_PC),   # sending again reads nothing of the game
], ids=["build-sd", "build-wifi", "send-sd", "send-wifi"])
def test_getting_ready_never_ends(win, monkeypatch, target, send_only, said):
    go, real = threading.Event(), jobs.get_ready
    monkeypatch.setattr(jobs, "answers", lambda address: True)
    if target == "ftp":
        win.toFtp.click()
    win.begin().step("send")
    win.finish("disconnected" if target == "ftp" else "card_gone")
    if not send_only:
        win.back.click()
    pressed = win.retry if send_only else win.build
    win.until(pressed.isEnabled)
    monkeypatch.setattr(jobs, "READY_GIVE_UP", 300)
    monkeypatch.setattr(jobs, "get_ready", lambda *a: go.wait(20) and real(*a))
    asked = []
    monkeypatch.setattr(form, "check_game", lambda *a: asked.append("game") or form.Field(True))
    monkeypatch.setattr(form, "check_target", lambda *a: asked.append("sd") or form.Field(True))
    pressed.click()
    win.until(lambda: win.question)
    assert win.question.text() == "The build can't start"
    assert win.question.informativeText() == said
    win.answer("OK")
    win.until(pressed.isEnabled)
    win.until(lambda: "sd" in asked and (send_only or "game" in asked))   # the notes say which one is dead
    go.set()   # late: it starts nothing
    win.settle()
    assert len(win.runners) == 1 and win.says("busy") == ""


def test_getting_ready_has_more_patience_than_a_check(win, monkeypatch):
    """It reads the exe and the sizes of thousands of files, maybe from a disk that has to wake up first."""
    assert (jobs.GIVE_UP, jobs.READY_GIVE_UP) == (15_000, 60_000)
    real = jobs.get_ready
    monkeypatch.setattr(jobs, "GIVE_UP", 100)
    monkeypatch.setattr(jobs, "get_ready", lambda *a: time.sleep(0.5) or real(*a))
    win.begin()
    assert not win.question


def test_a_question_has_no_end_of_patience(win, monkeypatch):
    monkeypatch.setattr(jobs, "GIVE_UP", 300)
    monkeypatch.setattr(jobs, "READY_GIVE_UP", 300)
    monkeypatch.setattr(form, "check_space", lambda *a: "too little")
    win.build.click()
    win.until(lambda: win.question)
    win.settle(0.4)
    assert win.question.text() == "There may not be enough space"
    win.answer("Build anyway")
    assert len(win.runners) == 1


def test_quick_typing_is_checked_once(win, monkeypatch):
    seen, real = [], form.check_target
    monkeypatch.setattr(form, "check_target", lambda a, out: seen.append(a.sd) or real(a, out))
    monkeypatch.setattr(window, "TYPING", 100)
    win.activate()
    win.sd.setFocus()
    win.settle()
    seen.clear()
    win.sd.clear()
    QTest.keyClicks(win.sd, "abcdef")
    win.until(lambda: win.says("targetNote") == GONE)
    assert seen == ["abcdef"]


def test_nothing_is_checked_on_the_windows_thread(opened, place, monkeypatch):
    place.filled()
    mine, found = threading.get_ident(), []

    def watched(module, name):
        real = getattr(module, name)

        def call(*a, **kw):
            if threading.get_ident() == mine:
                found.append((name, a))
            return real(*a, **kw)
        monkeypatch.setattr(module, name, call)

    for name in ("load", "save"):
        watched(settings, name)
    for name in ("check_game", "check_space", "typed_path", "first_answers", "argv"):
        watched(form, name)
    for name in ("first_folder", "get_ready", "answers"):
        watched(jobs, name)
    monkeypatch.setattr(form.os.path, "isdir", lambda p, real=os.path.isdir: (
        found.append(("isdir", p)) if threading.get_ident() == mine and place.card in str(p) else None) or real(p))
    w = opened()
    w.begin()
    w.runner.step("send")
    w.finish("card_gone")
    w.until(w.retry.isEnabled)
    w.back.click()
    w.ready()
    assert [f for f in found if not (f[0] == "first_answers" and f[1][1] == [])] == []   # without copies: no disk


def test_a_check_that_breaks(win, monkeypatch):
    def broken(path, copies):
        raise RuntimeError("not foreseen")

    monkeypatch.setattr(form, "check_game", broken)
    win.game.setText("x")
    win.until(lambda: win.says("gameNote") == "This folder can't be checked. Choose another one.")
    assert not win.build.isEnabled()


def test_answers_are_saved_and_come_back(opened, place):
    w = opened()
    w.until(lambda: w.says("gameNote") == form.FOUND)
    w.game.setText(f'  "{place.game}" ')
    w.switch2.click()
    w.sd.setText(place.card)
    w.ftp.setText(" ftp://192.0.2.20:5000/ ")
    w.toFtp.click()
    w.fr.click()
    w.ready()
    w.build.click()
    w.until(lambda: os.path.exists(os.path.join(place.dd, "last.json")))
    with open(os.path.join(place.dd, "last.json"), encoding="utf-8") as f:
        assert json.load(f) == {"console": "switch2", "ff7": place.game, "target": "ftp", "sd": place.card,
                                "ftp": "192.0.2.20:5000", "languages": "en,fr"}
    again = opened()
    again.ready()
    assert again.win.answers() == form.Answers(ff7=place.game, console="switch2", target="ftp", sd=place.card,
                                               ftp="192.0.2.20:5000", languages=("en", "fr"))


def test_answers_that_are_no_text(opened, place):
    place.filled(ff7="/x\ud800", sd="/y\ud800")
    w = opened(copies=[])
    w.until(lambda: w.says("targetNote") == GONE and w.says("gameNote") not in ("Checking…", ""))
    assert not w.build.isEnabled()


def test_update_banner(opened):
    w = opened()
    w.settle()
    assert not w.banner.isVisible() and not w.download.isVisible()
    url = "https://github.com/zakthompson/ff7-recomp-nx/releases/tag/nx-v0.3.1"
    w = opened(release=updates.Release("0.3.1", url))
    w.until(w.banner.isVisible)
    assert w.says("banner") == "Version 0.3.1 is available."
    w.download.click()
    assert w.urls == [url]


def test_an_update_check_that_hangs_holds_nothing(opened):
    go = threading.Event()
    w = opened(check_update=lambda: go.wait(20))
    w.until(lambda: w.says("gameNote") == form.FOUND)
    assert w.win.close() and not w.win.isVisible()
    go.set()


def test_the_line_at_the_bottom(win):
    assert win.version.text() == "Version dev"
    win.projectPage.click()
    win.licences.click()
    assert win.urls[0] == "https://github.com/zakthompson/ff7-recomp-nx"
    assert win.urls[1].startswith("file:") and win.urls[1].endswith(os.path.basename(ROOT))


def test_links_in_the_linux_package(monkeypatch):
    """Not with Qt: xdg-open and the browser would get this app's libraries."""
    started = []
    monkeypatch.setattr(window.subprocess, "Popen", lambda cmd, **kw: started.append((cmd, kw["env"])))
    monkeypatch.setattr(window.frozen, "is_frozen", lambda: True)
    monkeypatch.setattr(sys, "platform", "linux")
    monkeypatch.setenv("LD_LIBRARY_PATH", "the app's")
    window.open_url(QUrl.fromLocalFile("/a b"))
    assert started[0][0] == ["xdg-open", "file:///a%20b"] and "LD_LIBRARY_PATH" not in started[0][1]


# ---- choosing a folder ---------------------------------------------------------------------------------------------
def dialog(w):
    w.until(lambda: isinstance(w.win._dialog, QFileDialog))
    return w.win._dialog


def same(a, b):
    return os.path.realpath(a) == os.path.realpath(b)


def test_browse_starts_where_the_field_points(win, place):
    win.toFtp.click()
    win.sdBrowse.click()
    win.sdBrowse.click()   # one dialog
    d = dialog(win)
    assert len(win.win.findChildren(QFileDialog)) == 1
    assert same(d.directory().absolutePath(), place.card)
    other = place.root / "another card"
    other.mkdir()
    d.fileSelected.emit(str(other))
    d.reject()
    assert win.toSd.isChecked() and win.sd.text() == str(other)
    win.until(lambda: win.says("targetNote") == form.ODD_CARD)
    assert win.build.isEnabled() and win.win._dialog is None


def test_browse_starts_in_steams_library(win, place):
    win.game.clear()
    win.gameBrowse.click()
    d = dialog(win)
    assert same(d.directory().absolutePath(), os.path.dirname(place.game))
    d.reject()
    assert win.game.text() == ""


def test_the_same_folder_chosen_again_is_checked(win, place):
    cfg = os.path.join(place.game, "ff7", "workingdir", "ff7input.cfg")
    os.rename(cfg, cfg + "-gone")
    win.gameBrowse.click()
    dialog(win).fileSelected.emit(place.game)
    dialog(win).reject()
    win.until(lambda: "ff7input.cfg" in win.says("gameNote"))
    os.rename(cfg + "-gone", cfg)
    win.gameBrowse.click()
    dialog(win).fileSelected.emit(place.game)
    dialog(win).reject()
    win.until(lambda: win.says("gameNote") == form.FOUND)
    shutil.rmtree(place.card)
    win.sdBrowse.click()
    dialog(win).fileSelected.emit(place.card)
    dialog(win).reject()
    win.until(lambda: win.says("targetNote") == GONE)


def test_no_folder_dialog_over_a_build(win, monkeypatch):
    """Browse, then Build before the dialog is there."""
    go = threading.Event()
    monkeypatch.setattr(window, "DIALOG_WAIT", 50)
    monkeypatch.setattr(jobs, "first_folder", lambda *a: go.wait(20) and "")
    win.gameBrowse.click()
    win.begin()
    win.settle(0.15)
    go.set()
    win.settle()
    assert not win.win.findChildren(QFileDialog)
    win.finish("ok", code=0)
    win.back.click()
    win.gameBrowse.click()   # it works again
    dialog(win).reject()


def test_browse_on_a_drive_that_hangs(win, monkeypatch):
    go = threading.Event()
    monkeypatch.setattr(window, "DIALOG_WAIT", 50)
    monkeypatch.setattr(jobs, "first_folder", lambda *a: go.wait(20) and "")
    win.sdBrowse.click()
    d = dialog(win)
    go.set()
    win.settle()
    assert win.win._dialog is d
    d.reject()


# ---- a run ---------------------------------------------------------------------------------------------------------
def test_whole_run(win, place):
    r = win.begin()
    assert r.argv == form.argv(win.win.answers(), *settings.folders(place.dd, "switch1"))
    assert os.path.isdir(os.path.join(place.dd, "out-switch1"))
    assert r.running and win.says("stepTitle") == "Step 1 of 4: Translating the game"
    seen = []
    for name, title in (("translate", "Step 1 of 4: Translating the game"),
                        ("build", "Step 2 of 4: Building the game for Switch"),
                        ("prepare", "Step 3 of 4: Preparing the files"),
                        ("send", "Step 4 of 4: Copying to the SD card")):
        r.step(name, 50)
        win.until(lambda: win.says("stepTitle") == title)
        seen.append(win.bar.value())
        assert win.percent.text() == f"{win.bar.value() // 10}%"
    assert seen == sorted(set(seen))
    win.finish("ok", code=0)
    assert (win.says("endTitle"), win.says("endText")) == (
        "Done", "Eject the SD card and put it in your console. " + outcome.HOLD_R)
    assert not win.retry.isVisible() and not win.openLog.isVisible() and win.back.isVisible()
    win.back.click()
    assert win.page == "form" and win.sd.isVisible()
    win.ready()


def test_the_time_left_is_shown(win, monkeypatch):
    r = win.begin()
    monkeypatch.setattr(type(win.win._run.bar), "time_left", "About 10 minutes left in this step")
    r.step("build", 50)
    win.until(lambda: win.says("timeLeft") == "About 10 minutes left in this step")


@pytest.mark.parametrize("step", ["build", "send"])
@pytest.mark.parametrize("kind", events.KINDS)
def test_each_ending(win, kind, step):
    r = win.begin()
    r.step(step)
    end = {"event": "end", "code": 1, "kind": kind, "message": "the builder's words"}
    win.finish(kind, "the builder's words")
    said = outcome.describe(end, step, "sd", "linux")
    assert (win.says("endTitle"), win.says("endText")) == (said.title, said.text)
    assert (win.retry.isVisible(), win.buildAgain.isVisible(), win.openLog.isVisible()) == (
        said.retry, said.again, said.log)
    assert win.sd.isVisible() == said.retry   # the target can be changed before the next try


def test_a_builder_that_never_started(win):
    win.begin()
    win.finish("package", "No such file", code=None)
    assert win.says("endTitle") == "The build didn't finish"


def test_try_again_sends_only(opened, place):
    place.filled(target="ftp")
    w = opened()
    w.win._connect_first = lambda a, argv: w.win._start(a, False, argv)
    r = w.begin()
    r.lines("the first run's line")
    r.step("send", 50)
    w.finish("unreachable")
    assert w.retry.isEnabled()
    w.ftp.setText("192.0.2")
    assert not w.retry.isEnabled()
    w.ftp.setText("192.0.2.21:5000")
    w.retry.click()
    w.until(lambda: len(w.runners) == 2)
    a = form.Answers(ff7=place.game, console="switch1", target="ftp", sd=place.card, ftp="192.0.2.21:5000")
    assert w.runner.argv == form.argv(a, *settings.folders(place.dd, "switch1"), send_only=True)
    assert settings.load(place.dd)["ftp"] == "192.0.2.21:5000"
    assert w.page == "building" and w.says("stepTitle") == "Sending over Wi-Fi"
    assert w.bar.value() == 0 and w.details.toPlainText() == ""
    r.on_event({"event": "progress", "step": "send", "done": 9, "total": 10})   # late, of the first run
    r.on_end({"event": "end", "code": 1, "kind": "unknown", "message": ""})
    w.settle()
    assert w.page == "building" and w.bar.value() == 0
    w.finish("ok", code=0)
    assert w.says("endText") == outcome.HOLD_R


def test_try_again_when_the_card_is_back(win, place, monkeypatch):
    win.begin().step("send")
    os.rename(place.card, place.card + "-out")
    win.finish("card_gone")
    win.until(lambda: win.says("targetNote") == GONE)
    assert not win.retry.isEnabled()
    os.rename(place.card + "-out", place.card)
    win.activate()
    win.until(win.retry.isEnabled)


def test_try_again_follows_the_card_by_itself(win, place, monkeypatch):
    """The first look may come while the system still has the folder of a card that was pulled."""
    looks, busy, most, real = [], [], [], form.check_target

    def check(*a):
        busy.append(True)
        most.append(len(busy))
        looks.append(threading.current_thread())
        time.sleep(0.01)
        busy.pop()
        return real(*a)

    monkeypatch.setattr(form, "check_target", check)
    win.win._looks.setInterval(5)
    win.settle(0.1)
    assert not looks   # the form, with a card that is there: only when the window is activated
    win.begin().step("send")
    looks.clear()
    win.settle(0.1)
    assert not looks   # not during a run
    win.finish("card_gone")
    win.until(win.retry.isEnabled)
    for _ in range(2):
        os.rename(place.card, place.card + "-out")
        win.until(lambda: not win.retry.isEnabled())
        assert win.says("targetNote") == GONE
        os.rename(place.card + "-out", place.card)
        win.until(win.retry.isEnabled)
    assert max(most) == 1 and threading.main_thread() not in looks
    release = threading.Event()
    monkeypatch.setattr(window.jobs, "get_ready", lambda *a: release.wait(10) and ("no", "", []))
    win.retry.click()
    win.settle(0.05)   # a look that was under way
    looks.clear()
    win.settle(0.1)
    assert not looks   # nor while one gets ready
    release.set()
    win.until(lambda: win.question)


def card_out(win, place):
    os.rename(place.card, place.card + "-out")
    win.until(lambda: not win.retry.isEnabled())


def card_in(win, place):
    os.rename(place.card + "-out", place.card)
    win.until(win.retry.isEnabled)


def test_the_focus_waits_for_try_again(win, place):
    """Try again goes off while the card is out: Back has the focus meanwhile, and not the next button there is."""
    win.win._looks.setInterval(5)
    win.begin().step("send")
    win.finish("card_gone")
    win.until(win.retry.isEnabled)
    focus = win.win.focusWidget
    assert focus() is win.retry
    for _ in range(2):
        card_out(win, place)
        win.settle()
        assert focus() is win.back
        card_in(win, place)
        assert focus() is win.retry
    for name in ("sd", "openLog", "back"):   # where the player went, the focus stays
        getattr(win, name).setFocus()
        card_out(win, place)
        assert focus() is getattr(win, name)
        card_in(win, place)
        assert focus() is getattr(win, name)
    win.retry.setFocus()
    card_out(win, place)
    win.sd.setFocus()   # the player types another folder meanwhile
    card_in(win, place)
    assert focus() is win.sd


def test_the_focus_when_the_card_is_out_from_the_start(win, place):
    win.win._looks.setInterval(5)
    win.begin().step("send")
    win.win._target = form.Field(False)   # the last look's answer
    os.rename(place.card, place.card + "-out")
    win.finish("card_gone")
    win.settle()
    assert not win.retry.isEnabled() and win.win.focusWidget() is win.back
    card_in(win, place)
    assert win.win.focusWidget() is win.retry


@pytest.mark.parametrize("kind", ["disk_full", "blocked", "unknown", "card_gone"])
def test_build_again(win, place, kind, monkeypatch):
    """The ending says "press Build again": the button is there, and it is the default."""
    first = win.begin()
    win.finish(kind)
    assert "Build again" in win.says("endText")
    assert win.buildAgain.isVisible() and win.back.isVisible() and not win.retry.isVisible()
    assert win.buildAgain.isDefault() and not win.back.isDefault()
    assert QApplication.focusWidget() is win.buildAgain or not win.win.isActiveWindow()
    monkeypatch.setattr(form, "check_space", lambda *a: "too little")   # the same preparations as Build's
    win.buildAgain.click()
    assert not win.buildAgain.isEnabled() and not win.back.isEnabled()
    assert win.endBusy.isVisible() and win.says("endBusy") == "Checking the free space…"
    win.until(lambda: win.question)
    win.answer("Go back")
    assert win.page == "end" and win.buildAgain.isEnabled() and not win.endBusy.isVisible()
    win.buildAgain.click()
    win.until(lambda: win.question)
    win.answer("Build anyway")
    assert win.page == "building" and len(win.runners) == 2 and win.runner.argv == first.argv
    win.finish("ok", code=0)
    assert not win.buildAgain.isVisible() and win.back.isDefault()


def test_a_held_return_does_not_build_again_and_again(win):
    assert not [k for k in win.win.findChildren(QShortcut) if k.autoRepeat()]


def test_a_runner_that_ends_as_it_starts(win):
    """The system gives it no thread: its end comes from within start(), on the window's own thread."""
    make = win.win._make_runner

    def refused(argv, *calls):
        r = make(argv, *calls)
        r.start = lambda: r.on_end({"event": "end", "code": None, "kind": "blocked", "message": "no thread"})
        return r

    win.win._make_runner = refused
    win.build.click()
    win.until(lambda: win.page == "end")
    assert "no thread" in win.says("endText")


def test_open_the_logs_folder(win, place):
    win.begin()
    win.finish("unknown")
    win.openLog.click()
    win.until(lambda: win.urls)
    assert win.urls.pop().endswith("/data folder")   # there is no builder.log
    log = os.path.join(place.dd, "out-switch1", "builder.log")
    with open(log, "w") as f:
        f.write("x")
    win.openLog.click()
    win.until(lambda: win.urls)
    assert win.urls.pop().endswith("/out-switch1")


@pytest.mark.parametrize("end", [
    {"code": 255, "kind": "unknown", "message": "no Python", "last": ["[PYI-1:ERROR] no Python"]},
    {"code": None, "kind": "package", "message": "No such file"},
    {"code": 64, "kind": "card_gone", "message": "--sd /card: no such folder"}])   # the card went just after Build
def test_open_the_log_of_a_builder_that_wrote_none(win, place, end):
    """What it said is in window.log only; builder.log is an earlier run's, or breaks off."""
    r = win.begin()
    with open(os.path.join(place.dd, "out-switch1", "builder.log"), "w") as f:
        f.write("an earlier run's")
    r.running = False
    r._call(r.on_end, {"event": "end", **end})
    r.ended.set()
    win.until(lambda: win.page == "end")
    win.openLog.click()
    win.until(lambda: win.urls)
    assert win.urls.pop().endswith("/data folder")


def test_details_show_the_log_lines(win):
    r = win.begin()
    assert not win.details.isVisible() and win.showDetails.text() == "▸ Show details"
    win.showDetails.click()
    assert win.details.isVisible() and win.showDetails.text() == "▾ Hide details"
    r.lines("one", "<b>two</b>", "")
    win.until(lambda: win.details.toPlainText() == "one\n<b>two</b>\n")
    r.lines("x" * 100_000)
    win.until(lambda: "xxx" in win.details.toPlainText())
    assert len(win.details.toPlainText()) < 3000


def test_a_flood_of_lines(win):
    r = win.begin()
    win.showDetails.click()
    r.lines(*(f"line {n}" for n in range(200_000)))
    began = time.monotonic()
    win.until(lambda: "line 199999" in win.details.toPlainText())
    assert time.monotonic() - began < 3
    assert win.details.document().blockCount() <= pages.LOG_LINES


def test_the_last_lines_are_shown_before_the_end(win):
    r = win.begin()
    r.lines("the last")
    win.finish("unknown")
    assert win.details.toPlainText() == "the last"


def test_the_real_builder(win):
    """The builder itself as a child, by the real Runner: from source and without a kit it only says so."""
    win.win._make_runner = ff7nx_window._make_runner
    win.ready()
    win.build.click()
    win.until(lambda: win.page == "end", 30)
    assert win.says("endTitle") == "The build didn't finish" and "--kit" in win.says("endText")
    assert "--kit" in win.details.toPlainText() and "@ff7nx" not in win.details.toPlainText()


# ---- before a run --------------------------------------------------------------------------------------------------
def test_little_space_is_a_question(win, monkeypatch):
    monkeypatch.setattr(form, "check_space", lambda *a: "too little")
    win.build.click()
    assert win.says("busy") == "Checking the free space…"
    assert not win.build.isEnabled() and not win.game.isEnabled() and not win.sd.isEnabled()
    win.win._build()   # twice is once
    win.until(lambda: win.question)
    assert win.question.text() == "There may not be enough space"
    assert win.question.informativeText() == "too little"
    assert win.question.defaultButton().text() == "Go back"
    win.answer("Go back")
    assert not win.runners and win.build.isEnabled() and win.game.isEnabled() and win.says("busy") == ""
    win.build.click()
    win.until(lambda: win.question)
    win.answer("Build anyway")
    assert len(win.runners) == 1 and win.page == "building"


@pytest.mark.parametrize("platform", ["linux", "darwin"])
def test_console_does_not_answer(opened, place, monkeypatch, platform):
    asked = []

    def connect(host, port, **kw):
        asked.append((host, port, kw))
        raise TimeoutError("timed out")

    monkeypatch.setattr(jobs.ftp, "connect", connect)
    place.filled(target="ftp")
    w = opened(platform=platform)
    w.ready()
    w.build.click()
    w.until(lambda: w.question)
    assert asked == [("192.0.2.20", 5000, {"timeout": 5})]
    assert w.question.text() == "The console doesn't answer"
    assert w.question.informativeText().startswith("Check that its FTP app is open")   # not the title again
    assert ("Local Network" in w.question.informativeText()) == (platform == "darwin")
    w.answer("Go back")
    assert not w.runners and w.build.isEnabled()
    w.build.click()
    w.until(lambda: w.question)
    w.answer("Build anyway")
    assert len(w.runners) == 1


def test_a_console_that_answers_too_late(opened, place, monkeypatch):
    """A name that is looked up for minutes: connect()'s timeout doesn't cover it."""
    go = threading.Event()
    place.filled(target="ftp")
    w = opened()
    w.ready()
    monkeypatch.setattr(jobs, "GIVE_UP", 300)
    monkeypatch.setattr(jobs, "answers", lambda address: go.wait(20))
    w.build.click()
    w.until(lambda: w.question)
    assert w.question.text() == "The console doesn't answer"
    go.set()
    w.settle()
    assert w.question and not w.runners
    w.answer("Build anyway")
    assert len(w.runners) == 1


def test_console_answers(opened, place, monkeypatch):
    closed = []

    class Conn:
        def close(self):
            closed.append(True)

    monkeypatch.setattr(jobs.ftp, "connect", lambda *a, **kw: Conn())
    place.filled(target="ftp")
    w = opened()
    w.begin()
    assert closed == [True] and not w.question


def test_the_data_folder_cannot_be_made(opened, place):
    place.filled()
    w = opened()
    w.ready()
    shutil.rmtree(place.dd)
    with open(place.dd, "w") as f:   # a file is in its place
        f.write("x")
    w.build.click()
    w.until(lambda: w.question)
    assert w.question.text() == "The build can't start"
    assert "can't make its folder" in w.question.informativeText()
    w.answer("OK")
    assert not w.runners and w.page == "form" and w.build.isEnabled()


def test_answers_that_cannot_be_saved_stop_nothing(win, monkeypatch):
    def refuse(dd, answers):
        raise PermissionError(13, "Permission denied")

    monkeypatch.setattr(settings, "save", refuse)
    win.begin()


# ---- stopping ------------------------------------------------------------------------------------------------------
def test_cancel_while_building_does_not_ask(win):
    r = win.begin()
    r.step("build", 10)
    win.until(lambda: "Building" in win.says("stepTitle"))
    win.cancel.click()
    assert r.stops == 1 and not win.question
    assert not win.cancel.isEnabled() and win.cancel.text() == "Stopping…"
    win.finish("stopped", code=130)
    assert (win.says("endTitle"), win.says("endText")) == ("Stopped", "The next build goes on from here.")
    win.back.click()
    win.begin()
    assert win.cancel.isEnabled() and win.cancel.text() == "&Cancel"


def test_cancel_while_sending_asks(win):
    r = win.begin()
    r.step("send", 10)
    win.until(lambda: "Copying" in win.says("stepTitle"))
    win.cancel.click()
    assert win.question.text() == "Stop copying?" and "incomplete" in win.question.informativeText()
    win.answer("No")
    assert r.stops == 0 and win.cancel.isEnabled()
    win.cancel.click()
    win.answer("Yes")
    assert r.stops == 1 and not win.cancel.isEnabled()
    win.finish("stopped", code=130)
    assert "aren't complete" in win.says("endText") and win.retry.isVisible()


def test_the_run_ends_while_the_question_is_open(win):
    r = win.begin()
    r.step("send", 10)
    win.until(lambda: "Copying" in win.says("stepTitle"))
    win.cancel.click()
    box = win.question
    win.finish("ok", code=0)
    assert not box.isVisible() and not win.question
    assert win.says("endTitle") == "Done" and r.stops == 0


def test_close_during_a_build_asks(win):
    r = win.begin()
    assert not win.win.close() and win.win.isVisible()
    assert win.question.text() == "Stop the build and close?"
    win.answer("No")
    assert r.stops == 0 and win.page == "building"
    win.win.close()
    win.answer("Yes")
    assert r.stops == 1 and win.cancel.text() == "Stopping…"
    win.settle(0.1)
    assert win.win.isVisible()
    assert not win.win.close() and not win.question   # it is closing already
    r.end("stopped")
    win.until(lambda: not win.win.isVisible())


def test_the_close_question_follows_the_build(win):
    """Opened while building, answered while the files are being sent."""
    r = win.begin()
    win.win.close()
    assert "is kept" in win.question.informativeText()
    r.step("send", 1)
    win.until(lambda: "incomplete" in win.question.informativeText())
    assert win.question.text() == "Stop the build and close?"
    box = win.question
    r.step("send", 2)
    win.settle()
    assert win.question is box   # asked anew once, not with each event
    win.answer("Yes")
    assert r.stops == 1
    r.end("stopped")
    win.until(lambda: not win.win.isVisible())


def test_the_close_question_while_translating(win):
    """An unfinished translation is thrown away: nothing is kept."""
    r = win.begin()
    r.step("translate", 10)
    win.until(lambda: win.win._run.bar.step == "translate")
    win.win.close()
    assert win.question.informativeText() == "The next build starts from the beginning."
    r.step("build", 1)
    win.until(lambda: "is kept" in win.question.informativeText())
    win.answer("No")
    assert r.stops == 0


def test_close_after_cancel_does_not_ask(win):
    r = win.begin()
    win.cancel.click()
    win.win.close()
    assert not win.question and win.win.isVisible()
    r.end("stopped")
    win.until(lambda: not win.win.isVisible())
    assert r.stops == 1


def test_a_build_that_does_not_stop_does_not_hold_the_window(win, monkeypatch):
    monkeypatch.setattr(window, "STOP_SECONDS", 0.2)
    win.begin()
    win.win.close()
    win.answer("Yes")
    win.until(lambda: not win.win.isVisible())


def test_the_run_ends_while_close_is_asked(win):
    r = win.begin()
    win.win.close()
    win.finish("ok", code=0)
    assert not win.question and win.win.isVisible() and r.stops == 0
    assert win.win.close()


def test_close_ends_a_real_process(win):
    made = []

    def make(argv, *calls):
        code = "import time; print('up', flush=True); time.sleep(60)"
        made.append(runner.Runner([sys.executable, "-c", code], *calls))
        return made[-1]

    win.win._make_runner = make
    win.ready()
    win.build.click()
    win.until(lambda: "up" in win.details.toPlainText(), 20)
    win.win.close()
    win.answer("Yes")
    assert win.win.isVisible()
    win.until(lambda: not win.win.isVisible(), 20)
    assert made[0].wait(0) and not made[0].running


def test_the_systems_quit(win):
    """Cmd+Q and a logout on a Mac: Qt closes the windows, and stays when one of them does."""
    win.begin()
    quits = []
    win.app.aboutToQuit.connect(lambda: quits.append(True))
    win.app.sendEvent(win.app, QEvent(QEvent.Type.Quit))   # what the platform sends
    assert win.question
    win.settle()
    assert win.win.isVisible() and not quits
    win.answer("No")


def test_the_end_of_the_session(win):
    class Manager:
        def __init__(self, may):
            self.may, self.calls = may, []

        def allowsInteraction(self):
            return self.may

        def cancel(self):
            self.calls.append("cancel")

        def release(self):
            self.calls.append("release")

    m = Manager(True)
    win.win.session_ends(m)
    assert m.calls == [] and win.win.isVisible()   # nothing runs: nothing to say
    win.begin()
    win.win.session_ends(m)
    assert m.calls == ["cancel", "release"] and win.question
    win.answer("No")
    m = Manager(False)
    win.win.session_ends(m)
    assert m.calls == [] and not win.question and win.runner.stops == 1


def test_an_error_nobody_foresaw(win, monkeypatch):
    def broken(*a):
        raise RuntimeError("no runner")

    win.win._make_runner = broken
    ff7nx_window._catch(win.win)
    logged = []
    monkeypatch.setattr(ff7nx_window.log, "critical", lambda *a, **kw: logged.append(kw["exc_info"][1]))
    win.ready()
    win.build.click()
    win.until(lambda: win.page == "end")
    assert str(logged[0]) == "no runner"
    assert win.says("endTitle") == "The build didn't finish" and "RuntimeError: no runner" in win.says("endText")
    win.back.click()
    win.ready()


@pytest.mark.parametrize("recovers", [True, False])
def test_an_error_in_a_delayed_call(win, monkeypatch, recovers):
    """PySide tells no hook of an exception in a QTimer.singleShot call, and loses the queued call after it."""
    def broken(*a):
        raise RuntimeError("odd")

    ff7nx_window._catch(win.win)
    logged, came, recovered = [], [], []
    monkeypatch.setattr(ff7nx_window.log, "critical", lambda *a, **kw: logged.append(sys.exc_info()[1]))
    monkeypatch.setattr(win.win, "recover", recovered.append if recovers else broken)
    win.settle()
    monkeypatch.setattr(win.win, "_fit", broken)
    win.win._refresh()
    win.win._post(came.append, 1)
    win.until(lambda: came and logged and (recovered or len(logged) > 1))
    win.win._post(came.append, 2)
    win.until(lambda: came == [1, 2])
    win.settle()
    assert [str(e) for e in logged] == ["odd"] * (1 if recovers else 2)   # recover() isn't tried for its own error
    assert recovered == (["RuntimeError: odd"] if recovers else [])


# ---- keyboard, sizes, screen readers -------------------------------------------------------------------------------
def focus_order(w):
    w.activate()
    w.game.setFocus()
    seen = []
    while QApplication.focusWidget().objectName() not in seen:
        seen.append(QApplication.focusWidget().objectName())
        QTest.keyClick(QApplication.focusWidget(), Qt.Key.Key_Tab)
    return seen


def test_tab_order(win):
    assert focus_order(win) == ["game", "gameBrowse", "switch1", "toSd", "sd", "sdBrowse", "ftp", "fr", "de", "es",
                                "build", "projectPage", "licences"]   # the arrow keys move between radio buttons
    win.begin()
    assert QApplication.focusWidget() is win.win.building   # it shows no ring; and never Cancel, which Return presses
    seen = []
    for _ in range(2):
        QTest.keyClick(QApplication.focusWidget(), Qt.Key.Key_Tab)
        seen.append(QApplication.focusWidget().objectName())
    assert seen == ["showDetails", "cancel"]


def test_return_presses_build(win):
    win.activate()
    win.game.setFocus()
    QTest.keyClick(win.game, Qt.Key.Key_Return)
    win.until(lambda: win.runners)


def test_return_on_another_button_presses_that_one(win):
    win.activate()
    win.projectPage.setFocus()
    QTest.keyClick(win.projectPage, Qt.Key.Key_Return)
    assert len(win.urls) == 1
    win.settle()
    assert win.page == "form" and not win.runners and win.says("busy") == ""


def test_return_on_the_end_page(win):
    win.begin().step("send")
    win.finish("disconnected")
    assert win.retry.isDefault() and not win.back.isDefault() and QApplication.focusWidget() is win.retry
    win.activate()
    win.ftp.setFocus()
    QTest.keyClick(win.ftp, Qt.Key.Key_Return)
    win.until(lambda: len(win.runners) == 2)
    win.settle()
    QTest.keyClick(QApplication.focusWidget(), Qt.Key.Key_Return)   # a second Return must not stop the run
    assert win.runner.stops == 0 and not win.details.isVisible()
    win.finish("ok")
    assert win.back.isDefault() and QApplication.focusWidget() is win.back


def test_return_while_build_is_off_and_escape(win):
    win.activate()
    win.game.setText("")
    win.game.setFocus()
    QTest.keyClick(win.game, Qt.Key.Key_Return)
    QTest.keyClick(win.game, Qt.Key.Key_Escape)
    win.settle()
    assert win.win.isVisible() and not win.runners


def test_names_for_screen_readers(win):
    for name in ("game", "sd", "ftp", "gameBrowse", "sdBrowse", "switch1", "switch2", "toSd", "toFtp", "bar",
                 "details"):
        assert getattr(win, name).accessibleName(), name
    assert win.win.form.game_label.buddy() is win.game


def test_the_title_names_nothing(win, place):
    title = win.win.windowTitle()
    win.begin()
    win.finish("ok")
    assert win.win.windowTitle() == title == "ff7-recomp-nx builder"


def test_long_paths_do_not_widen_the_window(win, place):
    page = win.win.form.body
    before = page.minimumSizeHint().width()
    path = "/" + "x" * 900 + "/" + "a folder/" * 50
    win.game.setText(path)
    win.sd.setText(path)
    win.until(lambda: win.says("gameNote").startswith("The game isn't") and win.says("targetNote") == GONE)
    win.gameNote.say(f"{path} could not be read.")
    assert page.minimumSizeHint().width() == before


FIRST_BUILD = "The first build takes about 20 minutes, or longer on a slower PC. Later ones take a few minutes."


def test_how_long_a_first_build_takes(win, monkeypatch):
    r = win.begin()
    assert win.says("timeLeft") == FIRST_BUILD
    r.step("build", 10)
    win.until(lambda: win.says("stepTitle").startswith("Step 2"))
    assert win.says("timeLeft") == FIRST_BUILD
    estimate = "About 10 minutes left in this step"
    said = [estimate]
    monkeypatch.setattr(type(win.win._run.bar), "time_left", property(lambda bar: said[0]))
    win.until(lambda: win.says("timeLeft") == estimate)
    said[0] = ""   # a stall
    win.until(lambda: win.says("timeLeft") == "")
    win.settle()
    assert win.says("timeLeft") == ""


@pytest.mark.parametrize("size", [1, 2], ids=["plain", "large text"])
def test_how_long_a_first_build_takes_wraps(opened, place, app, size):
    font = app.font()
    big = app.font()
    big.setPointSizeF(font.pointSizeF() * size)
    app.setFont(big)
    try:
        place.filled()
        w = opened()
        w.begin()
        w.win.resize(w.win.minimumSize())
        w.settle()
        page = w.win.building
        with_it = page.body.minimumSizeHint().width()
        label = w.timeLeft
        assert w.says("timeLeft") == FIRST_BUILD and label.height() >= label.heightForWidth(label.width())
        assert label.fontMetrics().horizontalAdvance(FIRST_BUILD) > label.width()   # so it is on more lines than one
        assert page.horizontalScrollBar().maximum() == 0
        label.say("")
        w.settle()
        assert page.body.minimumSizeHint().width() == with_it
    finally:
        app.setFont(font)


def test_very_large_text(opened, place, app):
    font = app.font()
    big = app.font()
    big.setPointSizeF(font.pointSizeF() * 2)
    app.setFont(big)
    try:
        place.filled()
        w = opened()
        w.ready()
        w.win.resize(w.win.minimumSize())
        w.settle()
        page = w.win.form
        assert page.verticalScrollBar().maximum() > 0   # what doesn't fit can be reached
        assert page.horizontalScrollBar().maximum() == 0
        for child in page.body.findChildren(QPushButton):
            assert child.width() >= child.minimumSizeHint().width(), child.objectName()
    finally:
        app.setFont(font)


def test_the_window_shows_the_whole_page(win):
    page = win.win.form
    win.settle()
    assert page.verticalScrollBar().maximum() == 0 and page.horizontalScrollBar().maximum() == 0


# ---- the program ---------------------------------------------------------------------------------------------------
@pytest.fixture
def program(place, monkeypatch, app):
    """The program's own things: the test's data folder, no Steam, no network, no window that stays open."""
    dd = settings.data_dir(sys.platform, os.environ, os.path.expanduser("~"))
    assert str(place.root) in dd
    monkeypatch.setattr(ff7nx_window, "_find_copies", lambda: [])
    monkeypatch.setattr(ff7nx_window, "_check_update", lambda: ff7nx_window.log.info("update check: offline"))
    return dd


def test_the_program(program, app, monkeypatch):
    def run():
        win = next(w for w in app.topLevelWidgets() if isinstance(w, window.MainWindow) and w.isVisible())
        end = time.monotonic() + 10
        while win.form.game_note.text() != form.NOT_FOUND and time.monotonic() < end:
            app.processEvents()
            time.sleep(0.002)
        assert not QLockFile(os.path.join(program, "window.lock")).tryLock(0)
        sys.excepthook(ValueError, ValueError("odd \ud800"), None)
        win.close()
        return 0

    monkeypatch.setattr(QApplication, "exec", staticmethod(run))
    hook = sys.excepthook
    assert ff7nx_window.main([]) == 0
    assert sys.excepthook is hook
    with open(os.path.join(program, "window.log"), encoding="utf-8") as f:
        text = f.read()
    assert "update check: offline" in text and "ValueError: odd" in text
    assert ff7nx_window.main([]) == 0   # the lock is free again, the log new
    assert not [h for h in logging.getLogger("ff7nx.window").handlers]


def test_second_window(program, monkeypatch):
    said = []
    monkeypatch.setattr("PySide6.QtWidgets.QMessageBox.exec", lambda self: said.append(self.text()))
    os.makedirs(program)
    lock = QLockFile(os.path.join(program, "window.lock"))
    assert lock.tryLock(0)
    try:
        assert ff7nx_window.main([]) == 1
    finally:
        lock.unlock()
    assert said == ["The builder is already open."]
    assert not os.path.exists(os.path.join(program, "window.log"))   # the first one's is left alone


@pytest.mark.parametrize("left", [b"", b"no lock"])
def test_a_broken_lock_file(program, app, monkeypatch, left):
    """A crash between making window.lock and writing it: nobody holds it, and it would block every later start."""
    said = []
    monkeypatch.setattr("PySide6.QtWidgets.QMessageBox.exec", lambda self: said.append(self.text()))
    monkeypatch.setattr(QApplication, "exec", staticmethod(lambda: 0))
    os.makedirs(program)
    lock = os.path.join(program, "window.lock")
    with open(lock, "wb") as f:
        f.write(left)
    assert ff7nx_window.main([]) == 1 and said   # just made: its owner may be about to write it
    old = time.time() - 60
    os.utime(lock, (old, old))
    assert ff7nx_window.main([]) == 0 and len(said) == 1
    assert not os.path.exists(lock)


def test_self_test(tmp_path, monkeypatch):
    file = tmp_path / "result.txt"
    assert ff7nx_window.main(["--self-test", str(file)]) == 0
    assert file.read_text(encoding="utf-8") == "PASS the window opens (offscreen)\n"   # Qt's name for the platform

    def fails():
        raise RuntimeError("because\nof this")

    monkeypatch.setattr(ff7nx_window, "SELF_TESTS", [("one", lambda: None), ("two", fails)])
    assert ff7nx_window.main(["--self-test", str(file)]) == 1
    assert file.read_text(encoding="utf-8") == "PASS one\nFAIL two: because of this\n"
    assert ff7nx_window.main(["--self-test"]) == 64
    assert ff7nx_window.main(["--self-test", str(tmp_path / "none" / "x")]) == 1


@pytest.fixture
def package(tmp_path, monkeypatch):
    """What the package's own checks look at, whole; GitHub is never asked."""
    app = tmp_path / "files"
    exe = ".exe" if os.name == "nt" else ""
    for name in (f"llvm/bin/clang{exe}", f"llvm/bin/ld.lld{exe}", "kit/kit-switch1-1.0.0.zip",
                 "kit/kit-switch2-1.0.0.zip"):
        write(str(app / name))
    asked = []
    monkeypatch.setattr(frozen, "app_dir", lambda: str(app))
    monkeypatch.setattr(updates, "fetch", lambda *a: asked.append(a) or b"{}")
    return app, asked


def test_the_packages_checks(package):
    for _, check in ff7nx_window.PACKAGE_TESTS:
        check()
    assert package[1] == [(updates.LATEST, updates.HEADERS, updates.TIMEOUT)]


def test_from_source_the_package_is_not_checked(tmp_path, monkeypatch, package):
    file = tmp_path / "result.txt"
    monkeypatch.setattr(ff7nx_window, "SELF_TESTS", [("one", lambda: None)])
    monkeypatch.setattr(ff7nx_window, "PACKAGE_TESTS", [("two", lambda: None)])
    assert ff7nx_window.main(["--self-test", str(file)]) == 0
    assert file.read_text(encoding="utf-8") == "PASS one\n"
    monkeypatch.setattr(sys, "frozen", True, raising=False)
    assert ff7nx_window.main(["--self-test", str(file)]) == 0
    assert file.read_text(encoding="utf-8") == "PASS one\nPASS two\n"


@pytest.mark.parametrize("code,ok", [
    ("print('ff7nx-builder dev')", True), ("print('ff7nx-builder 0.0.1')", False), ("raise SystemExit(3)", False)])
def test_the_inner_builders_version(monkeypatch, code, ok):
    monkeypatch.setattr(frozen, "builder_cmd", lambda: [sys.executable, "-c", code])
    if ok:
        return ff7nx_window._same_version()
    with pytest.raises(RuntimeError):
        ff7nx_window._same_version()


@pytest.mark.parametrize("gone,said", [
    ("llvm/bin/clang", "clang"), ("llvm/bin/ld.lld", r"ld\.lld"), ("kit/kit-switch1-1.0.0.zip", "kit-switch1-"),
    ("kit/kit-switch2-1.0.0.zip", "kit-switch2-")])
def test_a_package_that_lacks_a_part(package, gone, said):
    os.remove(str(package[0] / gone) + (".exe" if os.name == "nt" and "llvm" in gone else ""))
    with pytest.raises(RuntimeError, match=said):
        ff7nx_window._parts_there()


def test_github_answers_with_an_error(package, monkeypatch):
    """Any HTTP status is an answer: the connection was made, and its certificate checked."""
    def fetch(error):
        def f(*a):
            raise error
        return f

    for error in (urllib.error.HTTPError(updates.LATEST, 403, "rate limit", {}, None), updates.Refused("elsewhere")):
        monkeypatch.setattr(updates, "fetch", fetch(error))
        ff7nx_window._https_works()
    monkeypatch.setattr(updates, "fetch", fetch(urllib.error.URLError("CERTIFICATE_VERIFY_FAILED")))
    with pytest.raises(urllib.error.URLError):
        ff7nx_window._https_works()


@pytest.mark.parametrize("platform,style,ok", [
    ("cocoa", "macos", True), ("cocoa", "fusion", False), ("windows", "windows11", True),
    ("windows", "windowsvista", True), ("windows", "fusion", False), ("offscreen", "fusion", True),
    ("xcb", "fusion", True)])
def test_the_systems_look(platform, style, ok):
    """Qt draws in a style of its own where the package lacks the system's."""
    if ok:
        return ff7nx_window._check_look(platform, style)
    with pytest.raises(RuntimeError, match=style):
        ff7nx_window._check_look(platform, style)


def child(code, tmp_path, *args):
    env = {**os.environ, "HOME": str(tmp_path), "USERPROFILE": str(tmp_path), "LOCALAPPDATA": str(tmp_path),
           "XDG_DATA_HOME": str(tmp_path), "PYTHONPATH": os.path.dirname(WINDOW_PY)}
    r = subprocess.run([sys.executable, "-c", code, *args], env=env, capture_output=True, text=True, timeout=60)
    r.stderr = "".join(x for x in r.stderr.splitlines(True) if not x.startswith("qt.qpa."))   # the platform's remarks
    return r


def test_the_program_without_any_stream(tmp_path):
    """A windowed program on Windows has no stdin, stdout or stderr."""
    file = tmp_path / "result.txt"
    code = ("import sys; sys.stdin = sys.stdout = sys.stderr = None; import ff7nx_window; "
            "sys.exit(ff7nx_window.main(['--self-test', sys.argv[1]]))")
    r = child(code, tmp_path, str(file))
    assert (r.returncode, r.stdout, r.stderr) == (0, "", "")
    assert file.read_text(encoding="utf-8") == "PASS the window opens (offscreen)\n"


@pytest.mark.parametrize("packaged", [True, False])
def test_opened_programs_dont_get_the_packages_qt(packaged, tmp_path):
    """The package's start puts its Qt's folders into the environment, and a browser or a file window that is opened
    gets it. They go once Qt has read them; Qt still finds there what it loads later (here a kind of picture). From
    source they are the player's own, and stay."""
    from PySide6.QtCore import QLibraryInfo
    real, plugins = QLibraryInfo.path(QLibraryInfo.LibraryPath.PluginsPath), tmp_path / "plugins"
    shutil.copytree(os.path.join(real, "imageformats"), plugins / "imageformats")
    code = """if True:
        import os, sys
        os.environ["QT_PLUGIN_PATH"], os.environ["QML2_IMPORT_PATH"] = sys.argv[1:]
        import ff7nx_window
        sys.frozen = %r
        app = ff7nx_window._application()
        left = [n for n in ("QT_PLUGIN_PATH", "QML2_IMPORT_PATH") if n in os.environ]
        for path in app.libraryPaths()[1:]:
            app.removeLibraryPath(path)   # so that the picture's reader can only come from the variable's folder
        from PySide6.QtGui import QImageReader
        print(left, b"jpeg" in [bytes(f.data()) for f in QImageReader.supportedImageFormats()], len(app.libraryPaths()))
    """
    r = child(code % packaged, tmp_path, str(plugins), str(tmp_path / "qml"))
    left = [] if packaged else ["QT_PLUGIN_PATH", "QML2_IMPORT_PATH"]
    assert (r.returncode, r.stdout, r.stderr) == (0, f"{left} True 1\n", "")


def test_without_qt(tmp_path):
    code = ("import sys; sys.modules['PySide6'] = None; import ff7nx_window; sys.exit(ff7nx_window.main([]))")
    r = child(code, tmp_path)
    assert r.returncode == 1 and r.stdout == ""
    assert r.stderr.startswith("The builder's window can't open: PySide6 (Qt) is missing") and r.stderr.count("\n") == 1


def test_the_program_ends_while_a_check_hangs(tmp_path):
    """A daemon thread in a call that doesn't come back, as a lookup on a bad line."""
    code = """if True:
        import sys, time, ff7nx_window
        from PySide6.QtCore import QTimer
        from PySide6.QtWidgets import QApplication
        app = QApplication([])
        ff7nx_window._find_copies = lambda: []
        ff7nx_window._check_update = lambda: time.sleep(60)
        QTimer.singleShot(300, app.quit)
        sys.exit(ff7nx_window.main([]))
    """
    began = time.monotonic()
    r = child(code, tmp_path)
    assert (r.returncode, r.stderr) == (0, "") and time.monotonic() - began < 20
