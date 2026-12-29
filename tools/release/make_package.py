#!/usr/bin/env python3
"""Make a player's package: one zip per OS with the window, the builder it starts, their LLVM and the engine kits.

usage: make_package.py --os {windows-x64,linux-x64} --dist DIST --llvm DIR --kit ZIP --kit ZIP --version V --out DIR
       make_package.py --assemble --dist APP --llvm DIR --kit ZIP --kit ZIP --version V --out DIR      (macOS, step 1)
       make_package.py --zip-app APP --version V --out DIR                                             (macOS, step 2)

  --dist     what PyInstaller made of builder/ff7nx-builder.spec. Windows and Linux: its DIST folder, with
             ff7-recomp-nx/ (the window's program and files/) and ff7nx-builder/ (the builder's program). macOS:
             DIST/ff7-recomp-nx.app. What else lies beside the programs is not packed (logged and left out)
  --llvm     the LLVM folder tools/nx/fetch_llvm.py made for that OS (bin/clang, bin/ld.lld, lib/clang/, LICENSE.TXT)
  --kit      an engine kit, given twice: kit-switch1-<V>.zip and kit-switch2-<V>.zip (kitformat.zip_name), each with
             VERSION V, one per console
  --version  V: the package's version (the nx-v tag's, without nx-v)
  --out      where ff7-recomp-nx-<V>-<os>.zip, or with --assemble the whole ff7-recomp-nx.app, is written

The zip of Windows and Linux holds one folder, ff7-recomp-nx-<V>-<os>/, with three things in it: the window's program,
README.md and files/. files/ holds the builder's program, what both programs load, llvm/, kit/, LICENSE,
THIRD-PARTY-NOTICES.md and licenses/ (this folder's notices, and the licence texts of the programs' parts:
tools/release/licenses/package/). The zip of macOS holds ff7-recomp-nx.app alone, with llvm/, kit/ and the texts, the
readme too, in its Contents/Resources. An app is signed as a whole, so macOS takes two steps: --assemble puts the app
together (--dist is only read), then it is signed, then --zip-app packs it. --assemble leaves out the app's seal that
PyInstaller made (Contents/_CodeSignature): it doesn't cover what is added, and macOS would call the app damaged.

It is refused, and nothing written, when:
  - a part is missing: those above, or in what PyInstaller made capstone's native library (the lift cannot run without
    it), Qt's plugin for the system (no window without it), on Linux the library this one needs for X11 that Ubuntu's
    desktop lacks (libxcb-cursor), or certifi's certificates (no update check);
  - two files would get the same name (the case of letters doesn't count: it doesn't on Windows and macOS);
  - --kit is not given exactly twice, once per console (the line names the kit that is missing, given more than once, or
    not one of the two), or a kit's VERSION is not V, or its CONSOLE file (none: switch2) is not its name's;
  - the app's Info.plist has another version, starts another program or hides the window (LSBackgroundOnly);
  - any file in it holds /Volumes/ (a macOS disk's path) or this machine's home folder ($HOME, and on
    Windows %USERPROFILE%), as UTF-8 or UTF-16LE text, a Windows home in either separator and any case. Every file
    is read: the kit's members unpacked, and the PyInstaller executables' zlib streams (their compressed modules)
    inflated. Only these: the build-machine paths in LLVM's binaries, in Python's, and devkitPro's in the kit's
    runtime.o (newlib's __FILE__ strings, ruling R20) are third-party and pass. On a GitHub-hosted runner
    ($RUNNER_ENVIRONMENT github-hosted) the home folder is the runner's (/home/runner, /Users/runner,
    C:\\Users\\runneradmin): not personal, and what LLVM's and Python's own release builds hold too, so it is not
    looked for there (logged);
  - a symlink points outside its folder (outside the app), or at nothing;
  - the app that --zip-app is given has no seal: the signing between the two steps was forgotten.
--zip-app also asks all the rest again of the app it is given: it was in other hands since --assemble.

Symlinks (LLVM's bin/clang and bin/ld.lld on macOS and Linux: lld picks its flavour from its name, so ld.lld must stay
ld.lld; those that PyInstaller and Qt's frameworks have in an app) are stored as symlinks for macOS and Linux: Archive
Utility (a double-click), ditto and unzip restore them. The Windows package has none: Explorer's unzip cannot make one,
so a symlink's target is stored under the link's name. Each entry keeps its permissions (the executables stay
executable) and is deflated, but a zip (the kit, base_library.zip: compressed already) and a symlink, which are stored;
the dates are fixed, so the same parts give the same zip.
Exit codes: 0 written; 1 refused (one line per problem); 64 usage.
"""
import argparse
import io
import os
import plistlib
import re
import shutil
import stat
import sys
import zipfile
import zlib
from xml.parsers.expat import ExpatError

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, os.path.join(ROOT, "builder"))   # the kit's name is builder/ff7nx/kitformat.py's (S1b ruling R20)
from ff7nx import consoles, kitformat  # noqa: E402
OSES = ("windows-x64", "macos-arm64", "linux-x64")
MACOS = "macos-arm64"
WINDOW, BUILDER = "ff7-recomp-nx", "ff7nx-builder"   # the two programs, as the spec names them
FILES = "files"   # Windows and Linux: everything but the window's program and the readme
APP = "ff7-recomp-nx.app"
# capstone's native library, as its wheel names it on each OS (the self-test's first check loads it)
CAPSTONE_LIB = {"windows-x64": "capstone.dll", "macos-arm64": "libcapstone.dylib", "linux-x64": "libcapstone.so"}
# Qt's plugin for the system's windows, without which none opens
PLATFORM_PLUGIN = {"windows-x64": "qwindows.dll", "macos-arm64": "libqcocoa.dylib", "linux-x64": "libqxcb.so"}
XCB_CURSOR = "libxcb-cursor.so.0"   # libqxcb.so's; PyInstaller takes it from the machine that freezes, if it is there
CERTIFICATES = "cacert.pem"   # certifi's
SEAL = f"{APP}/Contents/_CodeSignature/"   # the whole app's signature; the libraries in it have their own
PACKAGE_NAME = "ff7-recomp-nx-{version}-{os}"
VERSION_RE = re.compile(r"\d+\.\d+\.\d+[0-9A-Za-z.+-]*")
NOTICES = os.path.join("tools", "release", "THIRD-PARTY-NOTICES.md")
PACKAGE_LICENSES = os.path.join("tools", "release", "licenses", "package")
TEXTS = (("README.md", "README.md"), ("LICENSE", "LICENSE"), ("THIRD-PARTY-NOTICES.md", NOTICES))
ALWAYS = "/Volumes/"   # a macOS disk's path: never in a package, whoever packs it
RUNNER_HOMES = ("runner", "runneradmin")   # GitHub's runners' user names (Linux and macOS; Windows)
SKIP_NAMES = (".DS_Store",)
DATE = (1980, 1, 1, 0, 0, 0)
CHUNK = 1 << 22


