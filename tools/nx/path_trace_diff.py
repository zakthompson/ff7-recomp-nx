#!/usr/bin/env python3
"""Compare the path mappings of two runs (S1c Task 3: the path index on and off must map every path the same).

usage: python3 -I tools/nx/path_trace_diff.py LOG_A LOG_B

Each log is a run's stderr with FF7_PATH_TRACE=1 (tools/run_headless_mac.sh's logs/headless-mac-N.log): its "[path] "
lines (src/hle/ff7_paths.c: "[path] <guest> -> <host>[ (mod)| (host)| (new)]" and "[path] cwd ..."). Each run has its
own run folder, so the game folder (the "game dir <X>" line) is written <game> in both, and its parent <game>/.. (the
mods and the mod cache sit beside it in an --m3 mods run). A run folder reached through a symlinked parent (build/ is
one) is the same folder: any path ending in the run folder's own name (run.XXXXXX, runmods.XXXXXX) counts as it, in
any case (FFNx lower-cases some paths it builds). The lines are compared as multisets (the order of FFNx's loader
threads varies).

Exit 0 when they are equal; else 1, with the first 20 differences ("-" only in A, "+" only in B, with the counts).
"""
import re
import sys
from collections import Counter

GAME_DIR = re.compile(r"\bgame dir (\S+)")
RUN_DIR = re.compile(r"^run\w*\.\w+$")   # run.XXXXXX, runmods.XXXXXX


def game_dir(lines):
    for line in lines:
        m = GAME_DIR.search(line)
        if m:
            return m.group(1).rstrip("/")
    return None


def normaliser(game):
    """a function that writes a [path] line with the run's own folders as <game> and <game>/.."""
    if not game:
        return lambda s: s
    comps = game.split("/")
    run_at = next((i for i in range(len(comps) - 1, -1, -1) if RUN_DIR.match(comps[i])), None)
    subs = []
    if run_at is None:
        # no run folder in it: the game folder and its parent as written
        subs.append((re.compile(re.escape(game) + r"(?=[/\\\s]|$)", re.I), "<game>"))
        parent = game.rsplit("/", 1)[0]
        if parent:
            subs.append((re.compile(re.escape(parent) + r"(?=[/\\\s]|$)", re.I), "<game>/.."))
    else:
        # the game folder is <anything>/run.XXXXXX[/game]: the longest tail first, then the run folder itself
        tail = comps[run_at:]
        for j in range(len(tail), 0, -1):
            pat = r"[^\s]*/" + re.escape("/".join(tail[:j])) + r"(?=[/\\\s]|$)"
            subs.append((re.compile(pat, re.I), "<game>" + "/.." * (len(tail) - j)))

    def norm(s):
        for rx, rep in subs:
            s = rx.sub(rep, s)
        return s
    return norm


def path_lines(path):
    with open(path, encoding="utf-8", errors="replace") as f:
        lines = f.read().splitlines()
    norm = normaliser(game_dir(lines))
    out = Counter()
    for line in lines:
        at = line.find("[path] ")
        if at >= 0:
            out[norm(line[at:])] += 1
    return out


def main(argv):
    if len(argv) != 3:
        print(__doc__.strip().splitlines()[2], file=sys.stderr)
        return 2
    a, b = path_lines(argv[1]), path_lines(argv[2])
    diffs = []
    for line in sorted(set(a) | set(b)):
        if a[line] != b[line]:
            sign = "-" if a[line] > b[line] else "+"
            diffs.append(f"{sign} {line}   (A {a[line]}, B {b[line]})")
    print(f"path_trace_diff: A {sum(a.values())} lines ({len(a)} distinct), B {sum(b.values())} ({len(b)} distinct)")
    if not diffs:
        print("path_trace_diff: equal")
        return 0
    print(f"path_trace_diff: {len(diffs)} differ; the first {min(20, len(diffs))}:")
    for d in diffs[:20]:
        print("  " + d)
    return 1


if __name__ == "__main__":
    sys.exit(main(sys.argv))
