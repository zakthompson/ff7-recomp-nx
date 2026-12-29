#!/usr/bin/env python3
"""ff7-recomp-nx: the builder with a window (ff7nx/window.py), which runs the command-line builder (ff7nx_build.py).

usage: ff7nx_window.py                    open the window
       ff7nx_window.py --self-test FILE   check that the window works on this computer, without showing one: a line
                                          PASS <name> or FAIL <name>: <why> for each check in FILE, the first with Qt's
                                          name for the platform it ran on, as in (xcb). In a package it also checks
                                          the package's parts, and that a safe connection to GitHub, which the update
                                          check needs, can be made; from source it doesn't use the network
Exit codes: 0; 1 a failed check, no Qt, or a window that is open already; 64 usage.

A program with a window may have no console: it never reads stdin or writes to stdout, and stderr is used only where
there is one. What goes wrong is in <data folder>/window.log, started anew each time.
"""
import logging
import os
import sys
import tempfile
import threading
import time
import urllib.error

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from ff7nx import consoles, events, form, frozen, runner, settings, steam, updates  # noqa: E402
from ff7nx.version import BUILDER_VERSION  # noqa: E402

NO_QT = "The builder's window can't open: PySide6 (Qt) is missing ({why})."
ALREADY_OPEN = "The builder is already open."
LOCK_SECONDS = 5   # a lock file without an owner that is older was left by a crash
SELF_TEST_SECONDS = 20
BUILDER_SECONDS = 60   # the first start of a program that was just unpacked: the system may look through it
# the system's own look, by Qt's name for the platform: Qt draws in a style of its own when the package lacks it
LOOKS = {"cocoa": ("macos",), "windows": ("windows11", "windowsvista")}
log = logging.getLogger("ff7nx.window")


def _complain(text):
    if sys.stderr:
        print(text, file=sys.stderr)


def _start_log(dd):
    """window.log; a window that can't write it opens all the same."""
    log.setLevel(logging.INFO)
    log.propagate = False   # the last resort of a logger is stderr
    try:
        handler = logging.FileHandler(os.path.join(dd, "window.log"), mode="w", encoding="utf-8",
                                      errors="backslashreplace")   # a path may be no valid text
    except OSError:
        handler = logging.NullHandler()
    handler.setFormatter(logging.Formatter("%(asctime)s %(message)s", "%H:%M:%S"))
    log.addHandler(handler)
    return handler


def _catch(window):
    """An exception in a slot goes to window.log, and doesn't leave the window waiting for what will never come."""
    from PySide6.QtCore import QTimer

    def recover(message):
        try:   # PySide tells nobody of an error in a singleShot call. This one's must not come back here for ever
            window.recover(message)
        except Exception:
            log.critical("the window could not recover", exc_info=True)

    def unforeseen(kind, error, trace):
        log.critical("not foreseen", exc_info=(kind, error, trace))
        QTimer.singleShot(0, window, lambda: recover(f"{kind.__name__}: {error}"))

    sys.excepthook = unforeseen
    threading.excepthook = lambda a: log.critical("not foreseen", exc_info=(a.exc_type, a.exc_value, a.exc_traceback))


def _find_copies():
    return steam.find_copies(steam.steam_roots(sys.platform, os.environ, os.path.expanduser("~")))


def _make_runner(argv, *calls):
    return runner.Runner([*frozen.builder_cmd(), *argv], *calls)


def _check_update():
    return updates.check(BUILDER_VERSION, log=log.info)


def _lock(path):
    """The QLockFile of the only window, or None when there is one already. A folder that takes no file has no lock, and
    the window opens all the same."""
    from PySide6.QtCore import QLockFile

    lock = QLockFile(path)
    lock.setStaleLockTime(0)   # it is held as long as the window is open; one that a dead program left doesn't count

    def held():
        return not lock.tryLock(0) and lock.error() == QLockFile.LockError.LockFailedError

    if not held():
        return lock
    if not lock.getLockInfo()[0]:   # no process id: a crash between making the file and writing it. Qt keeps such a one
        try:
            if abs(time.time() - os.path.getmtime(path)) > LOCK_SECONDS:
                os.remove(path)   # Windows refuses while a program holds it
        except OSError:
            pass
        if not held():
            return lock
    return None


def _application():
    """The QApplication. Once it stands, Qt has read the environment."""
    from PySide6.QtWidgets import QApplication

    app = QApplication.instance() or QApplication(["ff7-recomp-nx"])
    frozen.forget_qt_paths()
    return app


def _open():
    from PySide6.QtCore import Qt
    from PySide6.QtGui import QIcon
    from PySide6.QtWidgets import QMessageBox

    from ff7nx import window

    app = _application()
    if sys.platform != "darwin":   # there the app's own is shown
        app.setWindowIcon(QIcon(frozen.icon()))
    dd = settings.data_dir(sys.platform, os.environ, os.path.expanduser("~"))
    try:
        os.makedirs(dd, exist_ok=True)
    except OSError:
        pass   # Build says so
    lock = _lock(os.path.join(dd, "window.lock"))
    if not lock:
        QMessageBox(QMessageBox.Icon.Information, window.TITLE, ALREADY_OPEN).exec()
        return 1
    handler = _start_log(dd)
    hooks = sys.excepthook, threading.excepthook
    try:
        log.info("ff7-recomp-nx builder %s on %s", BUILDER_VERSION, sys.platform)
        win = window.MainWindow(dd, sys.platform, _find_copies, _make_runner, _check_update)
        _catch(win)
        app.commitDataRequest.connect(win.session_ends, Qt.ConnectionType.DirectConnection)
        win.show()
        return app.exec()
    finally:
        sys.excepthook, threading.excepthook = hooks
        log.removeHandler(handler)
        handler.close()
        lock.unlock()