class PackageError(Exception):
    """The package cannot be made; the message says why (one line per problem)."""


def log(msg):
    print(f"make_package: {msg}", flush=True)


def exe_name(name, os_name):
    return name + (".exe" if os_name == "windows-x64" else "")


class Places:
    """Where the parts are in one OS's package, as arcnames: its one folder (top), the two programs, the folder with
    llvm/, kit/ and the licences (inner: builder/ff7nx/frozen.py's app_dir) and the readme."""

    def __init__(self, os_name, version):
        if os_name == MACOS:
            self.top, self.inner = APP, f"{APP}/Contents/Resources"
            self.window, self.builder = (f"{APP}/Contents/MacOS/{n}" for n in (WINDOW, BUILDER))
        else:
            self.top = PACKAGE_NAME.format(version=version, os=os_name)
            self.inner = f"{self.top}/{FILES}"
            self.window = f"{self.top}/{exe_name(WINDOW, os_name)}"
            self.builder = f"{self.inner}/{exe_name(BUILDER, os_name)}"
        self.texts = {n: f"{self.top if n == 'README.md' and os_name != MACOS else self.inner}/{n}" for n, _ in TEXTS}


# ---- what no file may hold ----

class Needle:
    """A string no packed file may hold: its byte forms (UTF-8 and UTF-16LE; a Windows path in both separators) and
    whether the match ignores case (a Windows path)."""

    def __init__(self, text, why, windows=False):
        self.text, self.why, self.fold = text, why, windows
        forms = {text}
        if windows:
            forms |= {text.replace("\\", "/"), text.replace("/", "\\")}
            forms = {f.lower() for f in forms}
        self.forms = sorted({f.encode("utf-8") for f in forms} | {f.encode("utf-16-le") for f in forms})


