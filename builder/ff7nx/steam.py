"""Finding the player's FINAL FANTASY VII through Steam, for the guided start (guided.py).

steam_roots() lists the Steam folders where Steam is usually installed on this platform (Windows: the registry's
SteamPath, then %ProgramFiles(x86)%\\Steam); find_copies() reads each one's steamapps/libraryfolders.vdf (parse_vdf,
a small KeyValues reader), and checks steamapps/common/FINAL FANTASY VII (check.check_install) in the libraries listing
FF7 (app 39140): a copy that can't be used is kept with the reason, and find_ff7() is the usable ones' folders. Nothing
here is required: a player whose game is elsewhere pastes its folder.
"""
import ntpath
import os
import posixpath
from dataclasses import dataclass

from . import check

FF7_APP_ID = "39140"
GAME_FOLDER = "FINAL FANTASY VII"           # steamapps/common/<installdir> (the app's manifest's installdir)
STEAM_KEY, STEAM_VALUE = r"Software\Valve\Steam", "SteamPath"   # HKEY_CURRENT_USER


def _winreg_read(key, value):
    """HKEY_CURRENT_USER\\<key>\\<value>, or None (no such value, or not Windows)."""
    try:
        import winreg
    except ImportError:
        return None
    try:
        with winreg.OpenKey(winreg.HKEY_CURRENT_USER, key) as k:
            v, _ = winreg.QueryValueEx(k, value)
    except OSError:
        return None
    return v if isinstance(v, str) and v.strip() else None


def _env(env, name):
    """env[name], ignoring the name's case (Windows' variables are; an injected Mapping may not be)."""
    if name in env:
        return env[name]
    low = name.lower()
    return next((v for k, v in env.items() if k.lower() == low), None)


def steam_roots(platform: str, env, home: str, registry=None) -> list:
    """The folders Steam is installed in on this platform, most likely first, each once. They may not exist.
    registry(key, value) reads HKEY_CURRENT_USER (default: winreg; tests inject it)."""
    if platform == "win32":
        read = _winreg_read if registry is None else registry
        roots = []
        reg = read(STEAM_KEY, STEAM_VALUE)
        if reg:
            roots.append(ntpath.normpath(reg.strip()))
        pf86 = _env(env, "ProgramFiles(x86)") or r"C:\Program Files (x86)"
        roots.append(ntpath.join(pf86, "Steam"))
        key = lambda p: ntpath.normcase(ntpath.normpath(p))   # noqa: E731
    elif platform == "darwin":
        roots = [posixpath.join(home, "Library", "Application Support", "Steam")]
        key = posixpath.normpath
    else:   # Linux (and the BSDs): the native client's two places, then Flatpak's
        roots = [posixpath.join(home, ".steam", "steam"), posixpath.join(home, ".local", "share", "Steam")]
        xdg = _env(env, "XDG_DATA_HOME")
        if xdg and posixpath.isabs(xdg):
            roots.append(posixpath.join(xdg, "Steam"))
        roots.append(posixpath.join(home, ".var", "app", "com.valvesoftware.Steam", ".local", "share", "Steam"))
        key = posixpath.normpath
    seen, out = set(), []
    for r in roots:
        if key(r) not in seen:
            seen.add(key(r))
            out.append(r)
    return out


# ---- KeyValues (.vdf) -------------------------------------------------------------------------------------------
_ESCAPES = {"n": "\n", "t": "\t", "\\": "\\", '"': '"'}


def _tokens(text):
    i, n = 0, len(text)
    while i < n:
        c = text[i]
        if c.isspace():
            i += 1
        elif text.startswith("//", i):
            while i < n and text[i] != "\n":
                i += 1
        elif c in "{}":
            yield c
            i += 1
        elif c == '"':
            i += 1
            buf = []
            while i < n and text[i] != '"':
                if text[i] == "\\" and i + 1 < n:
                    buf.append(_ESCAPES.get(text[i + 1], "\\" + text[i + 1]))
                    i += 2
                else:
                    buf.append(text[i])
                    i += 1
            i += 1
            yield ("s", "".join(buf))
        elif c == "[":   # a platform conditional ([$WIN32]): ignored
            while i < n and text[i] != "]":
                i += 1
            i += 1
        else:            # an unquoted token
            j = i
            while j < n and not text[j].isspace() and text[j] not in '{}"':
                j += 1
            yield ("s", text[i:j])
            i = j


