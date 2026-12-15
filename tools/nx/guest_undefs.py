#!/usr/bin/env python3
"""The game objects' external undefined symbols: what the lifted code calls in the runtime (libc and math, the recomp
runtime's g_* registers and recomp_* helpers, the engine's ff7_* entry points).

usage: guest_undefs.py <obj_dir> [--nm NM]

It reads every *.o in obj_dir with `nm` (llvm-nm or devkitA64's), and prints, sorted, one per line, each symbol some
object references as a strong undefined (nm type U) and no object defines. A weak undefined (w) is left out: it pulls
no archive member in today's link, so the kit's `-r` step (tools/nx/make_runtime_block.py) must not -u it either.
The output is tools/nx/guest_undefs.txt, which holds symbol names only (no game code or data).
It exits 1, naming them, if the list holds one of the six names the kit wraps (WRAPPED): the final link passes no
--wrap, so a game reference to one would reach the unwrapped function.
"""
import argparse
import os
import subprocess
import sys

# the six -Wl,--wrap= names of today's link (src/nx/CMakeLists.txt); the runtime block applies them at its -r step
WRAPPED = ("exit", "_exit", "abort", "threadCreate", "threadClose", "pthread_create")
BATCH = 200   # objects per nm call (the command line stays short on every OS)


class UndefsError(Exception):
    """nm failed, or its output was not understood."""


def parse_nm(text):
    """(strong undefined names, defined names) from `nm -P` (POSIX format: "name type [value size]") output. A line
    ending in ':' names the next object and is skipped."""
    undef, defined = set(), set()
    for line in text.splitlines():
        parts = line.split()
        if not parts or line.endswith(":"):
            continue
        if len(parts) < 2:
            raise UndefsError(f"unexpected nm line: {line!r}")
        name, kind = parts[0], parts[1]
        if kind == "U":
            undef.add(name)
        elif kind in ("w", "v"):   # weak undefined: no archive pull
            continue
        else:
            defined.add(name)
    return undef, defined


def guest_undefs(obj_dir, nm):
    """The sorted external strong undefined symbols of obj_dir's *.o files."""
    objs = sorted(os.path.join(obj_dir, f) for f in os.listdir(obj_dir) if f.endswith(".o"))
    if not objs:
        raise UndefsError(f"no *.o in {obj_dir}")
    undef, defined = set(), set()
    for i in range(0, len(objs), BATCH):
        r = subprocess.run([nm, "-P"] + objs[i:i + BATCH], capture_output=True, text=True)
        if r.returncode != 0:
            raise UndefsError(f"{nm} failed: {r.stderr.strip()}")
        u, d = parse_nm(r.stdout)
        undef |= u
        defined |= d
    return sorted(undef - defined)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("obj_dir", help="the game objects (the builder's compile output)")
    ap.add_argument("--nm", default="llvm-nm", help="nm to use (default: llvm-nm on PATH)")
    a = ap.parse_args(argv)
    try:
        names = guest_undefs(a.obj_dir, a.nm)
    except (UndefsError, OSError) as e:
        print(f"guest_undefs: {e}", file=sys.stderr)
        return 1
    bad = [n for n in names if n in WRAPPED]
    if bad:
        print(f"guest_undefs: the game objects reference {', '.join(bad)}: a wrapped name (the final link passes no "
              "--wrap)", file=sys.stderr)
        return 1
    sys.stdout.write("".join(n + "\n" for n in names))
    return 0


if __name__ == "__main__":
    sys.exit(main())