def _windows_path(p):
    return bool(re.match(r"^[A-Za-z]:[\\/]", p)) or "\\" in p


def needles(env):
    """The strings no packed file may hold: /Volumes/, and this machine's home folder (each way it may be spelled)
    unless this is a GitHub runner, whose home is not personal. (needles, a note for the log or None)."""
    out = [Needle(ALWAYS, "a macOS disk's path")]
    homes = []
    for h in (env.get("HOME"), env.get("USERPROFILE"), os.path.expanduser("~") if env is os.environ else None):
        for p in (h, os.path.realpath(h) if h else None):
            p = (p or "").rstrip("/\\")
            if p and p not in homes and len(p) > 3:   # never "", "/" or "C:\"
                homes.append(p)
    if env.get("GITHUB_ACTIONS") == "true" and env.get("RUNNER_ENVIRONMENT") == "github-hosted" and homes and all(
            re.split(r"[\\/]", h)[-1].lower() in RUNNER_HOMES for h in homes):
        return out, (f"the home folder ({', '.join(homes)}) is a GitHub runner's: not personal, and LLVM's and "
                     "Python's own release builds hold it too, so it is not looked for")
    for h in homes:
        if not any(n.text == h for n in out):
            out.append(Needle(h, "this machine's home folder", windows=_windows_path(h)))
    return out, None


def _scan_stream(read, needs):
    """The needles found in the bytes read() returns, chunk by chunk (each chunk overlapping the last by the longest
    form, so a string split between two is found)."""
    keep = max(len(f) for n in needs for f in n.forms) - 1
    fold = any(n.fold for n in needs)
    found, tail = [], b""
    while True:
        b = read(CHUNK)
        if not b:
            return found
        data = tail + b
        low = data.lower() if fold else data
        for n in needs:
            if n not in found and any(f in (low if n.fold else data) for f in n.forms):
                found.append(n)
        tail = data[-keep:] if keep > 0 else b""


# PyInstaller's CArchive cookie (PyInstaller/archive/writers.py, the bootloader's pyi_archive.h): an app executable
# carries its modules zlib-compressed (the PYZ's entries, the scripts), so their text is not in the file's bytes
PYI_COOKIE = b"MEI\x0c\x0b\x0a\x0b\x0e"
ZLIB_HEADER = re.compile(b"\x78[\x01\x5e\x9c\xda]")
ZLIB_FEED = 1 << 16


def zlib_streams(data):
    """Every zlib stream in data, decompressed: each place a zlib header starts one that inflates to its end (the
    scan goes on after it). No PyInstaller needed: its archives are zlib streams in the executable, whatever its
    version's TOC format. A run of bytes that only looks like a header fails within a few bytes."""
    mv = memoryview(data)
    i, n = 0, len(data)
    while True:
        m = ZLIB_HEADER.search(data, i)
        if not m:
            return
        i = m.start()
        d, out, pos = zlib.decompressobj(), [], i
        try:
            while not d.eof and pos < n:
                chunk = mv[pos:pos + ZLIB_FEED]
                out.append(d.decompress(chunk))
                pos += len(chunk)
        except zlib.error:
            i += 1
            continue
        if not d.eof:
            i += 1
            continue
        yield b"".join(out)
        i = pos - len(d.unused_data)


def scan_file(path, needs):
    """The needles a file holds: in its bytes; in a zip's members, unpacked; and in a PyInstaller executable's zlib
    streams, inflated (its modules: the frozen _sysconfigdata holds the build Python's install path). Each hit is
    (where, needle): where "" for the file's own bytes, a member's name, or "zlib@<offset>"."""
    with open(path, "rb") as f:
        hits = [("", n) for n in _scan_stream(f.read, needs)]
    if zipfile.is_zipfile(path):   # the kit, PyInstaller's base_library.zip
        try:
            with zipfile.ZipFile(path) as z:
                for info in z.infolist():
                    if not info.is_dir():
                        with z.open(info) as m:
                            hits += [(info.filename, n) for n in _scan_stream(m.read, needs)]
        except (zipfile.BadZipFile, RuntimeError, NotImplementedError, EOFError, zlib.error):
            pass   # what looked like a zip's end but is not one (an executable's data): its bytes were read above
    if os.path.getsize(path) < 1 << 28:   # PyInstaller's executable is a few MB; LLVM's binaries are not its
        with open(path, "rb") as f:
            data = f.read()
        if PYI_COOKIE in data:
            seen = {n for _, n in hits}
            for k, blob in enumerate(zlib_streams(data)):
                for n in _scan_stream(io.BytesIO(blob).read, needs):
                    if n not in seen:
                        seen.add(n)
                        hits.append((f"a compressed module, zlib stream {k}", n))
    return hits


