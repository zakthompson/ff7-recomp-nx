"""The window's page, without the window: what is valid, what is said beside each field, and the command line the
answers make. Plain Python with no Qt, so that it is tested without one.

A folder may come from a file dialog or be typed into its field: every rule here reads it through typed_path(), so what
is checked is what is built. The answers are kept by settings.py.
"""
import contextlib
import logging
import math
import os
import shutil
import sys
from dataclasses import dataclass

from . import check, consoles, events, sdcopy, settings, stage

FOUND = "✓ Found in Steam"
USABLE = "✓ This is the right version"
NOT_FOUND = ("The game wasn't found. In Steam, right-click FINAL FANTASY VII, choose Manage > Browse local files, "
             "then choose that folder here.")
NOT_CHOSEN = "Choose the folder of the game. Steam has it in {path}."
NOT_USABLE = "Steam has the game in {path}, but it can't be used. {why}"
# for Steam's own folder, in place of check.NOT_HERE, which would send the player to the folder they have already
INCOMPLETE = ("Steam's copy in {path} isn't complete. In Steam, open the game's Properties > Installed Files, choose "
              "\"Verify integrity of game files\", then come back here.")
NO_CARD = "Choose the SD card."
CARD_GONE = "The SD card isn't in this computer, or it has another name now."
OWN_FOLDER = "Choose the SD card, not the builder's own folder."
ODD_CARD = "This doesn't look like a Switch's SD card, but you can use it."
BAD_ADDRESS = "Type the address the FTP app on your console shows, such as 192.0.2.20:5000."
CARD_FOLDERS = ("switch", "atmosphere")   # a Switch's SD card holds one of them
GB, MB = 10 ** 9, 10 ** 6   # as the systems and the cards' makers count
log = logging.getLogger("ff7nx.window")


@dataclass
class Field:
    ok: bool
    text: str = ""   # what is said beside the field; "" says nothing


@dataclass
class Answers:
    ff7: str = ""
    console: str = ""   # "" until chosen: the wrong one costs a whole build
    target: str = "sd"
    sd: str = ""
    ftp: str = ""
    languages: tuple = ("en",)


def typed_path(s) -> str:
    """The folder a field holds: one that is there is taken as it is (a dialog's), else settings.clean_path's rules."""
    s = s.replace("\0", "")   # no path holds one, and the system calls raise on it
    if os.path.isdir(s):
        return settings.drive_root(s) if sys.platform == "win32" else s
    return settings.clean_path(s, sys.platform, os.path.expanduser("~"))


def first_answers(saved: dict, copies: list) -> Answers:
    """The page as it opens: last time's answers (settings.load), else Steam's first usable copy and no console. A
    game that is no longer where it was (Steam moved it) gives way to Steam's copy."""
    found = next((c.path for c in copies if c.install), "")
    ff7 = saved.get("ff7", "")
    if not ff7 or (found and not os.path.isdir(ff7)):
        ff7 = found
    languages = saved.get("languages", "").split(",")
    return Answers(ff7=ff7, console=saved.get("console", ""), target=saved.get("target", "sd"), sd=saved.get("sd", ""),
                   ftp=saved.get("ftp", ""), languages=tuple(dict.fromkeys(["en", *filter(None, languages)])))


def _same_folder(a, b):
    try:
        return os.path.samefile(a, b)
    except OSError:
        return False


def check_game(path: str, copies: list) -> Field:
    """The game's field. It reads the whole exe: call it off the window's thread. What is too long to be said there,
    with the paths that a bug report needs, goes to the window's log."""
    path = typed_path(path)
    if not path:
        usable = next((c for c in copies if c.install), None)
        if usable:
            return Field(False, NOT_CHOSEN.replace("{path}", usable.path))
        # Steam's copies can't be used (the first one's reason names it), or there is none
        if copies and copies[0].short == check.NOT_HERE:
            return Field(False, INCOMPLETE.replace("{path}", copies[0].path))
        if copies and copies[0].short:   # an empty field doesn't show which folder it is about
            return Field(False, NOT_USABLE.replace("{path}", copies[0].path).replace("{why}", copies[0].short))
        return Field(False, copies[0].reason if copies else NOT_FOUND)
    try:
        check.check_install(path)
    except check.InputError as e:
        log.info("the game can't be used: %s", e)
        steams = next((c.path for c in copies if _same_folder(path, c.path)), "")
        if steams and e.short == check.NOT_HERE:
            return Field(False, INCOMPLETE.replace("{path}", steams))
        return Field(False, e.short or str(e))
    except OSError as e:
        return Field(False, f"{path} could not be read ({e.strerror or e}).")
    except ValueError:   # a name that is no text (half a character, which last.json can hold)
        return Field(False, f"{path.encode(errors='replace').decode()} could not be read.")
    found = any(c.install and _same_folder(path, c.path) for c in copies)
    return Field(True, FOUND if found else USABLE)


