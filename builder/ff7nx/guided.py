"""The guided start: the builder run with no arguments from a terminal (a player double-clicking the app) asks its
questions in plain words and returns the command line they make, for ff7nx_build.main.

It asks for the FINAL FANTASY VII folder (the ones steam.py found, numbered, or a pasted folder), where the files
go (1: a folder such as the SD card's root: --sd; 2: the console's FTP server: --ftp) and the game languages
(default en). --out and --work are under data_dir() (the app's own folder in the player's data), and the answers are
kept in <data_dir>/last.json: the next run first offers "Use the same settings as last time?".
Everything said here is for players: no repo paths, scripts or developer tools.
"""
import json
import ntpath
import os
import posixpath
import re

from . import check, ftp, sdcopy, stage, steam

APP = "ff7-recomp-nx"
LAST = "last.json"
FTP_EXAMPLE = "<console-ip>:5000"
DEFAULT_LANGUAGES = "en"
LANGUAGE_NAMES = {"en": "English", "fr": "French", "de": "German", "es": "Spanish", "ja": "Japanese"}


def _pm(platform):
    return ntpath if platform == "win32" else posixpath


def data_dir(platform, env, home) -> str:
    """Where the guided start keeps its builds and answers: %LOCALAPPDATA%\\ff7-recomp-nx (Windows),
    ~/Library/Application Support/ff7-recomp-nx (macOS), $XDG_DATA_HOME or ~/.local/share, /ff7-recomp-nx (others)."""
    if platform == "win32":
        base = steam._env(env, "LOCALAPPDATA") or ntpath.join(home, "AppData", "Local")
        return ntpath.join(base, APP)
    if platform == "darwin":
        return posixpath.join(home, "Library", "Application Support", APP)
    xdg = steam._env(env, "XDG_DATA_HOME")
    base = xdg if xdg and posixpath.isabs(xdg) else posixpath.join(home, ".local", "share")
    return posixpath.join(base, APP)


def drive_root(s):
    """A bare Windows drive ("E:", which means that drive's current folder) as its root ("E:\\"); else s."""
    return s + "\\" if re.fullmatch(r"[A-Za-z]:", s) else s


def clean_path(s, platform, home):
    """A folder as typed or pasted: spaces around it, quotes ("..." or '...', and PowerShell's & '...') and, outside
    Windows, a Terminal drag and drop's backslash escapes and a leading ~ taken off. A bare drive (E:) is its root."""
    s = s.strip()
    if s.startswith("& "):
        s = s[2:].strip()
    if len(s) >= 2 and s[0] == s[-1] and s[0] in "\"'":
        s = s[1:-1].strip()
    if platform == "win32":
        return drive_root(s)
    if s == "~" or s.startswith("~/"):
        s = home + s[1:]
    if "\\" in s and not os.path.exists(s):
        s = re.sub(r"\\(.)", r"\1", s)
    return s


def _yes(ask, say, prompt):
    while True:
        a = ask(prompt).strip().lower()
        if a in ("", "y", "yes"):
            return True
        if a in ("n", "no"):
            return False
        say("Type y for yes or n for no.")


def _ask_ff7(ask, say, platform, env, home):
    found = steam.find_ff7(steam.steam_roots(platform, env, home))
    if found:
        say("Found your FINAL FANTASY VII (Steam):" if len(found) == 1 else
            "Found these FINAL FANTASY VII folders (Steam):")
        for i, f in enumerate(found, 1):
            say(f"  {i}: {f}")
        prompt = ("Press Enter to use it, or paste another FINAL FANTASY VII folder: " if len(found) == 1 else
                  "Type its number, or paste another FINAL FANTASY VII folder: ")
    else:
        say("FINAL FANTASY VII was not found in Steam's usual folders.")
        say("To find its folder: in Steam, right-click FINAL FANTASY VII, then Manage > Browse local files.")
        prompt = "Paste the FINAL FANTASY VII folder here: "
    while True:
        a = ask(prompt).strip()
        if found and a == "" and len(found) == 1:
            return found[0]
        if found and a.isdigit() and 1 <= int(a) <= len(found):
            return found[int(a) - 1]
        if not a:
            continue
        path = clean_path(a, platform, home)
        try:
            check.check_install(path)
            return path
        except check.InputError as e:
            say(str(e))
        except OSError as e:
            say(f"{path} could not be read ({e.strerror or e}).")
        say("Try again with the folder Steam opens for the game (it holds the ff7 folder).")


def _folder_example(platform):
    if platform == "win32":
        return "for an SD card, its drive, such as E:\\"
    if platform == "darwin":
        return "for an SD card, drag the card from Finder's sidebar into this window"   # its path, typed for you
    return "for an SD card, such as /media/<you>/<card name>"


def _ask_folder(ask, say, platform, home, out):
    while True:
        a = ask(f"The folder ({_folder_example(platform)}): ").strip()
        if not a:
            continue
        path = clean_path(a, platform, home)
        if not os.path.isdir(path):
            say(f"{path} is not there (is the SD card in?). Put the card in, then type its folder again.")
        elif sdcopy.inside(path, out):
            say(f"{path} is inside the builder's own folder. Choose the SD card's folder.")
        else:
            return path


def _ask_ftp(ask, say):
    say("On your Switch 2, start the FTP server app (such as ftpd): its screen shows the address to type here.")
    while True:
        a = ask(f"The console's FTP address, such as {FTP_EXAMPLE}: ").strip()
        a = re.sub(r"^ftp://", "", a, flags=re.I).rstrip("/")
        if not a:
            continue
        try:
            host, port = ftp.parse_target(a)
            return f"{host}:{port}"
        except ValueError:
            say(f"{a} is not an address with its port. Type it as the FTP app shows it, such as {FTP_EXAMPLE}.")


