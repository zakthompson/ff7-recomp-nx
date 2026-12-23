#!/usr/bin/env python3
"""Per-game-mode frame statistics from an nx.log (the "nx: frames: mode ..." lines of src/nx/nx_frames.c).

  frame_report.py <nx.log> [--from LINE_RE] [--to LINE_RE]

--from starts at the first line matching the regex (inclusive), --to stops at the first line after that which
matches (exclusive). Per mode it prints windows, frames, p50 and p99 (each the median of the windows'), max, the
percentage of frames over 25 ms raw, and with movie windows left out (M3-R2: a window whose p50 is 64 to 70 ms is a
15 fps movie), then PASS or FAIL against the bar of under 1% of frames over 25 ms; a mode with movie windows only has
nothing to judge and says n/a. Exit 0 if every mode judged passes, 1 if one fails, 2 when there is nothing to judge (no
frame lines, or movies only).
"""
import argparse
import re
import statistics
import sys

BAR_PCT = 1.0
MOVIE_P50_MS = (64.0, 70.0)

FRAME_RE = re.compile(
    r"nx: frames: mode (-?\d+) n (\d+) p50 ([\d.]+)ms p99 ([\d.]+)ms max ([\d.]+)ms >25ms (\d+) \(")


def is_movie_window(p50_ms):
    return MOVIE_P50_MS[0] <= p50_ms <= MOVIE_P50_MS[1]


def analyse(lines, start=None, end=None):
    """{mode: stats} for the frame lines between the --from and --to matches."""
    started = start is None
    windows = {}
    for line in lines:
        if not started:
            if not re.search(start, line):
                continue
            started = True
        elif end is not None and re.search(end, line):
            break
        m = FRAME_RE.search(line)
        if m:
            mode = int(m.group(1))
            windows.setdefault(mode, []).append(
                (int(m.group(2)), float(m.group(3)), float(m.group(4)), float(m.group(5)), int(m.group(6))))
    out = {}
    for mode, ws in windows.items():
        frames = sum(w[0] for w in ws)
        over = sum(w[4] for w in ws)
        keep = [w for w in ws if not is_movie_window(w[1])]
        frames_ex = sum(w[0] for w in keep)
        over_ex = sum(w[4] for w in keep)
        out[mode] = {
            "windows": len(ws), "frames": frames,
            "p50": round(statistics.median(w[1] for w in ws), 2),
            "p99": round(statistics.median(w[2] for w in ws), 2),
            "max": max(w[3] for w in ws),
            "over": over, "pct_raw": 100.0 * over / frames if frames else 0.0,
            "movie_windows": len(ws) - len(keep), "movie_frames": frames - frames_ex,
            "over_ex": over_ex, "frames_ex": frames_ex,
            "pct_ex": 100.0 * over_ex / frames_ex if frames_ex else None,   # None: movies only
        }
    return out


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("log")
    ap.add_argument("--from", dest="start", metavar="LINE_RE")
    ap.add_argument("--to", dest="end", metavar="LINE_RE")
    a = ap.parse_args(argv)
    with open(a.log, errors="replace") as f:
        res = analyse(f.read().splitlines(), a.start, a.end)
    if not res:
        print("frame_report: no frame lines in the selected range", file=sys.stderr)
        return 2
    ok, judged = True, 0
    for mode in sorted(res):
        r = res[mode]
        if r["pct_ex"] is None:
            verdict = f"nothing left  n/a (bar < {BAR_PCT:g}%)"
        else:
            passed = r["pct_ex"] < BAR_PCT
            ok, judged = ok and passed, judged + 1
            verdict = (f"{r['over_ex']}/{r['frames_ex']} = {r['pct_ex']:.2f}%  {'PASS' if passed else 'FAIL'} "
                       f"(bar < {BAR_PCT:g}%)")
        print(f"mode {mode}: {r['windows']} windows, {r['frames']} frames, p50 {r['p50']:.1f} ms, p99 {r['p99']:.2f} ms, "
              f"max {r['max']:.1f} ms")
        print(f"  over 25 ms: {r['over']} ({r['pct_raw']:.2f}% raw); movie windows left out: {r['movie_windows']} "
              f"({r['movie_frames']} frames) -> {verdict}")
    if not judged:
        print("frame_report: movie windows only: nothing to judge", file=sys.stderr)
        return 2
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
