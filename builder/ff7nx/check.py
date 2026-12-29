"""The builder's first input check, the whole of it: the player's FF7 folder (the game's exe, its data and the pad
configuration beside them). Only the Steam 1.02 exe is accepted (ruling M4a-R9); the search follows the launcher's
GameInstall.importGame (Steam's places, then a recursive search)."""
import hashlib
import os
from dataclasses import dataclass

STEAM_102_SHA1 = "ac306ae92615af75ff36bba6347c67ca1284151d"
TEXT_MODE_SHA1 = "31fe8ea66cc70fe01b75b07cce0060bfd0d6347b"   # the exe after an FTP text-mode copy
SHA1_2013_PREFIX = "1c9a6f4b6f55"                              # the 2013 Edition's exe
REQUIRED = ("field/char.lgp", "field/flevel.lgp", "battle/battle.lgp", "battle/magic.lgp", "menu/menu_us.lgp",
            "minigame/chocobo.lgp", "minigame/condor.lgp", "wm/world_us.lgp", "cd/moviecam.lgp",
            "sound/audio.fmt", "sound/audio.dat")

STEAM_EXE = (("ff7", "resources", "ff7_1.02", "ff7_en"), ("resources", "ff7_1.02", "ff7_en"))
STEAM_DATA = (("ff7", "workingdir", "data"), ("workingdir", "data"))
EXE_NAMES = ("ff7_en", "ff7_en.exe")
LAUNCHER = "ff7_launcher.exe"
# folders the search skips: the game's own data (searched as a whole) and big unrelated ones
SKIP = frozenset(("data", "movies", "music", "music_ogg", "shaders", "mods", "direct", "textures", "voice", "sfx",
                  "ambient", "redist", "__support", "_commonredist", "lang-en", "lang-fr", "lang-de", "lang-es",
                  "lang-ja"))
MAX_DEPTH = 5


# short texts, for the window: said beside the field that shows the folder
NOT_HERE = ("The game isn't in this folder. In Steam, right-click FINAL FANTASY VII, choose Manage > Browse local "
            "files, then choose that folder here.")
UNREADABLE = "The game's file ff7_en can't be read ({why}). Check its permissions, and that its drive is connected."
DAMAGED = "The game's file ff7_en was damaged while it was copied. Copy the game again."
OLD_EDITION = "This is the 2013 edition, the older Steam version. The builder needs the current Steam release."
OTHER_RELEASE = "This isn't the current Steam release of the game. Other releases, such as GOG's, don't work yet."
FILES_MISSING = ("Some of the game's files are missing. In Steam, open the game's Properties > Installed Files, choose "
                 "\"Verify integrity of game files\", then come back here.")
NO_PAD = ("The game's file ff7input.cfg is missing. In Steam, open the game's Properties > Installed Files, choose "
          "\"Verify integrity of game files\", then start the game once and come back here.")


class InputError(Exception):
    """The player's FF7 folder cannot be used; the message says why and what to do, with the paths. short: the same for
    a player who sees the folder beside it, or ""."""

    def __init__(self, message, short=""):
        super().__init__(message)
        self.short = short


@dataclass
class Install:
    root: str
    exe: str
    data: str
    sha1: str
    layout: str   # "steam": both found in Steam's places; "search": found by the recursive search

    @property
    def cfg(self) -> str:
        """The pad configuration, ff7input.cfg, beside the data folder."""
        return os.path.join(os.path.dirname(self.data), "ff7input.cfg")


def _child(d, name):
    """d/name, matching the name ignoring case; None when absent."""
    p = os.path.join(d, name)
    if os.path.exists(p):
        return p
    try:
        for n in os.listdir(d):
            if n.lower() == name.lower():
                return os.path.join(d, n)
    except OSError:
        pass
    return None


def find_path(root, parts, want_dir):
    """root/parts, each name matched ignoring case; None when absent, or not of the kind asked for."""
    p = root
    for part in parts:
        p = _child(p, part)
        if p is None:
            return None
    return p if (os.path.isdir(p) if want_dir else os.path.isfile(p)) else None


