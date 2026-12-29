"""builder/ff7nx/outcome.py: the end event as what the player reads."""
import errno

import pytest

from ff7nx import events, outcome

PLATFORMS = ("darwin", "win32", "linux")
HOLD_R = "Hold R while you start any game to open the homebrew menu, choose ff7-recomp-nx, and press Play."
BUILD = "The build didn't finish"
SD = "The files weren't copied to the SD card"
FTP = "The files weren't sent to the console"


def describe(kind, message="", step="build", target="sd", platform="linux"):
    return outcome.describe({"event": "end", "code": 1, "kind": kind, "message": message}, step, target, platform)


@pytest.mark.parametrize("platform", PLATFORMS)
def test_ok_sd(platform):
    assert describe("ok", step="send", platform=platform) == outcome.Outcome(
        "Done", "Eject the SD card and put it in your console. " + HOLD_R, retry=False, log=False)


@pytest.mark.parametrize("platform", PLATFORMS)
def test_ok_wifi(platform):
    assert describe("ok", step="send", target="ftp", platform=platform) == outcome.Outcome(
        "Done", HOLD_R, retry=False, log=False)


@pytest.mark.parametrize("platform", PLATFORMS)
def test_game(platform):
    message = "The game's data folder X is incomplete.\nMissing: a, b."
    assert describe("game", message, step="", platform=platform) == outcome.Outcome(
        BUILD, message, retry=False, log=False)


def test_package():
    assert describe("package", "kit: no manifest", step="translate") == outcome.Outcome(
        BUILD, "Some of this program's files are missing. Unzip the whole download again and start it from there.",
        retry=False, log=True)


@pytest.mark.parametrize("platform", ["darwin", "linux"])
def test_blocked(platform):
    hint = ("macOS stopped the compiler. Open System Settings > Privacy & Security, allow it there, then press Build "
            "again.")
    assert describe("blocked", hint, platform=platform) == outcome.Outcome(
        BUILD, hint, retry=False, log=True, again=True)


def test_blocked_on_windows():
    assert describe("blocked", "clang was killed", platform="win32") == outcome.Outcome(
        BUILD, "Your antivirus or Windows stopped a part of this program. Allow it there, then press Build again.",
        retry=False, log=True, again=True)


def test_disk_full():
    text = "This computer's disk is full. Make some space and press {} again: the finished work is kept."
    assert describe("disk_full") == outcome.Outcome(
        BUILD, text.format("Build"), retry=False, log=True, again=True)
    assert describe("disk_full", step="send") == outcome.Outcome(SD, text.format("Try"), retry=True, log=True)


def test_card_full():
    assert describe("card_full", step="send") == outcome.Outcome(
        SD, "The SD card is full. Make some space on it, then press Try again.", retry=True, log=True)


def test_card_gone():
    text = "The SD card can't be reached any more. Put it back in, then press {} again."
    assert describe("card_gone", step="send") == outcome.Outcome(SD, text.format("Try"), retry=True, log=True)
    # the builder's own check of --sd, before any step: there is no Try again then
    assert describe("card_gone", step="") == outcome.Outcome(
        BUILD, text.format("Build"), retry=False, log=True, again=True)


UNREACHABLE = ("The console doesn't answer. Check that its FTP app is open, that the address is the one it shows, and "
               "that both are on the same network.")


@pytest.mark.parametrize("platform", ["win32", "linux"])
def test_unreachable(platform):
    assert describe("unreachable", "timed out", "send", "ftp", platform) == outcome.Outcome(
        FTP, UNREACHABLE, retry=True, log=False)


def test_unreachable_on_macos():
    assert describe("unreachable", "timed out", "send", "ftp", "darwin") == outcome.Outcome(
        FTP, UNREACHABLE + " If it still fails, look in System Settings > Privacy & Security > Local Network: this app "
        "must be allowed there.", retry=True, log=False)


def test_disconnected():
    assert describe("disconnected", "reset", "send", "ftp") == outcome.Outcome(
        FTP, "The connection to the console was lost. Keep its FTP app open and the console awake, then press Try "
        "again.", retry=True, log=True)