# ---- the parts ----

def _walk(base, arc_base, os_name, entries):
    """Every file, folder and symlink under base as (arcname, path, kind[, target]) in entries; PackageError for a
    symlink that leaves base or points at nothing."""
    base = os.path.abspath(base)
    for dp, dns, fns in os.walk(base):
        dns.sort()
        rel_dp = os.path.relpath(dp, base)
        for name in sorted(dns) + sorted(fns):
            if name in SKIP_NAMES:
                continue
            full = os.path.join(dp, name)
            rel = name if rel_dp == "." else os.path.join(rel_dp, name)
            arc = arc_base + "/" + rel.replace(os.sep, "/")
            if os.path.islink(full):
                target = os.readlink(full)
                resolved = os.path.realpath(full)
                if os.path.isabs(target) or not (resolved + os.sep).startswith(os.path.realpath(base) + os.sep):
                    raise PackageError(f"{full} links to {target}, outside {base}")
                if not os.path.exists(resolved):
                    raise PackageError(f"{full} links to {target}, which is not there")
                if os_name == "windows-x64":
                    if os.path.isdir(resolved):
                        raise PackageError(f"{full} links to the folder {target}: a Windows package cannot hold a "
                                           "symlink, and a folder is not copied under a link's name")
                    entries.append((arc, resolved, "file"))
                else:
                    entries.append((arc, full, "link", target.replace(os.sep, "/")))
                if name in dns:
                    dns.remove(name)   # os.walk does not follow it; nor do we
            elif name in dns:
                entries.append((arc + "/", full, "dir"))
            else:
                entries.append((arc, full, "file"))


def _kit_version(kit):
    try:
        with zipfile.ZipFile(kit) as z:
            return z.read("VERSION").decode("utf-8").strip()
    except (OSError, KeyError, zipfile.BadZipFile, UnicodeDecodeError) as e:
        raise PackageError(f"{kit}: its VERSION cannot be read ({e}): not an engine kit") from None


def _kit_console(kit):
    """The console a kit says it is for: its CONSOLE file; none means switch2 (kits from before Switch 1 had none)."""
    try:
        with zipfile.ZipFile(kit) as z:
            try:
                return z.read("CONSOLE").decode("utf-8").strip()
            except KeyError:
                return "switch2"
    except (OSError, zipfile.BadZipFile, UnicodeDecodeError) as e:
        raise PackageError(f"{kit}: its CONSOLE cannot be read ({e}): not an engine kit") from None


def _kit_problems(kit, console, version):
    """What is wrong with the kit that is named for this console and version."""
    out = []
    got, said = _kit_version(kit), _kit_console(kit)
    if got != version:
        out.append(f"{kit}: its VERSION is {got}, not {version}")
    if said != console:
        out.append(f"{kit}: its CONSOLE is {said}, not {console}: the kit is named for the other console")
    return out


def _given_kits(kits, version):
    """({console: its kit}, the problems) of the --kit options."""
    wants = {c: kitformat.zip_name(c, version) for c in consoles.KEYS}   # console -> its kit's file name
    given, problems = {}, []
    for kit in kits:
        c = next((c for c, w in wants.items() if w == os.path.basename(kit)), None)
        if c is None:
            problems.append(f"--kit {os.path.basename(kit)} is not {' or '.join(wants.values())}: the package carries "
                            "its version's kit of each console")
            continue
        given.setdefault(c, []).append(kit)
    for c, w in wants.items():
        if not given.get(c):
            problems.append(f"--kit: {w} is missing: the package carries one kit per console")
        elif len(given[c]) > 1:
            problems.append(f"--kit: {w} is given more than once: the package carries one kit per console")
        elif os.path.isfile(given[c][0]):
            problems += _kit_problems(given[c][0], c, version)
    return {c: ks[0] for c, ks in given.items()}, problems