def check_target(a: Answers, out: str) -> Field:
    """The field of the chosen target: the SD card's folder, or the address (its form only: nothing is connected)."""
    if a.target == "ftp":
        return Field(True) if settings.clean_address(a.ftp) else Field(False, BAD_ADDRESS)
    path = typed_path(a.sd)
    if not path:
        return Field(False, NO_CARD)
    if not os.path.isdir(path):
        return Field(False, CARD_GONE)
    try:
        if sdcopy.inside(path, out):
            return Field(False, OWN_FOLDER)
    except OSError:   # pulled out just now
        return Field(False, CARD_GONE)
    try:
        names = {n.casefold() for n in os.listdir(path)}
    except OSError:   # a card the system won't let us list: the copy says why
        return Field(True)
    return Field(True, "" if names.intersection(CARD_FOLDERS) else ODD_CARD)


_size = os.path.getsize


def _device(path):
    """The drive path is on, or will be on: that of its nearest folder that exists."""
    path = os.path.abspath(path)
    while not os.path.exists(path) and os.path.dirname(path) != path:
        path = os.path.dirname(path)
    return os.stat(path).st_dev


def _data_size(data, languages):
    """The bytes of the game's data as stage.stage_sd stages it: without the languages not chosen."""
    if not os.path.isdir(data):   # os.walk would count nothing, and say nothing
        raise FileNotFoundError(data)
    skip = {f"lang-{x}" for x in stage.ALL_LANGS if x != "en" and x not in languages}
    return sum(_size(path) for path, _ in stage.tree_files(data, skip))


def _short(where, need, free):
    # what is free is cut, not rounded: it never reads as enough
    return (f"About {math.ceil(need / GB)} GB is needed on {where}, {math.floor(free / (GB // 10)) / 10:.1f} GB is "
            "free.")


def check_space(a: Answers, install, out: str, usage=shutil.disk_usage) -> str:
    """"" or where there is too little room: on this computer, on the SD card, or both. install: check.Install of the
    game. A measurement that fails says nothing. usage: shutil.disk_usage (tests give their own)."""
    out = os.path.abspath(out)
    # the console's work folder is beside its out (settings.folders)
    work = settings.folders(os.path.dirname(out), a.console or consoles.DEFAULT)[1]
    said = []
    with contextlib.suppress(OSError):
        game = _data_size(install.data, a.languages)
        need = GB if os.path.isdir(os.path.join(work, "lift")) else 2 * GB
        # on another drive the data is copied into out, not linked; once it is there, a rebuild copies no second one
        staged = check.find_path(os.path.join(out, "sd"), [*stage.GAME_DIR.split("/"), "data"], True)
        if not staged and _device(install.data) != _device(out):
            need += game
        parent = out
        while not os.path.isdir(parent) and os.path.dirname(parent) != parent:
            parent = os.path.dirname(parent)
        free = usage(parent).free
        if free < need:
            said.append(_short("this computer", need, free))
        card = typed_path(a.sd) if a.target == "sd" else ""
        if card and os.path.isdir(card):
            has_game = check.find_path(card, stage.GAME_DIR.split("/"), True)
            need = 200 * MB + (0 if has_game else game)
            free = usage(card).free
            if free < need:
                said.append(_short("the SD card", need, free))
    return " ".join(said)


def ready(a: Answers, game: Field, target: Field) -> bool:
    """Whether Build may be pressed; game and target: check_game's and check_target's fields for these answers."""
    return game.ok and target.ok and a.console in consoles.KEYS and "en" in a.languages


def argv(a: Answers, out: str, work: str, send_only: bool = False) -> list:
    """The builder's command line for answers that are ready(); send_only: only the copy or the transfer again."""
    if a.target == "sd":
        to = ["--sd", typed_path(a.sd)]
    else:
        to = ["--ftp", settings.clean_address(a.ftp)]
    if send_only:
        return ["--push-only", "--console", a.console, "--out", out, *to, events.OPTION]
    return ["--console", a.console, "--ff7", typed_path(a.ff7), "--out", out, "--work", work,
            "--languages", ",".join(a.languages), *to, events.OPTION]