@pytest.mark.parametrize("target", ["sd", "ftp"])
def test_stopped_in_the_send_step(target):
    assert describe("stopped", "Stopped.", "send", target) == outcome.Outcome(
        "Stopped", "The files on the card aren't complete, so the game may not start. Press Try again to send the "
        "rest.", retry=True, log=False)


def test_stopped_while_translating():
    """An unfinished translation is thrown away."""
    for target in ("sd", "ftp"):
        assert describe("stopped", "Stopped.", "translate", target) == outcome.Outcome(
            "Stopped", "The next build starts from the beginning.", retry=False, log=False)


@pytest.mark.parametrize("step", ["", "build", "prepare"])
def test_stopped_before(step):
    assert describe("stopped", "Stopped.", step) == outcome.Outcome(
        "Stopped", "The next build goes on from here.", retry=False, log=False)


WRONG = "Something went wrong. Press {} again; if it happens again, the log has the details for a bug report."


def test_unknown():
    assert describe("unknown", "the link failed (exit 1)\nld: more") == outcome.Outcome(
        BUILD, WRONG.format("Build") + "\n\nthe link failed (exit 1)", retry=False, log=True, again=True)
    assert describe("unknown", "odd {again}", "send", "ftp") == outcome.Outcome(
        FTP, WRONG.format("Try") + "\n\nodd {again}", retry=True, log=True)
    assert describe("unknown", "", "send") == outcome.Outcome(SD, WRONG.format("Try"), retry=True, log=True)


NOT_ALLOWED = "The system stopped a part of this program. Allow it, then press {} again."


@pytest.mark.parametrize("platform", ["darwin", "linux"])
def test_blocked_without_a_next_step(platform):
    message = "/opt/x/llvm/bin/clang could not be run (Permission denied)"
    assert describe("blocked", message, platform=platform) == outcome.Outcome(
        BUILD, NOT_ALLOWED.format("Build") + "\n\n" + message, retry=False, log=True, again=True)
    assert describe("blocked", message, "send", platform=platform).text == NOT_ALLOWED.format("Try") + "\n\n" + message


def test_refused_removable_disk():
    kind = events.kind("sd", PermissionError(errno.EPERM, "Operation not permitted"))
    assert describe(kind, "Operation not permitted", "send", platform="darwin") == outcome.Outcome(
        SD, "macOS doesn't let this app use the SD card. Allow it in System Settings > Privacy & Security > Files and "
        "Folders, then press Try again.", retry=True, log=False)


@pytest.mark.parametrize("platform", ["win32", "linux"])
def test_card_refused_elsewhere(platform):
    text = "The SD card can't be written to. Check that it isn't locked or read-only, then press {} again."
    assert describe("card_refused", "E:\\switch: Access is denied\nmore", "send", platform=platform) == outcome.Outcome(
        SD, text.format("Try") + "\n\nE:\\switch: Access is denied", retry=True, log=True)
    refused = describe("card_refused", "", "build", platform=platform)
    assert refused.text == text.format("Build") and refused.again


HINT = "The system stopped the compiler: it may have run short of memory. Close other programs and press Build again."


@pytest.mark.parametrize("platform", PLATFORMS)
@pytest.mark.parametrize("step", ["", "build", "send"])
@pytest.mark.parametrize("kind", events.KINDS)
def test_the_words_match_the_buttons(kind, step, platform):
    for target in ("sd", "ftp"):
        o = describe(kind, HINT if kind == "blocked" else "why", step, target, platform)
        assert o.title and o.text
        assert o.retry or "Try again" not in o.text
        assert o.again == ("Build again" in o.text) and not (o.again and o.retry)


@pytest.mark.parametrize("end", [
    {}, {"event": "end"}, {"kind": None, "message": None, "code": None}, {"kind": "no such", "message": 7},
    {"kind": ["game"], "message": ["x"], "code": "1"}, {"kind": "unknown", "message": " \n "}, {"kind": "game"},
])
def test_an_odd_end(end):
    assert outcome.describe(end, "", "sd", "linux") == outcome.Outcome(
        BUILD, WRONG.format("Build"), retry=False, log=True, again=True)


def test_an_odd_kind_keeps_its_message():
    assert outcome.describe({"kind": "new", "message": "\nwhy\nmore"}, "", "sd", "linux").text == \
        WRONG.format("Build") + "\n\nwhy"