def parts(os_name, dist, llvm, kits, version, root=ROOT):
    """The package's entries: (arcname, path, kind[, target]), kind file, exe, dir or link, sorted by arcname.
    PackageError naming every part that is missing."""
    at, mac = Places(os_name, version), os_name == MACOS
    tool = lambda n: os.path.join(llvm, "bin", exe_name(n, os_name))  # noqa: E731
    if mac:
        window, builder = (os.path.join(dist, "Contents", "MacOS", n) for n in (WINDOW, BUILDER))
        bundle = os.path.join(dist, "Contents", "Frameworks")
    else:
        window = os.path.join(dist, WINDOW, exe_name(WINDOW, os_name))
        builder = os.path.join(dist, BUILDER, exe_name(BUILDER, os_name))
        bundle = os.path.join(dist, WINDOW, FILES)
    licenses = os.path.join(root, PACKAGE_LICENSES)
    checks = [(window, os.path.isfile, "the window's program in --dist"),
              (builder, os.path.isfile, "the builder's program in --dist"),
              (bundle, os.path.isdir, f"--dist's {os.path.basename(bundle)}/ (what both programs load)"),
              (tool("clang"), os.path.isfile, "--llvm's clang"), (tool("ld.lld"), os.path.isfile, "--llvm's ld.lld"),
              (os.path.join(llvm, "LICENSE.TXT"), os.path.isfile, "--llvm's LICENSE.TXT"),
              (licenses, os.path.isdir, "the package's licence texts")]
    checks += [(k, os.path.isfile, "--kit's zip") for k in kits]
    checks += [(os.path.join(root, src), os.path.isfile, src) for _, src in TEXTS]
    problems = [f"missing {what}: {path}" for path, ok, what in checks if not ok(path)]
    by_console, wrong = _given_kits(kits, version)
    problems += wrong
    if problems:
        raise PackageError("\n".join(problems))
    entries = [(at.top + "/", dist, "dir")]
    if mac:
        _walk(dist, at.top, os_name, entries)
        entries = [e for e in entries if not e[0].startswith(SEAL)]
    else:
        for program, own in ((window, {FILES}), (builder, set())):
            folder = os.path.dirname(program)
            others = sorted(set(os.listdir(folder)) - {os.path.basename(program)} - own - set(SKIP_NAMES))
            if others:
                log(f"{folder} also holds {', '.join(others)}: left out")
        entries += [(at.window, window, "file"), (at.builder, builder, "file"), (at.inner + "/", bundle, "dir")]
        _walk(bundle, at.inner, os_name, entries)
    entries.append((f"{at.inner}/llvm/", llvm, "dir"))
    _walk(llvm, f"{at.inner}/llvm", os_name, entries)
    entries.append((f"{at.inner}/kit/", os.path.dirname(os.path.abspath(kits[0])), "dir"))
    for kit in by_console.values():
        entries.append((f"{at.inner}/kit/{os.path.basename(kit)}", kit, "file"))
    for name, src in TEXTS:
        entries.append((at.texts[name], os.path.join(root, src), "file"))
    entries.append((f"{at.inner}/licenses/", licenses, "dir"))
    _walk(licenses, f"{at.inner}/licenses", os_name, entries)
    return _in_order(_one_of_each(entries), at)


def _in_order(entries, at):
    """entries sorted by arcname, the programs' files as kind "exe": executable in the package whatever this machine's
    file modes say (a Windows packer has none)."""
    def runs(arc):
        return arc in (at.window, at.builder) or arc.startswith(f"{at.inner}/llvm/bin/")

    return sorted(((e[0], e[1], "exe") if e[2] == "file" and runs(e[0]) else e for e in entries), key=lambda e: e[0])


def _one_of_each(entries):
    """entries, a folder that several parts share once. PackageError when two files get one name."""
    seen, out, twice = {}, [], []
    for e in entries:
        first = seen.setdefault(e[0].rstrip("/").casefold(), e)
        if first is e:
            out.append(e)
        elif not (first[0] == e[0] and first[2] == e[2] == "dir"):
            twice.append(f"{first[0]} comes twice: from {first[1]} and from {e[1]}")
    if twice:
        raise PackageError("\n".join(twice))
    return out


