# -*- mode: python -*-
# PyInstaller spec of the frozen builder, ff7nx-builder (onedir): the player's PC needs no Python.
#
# Pinned (Task 12; the release CI installs these exact versions):
#   PyInstaller 6.22.3, pyinstaller-hooks-contrib 2026.11, on CPython 3.14.5
#   capstone==5.0.7, pefile==2024.8.26 (the lift's packages: the versions the reference lift ran with)
#
#   python -m pip install pyinstaller==6.22.3 pyinstaller-hooks-contrib==2026.11 capstone==5.0.7 pefile==2024.8.26
#   pyinstaller --noconfirm --distpath DIST --workpath WORK builder/ff7nx-builder.spec
#
# DIST/ff7nx-builder/ is the package: the ff7nx-builder executable and _internal/. The release puts llvm/ (the bundled
# LLVM, tools/nx/fetch_llvm.py --dest DIST/ff7nx-builder/llvm) and kit/ (the engine kit zip) beside the executable;
# `ff7nx-builder --self-test` then checks the whole.
#
# The kit's lift scripts run inside the app (ff7nx-builder --run-script, builder/ff7nx/frozen.py), so the app carries
# what they import: capstone (with its native library), pefile, and the whole standard library but its GUI, test
# and packaging parts (a newer kit's lifter may import a module this builder never does).
import importlib.util
import os
import sys

from PyInstaller.utils.hooks import collect_all, collect_submodules

ROOT = os.path.dirname(os.path.abspath(SPECPATH))   # SPECPATH: builder/
BUILDER = os.path.join(ROOT, "builder")
SELFTEST = os.path.join(ROOT, "tests", "builder", "data", "nro")   # synthetic fixtures (no game bytes)
SELFTEST_FILES = ("tiny.elf", "tiny.icon.jpg", "tiny.nacp", "tiny.nro")   # = ff7nx.frozen.SELFTEST_FILES

STDLIB_SKIP = {"tkinter", "turtle", "turtledemo", "idlelib", "test", "ensurepip", "venv", "lib2to3", "pydoc_data",
               "antigravity", "this", "__phello__", "__hello__"}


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
    excludes=sorted(STDLIB_SKIP - {"this", "antigravity"}),
    noarchive=False,
)
pyz = PYZ(a.pure)
exe = EXE(
    pyz,
    a.scripts,
    [],
    exclude_binaries=True,
    name="ff7nx-builder",
    console=True,
    debug=False,
    strip=False,
    upx=False,
)
coll = COLLECT(exe, a.binaries, a.datas, strip=False, upx=False, name="ff7nx-builder")
