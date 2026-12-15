#!/usr/bin/env python3
"""The engine kit's no-game-bytes gate (ruling M4a-R7): a kit holds no part of the game.

usage: kit_gate.py <kit.zip | kit folder> [--nm NM] [--ar AR] [--path P ...] [--release]

It refuses:
  - any archive member named recomp_* (a lifted file: `ar t`), and any loose recomp_*.c/.o/.obj file;
  - any defined symbol sub_XXXXXXXX (8 hex digits: a lifted function; `nm --defined-only` on every archive and
    object). An undefined reference is the engine calling into the player's own build, and passes;
  - any file named ff7_en* or *.lgp (the game's exe and data archives), in any case, romfs/ included (M4b-R29);
  - any file holding this machine's paths as a string (privacy, not game bytes: a kit is published): the packer's repo
    root and $HOME, as given and resolved, or each --path instead (a .gz is read unpacked too). The kit build maps the repo root away
    (-ffile-prefix-map, tools/env.sh FF7_PREFIX_MAP, src/nx/CMakeLists.txt FF7NX_PREFIX_MAP); this catches what slips.
    Every file is read, the runtime block (link/runtime.o, 100 MB) included;
  - any file holding /Volumes/ (a macOS disk: the build store's path) or the @DEVKITPRO@ token (a format-2 kit needs
    no devkitPro on the player's machine), whatever --path says;
  - anything under include/newlib/ but newlib's C headers (*.h, no c++/: libstdc++'s headers are not the kit's);
  - borealis' assets that are not the project's to ship (R30), in the launcher's romfs (nro/romfs.bin, its RomFS
    image read; or a romfs/ folder): font/switch_font.ttf and font/switch_icons.ttf (Nintendo's and Morisawa's fonts)
    and anything under img/pokemon/ (cmake/borealis.cmake copies an allow-list of borealis' resources);
  - with --release, licenses/TODO-Task14: the unfinished licence list of a kit made before Task 14 (make_kit.py now
    copies every text tools/release/THIRD-PARTY-NOTICES.md names, and refuses a kit missing one).
A file nm or ar cannot read is refused too: what is not read is not known to be clean.
It prints the paths it looks for (`gate: no file may hold <p>, ...`), then
`gate: PASS (<n> archives, <m> objects, 0 recomp_ members, 0 sub_ symbols)` and exits 0, or one line
`REFUSED <file>: <why>` per problem and exits 1. A zip is unpacked to a temporary folder first.
nm and ar default to devkitA64's ($DEVKITPRO, else /opt/devkitpro). tools/nx/make_kit.py runs gate() before it
writes a kit.
"""
import argparse
import gzip
import os
import re
import subprocess
import sys
import tempfile
import zipfile
import zlib

SUB = re.compile(r"^sub_[0-9A-Fa-f]{8}$")
LIFTED_SUFFIXES = (".c", ".o", ".obj")
ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
# what no kit file may hold on any machine, and why
FORBIDDEN = (("/Volumes/", "a macOS disk's path: the kit build's store or checkout leaked"),
             ("@DEVKITPRO@", "the format-1 token: a format-2 kit needs no devkitPro on the player's machine"))
NEWLIB = "include/newlib/"
LICENSES_TODO = "licenses/TODO-Task14"   # what make_kit.py wrote before Task 14 listed every licence text
ROMFS_IMAGE = "nro/romfs.bin"
# borealis' resources no kit romfs may hold (R30): (a path, or a folder ending in /), and why
NOT_OURS = (("font/switch_font.ttf",
             "Nintendo's and Morisawa's font: borealis' desktop font, not the project's to ship"),
            ("font/switch_icons.ttf", "Nintendo's icon font: borealis' desktop font, not the project's to ship"),
            ("img/pokemon/", "borealis' demo images (Pokémon): not the project's to ship"))