def lacks(entries, os_name, version):
    """What a package of these entries lacks or has wrong, one line per problem. Only the entries count, so this also
    judges an app that was put together before."""
    at, out = Places(os_name, version), []
    there = {e[0]: e[1] for e in entries if e[2] != "dir"}
    names = {arc.rsplit("/", 1)[-1] for arc in there}
    for arc, what in ((at.window, "the window's program"), (at.builder, "the builder's program"),
                      *((f"{at.inner}/llvm/bin/{exe_name(n, os_name)}", f"LLVM's {n}") for n in ("clang", "ld.lld")),
                      (f"{at.inner}/llvm/LICENSE.TXT", "LLVM's licence"), *((a, n) for n, a in at.texts.items())):
        if arc not in there:
            out.append(f"missing {what}: {arc}")
    for name, what in ((CAPSTONE_LIB[os_name], 'capstone\'s native library (the spec\'s collect_all("capstone"))'),
                       (PLATFORM_PLUGIN[os_name], "Qt's plugin for the system (tools/release/qt_parts.py)"),
                       *([(XCB_CURSOR, "which Qt needs for X11 windows (Ubuntu: libxcb-cursor0, installed before "
                                       "PyInstaller runs)")] if os_name == "linux-x64" else []),
                       (CERTIFICATES, "certifi's certificates")):
        if name not in names:
            out.append(f"missing {name}, {what}: PyInstaller did not bundle it")
    if not any(arc.startswith(f"{at.inner}/licenses/") for arc in there):
        out.append(f"missing the package's licence texts: {at.inner}/licenses/")
    wants = {f"{at.inner}/kit/{kitformat.zip_name(c, version)}": c for c in consoles.KEYS}
    for arc, c in wants.items():
        if arc in there:
            out += _kit_problems(there[arc], c, version)
        else:
            out.append(f"missing the kit of {c}: {arc}")
    out += [f"{arc} is not {' or '.join(w.rsplit('/', 1)[-1] for w in wants)}: the package carries its version's kit "
            "of each console and nothing else there"
            for arc in there if arc.startswith(f"{at.inner}/kit/") and arc not in wants]
    if os_name == MACOS:
        plist = f"{at.top}/Contents/Info.plist"
        out += _plist_problems(there[plist], version) if plist in there else [f"missing {plist}"]
    return out


def _plist_problems(path, version):
    try:
        with open(path, "rb") as f:
            keys = plistlib.load(f)
    except (OSError, ValueError, plistlib.InvalidFileException, ExpatError) as e:
        return [f"{path}: Info.plist cannot be read ({e})"]
    out = []
    if keys.get("CFBundleShortVersionString") != version:
        out.append(f"{path}: Info.plist's version is {keys.get('CFBundleShortVersionString')}, not {version}: the app "
                   "was frozen with another builder/ff7nx/version.py")
    if keys.get("CFBundleExecutable") != WINDOW:
        out.append(f"{path}: the app starts {keys.get('CFBundleExecutable')}, not {WINDOW}")
    if keys.get("LSBackgroundOnly"):
        out.append(f"{path}: LSBackgroundOnly is set: macOS would show no window")
    return out


def refusals(entries, needs):
    """One line per file holding a needle (a symlink's own target string is checked too)."""
    out = []
    for e in entries:
        arc, path, kind = e[:3]
        if kind == "dir":
            continue
        if kind == "link":
            hits = [("", n) for n in needs if any(f in (e[3].lower() if n.fold else e[3]).encode("utf-8")
                                                   for f in n.forms)]
        else:
            hits = scan_file(path, needs)
        for member, n in hits:
            where = f"{arc} ({member})" if member else arc
            out.append(f"REFUSED {where}: holds {n.text} ({n.why})")
    return out


# ---- the zip ----

def _mode(path):
    """0o755 for a file anyone may run, else 0o644 (a package's files are the player's: no other bits)."""
    return 0o755 if os.stat(path).st_mode & 0o111 else 0o644


