"""tools/release/qt_parts.py: what of Qt the packages carry, on names as PyInstaller gives them on each system (made
from the wheels of PySide6-Essentials 6.8.3); and tools/release/qt_licenses.py: the licence texts that go with it."""
import importlib.util
import json
import os
import sys

import pytest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.dont_write_bytecode = True   # the tools' folders stay clean


def _load(name):
    spec = importlib.util.spec_from_file_location(name, os.path.join(ROOT, "tools", "release", name + ".py"))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


qt_parts, qt_licenses = _load("qt_parts"), _load("qt_licenses")

QT = "PySide6/Qt/"
SHELLS = ("fullscreen-shell-v1", "ivi-shell", "qt-shell", "wl-shell-plugin", "xdg-shell")
GRAPHICS = ("dmabuf-server", "drm-egl-server", "qt-plugin-wayland-egl", "shm-emulation-server", "vulkan-server")
PACKED = {
    "darwin": [
        "QtCore", "QtDBus", "QtGui", "QtWidgets",   # links to the frameworks' libraries
        "PySide6/QtCore.abi3.so", "PySide6/QtGui.abi3.so", "PySide6/QtWidgets.abi3.so",
        "PySide6/libpyside6.abi3.6.8.dylib", "shiboken6/Shiboken.abi3.so", "shiboken6/libshiboken6.abi3.6.8.dylib",
        *(f"{QT}lib/{m}.framework/{f}" for m in ("QtCore", "QtDBus", "QtGui", "QtWidgets")
          for f in (f"Versions/A/{m}", "Versions/A/Resources/Info.plist", "Versions/Current", "Resources", m)),
        QT + "plugins/platforms/libqcocoa.dylib", QT + "plugins/platforms/libqoffscreen.dylib",
        QT + "plugins/styles/libqmacstyle.dylib",
        "Python", "Python.framework/Versions/3.12/Python", "libcapstone.dylib", "capstone/lib/libcapstone.dylib",
        "libssl.3.dylib", "python3.12/lib-dynload/_ssl.cpython-312-darwin.so", "base_library.zip",
        "certifi/cacert.pem", "icon/ff7-recomp-nx.png"],
    "win32": [
        "PySide6/QtCore.pyd", "PySide6/QtGui.pyd", "PySide6/QtWidgets.pyd", "PySide6/pyside6.abi3.dll",
        "shiboken6/Shiboken.pyd", "shiboken6/shiboken6.abi3.dll",
        "PySide6/Qt6Core.dll", "PySide6/Qt6Gui.dll", "PySide6/Qt6Widgets.dll",
        "PySide6/MSVCP140.dll", "PySide6/MSVCP140_1.dll", "PySide6/MSVCP140_2.dll", "PySide6/VCRUNTIME140.dll",
        "PySide6/VCRUNTIME140_1.dll", "shiboken6/MSVCP140.dll", "VCRUNTIME140.dll", "ucrtbase.dll",
        "api-ms-win-crt-runtime-l1-1-0.dll",
        "PySide6/plugins/platforms/qwindows.dll", "PySide6/plugins/platforms/qoffscreen.dll",
        "PySide6/plugins/styles/qmodernwindowsstyle.dll",
        "python312.dll", "python3.dll", "_ssl.pyd", "libssl-3.dll", "capstone/lib/capstone.dll"],
    "linux": [
        "PySide6/QtCore.abi3.so", "PySide6/QtGui.abi3.so", "PySide6/QtWidgets.abi3.so",
        "PySide6/libpyside6.abi3.so.6.8", "libpyside6.abi3.so.6.8", "shiboken6/libshiboken6.abi3.so.6.8",
        *(f"{QT}lib/libQt6{m}.so.6" for m in ("Core", "Gui", "Widgets", "DBus", "OpenGL", "XcbQpa", "WaylandClient",
                                              "WaylandEglClientHwIntegration", "WlShellIntegration")),
        "libQt6Core.so.6", QT + "lib/libicudata.so.73", QT + "lib/libicui18n.so.73", "libicuuc.so.73",
        *(f"{QT}plugins/platforms/lib{p}.so" for p in ("qxcb", "qoffscreen", "qwayland-egl", "qwayland-generic")),
        *(f"{QT}plugins/platformthemes/lib{p}.so" for p in ("qgtk3", "qxdgdesktopportal")),
        *(f"{QT}plugins/platforminputcontexts/lib{p}platforminputcontextplugin.so" for p in ("compose", "ibus")),
        *(f"{QT}plugins/xcbglintegrations/libqxcb-{p}-integration.so" for p in ("egl", "glx")),
        QT + "plugins/wayland-decoration-client/libbradient.so",
        *(f"{QT}plugins/wayland-graphics-integration-client/lib{p}.so" for p in GRAPHICS),
        *(f"{QT}plugins/wayland-shell-integration/lib{p}.so" for p in SHELLS),
        "libxcb-cursor.so.0", "libxcb-icccm.so.4", "libxcb-image.so.0", "libxcb-render-util.so.0", "libxcb-util.so.1",
        "libxcb-xkb.so.1", "libxkbcommon.so.0", "libxkbcommon-x11.so.0",
        "libpython3.12.so.1.0", "lib-dynload/_ssl.cpython-312-x86_64-linux-gnu.so",
        "python3.12/lib-dynload/_ssl.cpython-312-x86_64-linux-gnu.so", "capstone/lib/libcapstone.so"],
}
LEFT_OUT = {
    "darwin": [
        "QtNetwork", "QtSvg", "PySide6/QtNetwork.abi3.so", "PySide6/QtDBus.abi3.so",
        *(f"{QT}lib/{m}.framework/{f}" for m in ("QtNetwork", "QtSvg", "QtQml", "QtQmlModels", "QtQuick", "QtPdf",
                                                 "QtVirtualKeyboard", "QtOpenGL")
          for f in (f"Versions/A/{m}", "Versions/A/Resources/Info.plist", "Versions/Current", "Resources")),
        QT + "plugins/platforms/libqminimal.dylib", QT + "plugins/generic/libqtuiotouchplugin.dylib",
        QT + "plugins/iconengines/libqsvgicon.dylib", QT + "plugins/imageformats/libqpdf.dylib",
        QT + "plugins/imageformats/libqjpeg.dylib", QT + "plugins/networkinformation/libqscnetworkreachability.dylib",
        QT + "plugins/platforminputcontexts/libqtvirtualkeyboardplugin.dylib",
        QT + "plugins/tls/libqopensslbackend.dylib",
        QT + "translations/qtbase_de.qm", QT + "translations/qt_help_de.qm"],
    "win32": [
        "PySide6/Qt6Network.dll", "PySide6/Qt6Svg.dll", "PySide6/Qt6Qml.dll", "PySide6/Qt6Quick.dll",
        "PySide6/Qt6Pdf.dll", "PySide6/Qt6VirtualKeyboard.dll", "PySide6/Qt6OpenGL.dll", "PySide6/QtNetwork.pyd",
        "PySide6/opengl32sw.dll", "PySide6/translations/qtbase_de.qm",
        "PySide6/plugins/platforms/qdirect2d.dll", "PySide6/plugins/platforms/qminimal.dll",
        "PySide6/plugins/imageformats/qsvg.dll", "PySide6/plugins/iconengines/qsvgicon.dll",
        "PySide6/plugins/generic/qtuiotouchplugin.dll", "PySide6/plugins/tls/qschannelbackend.dll",
        "PySide6/plugins/platforminputcontexts/qtvirtualkeyboardplugin.dll"],
    "linux": [
        *(f"{QT}lib/libQt6{m}.so.6" for m in ("Network", "Svg", "Qml", "Quick", "Pdf", "VirtualKeyboard",
                                              "WaylandCompositor", "EglFSDeviceIntegration", "EglFsKmsSupport")),
        "libQt6Network.so.6",
        *(f"{QT}plugins/platforms/lib{p}.so" for p in ("qeglfs", "qlinuxfb", "qminimal", "qminimalegl",
                                                       "qvkkhrdisplay", "qvnc")),
        QT + "plugins/wayland-decoration-client/libadwaita.so",   # needs QtSvg
        QT + "plugins/wayland-graphics-integration-server/libqt-wayland-compositor-wayland-egl.so",   # needs QtQuick
        QT + "plugins/egldeviceintegrations/libqeglfs-emu-integration.so",
        QT + "plugins/platforminputcontexts/libqtvirtualkeyboardplugin.so",
        QT + "plugins/imageformats/libqgif.so", QT + "plugins/generic/libqevdevmouseplugin.so",
        QT + "translations/qtbase_de.qm",
        # the player's own GTK loads these too, and an older one beside it would break it
        "libgtk-3.so.0", "libgdk-3.so.0", "libglib-2.0.so.0", "libgio-2.0.so.0", "libfontconfig.so.1",
        "libfreetype.so.6", "libharfbuzz.so.0", "libX11.so.6", "libdbus-1.so.3", "libstdc++.so.6", "libgcc_s.so.1",
        "libzstd.so.1", "libpng16.so.16"],
}