# ---- the self-test -----------------------------------------------------------------------------------------------
def _stay_in_background():
    """No icon in the Dock, and no other program loses the keyboard. (TransformProcessType is what Qt itself calls.)"""
    os.environ["QT_MAC_DISABLE_FOREGROUND_APPLICATION_TRANSFORM"] = "1"
    import ctypes
    services = ctypes.CDLL("/System/Library/Frameworks/ApplicationServices.framework/ApplicationServices")
    this_process, background = (ctypes.c_uint32 * 2)(0, 2), 2
    services.TransformProcessType(this_process, ctypes.c_uint32(background))


def _check_look(platform, style):
    if style not in LOOKS.get(platform, (style,)):
        raise RuntimeError(f"Qt draws it in the style {style}, not {' or '.join(LOOKS[platform])}")


def _window_opens():
    """The whole window, drawn as the system draws it but never put on the screen, after its threads have brought it
    their answers."""
    if sys.platform == "darwin":
        _stay_in_background()
    elif sys.platform.startswith("linux") and not (os.environ.get("DISPLAY") or os.environ.get("WAYLAND_DISPLAY")):
        os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")   # Qt ends the program when it finds no screen
    from PySide6.QtCore import Qt
    from PySide6.QtGui import QPixmap

    from ff7nx import window

    app = _application()
    _check_look(app.platformName(), app.style().name())
    if QPixmap(frozen.icon()).isNull():
        raise RuntimeError(f"no icon: {frozen.icon()}")
    errors, hook = [], sys.excepthook
    sys.excepthook = lambda kind, error, trace: errors.append(error)
    try:
        with tempfile.TemporaryDirectory() as dd:
            win = window.MainWindow(dd, sys.platform, lambda: [], None, lambda: None)
            win.setAttribute(Qt.WidgetAttribute.WA_DontShowOnScreen)
            win.show()
            end = time.monotonic() + SELF_TEST_SECONDS
            while win.form.game_note.accessibleName() != form.NOT_FOUND and not errors:
                if time.monotonic() > end:
                    raise RuntimeError("the window's threads don't answer")
                app.processEvents()
                time.sleep(0.01)
            drawn = not win.grab().isNull()
            win.close()
    finally:
        sys.excepthook = hook
    if errors:
        raise errors[0]
    if not drawn:
        raise RuntimeError("nothing was drawn")
    return app.platformName()   # a log shows whether it was the system's own or "offscreen"


def _same_version():
    """The builder in the package, started as a build is."""
    lines, ends = [], []
    run = _make_runner(["--version", events.OPTION], lambda event: None, lines.append, ends.append)
    run.start()
    if not run.wait(BUILDER_SECONDS):
        run.stop()
        raise RuntimeError("the builder doesn't answer")
    if lines != [f"ff7nx-builder {BUILDER_VERSION}"]:
        raise RuntimeError(f"this is {BUILDER_VERSION}, and the builder said {lines}, {ends}")


def _parts_there():
    exe = ".exe" if sys.platform == "win32" else ""
    for tool in ("clang", "ld.lld"):
        path = os.path.join(frozen.app_dir(), "llvm", "bin", tool + exe)
        if not os.path.isfile(path):
            raise RuntimeError(f"no {path}")
    for console in consoles.KEYS:
        if not frozen.default_kit(frozen.app_dir(), console):
            raise RuntimeError(frozen.no_kit_message(frozen.app_dir(), console))


def _https_works():
    """The update check's own request. Any answer will do: the certificate is checked before there is one."""
    import certifi  # noqa: F401  updates.https_context() goes on without it, and a packaged Python may find no others

    try:
        updates.fetch(updates.LATEST, dict(updates.HEADERS), updates.TIMEOUT)
    except (urllib.error.HTTPError, updates.Refused):
        pass


# (name, check): a check returns when all is well, with a word for the log or None, else it raises with the reason
SELF_TESTS = [("the window opens", _window_opens)]
PACKAGE_TESTS = [("the builder has the window's version", _same_version),
                 ("LLVM and both kits are there", _parts_there),
                 ("a safe connection to GitHub", _https_works)]


def self_test(path) -> int:
    code = 0
    try:
        with open(path, "w", encoding="utf-8", errors="backslashreplace") as f:
            for name, test in SELF_TESTS + (PACKAGE_TESTS if frozen.is_frozen() else []):
                try:
                    word = test()
                    line = f"PASS {name}" + (f" ({word})" if word else "")
                except Exception as e:
                    line, code = f"FAIL {name}: {' '.join(str(e).split()) or type(e).__name__}", 1
                print(line, file=f, flush=True)
    except OSError as e:
        _complain(f"{path} could not be written: {e}")
        return 1
    return code


def main(argv) -> int:
    if argv[:1] == ["--self-test"]:
        if len(argv) != 2:
            _complain("usage: ff7nx_window.py --self-test FILE")
            return 64
        return self_test(argv[1])
    try:
        import PySide6.QtWidgets  # noqa: F401
    except ImportError as e:
        _complain(NO_QT.replace("{why}", str(e)))
        return 1
    return _open()


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
