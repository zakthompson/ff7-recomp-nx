# -*- mode: python -*-
# PyInstaller spec of the packages' two programs: the window (ff7-recomp-nx, builder/ff7nx_window.py) and the
# command-line builder it starts (ff7nx-builder, builder/ff7nx_build.py). The player's PC needs no Python and no Qt.
#
# Pinned in tools/release/requirements-release.in and .txt (.github/workflows/release.yml installs those, with hashes):
#   PyInstaller 6.22.3, pyinstaller-hooks-contrib 2026.11, on CPython 3.12 (the release: actions/setup-python 3.12)
#   capstone==5.0.7, pefile==2024.8.26 (the lift's packages: the versions the reference lift ran with)
#   PySide6-Essentials==6.8.3, shiboken6==6.8.3 (the window), certifi==2026.11.20 (its update check)
#
#   python -m pip install --require-hashes --only-binary=:all: -r tools/release/requirements-release.txt
#   pyinstaller --noconfirm --distpath DIST --workpath WORK builder/ff7nx-builder.spec
#
# It writes, for tools/release/make_package.py, which adds LLVM (tools/nx/fetch_llvm.py), the engine kits and the texts:
#   macOS            DIST/ff7-recomp-nx.app: both programs in Contents/MacOS, what they load in Contents/Frameworks and
#                    Contents/Resources
#   Windows, Linux   DIST/ff7-recomp-nx/: the window's program and files/ (Python, Qt), and DIST/ff7nx-builder/ with
#                    only the builder's program, which make_package.py puts into files/: it finds everything beside itself
# Both programs load the same copy of Python, so the package holds one. `ff7nx-builder --self-test` and
# `ff7-recomp-nx --self-test FILE` then check the finished package.
#
# The release builds with a relocatable CPython: actions/setup-python 3.12 (python.org's build on macOS and Windows),
# or locally python.org's installer or uv's managed CPython. A Python built against Homebrew (asdf, pyenv, brew) links
# Homebrew's dylibs (libintl, built with a recent macOS as minos): the first trial package, made with asdf's 3.14.5,
# runs only on macOS 26 or later; its libpython also holds the build machine's paths, which
# tools/release/make_package.py refuses. release.yml lists the bundle's and LLVM's minos (otool -l) and fails on one
# newer than 14.0 (README.md: macOS 14 or later) or unreadable.
#
# The kit's lift scripts run inside the builder (ff7nx-builder --run-script, builder/ff7nx/frozen.py), so it carries
# what they import: capstone (with its native library), pefile, and the whole standard library but its GUI, test
# and packaging parts (a newer kit's lifter may import a module this builder never does). readline and curses are left
# out too: no lifter needs a terminal UI, and they would bundle GNU readline (GPL) and ncurses; so are dbm, crypt, nis
# and spwd (libgdbm, GPL-3, on Linux). It carries no Qt.
#
# Of Qt only what the window needs is packed: tools/release/qt_parts.py says what, and why.
#
# Both run in UTF-8 mode (the EXE's "X utf8=1" option): a frozen interpreter ignores PYTHONUTF8, and without
# it, on Windows, a --run-script child printing a path outside the ANSI code page raises UnicodeEncodeError, and the
# lift scripts' open() without an encoding reads and writes the ANSI code page.
#
# The icons (builder/icon/) are drawn from docs/images/icon.svg by tools/release/make_icons.py.
import importlib.util
import os
import re
import sys

from PyInstaller.utils.hooks import collect_all, collect_submodules

ROOT = os.path.dirname(os.path.abspath(SPECPATH))   # SPECPATH: builder/
BUILDER = os.path.join(ROOT, "builder")
SELFTEST = os.path.join(ROOT, "tests", "builder", "data", "nro")   # synthetic fixtures (no game bytes)
SELFTEST_FILES = ("tiny.elf", "tiny.icon.jpg", "tiny.nacp", "tiny.nro")   # = ff7nx.frozen.SELFTEST_FILES
MAC = sys.platform == "darwin"
NAME = "ff7-recomp-nx"
ICON = os.path.join(BUILDER, "icon", NAME)

sys.path[:0] = [BUILDER, os.path.join(ROOT, "tools", "release")]
import qt_parts
from ff7nx.version import BUILDER_VERSION

