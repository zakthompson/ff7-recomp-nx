"""The builder as a frozen app (PyInstaller, builder/ff7nx-builder.spec; onedir): what differs from a source run.

A player's package holds two programs, the window (ff7-recomp-nx) and the command-line builder it starts
(ff7nx-builder), and one folder with what they use: llvm/ (the bundled LLVM) and kit/ (the engine kits:
kit-switch1-<VERSION>.zip and kit-switch2-<VERSION>.zip; the build's console picks one, default_kit), beside the
licences. That is files/ on Windows and Linux, with the builder in it and the window beside it, and Contents/Resources
of the .app on macOS, with both programs in Contents/MacOS. app_dir() is that folder for either program when frozen, the
repo when run from source. Nothing is written there: macOS may run a downloaded app from a read-only place.

The frozen builder has no Python to run the kit's lift scripts with, so it runs them itself: `ff7nx-builder --run-script
SCRIPT ARGS...` (run_script; hidden from --help) is the lift's "python". capstone and pefile are bundled, with the whole
standard library (a newer kit's lifter may import a module this builder does not).
"""
import glob
import os
import runpy
import sys
import traceback

from .kitformat import KitError, zip_name

# the self-test's write_nro check: tests/builder/data/nro's fixtures (synthetic: no game bytes), shipped as package
# data under ff7nx/selftest/ (the spec's datas)
SELFTEST_FILES = ("tiny.elf", "tiny.icon.jpg", "tiny.nacp", "tiny.nro")
_REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))


def is_frozen() -> bool:
    return bool(getattr(sys, "frozen", False))


def app_dir() -> str:
    """The package's folder with llvm/ and kit/ when frozen, the same for both programs, else the repo root."""
    if not is_frozen():
        return _REPO
    if sys.platform == "darwin":
        return os.path.join(os.path.dirname(os.path.dirname(os.path.realpath(sys.executable))), "Resources")
    return os.path.realpath(sys._MEIPASS)   # files/ for both: where PyInstaller's half of the package is


def lift_python_cmd() -> list:
    """The command the lift's scripts run under: this Python from source; the app itself (--run-script) frozen."""
    return [sys.executable, "--run-script"] if is_frozen() else [sys.executable]


def builder_cmd() -> list:
    """The command-line builder as the window starts it. Frozen, it is another program of the same package: beside the
    window's on macOS (Contents/MacOS), in the package's files/ on Windows and Linux (the window's sys._MEIPASS)."""
    if not is_frozen():
        return [sys.executable, os.path.join(_REPO, "builder", "ff7nx_build.py")]
    folder = os.path.dirname(os.path.realpath(sys.executable)) if sys.platform == "darwin" else sys._MEIPASS
    return [os.path.join(folder, "ff7nx-builder.exe" if sys.platform == "win32" else "ff7nx-builder")]


START_ENVIRONMENT = "/proc/self/environ"   # Linux: this process's environment as it was when it started
QT_PATHS = ("QT_PLUGIN_PATH", "QML2_IMPORT_PATH")   # what PyInstaller's pyi_rth_pyside6.py sets


def forget_qt_paths() -> None:
    """Takes QT_PATHS, which PyInstaller set for the package's Qt, out of this process's environment: a Qt program that
    the window opens would get them and load the package's plugins. Only once the QApplication stands: it has read them
    by then, and Qt loads what it needs later from the folders it has noted (QCoreApplication.libraryPaths)."""
    if is_frozen():
        for name in QT_PATHS:
            os.environ.pop(name, None)


def system_env(env) -> dict:
    """env, this process's environment, for a program that is not this app. Frozen on Linux, PyInstaller changes it:
    - LD_LIBRARY_PATH has the app's libraries first, and what was there is in LD_LIBRARY_PATH_ORIG (unset when nothing
      was): a system program that loads the app's libraries may not start;
    - QT_PATHS name the app's folders alone, until forget_qt_paths: the desktop's Qt programs, a file manager or a
      browser's helper, would load the app's older plugins. What the player had set (some systems need it) is kept
      nowhere but by the system.
    Elsewhere env comes back as it is. The only other program that the window starts there itself is macOS's caffeinate,
    which none of this concerns; to open things it asks Qt."""
    env = dict(env)
    if is_frozen() and sys.platform.startswith("linux"):
        env.pop("LD_LIBRARY_PATH", None)
        if "LD_LIBRARY_PATH_ORIG" in env:
            env["LD_LIBRARY_PATH"] = env.pop("LD_LIBRARY_PATH_ORIG")
        for name in QT_PATHS:
            env.pop(name, None)
        env.update(_at_start(QT_PATHS))
    return env