def _sha1(path):
    h = hashlib.sha1()
    with open(path, "rb") as f:
        for b in iter(lambda: f.read(1 << 20), b""):
            h.update(b)
    return h.hexdigest()


def _scan(d, depth, exes, datas, launchers):
    if depth > MAX_DEPTH:
        return
    try:
        names = sorted(os.listdir(d))
    except OSError:
        return
    for n in names:
        p = os.path.join(d, n)
        low = n.lower()
        if os.path.isdir(p):
            if low == "data":
                subs = {s.lower() for s in os.listdir(p)} if os.access(p, os.R_OK) else set()
                if "field" in subs and "menu" in subs:
                    datas.append(p)
            elif low not in SKIP:
                _scan(p, depth + 1, exes, datas, launchers)
        elif low in EXE_NAMES:
            exes.append(p)
        elif low == LAUNCHER:
            launchers.append(p)


def _missing(data):
    out = []
    for rel in REQUIRED:
        p = find_path(data, rel.split("/"), False)
        if p is None or os.path.getsize(p) == 0:
            out.append(rel)
    return out


def check_install(root: str) -> Install:
    root = os.path.abspath(root)
    exes, datas, launchers = [], [], []
    steam_exes = [p for p in (find_path(root, a, False) for a in STEAM_EXE) if p]
    steam_datas = [p for p in (find_path(root, a, True) for a in STEAM_DATA) if p]
    exes += steam_exes
    datas += steam_datas
    _scan(root, 0, exes, datas, launchers)
    seen, uniq = set(), []
    for p in exes:
        k = os.path.realpath(p)
        if k not in seen:
            seen.add(k)
            uniq.append(p)
    if not uniq:
        raise InputError(f"No ff7_en game file was found under {root}. The builder needs FINAL FANTASY VII as sold "
                         "on Steam today (ff7/resources/ff7_1.02/ff7_en).", NOT_HERE)
    found, text_mode, is_2013, other = None, None, bool(launchers) or bool(_child(root, LAUNCHER)), None
    for p in uniq:
        try:
            sha = _sha1(p)
        except OSError as e:
            raise InputError(f"{p} could not be read ({e.strerror}). Make it readable (check its permissions, and "
                             "that its drive is connected), then run the builder again.",
                             UNREADABLE.replace("{why}", e.strerror or str(e))) from None
        if sha == STEAM_102_SHA1:
            found = (p, sha)
            break
        if sha == TEXT_MODE_SHA1 and text_mode is None:
            text_mode = p
        if sha.startswith(SHA1_2013_PREFIX):
            is_2013 = True
        if other is None:
            other = (p, sha)
    if found is None:
        if text_mode:
            raise InputError(f"{text_mode} is the right file, but it was damaged while being copied (sent as text). "
                             "Copy it again.", DAMAGED)
        if is_2013:
            raise InputError(f"{root} is FINAL FANTASY VII - 2013 Edition, the older Steam version. The builder "
                             "needs the current Steam release.", OLD_EDITION)
        raise InputError(f"{other[0]} (SHA-1 {other[1]}) is not the Steam 1.02 release this builder is made for. "
                         "Other releases, such as GOG's, are not supported yet: no hash for them is known. If this "
                         "is a GOG copy, please report its SHA-1.", OTHER_RELEASE)
    if not datas:
        raise InputError(f"The game's data folder (with field/ and menu/) was not found under {root}.",
                         FILES_MISSING)
    data = datas[0]
    missing = _missing(data)
    if missing:
        raise InputError(f"The game's data folder {data} is incomplete. Missing: {', '.join(missing)}.",
                         FILES_MISSING)
    layout = "steam" if found[0] in steam_exes and data in steam_datas else "search"
    install = Install(root=root, exe=found[0], data=data, sha1=found[1], layout=layout)
    if not os.path.isfile(install.cfg):
        raise InputError(f"The pad configuration {install.cfg} was not found beside the game's data folder. "
                         "Is this the FINAL FANTASY VII (Steam) folder?", NO_PAD)
    return install