STDLIB_SKIP = {"tkinter", "_tkinter", "turtle", "turtledemo", "idlelib", "test", "ensurepip", "venv", "lib2to3",
               "pydoc_data", "readline", "curses", "_curses", "_curses_panel", "antigravity", "this", "__phello__",
               "__hello__",
               # the Unix database and account modules: no lifter needs them, and on Linux they bundle libgdbm
               # (GPL-3), libcrypt and libnsl
               "dbm", "_dbm", "_gdbm", "crypt", "_crypt", "nis", "spwd"}


def _stdlib():
    names = []
    for m in sorted(sys.stdlib_module_names):
        if m in STDLIB_SKIP or m.startswith("_test") or m.startswith("_xxtest") or "test" in m.split("_"):
            continue
        try:
            spec = importlib.util.find_spec(m)
        except (ImportError, ValueError):
            spec = None
        if spec is None:   # another platform's module (winreg, msvcrt, ...)
            continue
        if spec.submodule_search_locations:
            names += collect_submodules(m, filter=lambda n: not any(p in ("test", "tests", "idle_test", "__main__")
                                                                    for p in n.split(".")))
        else:
            names.append(m)
    return names


datas, binaries, hiddenimports = collect_all("capstone")   # its libcapstone too
# pefile is a module (with peutils) and its ordinal tables the ordlookup package
hiddenimports += ["pefile", "peutils"] + collect_submodules("ordlookup") + _stdlib()
datas += [(os.path.join(SELFTEST, n), os.path.join("ff7nx", "selftest")) for n in SELFTEST_FILES]

OPTIONS = [("X utf8=1", None, "OPTION")]   # UTF-8 mode: the frozen interpreter ignores PYTHONUTF8


def program(a, name, console, contents_directory):
    return EXE(PYZ(a.pure), a.scripts, OPTIONS, exclude_binaries=True, name=name, console=console,
               contents_directory=contents_directory, icon=ICON + (".icns" if MAC else ".ico"), debug=False,
               strip=False, upx=False)


a = Analysis(
    [os.path.join(BUILDER, "ff7nx_build.py")],
    pathex=[BUILDER],
    binaries=binaries,
    datas=datas,
    hiddenimports=hiddenimports,
    excludes=sorted(STDLIB_SKIP) + ["PySide6", "shiboken6"],
    noarchive=False,
)
w = Analysis(
    [os.path.join(BUILDER, "ff7nx_window.py")],
    pathex=[BUILDER],
    datas=[(ICON + ".png", "icon")],
    hiddenimports=["certifi"],   # updates.py does without it where it is missing: here it must not be
    excludes=sorted(STDLIB_SKIP) + ["PySide6.QtNetwork", "PySide6.QtSvg", "PySide6.QtQml", "PySide6.QtQuick",
                                    "PySide6.QtOpenGL"],
    noarchive=False,
)
qt = [e for e in w.binaries + w.datas if qt_parts.packed(e[0], sys.platform)]
files = [a.binaries, a.datas, qt]
if MAC:
    app = COLLECT(program(w, NAME, False, "files"), program(a, "ff7nx-builder", True, "files"), *files, strip=False,
                  upx=False, name=NAME)
    BUNDLE(
        app,
        name=NAME + ".app",
        icon=ICON + ".icns",
        bundle_identifier="io.github.zakthompson.ff7-recomp-nx",
        version=BUILDER_VERSION,
        info_plist={
            # Apple wants numbers alone here; the whole version (0.3.0-rc1) is CFBundleShortVersionString
            "CFBundleVersion": re.match(r"[0-9.]*[0-9]|", BUILDER_VERSION)[0] or "0",
            "LSBackgroundOnly": False,   # PyInstaller says True, because one of the two is a console program
            "LSMinimumSystemVersion": "14.0",
            "NSHighResolutionCapable": True,
            # macOS shows these when it asks whether the app may
            "NSRemovableVolumesUsageDescription": "To copy the game to your SD card.",
            "NSLocalNetworkUsageDescription": "To send the game to your console over Wi-Fi.",
        },
    )
else:
    COLLECT(program(w, NAME, False, "files"), *files, strip=False, upx=False, name=NAME)
    COLLECT(program(a, "ff7nx-builder", True, "."), strip=False, upx=False, name="ff7nx-builder")