def write_zip(entries, zpath):
    with zipfile.ZipFile(zpath, "w", zipfile.ZIP_DEFLATED, allowZip64=True) as z:
        for e in entries:
            arc, path, kind = e[:3]
            info = zipfile.ZipInfo(arc, date_time=DATE)
            info.create_system = 3   # Unix: the high 16 bits of external_attr are the mode (unzip, ditto read them)
            if kind == "dir":
                info.external_attr = (stat.S_IFDIR | 0o755) << 16 | 0x10   # and MS-DOS's directory bit
                z.writestr(info, b"")
            elif kind == "link":
                info.external_attr = (stat.S_IFLNK | 0o777) << 16
                info.compress_type = zipfile.ZIP_STORED
                z.writestr(info, e[3].encode("utf-8"))
            else:
                info.external_attr = (stat.S_IFREG | (0o755 if kind == "exe" else _mode(path))) << 16
                # deflated, but a zip (the kit, base_library.zip) is stored: it is compressed already
                info.compress_type = zipfile.ZIP_STORED if path.lower().endswith(".zip") else zipfile.ZIP_DEFLATED
                size = os.path.getsize(path)
                with open(path, "rb") as f, z.open(info, "w", force_zip64=size >= 1 << 31) as w:
                    shutil.copyfileobj(f, w, CHUNK)


def write_tree(entries, folder):
    """The entries as files in folder. Their dates are today's, and what the system attached to them stays behind."""
    for e in entries:
        path = os.path.join(folder, *e[0].split("/"))   # a folder's name ends in "/": so does its path
        if e[2] == "dir":
            os.makedirs(path, exist_ok=True)
        elif e[2] == "link":
            os.symlink(e[3], path)
        else:
            shutil.copyfile(e[1], path)
            os.chmod(path, 0o755 if e[2] == "exe" else _mode(e[1]))


def _checked(entries, os_name, version, env):
    """PackageError when the package may not be made of these entries."""
    problems = lacks(entries, os_name, version)
    if problems:
        raise PackageError("\n".join(problems))
    needs, note = needles(os.environ if env is None else env)
    if note:
        log(note)
    log("no file may hold " + ", ".join(n.text for n in needs) + " (UTF-8 or UTF-16LE)")
    problems = refusals(entries, needs)
    if problems:
        raise PackageError("\n".join(problems))


def _check_version(version):
    if not VERSION_RE.fullmatch(version):
        raise PackageError(f"--version {version}: not a version (0.1.0, 0.1.0-rc1, 0.0.0-gabc1234)")


def _count(entries):
    kinds = [e[2] for e in entries]
    return f"{kinds.count('file') + kinds.count('exe')} files, {kinds.count('link')} symlinks"


def _zip(entries, os_name, version, out):
    os.makedirs(out, exist_ok=True)
    zpath = os.path.join(out, PACKAGE_NAME.format(version=version, os=os_name) + ".zip")
    try:
        write_zip(entries, zpath + ".tmp")
        os.replace(zpath + ".tmp", zpath)
    except BaseException:
        if os.path.exists(zpath + ".tmp"):
            os.remove(zpath + ".tmp")
        raise
    log(f"{zpath}: {os.path.getsize(zpath) / 1048576:.1f} MB, {_count(entries)}")
    return zpath


def _parts(os_name, dist, llvm, kits, version, root, env):
    _check_version(version)
    entries = parts(os_name, os.path.abspath(dist), os.path.abspath(llvm), [os.path.abspath(k) for k in kits], version,
                    root)
    _checked(entries, os_name, version, env)
    return entries


def make_package(os_name, dist, llvm, kits, version, out, *, root=ROOT, env=None):
    """Write <out>/ff7-recomp-nx-<version>-<os>.zip of Windows or Linux; returns its path. PackageError (one line per
    problem) when it is refused: nothing is written then."""
    if os_name not in OSES:
        raise PackageError(f"--os {os_name}: one of {', '.join(OSES)}")
    if os_name == MACOS:
        raise PackageError(f"--os {MACOS}: the app is signed between two steps: --assemble, then --zip-app")
    return _zip(_parts(os_name, dist, llvm, kits, version, root, env), os_name, version, out)