@pytest.mark.parametrize("platform", ["darwin", "win32", "linux"])
def test_what_is_packed(platform):
    assert [n for n in PACKED[platform] if not qt_parts.packed(n, platform)] == []
    assert [n for n in LEFT_OUT[platform] if qt_parts.packed(n, platform)] == []


def test_windows_names_as_pyinstaller_gives_them():
    assert qt_parts.packed(r"PySide6\plugins\platforms\qwindows.dll", "win32")
    assert not qt_parts.packed(r"PySide6\plugins\platforms\qminimal.dll", "win32")
    assert not qt_parts.packed(r"PySide6\translations\qtbase_de.qm", "win32")


def test_no_plugin_is_packed_without_what_it_links():
    """On Linux and Windows no wheel is installed here: what the packed plugins link of Qt, as objdump -p says
    (docs/RELEASING.md, "With a new Qt version", has the commands)."""
    links = {"qxcb": "XcbQpa Gui Core", "qwayland-egl": "WaylandEglClientHwIntegration WaylandClient OpenGL Gui Core",
             "bradient": "WaylandClient Gui Core", "wl-shell-plugin": "WlShellIntegration WaylandClient Gui Core",
             "qgtk3": "Gui DBus Core", "vulkan-server": "OpenGL WaylandClient Gui Core",
             "composeplatforminputcontextplugin": "Gui Core", "ibusplatforminputcontextplugin": "Gui DBus Core"}
    for plugin, modules in links.items():
        assert any(n.endswith(f"/lib{plugin}.so") for n in PACKED["linux"]), plugin
        for m in modules.split():
            assert qt_parts.packed(f"{QT}lib/libQt6{m}.so.6", "linux"), (plugin, m)


