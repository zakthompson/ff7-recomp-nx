# -*- mode: python -*-
# PyInstaller spec of the frozen builder, ff7nx-builder (onedir): the player's PC needs no Python.
#
# Pinned (Task 12; .github/workflows/release.yml installs these exact versions):
#   PyInstaller 6.22.3, pyinstaller-hooks-contrib 2026.11, on CPython 3.12 (the release: actions/setup-python
#   3.12 on each runner; the builder needs nothing newer, and Task 12's trial ran on 3.14.5)
#   capstone==5.0.7, pefile==2024.8.26 (the lift's packages: the versions the reference lift ran with)
#
#   python -m pip install pyinstaller==6.22.3 pyinstaller-hooks-contrib==2026.11 capstone==5.0.7 pefile==2024.8.26
#   pyinstaller --noconfirm --distpath DIST --workpath WORK builder/ff7nx-builder.spec
#
# The release builds with a relocatable CPython: actions/setup-python 3.12 (python.org's build on macOS and Windows),
# or locally python.org's installer or uv's managed CPython. A Python built against Homebrew (asdf, pyenv, brew) links
# Homebrew's dylibs (libintl, built with a recent macOS as minos): the Task 12 trial package, made with asdf's 3.14.5,
# runs only on macOS 26 or later; its libpython also holds the build machine's paths, which
# tools/release/make_package.py refuses. release.yml lists the bundle's and LLVM's minos (otool -l) and fails on one
# newer than 14.0 (README.md: macOS 14 or later) or unreadable.
#
# DIST/ff7nx-builder/ is the package: the ff7nx-builder executable and _internal/. The release puts llvm/ (the bundled
# LLVM, tools/nx/fetch_llvm.py --dest DIST/ff7nx-builder/llvm) and kit/ (the engine kit zip) beside the executable;
# `ff7nx-builder --self-test` then checks the whole.
#
# The kit's lift scripts run inside the app (ff7nx-builder --run-script, builder/ff7nx/frozen.py), so the app carries
# what they import: capstone (with its native library), pefile, and the whole standard library but its GUI, test
# and packaging parts (a newer kit's lifter may import a module this builder never does). readline and curses are left
# out too: no lifter needs a terminal UI, and they would bundle GNU readline (GPL) and ncurses; so are dbm, crypt, nis
# and spwd (libgdbm, GPL-3, on Linux).
#
# The app runs in UTF-8 mode (the EXE's "X utf8=1" option): a frozen interpreter ignores PYTHONUTF8, and without
# it, on Windows, a --run-script child printing a path outside the ANSI code page raises UnicodeEncodeError, and the
# lift scripts' open() without an encoding reads and writes the ANSI code page.
import importlib.util
import os
import sys

from PyInstaller.utils.hooks import collect_all, collect_submodules

ROOT = os.path.dirname(os.path.abspath(SPECPATH))   # SPECPATH: builder/
BUILDER = os.path.join(ROOT, "builder")
SELFTEST = os.path.join(ROOT, "tests", "builder", "data", "nro")   # synthetic fixtures (no game bytes)
SELFTEST_FILES = ("tiny.elf", "tiny.icon.jpg", "tiny.nacp", "tiny.nro")   # = ff7nx.frozen.SELFTEST_FILES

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

a = Analysis(
    [os.path.join(BUILDER, "ff7nx_build.py")],
    pathex=[BUILDER],
    binaries=binaries,
    datas=datas,
    hiddenimports=hiddenimports,
    excludes=sorted(STDLIB_SKIP),
    noarchive=False,
)
pyz = PYZ(a.pure)
exe = EXE(
    pyz,
    a.scripts,
    [("X utf8=1", None, "OPTION")],   # UTF-8 mode: the frozen interpreter ignores PYTHONUTF8
    exclude_binaries=True,
    name="ff7nx-builder",
    console=True,
    debug=False,
    strip=False,
    upx=False,
)
coll = COLLECT(exe, a.binaries, a.datas, strip=False, upx=False, name="ff7nx-builder")