def parse_vdf(text: str) -> dict:
    """Valve's KeyValues text: {key: str or dict}. A later duplicate key wins. Malformed input is read as far as it
    makes sense (Steam writes these files; the builder only reads them)."""
    root = {}
    stack = [root]
    key = None
    for t in _tokens(text):
        if t == "{":
            child = {}
            if key is not None:
                stack[-1][key] = child
            stack.append(child)
            key = None
        elif t == "}":
            if len(stack) > 1:
                stack.pop()
            key = None
        elif key is None:
            key = t[1]
        else:
            stack[-1][key] = t[1]
            key = None
    return root


def _get(d, name):
    """d[name], ignoring the key's case (old clients wrote "LibraryFolders")."""
    if not isinstance(d, dict):
        return None
    low = name.lower()
    return next((v for k, v in d.items() if k.lower() == low), None)


def _same(a, b):
    return os.path.normcase(os.path.normpath(a)) == os.path.normcase(os.path.normpath(b))


def libraries(parsed: dict, root: str) -> list:
    """[(library folder, {app ids} or None)] from a parsed libraryfolders.vdf, the Steam folder itself first. The
    current form lists each library's apps; the old form ("1" "D:\\\\SteamLibrary") lists none (None), and leaves
    the Steam folder (a library all the same) out."""
    lf = _get(parsed, "libraryfolders")
    out = []
    if isinstance(lf, dict):
        for k, v in lf.items():
            if not k.isdigit():   # TimeNextStatsReport, ContentStatsID
                continue
            if isinstance(v, dict):
                path = _get(v, "path")
                apps = _get(v, "apps")
                if path:
                    out.append((path, set(apps) if isinstance(apps, dict) else set()))
            elif v:
                out.append((v, None))
    if not any(_same(p, root) for p, _ in out):
        out.insert(0, (root, None))
    return out


def _read(path):
    try:
        with open(path, encoding="utf-8", errors="replace") as f:
            return f.read()
    except OSError:
        return None


@dataclass
class Copy:
    """A FF7 folder Steam has: install when it can be used, else None and the reason why not. short: that
    reason without the path (check.InputError's), or ""."""
    path: str
    install: check.Install | None
    reason: str
    short: str = ""


def find_copies(roots: list) -> list:
    """The FF7 folders in these Steam folders' libraries, each once: the usable ones first."""
    copies, seen = [], set()
    for root in roots:
        steamapps = check._child(root, "steamapps") if os.path.isdir(root) else None
        if not steamapps:
            continue
        vdf = check._child(steamapps, "libraryfolders.vdf")
        text = _read(vdf) if vdf else None
        for lib, apps in libraries(parse_vdf(text) if text else {}, root):
            lib_apps = check._child(lib, "steamapps") if os.path.isdir(lib) else None
            if not lib_apps:
                continue
            if apps is None:   # no apps listed: the app's manifest in this library says it is installed here
                if not check._child(lib_apps, f"appmanifest_{FF7_APP_ID}.acf"):
                    continue
            elif FF7_APP_ID not in apps:
                continue
            common = check._child(lib_apps, "common")
            game = check._child(common, GAME_FOLDER) if common else None
            if not game or not os.path.isdir(game):
                continue
            k = os.path.normcase(os.path.realpath(game))
            if k in seen:
                continue
            seen.add(k)
            try:
                copies.append(Copy(game, check.check_install(game), ""))
            except check.InputError as e:
                copies.append(Copy(game, None, str(e), e.short))
            except OSError as e:
                copies.append(Copy(game, None, f"{game} could not be read ({e.strerror or e})."))
    return sorted(copies, key=lambda c: c.install is None)   # stable: Steam's order within each


def find_ff7(roots: list) -> list:
    """The folders of find_copies' usable copies."""
    return [c.path for c in find_copies(roots) if c.install]
