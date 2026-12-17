#!/usr/bin/env python3
"""Make a player's package: one zip per OS holding the frozen builder, the LLVM it runs and the engine kit.

usage: make_package.py --os {windows-x64,macos-arm64,linux-x64} --dist DIR --llvm DIR --kit ZIP --kit ZIP --version V --out DIR

  --dist     PyInstaller's output folder for builder/ff7nx-builder.spec (DIST/ff7nx-builder): the ff7nx-builder
             executable (ff7nx-builder.exe on Windows) and _internal/. Nothing else in it is packed (a trial run may
             have put llvm/ and kit/ there: logged and left out)
  --llvm     the LLVM folder tools/nx/fetch_llvm.py made for that OS (bin/clang, bin/ld.lld, lib/clang/, LICENSE.TXT)
  --kit      an engine kit, given twice: kit-switch1-<V>.zip and kit-switch2-<V>.zip (kitformat.zip_name), each with
             VERSION V, one per console
  --version  V: the package's version (the nx-v tag's, without nx-v)
  --out      where ff7-recomp-nx-<V>-<os>.zip is written

The zip holds one folder, ff7-recomp-nx-<V>-<os>/: ff7nx-builder[.exe], _internal/, llvm/, kit/kit-switch1-<V>.zip,
kit/kit-switch2-<V>.zip, README.md and LICENSE (the repo's), THIRD-PARTY-NOTICES.md and licenses/ (this folder's
notices, and the licence texts of the builder app's parts: tools/release/licenses/package/). It is refused, and no
zip written, when:
  - a part is missing: those above, or capstone's native library in _internal/ (the lift cannot run without it);
  - --kit is not given exactly twice, once per console (the line names the kit that is missing, given more than once, or
    not one of the two), or a kit's VERSION is not V, or its CONSOLE file (none: switch2) is not its name's;
  - any file under the folder holds /Volumes/ (a macOS disk's path) or this machine's home folder ($HOME, and on
    Windows %USERPROFILE%), as UTF-8 or UTF-16LE text, a Windows home in either separator and any case. Every file
    is read: the kit's members unpacked, and the PyInstaller executable's zlib streams (its compressed modules)
    inflated. Only these: the build-machine paths in LLVM's binaries, in Python's, and devkitPro's in the kit's
    runtime.o (newlib's __FILE__ strings, ruling R20) are third-party and pass. On a GitHub-hosted runner
    ($RUNNER_ENVIRONMENT github-hosted) the home folder is the runner's (/home/runner, /Users/runner,
    C:\\Users\\runneradmin): not personal, and what LLVM's and Python's own release builds hold too, so it is not
    looked for there (logged);
  - a symlink points outside its folder, or at nothing.

Symlinks (LLVM's bin/clang and bin/ld.lld on macOS and Linux: lld picks its flavour from its name, so ld.lld must stay
ld.lld) are stored as symlinks for macOS and Linux: Archive Utility (a double-click), ditto and unzip restore them.
The Windows package has none: Explorer's unzip cannot make one, so a symlink's target is stored under the link's
name. Each entry keeps its permissions (the executables stay executable) and is deflated, but a zip (the kit,
base_library.zip: compressed already) and a symlink, which are stored; the dates are fixed, so the same parts give
the same zip.
Exit codes: 0 written; 1 refused (one line per problem); 64 usage.
"""
import argparse
import io
import os
import re
import shutil
import stat
import sys
import zipfile
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, os.path.join(ROOT, "builder"))   # the kit's name is builder/ff7nx/kitformat.py's (S1b ruling R20)
from ff7nx import consoles, kitformat  # noqa: E402
OSES = ("windows-x64", "macos-arm64", "linux-x64")
APP = "ff7nx-builder"
INTERNAL = "_internal"
# capstone's native library, as its wheel names it on each OS (the self-test's first check loads it)
CAPSTONE_LIB = {"windows-x64": "capstone.dll", "macos-arm64": "libcapstone.dylib", "linux-x64": "libcapstone.so"}
PACKAGE_NAME = "ff7-recomp-nx-{version}-{os}"
VERSION_RE = re.compile(r"\d+\.\d+\.\d+[0-9A-Za-z.+-]*")
NOTICES = os.path.join("tools", "release", "THIRD-PARTY-NOTICES.md")
PACKAGE_LICENSES = os.path.join("tools", "release", "licenses", "package")
TOP_FILES = (("README.md", "README.md"), ("LICENSE", "LICENSE"), ("THIRD-PARTY-NOTICES.md", NOTICES))
ALWAYS = "/Volumes/"   # a macOS disk's path: never in a package, whoever packs it
RUNNER_HOMES = ("runner", "runneradmin")   # GitHub's runners' user names (Linux and macOS; Windows)
SKIP_NAMES = (".DS_Store",)
DATE = (1980, 1, 1, 0, 0, 0)
CHUNK = 1 << 22


