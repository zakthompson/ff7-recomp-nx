#!/usr/bin/env python3
"""The OpenGL driver's buffer code in a Switch 1 link is ours, once (S1c Task 32).

src/nx/libdrm_nouveau/source/nouveau.c is linked as an object file and defines every symbol of the installed
libdrm_nouveau.a's nouveau.o, so the linker must not take that member; the archive's other objects (pushbuf.o, which sends
the commands, and bomap.o) must still come from it. Read from the link's map (GNU ld's), where every input section names
the file it came from.

usage: test_gl_driver_object.py <map>   (tools/nx/build_nx.sh on the game's map, tools/nx/build_kit.sh on the runtime
block's, whose object every player's link takes). Exit 0 = PASS; 1 = a FAIL line for each failed check; 64 = usage.
Run by pytest it checks itself on small maps.
"""
import re
import sys

OURS = re.compile(r"libdrm_nouveau/source/nouveau\.(?:c\.)?o(?:bj)?$")
POOL = re.compile(r"/nx_gl_bocache\.(?:c\.)?o(?:bj)?$")
ARCHIVE = "libdrm_nouveau.a"
# what Mesa and pushbuf.o call: a section of each, from ours
CALLED = ("nouveau_bo_new", "nouveau_bo_ref", "nouveau_bo_map", "nouveau_bo_wait", "nouveau_bo_name_get", "nouveau_device_new",
          "nouveau_device_del")


def check(text):
    """the failures' texts (an empty list: passed)"""
    bad = []
    members = set(re.findall(re.escape(ARCHIVE) + r"\((\w+\.o)\)", text))
    if "nouveau.o" in members:
        bad.append(f"the link took {ARCHIVE}(nouveau.o): the library's own buffer code is in, beside ours or in its place")
    for m in ("pushbuf.o", "bomap.o"):
        if m not in members:
            bad.append(f"the link took no {ARCHIVE}({m}): is this a Switch 1 link?")
    # " .text.nouveau_bo_new\n   0xADDR  0xSIZE path" or on one line; a discarded section has address 0 (the -r link's have
    # address 0 too: there the size says it)
    owner = {}
    for name, size, path in re.findall(r"^ \.text\.(nouveau_\w+)\s+0x[0-9a-f]+\s+0x([0-9a-f]+) (\S.*)$", text, re.M):
        if int(size, 16):
            owner.setdefault(name, set()).add(path.strip())
    for name in CALLED:
        paths = owner.get(name, set())
        if not paths:
            bad.append(f"no section .text.{name} in the map")
        elif len(paths) > 1 or not OURS.search(next(iter(paths))):
            bad.append(f"{name} comes from {', '.join(sorted(paths))}")
    if not re.search(r"^LOAD \S*nx_gl_bocache\.(?:c\.)?o(?:bj)?$", text, re.M) and not any(
            POOL.search(p) for p in re.findall(r"0x[0-9a-f]+ (\S.*)$", text, re.M)):
        bad.append("nx_gl_bocache.o is not in the link")
    return bad


def main(argv):
    if len(argv) != 2:
        print(f"usage: {argv[0]} <link map>", file=sys.stderr)
        return 64
    try:
        with open(argv[1], encoding="utf-8", errors="replace") as f:
            bad = check(f.read())
    except OSError as e:
        bad = [f"cannot read the map: {e}"]
    for b in bad:
        print("FAIL " + b)
    if not bad:
        print(f"PASS  the OpenGL driver's buffer code is src/nx/libdrm_nouveau's; {ARCHIVE} gives the rest without its nouveau.o")
    return 1 if bad else 0


# ---- the check on small maps ----

def _map(ours=True, theirs=False):
    lines = ["Archive member included to satisfy reference by file (symbol)", "",
             "/p/libdrm_nouveau.a(pushbuf.o)", "/p/libdrm_nouveau.a(bomap.o)", ""]
    where = []
    if ours:
        where.append("CMakeFiles/nx_drm_nouveau.dir/libdrm_nouveau/source/nouveau.o")
        lines.append("LOAD CMakeFiles/nx_drm_nouveau.dir/nx_gl_bocache.o")
    if theirs:
        where.append("/p/libdrm_nouveau.a(nouveau.o)")
    for w in where:
        for n in CALLED:
            lines += [f" .text.{n}", f"                0x0000000000012340       0x7c {w}"]
    return "\n".join(lines) + "\n"


def test_ours_alone():
    assert check(_map()) == []


def test_the_archives_member_is_refused():
    assert any("nouveau.o): the library's own" in b for b in check(_map(theirs=True)))
    bad = check(_map(ours=False, theirs=True))
    assert any(b.startswith("nouveau_bo_new comes from /p/libdrm_nouveau.a(nouveau.o)") for b in bad)
    assert "nx_gl_bocache.o is not in the link" in bad


def test_not_a_switch1_link():
    assert len(check("LOAD x.o\n")) >= 9


if __name__ == "__main__":
    sys.exit(main(sys.argv))