def _at_start(names) -> dict:
    """Those of names that this process's environment had when it started, {} when that can't be read."""
    try:
        with open(START_ENVIRONMENT, "rb") as f:
            pairs = [entry.partition(b"=") for entry in f.read().split(b"\0")]
    except OSError:
        return {}
    found = {os.fsdecode(name): os.fsdecode(value) for name, equals, value in pairs if equals}
    return {name: found[name] for name in names if name in found}


def selftest_data() -> str:
    """The folder of SELFTEST_FILES: in the frozen app's bundle, or the repo's tests/builder/data/nro."""
    if is_frozen():
        return os.path.join(getattr(sys, "_MEIPASS", app_dir()), "ff7nx", "selftest")
    return os.path.join(_REPO, "tests", "builder", "data", "nro")


def icon() -> str:
    """The open window's icon, a PNG (tools/release/make_icons.py draws it)."""
    return os.path.join(sys._MEIPASS if is_frozen() else os.path.join(_REPO, "builder"), "icon", "ff7-recomp-nx.png")


def kit_glob(console: str) -> str:
    """The package's kit for console: kit-<console>-*.zip (KitError for an unknown console)."""
    return zip_name(console, "*")


def default_kit(app_dir: str, console: str):
    """The one kit/kit-<console>-*.zip in app_dir (the package's kit for that console), None when there is none;
    KitError naming them when there are several."""
    kits = sorted(glob.glob(os.path.join(glob.escape(os.path.join(app_dir, "kit")), kit_glob(console))))
    if len(kits) > 1:
        raise KitError(f"the package's kit/ folder holds {len(kits)} kits "
                       f"({', '.join(os.path.basename(k) for k in kits)}): keep one there, or name one with --kit")
    return kits[0] if kits else None


def no_kit_message(app_dir: str, console: str) -> str:
    """What the frozen app says when its package holds no kit for console."""
    return (f"the package's kit/ folder ({os.path.join(app_dir, 'kit')}) holds no {kit_glob(console)}: unzip the "
            "whole package again, or give --kit")


def run_script(argv: list) -> int:
    """`--run-script SCRIPT ARGS...`: SCRIPT run as `python SCRIPT ARGS...` would (runpy.run_path as __main__,
    sys.argv [SCRIPT, *ARGS], the script's folder first on sys.path), with $PCRECOMP's tools/{pe,disasm,lift} on
    sys.path next, as run_lift.py puts them from the PCRECOMP lift.py sets. No bytecode is written (the kit stays as
    its manifest says). Returns the script's exit code: 0, sys.exit's code, or 1 for an exception (its traceback on
    stderr) or a sys.exit message (printed on stderr)."""
    script, args = argv[0], argv[1:]
    saved_argv, saved_path, saved_bytecode = sys.argv, list(sys.path), sys.dont_write_bytecode
    pcrecomp = os.environ.get("PCRECOMP")
    extra = [os.path.join(pcrecomp, "tools", s) for s in ("pe", "disasm", "lift")] if pcrecomp else []
    sys.argv = [script, *args]
    sys.path[:0] = [os.path.dirname(os.path.abspath(script)), *extra]
    sys.dont_write_bytecode = True
    try:
        runpy.run_path(script, run_name="__main__")
        return 0
    except SystemExit as e:
        if e.code is None or isinstance(e.code, int):
            return e.code or 0
        print(e.code, file=sys.stderr)
        return 1
    except Exception:   # as the interpreter does: the traceback, exit 1
        traceback.print_exc()
        return 1
    finally:
        sys.argv, sys.path[:], sys.dont_write_bytecode = saved_argv, saved_path, saved_bytecode
        sys.stdout.flush()
        sys.stderr.flush()