def romfs_paths(data):
    """The file paths in a RomFS image (build_romfs' romfs.bin: a 0x50 header, then the directory and file metadata
    tables; names UTF-8). ValueError when it is not one."""
    import struct
    if len(data) < 0x50:
        raise ValueError("too short for a RomFS header")
    h = struct.unpack_from("<10Q", data, 0)
    if h[0] != 0x50:
        raise ValueError(f"not a RomFS image (header size {h[0]:#x})")
    dir_off, dir_size, file_off, file_size = h[3], h[4], h[7], h[8]
    if dir_off + dir_size > len(data) or file_off + file_size > len(data):
        raise ValueError("its metadata tables run past its end")

    def entry_name(off, at, fixed):
        n = struct.unpack_from("<I", data, off + at)[0]
        return data[off + fixed:off + fixed + n].decode("utf-8")

    dirs = {}

    def dir_path(o):
        if o in dirs:
            return dirs[o]
        if o >= dir_size or len(dirs) > dir_size:
            raise ValueError("a directory entry outside its table")
        parent = struct.unpack_from("<I", data, dir_off + o)[0]
        name = entry_name(dir_off + o, 0x14, 0x18)
        dirs[o] = "" if o == 0 else (dir_path(parent) + name + "/")
        return dirs[o]

    out, o = [], 0
    while o + 0x20 <= file_size:
        parent = struct.unpack_from("<I", data, file_off + o)[0]
        n = struct.unpack_from("<I", data, file_off + o + 0x1C)[0]
        out.append(dir_path(parent) + entry_name(file_off + o, 0x1C, 0x20))
        o += 0x20 + ((n + 3) & ~3)
    return out


def not_ours(path):
    """Why the romfs path is not the kit's to ship (NOT_OURS), or None."""
    for bad, why in NOT_OURS:
        if path == bad or (bad.endswith("/") and path.startswith(bad)):
            return why
    return None


def machine_paths(root=ROOT, home=None):
    """The paths of this machine no kit file may hold: the repo root and $HOME, each as given and resolved (no
    duplicates, no bare "/"). A path under another is kept too: its own hit names the source better."""
    home = os.environ.get("HOME", "") if home is None else home
    out = []
    for p in (root, home):
        if not p:
            continue
        for q in (os.path.normpath(os.path.abspath(p)), os.path.realpath(p)):
            if q != os.sep and q not in out:
                out.append(q)
    return out


def _hits(full, needles):
    """The strings of `needles` that the file holds anywhere in its bytes (a .gz: in its unpacked bytes too)."""
    with open(full, "rb") as f:
        data = f.read()
    if full.lower().endswith(".gz"):
        data += b"\0" + gzip.decompress(data)
    return [p for p in needles if p.encode() in data]


def _files(kit_dir):
    for dp, dn, fn in os.walk(kit_dir):
        dn.sort()
        for f in sorted(fn):
            full = os.path.join(dp, f)
            yield os.path.relpath(full, kit_dir).replace(os.sep, "/"), full


def _run(cmd):
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode != 0:
        tail = (r.stderr.strip() or r.stdout.strip()).splitlines()[-1:] or ["no output"]
        return None, f"{os.path.basename(cmd[0])} failed (exit {r.returncode}): {tail[0]}"
    return r.stdout, None


def _defined_subs(nm, path):
    """(the defined sub_XXXXXXXX symbols, each with its member when in an archive), or an error."""
    out, err = _run([nm, "--defined-only", path])
    if err:
        return None, err
    hits, member = [], None
    for line in out.splitlines():
        if line.endswith(":") and " " not in line:   # "member.o:" heads an archive member's symbols
            member = line[:-1]
            continue
        parts = line.split()
        if len(parts) >= 2 and SUB.match(parts[-1]):
            hits.append(f"{parts[-1]} (in {member})" if member else parts[-1])
    return hits, None


def _summary(items, limit=3):
    more = f", and {len(items) - limit} more" if len(items) > limit else ""
    return ", ".join(items[:limit]) + more