class PackageError(Exception):
    """The package cannot be made; the message says why (one line per problem)."""


def log(msg):
    print(f"make_package: {msg}", flush=True)


def exe_name(os_name):
    return APP + (".exe" if os_name == "windows-x64" else "")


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

def _walk(base, arc_base, os_name, entries, run_dir=None):
    """Every file, folder and symlink under base as (arcname, path, kind[, target]) in entries; PackageError for a
    symlink that leaves base or points at nothing. A file in base's run_dir (llvm/bin) is an "exe": executable in
    the zip whatever this machine's file modes say (a Windows packer has none)."""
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
                    entries.append((arc, resolved, "exe" if rel_dp == run_dir else "file"))
                else:
                    entries.append((arc, full, "link", target.replace(os.sep, "/")))
                if name in dns:
                    dns.remove(name)   # os.walk does not follow it; nor do we
            elif name in dns:
                entries.append((arc + "/", full, "dir"))
            else:
                entries.append((arc, full, "exe" if rel_dp == run_dir else "file"))


def _find(base, name):
    for dp, _, fns in os.walk(base):
        if name in fns:
            return os.path.join(dp, name)
    return None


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


def parts(os_name, dist, llvm, kits, version, root=ROOT):
    """The package's entries: (arcname, path, kind[, target]), kind file, dir or link, sorted by arcname. PackageError
    naming every part that is missing."""
    top = PACKAGE_NAME.format(version=version, os=os_name)
    exe, missing = exe_name(os_name), []
    tool = lambda n: os.path.join(llvm, "bin", n + (".exe" if os_name == "windows-x64" else ""))  # noqa: E731
    checks = [(os.path.join(dist, exe), os.path.isfile, f"--dist's {exe} (PyInstaller's executable)"),
              (os.path.join(dist, INTERNAL), os.path.isdir, f"--dist's {INTERNAL}/ (PyInstaller's onedir folder)"),
              (tool("clang"), os.path.isfile, "--llvm's clang"), (tool("ld.lld"), os.path.isfile, "--llvm's ld.lld"),
              (os.path.join(llvm, "LICENSE.TXT"), os.path.isfile, "--llvm's LICENSE.TXT"),
              (os.path.join(root, PACKAGE_LICENSES), os.path.isdir, "the package's licence texts")]
    checks += [(k, os.path.isfile, "--kit's zip") for k in kits]
    checks += [(os.path.join(root, src), os.path.isfile, src) for _, src in TOP_FILES]
    for path, ok, what in checks:
        if not ok(path):
            missing.append(f"missing {what}: {path}")
    if os.path.isdir(os.path.join(dist, INTERNAL)) and not _find(os.path.join(dist, INTERNAL), CAPSTONE_LIB[os_name]):
        missing.append(f"missing capstone's native library ({CAPSTONE_LIB[os_name]}) in {os.path.join(dist, INTERNAL)}:"
                       " PyInstaller did not bundle it (the spec's collect_all(\"capstone\"))")
    wants = {c: kitformat.zip_name(c, version) for c in consoles.KEYS}   # console -> its kit's file name
    given = {}
    for kit in kits:
        c = next((c for c, w in wants.items() if w == os.path.basename(kit)), None)
        if c is None:
            missing.append(f"--kit {os.path.basename(kit)} is not {' or '.join(wants.values())}: the package carries "
                           "its version's kit of each console")
            continue
        given.setdefault(c, []).append(kit)
    for c, w in wants.items():
        if not given.get(c):
            missing.append(f"--kit: {w} is missing: the package carries one kit per console")
        elif len(given[c]) > 1:
            missing.append(f"--kit: {w} is given more than once: the package carries one kit per console")
        elif os.path.isfile(given[c][0]):
            got = _kit_version(given[c][0])
            if got != version:
                missing.append(f"{given[c][0]}: its VERSION is {got}, not {version}")
            said = _kit_console(given[c][0])
            if said != c:
                missing.append(f"{given[c][0]}: its CONSOLE is {said}, not {c}: the kit is named for the other console")
    if missing:
        raise PackageError("\n".join(missing))
    others = sorted(set(os.listdir(dist)) - {exe, INTERNAL} - set(SKIP_NAMES))
    if others:
        log(f"--dist also holds {', '.join(others)}: left out (the package takes {exe} and {INTERNAL}/ from it)")
    entries = [(top + "/", root, "dir")]
    entries.append((f"{top}/{exe}", os.path.join(dist, exe), "exe"))
    entries.append((f"{top}/{INTERNAL}/", os.path.join(dist, INTERNAL), "dir"))
    _walk(os.path.join(dist, INTERNAL), f"{top}/{INTERNAL}", os_name, entries)
    entries.append((f"{top}/llvm/", llvm, "dir"))
    _walk(llvm, f"{top}/llvm", os_name, entries, run_dir="bin")
    entries.append((f"{top}/kit/", os.path.dirname(os.path.abspath(kits[0])), "dir"))
    for c, w in wants.items():
        entries.append((f"{top}/kit/{w}", given[c][0], "file"))
    for arc, src in TOP_FILES:
        entries.append((f"{top}/{arc}", os.path.join(root, src), "file"))
    entries.append((f"{top}/licenses/", os.path.join(root, PACKAGE_LICENSES), "dir"))
    _walk(os.path.join(root, PACKAGE_LICENSES), f"{top}/licenses", os_name, entries)
    return sorted(entries, key=lambda e: e[0])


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


