#!/usr/bin/env python3
"""The engine kit's no-game-bytes gate (ruling M4a-R7): a kit holds no part of the game.

usage: kit_gate.py <kit.zip | kit folder> [--nm NM] [--ar AR]

It refuses:
  - any archive member named recomp_* (a lifted file: `ar t`), and any loose recomp_*.c/.o/.obj file;
  - any defined symbol sub_XXXXXXXX (8 hex digits: a lifted function; `nm --defined-only` on every archive and
    object). An undefined reference is the engine calling into the player's own build, and passes;
  - any file named ff7_en* or *.lgp (the game's exe and data archives), in any case.
A file nm or ar cannot read is refused too: what is not read is not known to be clean.
It prints `gate: PASS (<n> archives, 0 recomp_ members, 0 sub_ symbols)` and exits 0, or one line
`REFUSED <file>: <why>` per problem and exits 1. A zip is unpacked to a temporary folder first.
nm and ar default to devkitA64's ($DEVKITPRO, else /opt/devkitpro). tools/nx/make_kit.py runs gate() before it
writes a kit.
"""
import argparse
import os
import re
import subprocess
import sys
import tempfile
import zipfile

SUB = re.compile(r"^sub_[0-9A-Fa-f]{8}$")
LIFTED_SUFFIXES = (".c", ".o", ".obj")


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


def gate(kit_dir, nm, ar):
    """The problems of the kit folder kit_dir, one line `REFUSED <file>: <why>` each; [] when it is clean."""
    problems = []
    for rel, full in _files(kit_dir):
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


def pass_line(kit_dir):
    return f"gate: PASS ({count_archives(kit_dir)} archives, 0 recomp_ members, 0 sub_ symbols)"


def main(argv=None):
    dkp_bin = os.path.join(os.environ.get("DEVKITPRO", "/opt/devkitpro"), "devkitA64", "bin")
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("kit", help="a kit zip (kit-switch2-<VERSION>.zip) or an unpacked kit folder")
    ap.add_argument("--nm", default=os.path.join(dkp_bin, "aarch64-none-elf-nm"))
    ap.add_argument("--ar", default=os.path.join(dkp_bin, "aarch64-none-elf-ar"))
    a = ap.parse_args(argv)
    for tool in (a.nm, a.ar):
        if not os.path.isfile(tool):
            print(f"kit_gate: {tool} not found (install devkitA64, set DEVKITPRO, or give --nm/--ar)", file=sys.stderr)
            return 1
    if os.path.isdir(a.kit):
        problems, line = gate(a.kit, a.nm, a.ar), pass_line(a.kit)
    else:
        with tempfile.TemporaryDirectory(prefix="kit_gate-") as tmp:
            with zipfile.ZipFile(a.kit) as z:
                z.extractall(tmp)
            problems, line = gate(tmp, a.nm, a.ar), pass_line(tmp)
    if problems:
        print("\n".join(problems))
        return 1
    print(line)
    return 0


if __name__ == "__main__":
    sys.exit(main())
