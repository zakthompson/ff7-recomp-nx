"""What of Qt a package carries: only what the builder's window needs. builder/ff7nx-builder.spec asks packed() for
each file PyInstaller found for the window; THIRD-PARTY-NOTICES.md and licenses/package/qt/ describe the result.

PyInstaller takes every plugin of a kind, and with one the libraries it links: the picture formats' PDF and SVG bring
QtPdf, QtNetwork and QtSvg, the on-screen keyboard QtQuick. The window draws with QtWidgets, shows no picture but its
own icon (a PNG, which QtGui reads itself) and never uses Qt's network or its translations.

- Libraries: LIBRARIES, whatever else is linked by a plugin that stays out.
- Plugins: the system's own platform and "offscreen" (a window without a screen: the self-test's way out), the system's
  look, and on Linux what X11 and Wayland windows, the desktop's theme, dead keys (compose) and input methods (ibus)
  need. Two of Wayland's kinds of plugin aren't for windows or can't work here: those for a Wayland server ("-server",
  they need QtQuick), and the window frame "adwaita", which needs QtSvg; Qt would choose it on GNOME for its name alone,
  and the window would have no frame.
- opengl32sw.dll (20 MB, Windows): OpenGL without a graphics card, and nothing here draws with OpenGL.
- Linux's system libraries: GTK (the theme's) is the player's own, with its settings and icons. It loads the player's
  glib, fontconfig, X11 and so on, and an older copy of one of those in the package would take its place and break it. A
  desktop has all of them. The package brings only what Ubuntu's desktop may lack, the xcb helpers and xkbcommon.
  What Python itself needs comes with the command-line builder's half, which this doesn't touch.
"""
import re

LIBRARIES = {"darwin": {"Core", "DBus", "Gui", "Widgets"},
             "win32": {"Core", "Gui", "Widgets"},
             "linux": {"Core", "DBus", "Gui", "OpenGL", "WaylandClient", "WaylandEglClientHwIntegration", "Widgets",
                       "WlShellIntegration", "XcbQpa"}}
BINDINGS = {"Core", "Gui", "Widgets"}   # Python's side of them
# kind -> names without lib and suffix, None: all of that kind
PLUGINS = {"darwin": {"platforms": {"qcocoa", "qoffscreen"}, "styles": None},
           "win32": {"platforms": {"qwindows", "qoffscreen"}, "styles": None},
           "linux": {"platforms": {"qxcb", "qoffscreen", "qwayland-egl", "qwayland-generic"}, "platformthemes": None,
                     "platforminputcontexts": {"composeplatforminputcontextplugin", "ibusplatforminputcontextplugin"},
                     "styles": None, "xcbglintegrations": None, "wayland-decoration-client": {"bradient"},
                     "wayland-graphics-integration-client": None, "wayland-shell-integration": None}}
LINUX_BROUGHT = re.compile(r"lib(xcb-|xkbcommon)")
BINDING = re.compile(r"PySide6/Qt(\w+)\.(?:abi3\.so|pyd)")
LIBRARY = re.compile(r"(?:PySide6/)?(?:Qt/lib/)?(?:libQt6(\w+)\.so\.6|Qt6(\w+)\.dll|Qt(\w+)(?:\.framework/.*)?)")
PLUGIN = re.compile(r"PySide6/(?:Qt/)?plugins/([^/]+)/(?:lib)?([^/]+)\.(?:dylib|dll|so)")
NEVER = re.compile(r"PySide6/(?:(?:Qt/)?(?:translations|qml)/|opengl32sw\.dll)")


def packed(name: str, platform: str) -> bool:
    """Whether the package carries the window's file name (its place in the package, with / or \\) on sys.platform
    platform. What isn't Qt's is, but for Linux's system libraries."""
    name = name.replace("\\", "/")
    if m := PLUGIN.fullmatch(name):
        names = PLUGINS[platform].get(m[1], ())
        return names is None or m[2] in names
    if m := BINDING.fullmatch(name):
        return m[1] in BINDINGS
    if m := LIBRARY.fullmatch(name):
        return (m[1] or m[2] or m[3]) in LIBRARIES[platform]
    if NEVER.match(name):
        return False
    if platform == "linux" and "/" not in name and ".so" in name:
        return bool(LINUX_BROUGHT.match(name)) or name.startswith(("libpython", "libpyside6", "libshiboken6", "libicu"))
    return True