def make_package(os_name, dist, llvm, kits, version, out, *, root=ROOT, env=None):
    """Write <out>/ff7-recomp-nx-<version>-<os>.zip; returns its path. PackageError (one line per problem) when it
    is refused: nothing is written then."""
    env = os.environ if env is None else env
    if os_name not in OSES:
        raise PackageError(f"--os {os_name}: one of {', '.join(OSES)}")
    if not VERSION_RE.fullmatch(version):
        raise PackageError(f"--version {version}: not a version (0.1.0, 0.1.0-rc1, 0.0.0-gabc1234)")
    entries = parts(os_name, os.path.abspath(dist), os.path.abspath(llvm), [os.path.abspath(k) for k in kits], version, root)
    needs, note = needles(env)
    if note:
        log(note)
    log("no file may hold " + ", ".join(n.text for n in needs) + " (UTF-8 or UTF-16LE)")
    problems = refusals(entries, needs)
    if problems:
        raise PackageError("\n".join(problems))
    links = sum(1 for e in entries if e[2] == "link")
    os.makedirs(out, exist_ok=True)
    zpath = os.path.join(out, PACKAGE_NAME.format(version=version, os=os_name) + ".zip")
    try:
        write_zip(entries, zpath + ".tmp")
        os.replace(zpath + ".tmp", zpath)
    except BaseException:
        if os.path.exists(zpath + ".tmp"):
            os.remove(zpath + ".tmp")
        raise
    files = sum(1 for e in entries if e[2] in ("file", "exe"))
    log(f"{zpath}: {os.path.getsize(zpath) / 1048576:.1f} MB, {files} files, {links} symlinks")
    return zpath


def main(argv=None):
    p = argparse.ArgumentParser(prog="make_package.py", description=__doc__.split("\n")[0])
    p.add_argument("--os", required=True, choices=OSES, dest="os_name")
    p.add_argument("--dist", required=True, help="PyInstaller's DIST/ff7nx-builder")
    p.add_argument("--llvm", required=True, help="fetch_llvm.py's folder for that OS")
    p.add_argument("--kit", required=True, action="append", dest="kits",
                   help="kit-switch1-<V>.zip and kit-switch2-<V>.zip: given twice, once per console")
    p.add_argument("--version", required=True, help="the package's version (the tag's, without nx-v)")
    p.add_argument("--out", required=True, help="where the zip is written")
    try:
        a = p.parse_args(argv)
    except SystemExit as e:
        return 64 if e.code else 0
    try:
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