def assemble_app(app, llvm, kits, version, out, *, root=ROOT, env=None):
    """Write <out>/ff7-recomp-nx.app, PyInstaller's app with LLVM, the kits and the texts in it; returns its path. The
    app must be signed after this. PackageError when it is refused: nothing is written then."""
    target = os.path.join(os.path.abspath(out), APP)
    if (os.path.realpath(target) + os.sep).startswith(os.path.realpath(app) + os.sep):
        raise PackageError(f"--out {out}: the app would replace the one that --dist names")
    entries = _parts(MACOS, app, llvm, kits, version, root, env)
    new = target + ".tmp"
    shutil.rmtree(new, ignore_errors=True)
    try:
        write_tree([(e[0].replace(APP, os.path.basename(new), 1), *e[1:]) for e in entries], os.path.dirname(target))
        if os.path.isdir(target):
            shutil.rmtree(target)
        os.replace(new, target)
    except BaseException:
        shutil.rmtree(new, ignore_errors=True)
        raise
    log(f"{target}: {_count(entries)}. Sign it, then pack it with --zip-app")
    return target


def zip_app(app, version, out, *, env=None):
    """Write <out>/ff7-recomp-nx-<version>-macos-arm64.zip of an app that assemble_app made and that was signed since;
    returns its path. PackageError when it is refused: nothing is written then."""
    _check_version(version)
    app = os.path.abspath(app)
    if not os.path.isdir(app):
        raise PackageError(f"missing --zip-app's app: {app}")
    entries = [(APP + "/", app, "dir")]
    _walk(app, APP, MACOS, entries)
    entries = _in_order(_one_of_each(entries), Places(MACOS, version))
    if not any(e[0] == SEAL + "CodeResources" for e in entries):
        raise PackageError(f"{app} is not signed as a whole ({SEAL}CodeResources is missing): sign it after --assemble "
                           "(codesign), then --zip-app")
    _checked(entries, MACOS, version, env)
    return _zip(entries, MACOS, version, out)


def _arguments(argv):
    p = argparse.ArgumentParser(prog="make_package.py", description=__doc__.split("\n")[0])
    p.add_argument("--os", choices=OSES, dest="os_name")
    p.add_argument("--assemble", action="store_true", help="macOS, step 1: write the whole app, to be signed")
    p.add_argument("--zip-app", metavar="APP", help="macOS, step 2: pack the signed app")
    p.add_argument("--dist", help="PyInstaller's DIST; with --assemble DIST/ff7-recomp-nx.app")
    p.add_argument("--llvm", help="fetch_llvm.py's folder for that OS")
    p.add_argument("--kit", action="append", dest="kits",
                   help="kit-switch1-<V>.zip and kit-switch2-<V>.zip: given twice, once per console")
    p.add_argument("--version", required=True, help="the package's version (the tag's, without nx-v)")
    p.add_argument("--out", required=True, help="where the zip (--assemble: the app) is written")
    a = p.parse_args(argv)
    if a.zip_app:
        if a.assemble or a.dist or a.llvm or a.kits or a.os_name not in (None, MACOS):
            p.error("--zip-app takes only --version and --out: the app holds the rest")
        return a
    if a.assemble and a.os_name not in (None, MACOS):
        p.error("--assemble is macOS's")
    if not a.assemble and not a.os_name:
        p.error("--os is required")
    if not a.assemble and a.os_name == MACOS:
        p.error(f"--os {MACOS}: the app is signed between two steps: --assemble, then --zip-app")
    lack = [o for o, v in (("--dist", a.dist), ("--llvm", a.llvm), ("--kit", a.kits)) if not v]
    if lack:
        p.error("the following arguments are required: " + ", ".join(lack))
    return a


def main(argv=None):
    try:
        a = _arguments(argv)
    except SystemExit as e:
        return 64 if e.code else 0
    try:
        if a.zip_app:
            zip_app(a.zip_app, a.version, a.out)
        elif a.assemble:
            assemble_app(a.dist, a.llvm, a.kits, a.version, a.out)
        else:
            make_package(a.os_name, a.dist, a.llvm, a.kits, a.version, a.out)
    except PackageError as e:
        print("\n".join(f"make_package: {line}" for line in str(e).splitlines()), file=sys.stderr)
        return 1
    except OSError as e:
        print(f"make_package: {e.filename + ': ' if e.filename else ''}{e.strerror or e}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
