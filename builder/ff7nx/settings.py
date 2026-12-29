"""What the builder keeps between runs, and how it reads what a player types: the data folder (the builds and the
answers), last.json and the clean-up of a typed folder or address. Plain Python with no Qt, for the window (form.py)
and the guided start (guided.py).

--out and --work are under data_dir() (the app's own folder in the player's data), one pair per console (rule D2):
folders(). last.json keeps the answers in 0.2.x's format, which 0.2.2's guided start still reads: "console", "ff7",
"target" ("sd" or "ftp"), "sd", "ftp" and "languages" (such as "en,fr").
"""
import json
import ntpath
import os
import posixpath
import re

from . import consoles, ftp, stage, steam

APP = "ff7-recomp-nx"
LAST = "last.json"
KEYS = ("console", "ff7", "target", "sd", "ftp", "languages")
TARGETS = ("sd", "ftp")
FTP_EXAMPLE = "<console-ip>:5000"


def data_dir(platform, env, home) -> str:
    """Where the builds and answers are kept: %LOCALAPPDATA%\\ff7-recomp-nx (Windows),
    ~/Library/Application Support/ff7-recomp-nx (macOS), $XDG_DATA_HOME or ~/.local/share, /ff7-recomp-nx (others)."""
    if platform == "win32":
        base = steam._env(env, "LOCALAPPDATA") or ntpath.join(home, "AppData", "Local")
        return ntpath.join(base, APP)
    if platform == "darwin":
        return posixpath.join(home, "Library", "Application Support", APP)
    xdg = steam._env(env, "XDG_DATA_HOME")
    base = xdg if xdg and posixpath.isabs(xdg) else posixpath.join(home, ".local", "share")
    return posixpath.join(base, APP)


def folders(dd, console, join=os.path.join):
    """The console's --out and --work under dd (D2): out, work for Switch 2; out-switch1, work-switch1 for Switch 1."""
    suffix = "" if console == "switch2" else f"-{console}"
    return join(dd, "out" + suffix), join(dd, "work" + suffix)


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


def clean_address(s):
    """A console's FTP address as typed ("ftp://" and a final slash allowed) as "HOST:PORT"; None when it is none."""
    if "\0" in s:   # no name holds one, and the system calls raise on it
        return None
    try:
        host, port = ftp.parse_target(re.sub(r"^ftp://", "", s.strip(), flags=re.I).rstrip("/"))
    except ValueError:
        return None
    return f"{host}:{port}"


def _text(v):
    return isinstance(v, str) and v != "" and "\0" not in v   # no path holds a NUL: the system calls refuse it


def load(dd) -> dict:
    """last.json's answers: every usable one, the others dropped without a word ({} for no file or a broken one). A
    file with a folder and a target but no console is 0.1.0's: Switch 2, the only console then."""
    try:
        with open(os.path.join(dd, LAST), encoding="utf-8") as f:
            d = json.load(f)
    except (OSError, ValueError, RecursionError):
        return {}
    if not isinstance(d, dict):
        return {}
    out = {k: d[k] for k in ("ff7", "sd") if _text(d.get(k))}
    if d.get("console") in consoles.KEYS:
        out["console"] = d["console"]
    if d.get("target") in TARGETS:
        out["target"] = d["target"]
    address = clean_address(d["ftp"]) if _text(d.get("ftp")) else None
    if address:
        out["ftp"] = address
    if isinstance(d.get("languages"), str):
        langs = [x.strip().lower() for x in d["languages"].split(",")]
        langs = ",".join(dict.fromkeys(x for x in langs if x in stage.ALL_LANGS))
        if langs:
            out["languages"] = langs
    if "console" not in d and "ff7" in out and out.get("target") in out:
        out["console"] = "switch2"
    return out


def save(dd, answers: dict):
    """Write last.json (atomically): those of KEYS that have a value; languages may be a sequence."""
    d = {k: answers[k] for k in KEYS if answers.get(k)}
    if "languages" in d and not isinstance(d["languages"], str):
        d["languages"] = ",".join(d["languages"])
    os.makedirs(dd, exist_ok=True)
    path = os.path.join(dd, LAST)
    tmp = path + ".tmp"
    with open(tmp, "w", encoding="utf-8") as f:
        json.dump(d, f, indent=1)
    os.replace(tmp, path)
