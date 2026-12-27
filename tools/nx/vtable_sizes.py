#!/usr/bin/env python3
"""One class, one table: no C++ class in a program has its virtual table in two sizes (0.2.2, after 0.2.1's crash at Play).

Two copies of a library with one class of the same name and different members compile and link without a word: the linker
keeps one copy of each inline function and table, and the code made for the other one calls the wrong function. FFNx and
the launcher each had a TOML parser like that. Two sizes of one table (_ZTV...) are the sign of it that object files show;
a class that differs in its data members alone, or has no virtual function, is not found.

usage: vtable_sizes.py <link map> [--dir DIR] [--nm NM]
  <link map>  GNU ld's -Map: the objects it loaded and the archives' members it took are the program. What else lies in
              the build folder does not count
  --dir       the folder the link ran in, which the map's paths start from (default: the map's own)
  --nm        default $DEVKITPRO/devkitA64/bin/aarch64-none-elf-nm (DEVKITPRO defaults to /opt/devkitpro)

Exit 0: every table has one size (a PASS line); 1: a FAIL line for each that has not, with who has which; 2: it could not
be checked (no map, a file of the link is gone, nm failed, no table read); 64: usage.

tools/nx/make_runtime_block.py calls check() on the runtime block's map, so tools/nx/build_kit.sh makes no kit of such a
program, for either console: the block has all of the program's C++, as every player's link takes it (the player's build
adds only the game's C).
"""
import argparse
import collections
import os
import re
import subprocess
import sys

MEMBER = re.compile(r"^(\S.*?\.a)\(([^()]+)\)(?:\s|$)")   # "lib/libx.a(y.o)   who asked for it": not indented
# nm -A -P: "libx.a[y.o]: name type value size", "y.o: name type value size"
SYMBOL = re.compile(r"^(.+?)(?:\[([^\[\]]+)\])?: (_ZTV\S+) ([A-Zu]) [0-9a-fA-F]+ ([0-9a-fA-F]+)$")


def inputs(text):
    """(objects, {archive: its members taken}) of a link, from its map's text"""
    objects, archives = [], collections.defaultdict(set)
    lines = iter(text.splitlines())
    if any(line.startswith("Archive member included") for line in lines):   # the list after it, up to the next heading
        for line in lines:
            m = MEMBER.match(line)
            if m:
                archives[m.group(1)].add(m.group(2))
            elif line and not line[0].isspace():
                break
    for path in re.findall(r"^LOAD (\S.*)$", text, re.M):
        if path != "linker stubs" and not path.endswith(".a") and path not in objects:
            objects.append(path)
    return objects, archives


def tables(nm, folder, objects, archives):
    """{table's name: {size: who defines it so}} of these inputs; RuntimeError when one cannot be read"""
    found = collections.defaultdict(lambda: collections.defaultdict(set))
    for path in objects + sorted(archives):
        r = subprocess.run([nm, "-A", "-P", "--defined-only", path], cwd=folder, capture_output=True, text=True, errors="replace")
        if r.returncode != 0:
            raise RuntimeError(f"nm {path}: {r.stderr.strip()[:300]}")
        for line in r.stdout.splitlines():
            m = SYMBOL.match(line) if "_ZTV" in line else None
            if m and (path not in archives or m.group(2) in archives[path]):
                member = f"({m.group(2)})" if m.group(2) else ""
                found[m.group(3)][int(m.group(5), 16)].add(os.path.basename(path) + member)
    return found


def check(map_path, folder, nm):
    """(a line for each class whose table has two sizes, how much was read) of the link that wrote map_path, run in folder;
    RuntimeError or OSError when it cannot be checked"""
    with open(map_path, encoding="utf-8", errors="replace") as f:
        objects, archives = inputs(f.read())
    found = tables(nm, folder, objects, archives)
    read = f"{len(found)} classes' tables in {len(objects)} objects and {len(archives)} archives"
    if not found:
        raise RuntimeError(f"{map_path}: {read}: not the link of a C++ program, or its map's format changed")
    bad = []
    for name, sizes in sorted(found.items()):
        if len(sizes) > 1:
            who = (f"{size} bytes in {', '.join(sorted(w)[:3])}{' and others' if len(w) > 3 else ''}" for size, w in sorted(sizes.items()))
            bad.append(f"{name}: {'; '.join(who)}")
    return bad, read


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("map")
    ap.add_argument("--dir")
    ap.add_argument("--nm", default=os.path.join(os.environ.get("DEVKITPRO") or "/opt/devkitpro", "devkitA64", "bin",
                                                 "aarch64-none-elf-nm"))
    try:
        a = ap.parse_args(argv)
    except SystemExit as e:
        return 64 if e.code else 0
    try:
        bad, read = check(a.map, a.dir or os.path.dirname(os.path.abspath(a.map)), a.nm)
    except (OSError, RuntimeError) as e:
        print(f"vtable_sizes: {e}", file=sys.stderr)
        return 2
    for line in bad:
        print("FAIL " + line)
    if not bad:
        print(f"PASS  {read}: one size each")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