def test_licences_of_what_qt_took_from_others(tmp_path, capsys):
    """qt_licenses.py: every attribution but the left out folders', each text once, from the entry's own file or from
    Qt's LICENSES."""
    def put(rel, data):
        path = tmp_path.joinpath(*rel.split("/"))
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(data, encoding="utf-8")

    put("base/LICENSES/CC0-1.0.txt", "cc zero")
    put("base/src/a/COPYING", "the a text  \n")
    put("base/src/a/qt_attribution.json", json.dumps([
        {"Id": "a", "Name": "A", "LicenseId": "MIT", "LicenseFile": "COPYING", "Copyright": ["(c) X", "(c) Y"]},
        {"Id": "a2", "Name": "A2", "License": "MIT License", "LicenseFiles": ["COPYING"]}]))
    put("base/src/b/qt_attribution.json", '{"Id": "b", "Name": "B", "LicenseId": "CC0-1.0", "QtUsage": "two\nlines"}')
    put("base/src/3rdparty/sqlite/qt_attribution.json", '{"Id": "s", "Name": "Not packed"}')
    text = qt_licenses.render([("qtbase", qt_licenses.attributions(str(tmp_path / "base")))])
    assert text.count("the a text\n") == text.count("cc zero\n") == 1 and "Not packed" not in text
    assert "Copyright: (c) X\n  (c) Y\nLicence: MIT\nText: number 1 below" in text and "Used: two lines\n" in text
    with pytest.raises(qt_licenses.LicenseError, match="no qt_attribution.json"):
        qt_licenses.attributions(str(tmp_path / "base" / "LICENSES"))
    assert qt_licenses.main([str(tmp_path / "none"), str(tmp_path)]) == 1 and qt_licenses.main([]) == 64
    assert "no qt_attribution.json" in capsys.readouterr().err