def gate(kit_dir, nm, ar, paths=None, release=False):
    """The problems of the kit folder kit_dir, one line `REFUSED <file>: <why>` each; [] when it is clean. paths: the
    machine paths no file may hold (default machine_paths()). release: refuse the unfinished licence list too."""
    paths = machine_paths() if paths is None else paths
    forbidden = dict(FORBIDDEN)
    problems = []
    for rel, full in _files(kit_dir):
        try:
            hits = _hits(full, list(paths) + list(forbidden))
        except (OSError, EOFError, gzip.BadGzipFile, zlib.error) as e:
            problems.append(f"REFUSED {rel}: cannot read it: {getattr(e, 'strerror', None) or e}")
            continue
        mine = [h for h in hits if h in paths]
        if mine:
            problems.append(f"REFUSED {rel}: holds this machine's path {_summary(mine)} (build with the repo root "
                            "mapped: tools/nx/build_kit.sh passes FF7_PREFIX_MAP)")
        for h in hits:
            if h in forbidden and h not in mine:
                problems.append(f"REFUSED {rel}: holds {h} ({forbidden[h]})")
        if rel.startswith(NEWLIB) and ("c++" in rel.split("/") or not rel.endswith(".h")):
            problems.append(f"REFUSED {rel}: not one of newlib's C headers (include/newlib holds C headers only: no "
                            "c++/)")
            continue
        if release and rel == LICENSES_TODO:
            problems.append(f"REFUSED {rel}: the licence list is not final (Task 14): a release kit carries every "
                            "licence text")
            continue
        if rel.startswith("romfs/") and not_ours(rel[len("romfs/"):]):
            problems.append(f"REFUSED {rel}: {not_ours(rel[len('romfs/'):])} (R30)")
            continue
        if rel == ROMFS_IMAGE:
            try:
                with open(full, "rb") as f:
                    inside = romfs_paths(f.read())
            except (OSError, ValueError, UnicodeDecodeError, IndexError) as e:
                problems.append(f"REFUSED {rel}: cannot list its files: {getattr(e, 'strerror', None) or e}")
                continue
            for p in inside:
                if not_ours(p):
                    problems.append(f"REFUSED {rel} ({p}): {not_ours(p)} (R30: cmake/borealis.cmake's allow-list)")
                elif os.path.basename(p).lower().startswith("ff7_en") or p.lower().endswith(".lgp"):
                    problems.append(f"REFUSED {rel} ({p}): a game file's name (ff7_en* or *.lgp)")
        name = os.path.basename(rel).lower()
        if name.startswith("ff7_en") or name.endswith(".lgp"):
            problems.append(f"REFUSED {rel}: a game file's name (ff7_en* or *.lgp)")
            continue
        if name.startswith("recomp_") and name.endswith(LIFTED_SUFFIXES):
            problems.append(f"REFUSED {rel}: a lifted file (recomp_*)")
            continue
        if name.endswith(".a"):
            out, err = _run([ar, "t", full])
            if err:
                problems.append(f"REFUSED {rel}: cannot list its members: {err}")
                continue
            members = [m for m in out.splitlines() if os.path.basename(m).startswith("recomp_")]
            if members:
                problems.append(f"REFUSED {rel}: {len(members)} lifted member(s) (recomp_*): {_summary(members)}")
                continue
        if name.endswith((".a", ".o", ".obj")):
            subs, err = _defined_subs(nm, full)
            if err:
                problems.append(f"REFUSED {rel}: cannot read its symbols: {err}")
            elif subs:
                problems.append(f"REFUSED {rel}: defines {len(subs)} lifted function(s) (sub_XXXXXXXX): "
                                f"{_summary(subs)}")
    return problems


def count_archives(kit_dir):
    return sum(1 for rel, _ in _files(kit_dir) if rel.lower().endswith(".a"))


def count_objects(kit_dir):
    return sum(1 for rel, _ in _files(kit_dir) if rel.lower().endswith((".o", ".obj")))


def paths_line(paths):
    return "gate: no file may hold " + (", ".join(paths) if paths else "(no machine paths given)")


def pass_line(kit_dir):
    return (f"gate: PASS ({count_archives(kit_dir)} archives, {count_objects(kit_dir)} objects, 0 recomp_ members, "
            "0 sub_ symbols)")


def main(argv=None):
    dkp_bin = os.path.join(os.environ.get("DEVKITPRO", "/opt/devkitpro"), "devkitA64", "bin")
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("kit", help="a kit zip (kit-switch2-<VERSION>.zip) or an unpacked kit folder")
    ap.add_argument("--nm", default=os.path.join(dkp_bin, "aarch64-none-elf-nm"))
    ap.add_argument("--ar", default=os.path.join(dkp_bin, "aarch64-none-elf-ar"))
    ap.add_argument("--path", action="append", dest="paths", metavar="P",
                    help="a machine path no file may hold (repeatable; default: this repo's root and $HOME)")
    ap.add_argument("--release", action="store_true", help=f"refuse {LICENSES_TODO} (a release kit)")
    a = ap.parse_args(argv)
    paths = a.paths if a.paths else machine_paths()
    print(paths_line(paths), flush=True)
    for tool in (a.nm, a.ar):
        if not os.path.isfile(tool):
            print(f"kit_gate: {tool} not found (install devkitA64, set DEVKITPRO, or give --nm/--ar)", file=sys.stderr)
            return 1
    if os.path.isdir(a.kit):
        problems, line = gate(a.kit, a.nm, a.ar, paths, a.release), pass_line(a.kit)
    else:
        with tempfile.TemporaryDirectory(prefix="kit_gate-") as tmp:
            with zipfile.ZipFile(a.kit) as z:
                z.extractall(tmp)
            problems, line = gate(tmp, a.nm, a.ar, paths, a.release), pass_line(tmp)
    if problems:
        print("\n".join(problems))
        return 1
    print(line)
    return 0


if __name__ == "__main__":
    sys.exit(main())
