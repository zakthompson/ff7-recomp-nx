#!/usr/bin/env python3
"""Write the licence texts of the third-party code inside the Qt libraries that a package holds.

usage: qt_licenses.py QTBASE QTWAYLAND

QTBASE and QTWAYLAND are the unpacked source archives of the Qt release that tools/release/requirements-release.in pins
(docs/RELEASING.md, "A release candidate", step 4, says where they are). Written: tools/release/licenses/package/qt/
THIRD-PARTY.txt, which every package carries. Run it again, and read what changed, when Qt's version changes.

Qt describes the code it took from others in its qt_attribution.json files. They are all taken but those of LEFT_OUT:
naming one too many does no harm. Every system gets the same file; "Used" in it says where a part belongs.
"""
import json
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "licenses", "package", "qt", "THIRD-PARTY.txt")
# what no package holds (tools/release/qt_parts.py), by the folder of its qt_attribution.json
LEFT_OUT = (
    "cmake/", "src/testinternal/", "src/testlib/",              # Qt's own build and tests
    "src/3rdparty/android", "src/3rdparty/gradle", "src/3rdparty/wasm",   # other systems
    "src/3rdparty/libjpeg", "src/3rdparty/libpsl", "src/3rdparty/sqlite",   # the JPEG plugin, Qt Network, Qt SQL
)
RULE = "=" * 100


class LicenseError(Exception):
    pass


def attributions(source):
    """[(entry, its licence's text)] of one unpacked Qt module, in the order of the folders."""
    out = []
    for folder, subfolders, files in os.walk(source):
        subfolders.sort()
        rel = os.path.relpath(folder, source).replace(os.sep, "/")
        if "qt_attribution.json" not in files or (rel + "/").startswith(LEFT_OUT):
            continue
        with open(os.path.join(folder, "qt_attribution.json"), encoding="utf-8") as f:
            entries = json.loads(f.read(), strict=False)   # some hold line ends inside a string
        for e in entries if isinstance(entries, list) else [entries]:
            out.append((e, _text(source, folder, e)))
    if not out:
        raise LicenseError(f"{source}: no qt_attribution.json: not the sources of a Qt module")
    return out


def _text(source, folder, entry):
    """The licence file that the entry names; without one, Qt's own copy of each licence in its SPDX expression."""
    files = entry.get("LicenseFiles") or [entry.get("LicenseFile")]
    paths = [os.path.join(folder, f) for f in files if f]
    if not paths:
        names = [w for w in entry.get("LicenseId", "").split() if w not in ("AND", "OR", "WITH")]
        paths = [os.path.join(source, "LICENSES", n + ".txt") for n in names]
    if not paths:
        raise LicenseError(f"{folder}: {entry.get('Id')} names no licence")
    texts = []
    for path in paths:
        with open(path, encoding="utf-8", errors="replace") as f:
            texts.append("\n".join(line.rstrip() for line in f.read().strip().splitlines()))
    return "\n\n".join(texts)


def _lines(value):
    """One or more lines, without the line ends and spaces that came from the JSON file's own layout."""
    return "\n  ".join(" ".join(v.split()) for v in (value if isinstance(value, list) else [value]))


def render(modules):
    """The whole file for [(a module's name, its attributions)]. A text that several parts share is there once."""
    lines = ["Third-party code in the Qt libraries of this package, from Qt's own attribution files.",
             "The Qt libraries themselves are under the LGPL, version 3: LGPL-3.0-only.txt.", ""]
    texts = {}   # text -> its number
    for module, entries in modules:
        for e, text in entries:
            number = texts.setdefault(text, len(texts) + 1)
            lines += [RULE, f"{_lines(e['Name'])} (in {module})"]
            for label, key in (("Version", "Version"), ("Used", "QtUsage"), ("Home page", "Homepage"),
                               ("Copyright", "Copyright")):
                if e.get(key):
                    lines.append(f"{label}: {_lines(e[key])}")
            lines += [f"Licence: {_lines(e.get('License') or e['LicenseId'])}", f"Text: number {number} below"]
    for text, number in texts.items():
        lines += ["", RULE, f"Text {number}", RULE, "", text]
    return "\n".join(lines) + "\n"


def main(argv=None):
    argv = sys.argv[1:] if argv is None else argv
    if len(argv) != 2:
        print("usage: qt_licenses.py QTBASE QTWAYLAND", file=sys.stderr)
        return 64
    try:
        text = render([(name, attributions(source)) for name, source in zip(("qtbase", "qtwayland"), argv)])
    except (LicenseError, OSError) as e:
        print(f"qt_licenses: {e}", file=sys.stderr)
        return 1
    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    with open(OUT, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)
    return 0


if __name__ == "__main__":
    sys.exit(main())