def _ask_target(ask, say, platform, home, out):
    say("Where should the game files go?")
    say("  1: a folder, such as your SD card's root (put the card in this computer first)")
    say("  2: straight to your Switch 2 over Wi-Fi (an FTP server app on the console)")
    while True:
        a = ask("Type 1 or 2: ").strip()
        if a == "1":
            return "sd", _ask_folder(ask, say, platform, home, out)
        if a == "2":
            return "ftp", _ask_ftp(ask, say)


def _languages(s):
    langs = [x.strip().lower() for x in s.split(",") if x.strip()]
    bad = [x for x in langs if x not in stage.ALL_LANGS]
    return (",".join(dict.fromkeys(langs)) if langs and not bad else None), bad


def _ask_languages(ask, say):
    names = ", ".join(f"{c} ({LANGUAGE_NAMES[c]})" for c in stage.DEFAULT_LANGS)
    say(f"Game languages: {names}.")
    while True:
        a = ask("Press Enter for English, or type the ones you want with commas (such as en,fr): ").strip()
        if not a:
            return DEFAULT_LANGUAGES
        langs, bad = _languages(a)
        if langs:
            return langs
        say(f"{', '.join(bad) or a} is not one of: {', '.join(stage.ALL_LANGS)}.")


def _load(path):
    try:
        with open(path, encoding="utf-8") as f:
            d = json.load(f)
    except (OSError, ValueError):
        return None
    if not isinstance(d, dict) or not isinstance(d.get("ff7"), str) or d.get("target") not in ("sd", "ftp"):
        return None
    if not isinstance(d.get(d["target"]), str) or not isinstance(d.get("languages"), str):
        return None
    if not _languages(d["languages"])[0]:
        return None
    if d["target"] == "ftp":
        try:
            ftp.parse_target(d["ftp"])
        except ValueError:
            return None
    return d


def _save(dd, answers):
    os.makedirs(dd, exist_ok=True)
    path = os.path.join(dd, LAST)
    tmp = path + ".tmp"
    with open(tmp, "w", encoding="utf-8") as f:
        json.dump(answers, f, indent=1)
    os.replace(tmp, path)


def _argv(answers, dd, pm):
    argv = ["--ff7", answers["ff7"], "--out", pm.join(dd, "out"), "--work", pm.join(dd, "work"),
            "--languages", answers["languages"]]
    return argv + (["--sd", answers["sd"]] if answers["target"] == "sd" else ["--ftp", answers["ftp"]])


def _describe(answers):
    to = answers["sd"] if answers["target"] == "sd" else f"the Switch 2 at {answers['ftp']} (FTP)"
    return [f"FINAL FANTASY VII: {answers['ff7']}", f"Files go to: {to}", f"Languages: {answers['languages']}"]


def _first_build_note(say, dd):
    say(f"The first build takes about 20 minutes and needs several GB of free space in {dd}. "
        "Later builds reuse that work and are much quicker.")


def run_guided(ask, say, platform, env, home) -> list:
    """Ask the questions (ask(prompt) -> the answer; say(text) shows a line) and return the argv for main. The answers
    are saved to <data_dir>/last.json; with one there, the first question is whether to use them again."""
    dd = data_dir(platform, env, home)
    pm = _pm(platform)
    out = pm.join(dd, "out")
    last = _load(os.path.join(dd, LAST))
    if last:
        say("Last time:")
        for line in _describe(last):
            say(f"  {line}")
        if _yes(ask, say, "Use the same settings as last time? (Enter: yes, n: no) "):
            changed = False
            try:   # the game may have moved since (Steam's "Move install folder"), or its drive be unplugged
                check.check_install(last["ff7"])
            except (check.InputError, OSError) as e:
                why = (e.strerror or str(e)) if isinstance(e, OSError) else str(e)
                say(f"The FINAL FANTASY VII folder from last time can't be used now: {why}")
                last["ff7"] = _ask_ff7(ask, say, platform, env, home)
                changed = True
            if last["target"] == "sd" and not os.path.isdir(last["sd"]):
                say(f"{last['sd']} is not there now (is the SD card in?). Put the card in, or choose another folder.")
                last["sd"] = _ask_folder(ask, say, platform, home, out)
                changed = True
            if changed:
                _save(dd, last)
            return _argv(last, dd, pm)
        say("")
    say("This makes the ff7-recomp-nx files for your Switch 2 from your own FINAL FANTASY VII (Steam).")
    say("")
    answers = {"ff7": _ask_ff7(ask, say, platform, env, home)}
    say("")
    target, where = _ask_target(ask, say, platform, home, out)
    answers.update(target=target, **{target: where})
    say("")
    answers["languages"] = _ask_languages(ask, say)
    say("")
    _first_build_note(say, dd)
    _save(dd, answers)
    return _argv(answers, dd, pm)


def closing(argv, code) -> str:
    """The guided start's last words, after main ran argv and returned code."""
    if code == 0:
        if "--sd" in argv:
            return ("All done. If that folder is your SD card, eject it safely, put it in your Switch 2 and start "
                    "ff7-recomp-nx from the homebrew menu.")
        return "All done. On your Switch 2, start ff7-recomp-nx from the homebrew menu."
    log = os.path.join(argv[argv.index("--out") + 1], "builder.log") if "--out" in argv else None
    if log and not os.path.isfile(log):   # refused before the build made its folder (the kit, the toolchain)
        log = None
    return ("The build stopped: the lines above say why. Fix that, then start the builder again: your answers are "
            "kept." + (f" The whole log is in {log}" if log else ""))
