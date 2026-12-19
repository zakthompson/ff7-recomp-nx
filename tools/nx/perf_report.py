#!/usr/bin/env python3
"""FF7_PERF=1's summary from an nx.log (the "nx: perf: ..." lines of src/nx/nx_perf.c, S1c).

  perf_report.py <nx.log> [--from LINE_RE] [--to LINE_RE]

Per game mode, and inside a mode per apm configuration tag (FF7_PERF_APM_ALT tags each battle's windows with the
configuration in effect; untagged windows are "-"): windows, drawn and undrawn frames; for work, limit, bgfx.frame,
rt submit, flip, cmds, waitSubmit and gpu the frame-weighted average and the p95 of the windows' maxima; resource and
io totals; the interpreter's calls, steps and time and its top functions summed over the windows. Then the sys lines
(clocks and apm configurations seen, cpu% and idle% averages, the audio mix, underruns), the apm experiment's own
lines, and the battle clock split: mode 1's windows per configuration side by side.
--from starts at the first line matching the regex (inclusive), --to stops at the first line after that which
matches (exclusive). Exit 0, or 2 when there are no perf lines.
"""
import argparse
import math
import re
import sys

STAT = r"(-/-|[\d.]+/[\d.]+)"
AVG = r"(-|[\d.]+)"
MODE_RE = re.compile(
    r"nx: perf: mode (-?\d+) n (\d+) undrawn (\d+) \| work " + STAT + r" limit " + AVG + r" bgfx\.frame " + STAT +
    r" \| rt submit " + STAT + r" flip " + STAT + r" cmds " + STAT + r" waitSubmit " + AVG + r" \| gpu " + STAT +
    r" \| draws (-|\d+)(?: \| apm (0x[0-9A-F]{8}|mixed))?\s*$")
RES_RE = re.compile(
    r"nx: perf: mode (-?\d+) res: tex\+ (\d+) ([\d.]+)MB (\d+)ms \(rt (\d+)ms\) upd (\d+) ([\d.]+)MB (\d+)ms "
    r"prog\+ (\d+) shader\+ (\d+) (\d+)ms \| io open (\d+) ([\d.]+)ms stat (\d+) ([\d.]+)ms extract (\d+) ([\d.]+)MB "
    r"(\d+)ms reads (\d+) ([\d.]+)MB (\d+)ms max (\d+)ms decode (\d+) (\d+)ms")
INTERP_RE = re.compile(
    r"nx: perf: mode (-?\d+) interp: (\d+) fn ([\d.]+[KM]?) calls ([\d.]+[KM]?) steps ([\d.]+)ms max ([\d.]+)ms"
    r"(?: \((\d+) calls of further functions not named\))?(?:; top((?: 0x[0-9A-F]{8} [\d.]+ms)+))?")
SYS_RE = re.compile(
    r"nx: perf: sys (\S+)/(\S+)/(\S+) MHz apm conf (\S+) (handheld|docked|-) \| cpu% game (\S+) render (\S+) main (\S+) "
    r"feeder (\S+) \| idle% c0 (\S+) c1 (\S+) c2 (\S+) \| audio mix (\S+) ms per 10 ms block, underruns (\d+)")
APM_RE = re.compile(r"nx: perf: apm .*")
GPU_RE = re.compile(r"nx: perf: gpu timer.*")

TIMED = ("work", "limit", "frame", "submit", "flip", "cmds", "wait_submit", "gpu")
LABEL = {"work": "work", "limit": "limit", "frame": "bgfx.frame", "submit": "submit", "flip": "flip", "cmds": "cmds",
         "wait_submit": "waitSubmit", "gpu": "gpu"}
RES_KEYS = ("tex_n", "tex_mb", "tex_ms", "tex_rt_ms", "upd_n", "upd_mb", "upd_ms", "prog_n", "shader_n", "progshader_ms",
            "open_n", "open_ms", "stat_n", "stat_ms", "extract_n", "extract_mb", "extract_ms", "read_n", "read_mb",
            "read_ms", "read_max_ms", "decode_n", "decode_ms")


def count(text):
    """nx_perf_count_text's "950", "12.3K", "1.1M" back to a number"""
    if text.endswith("M"):
        return float(text[:-1]) * 1e6
    if text.endswith("K"):
        return float(text[:-1]) * 1e3
    return float(text)


def stat(text):
    """("avg", "max") in ms, or None for "-/-" or "-" """
    if text in ("-", "-/-"):
        return None
    parts = text.split("/")
    return (float(parts[0]), float(parts[1]) if len(parts) > 1 else None)


def p95(values):
    """nearest rank"""
    if not values:
        return None
    v = sorted(values)
    return v[max(0, math.ceil(0.95 * len(v)) - 1)]


def new_group():
    g = {"windows": 0, "frames": 0, "undrawn": 0, "draws": [], "fns": {}, "interp_calls": 0.0, "interp_steps": 0.0,
         "interp_ms": 0.0, "interp_max": 0.0, "fn_lost": 0}
    for k in TIMED:
        g[k] = {"wsum": 0.0, "w": 0, "maxes": []}
    for k in RES_KEYS:
        g[k] = 0.0
    return g


def analyse(lines, start=None, end=None):
    """{"modes": {mode: {tag: group}}, "sys": [...], "apm": [lines], "gpu": [lines]}"""
    started = start is None
    modes = {}
    sys_lines, apm_lines, gpu_lines = [], [], []
    current = {}   # mode -> the group its latest mode line went to (its res and interp lines follow it)
    for line in lines:
        if not started:
            if not re.search(start, line):
                continue
            started = True
        elif end is not None and re.search(end, line):
            break
        m = MODE_RE.search(line)
        if m:
            mode, frames = int(m.group(1)), int(m.group(2))
            tag = m.group(13) or "-"
            g = modes.setdefault(mode, {}).setdefault(tag, new_group())
            current[mode] = g
            g["windows"] += 1
            g["frames"] += frames
            g["undrawn"] += int(m.group(3))
            for key, grp in zip(TIMED, (4, 5, 6, 7, 8, 9, 10, 11)):
                s = stat(m.group(grp))
                if s is None:
                    continue
                g[key]["wsum"] += s[0] * frames
                g[key]["w"] += frames
                if s[1] is not None:
                    g[key]["maxes"].append(s[1])
            if m.group(12) != "-":
                g["draws"].append(int(m.group(12)))
            continue
        m = RES_RE.search(line)
        if m:
            g = current.get(int(m.group(1)))
            if g is not None:
                for key, val in zip(RES_KEYS, m.groups()[1:]):
                    if key == "read_max_ms":
                        g[key] = max(g[key], float(val))
                    else:
                        g[key] += float(val)
            continue
        m = INTERP_RE.search(line)
        if m:
            g = current.get(int(m.group(1)))
            if g is not None:
                g["interp_calls"] += count(m.group(3))
                g["interp_steps"] += count(m.group(4))
                g["interp_ms"] += float(m.group(5))
                g["interp_max"] = max(g["interp_max"], float(m.group(6)))
                g["fn_lost"] += int(m.group(7) or 0)
                for va, ms in re.findall(r"(0x[0-9A-F]{8}) ([\d.]+)ms", m.group(8) or ""):
                    g["fns"][va] = g["fns"].get(va, 0.0) + float(ms)
            continue
        m = SYS_RE.search(line)
        if m:
            sys_lines.append(m.groups())
            continue
        m = APM_RE.search(line)
        if m:
            apm_lines.append(m.group(0))
            continue
        m = GPU_RE.search(line)
        if m:
            gpu_lines.append(m.group(0))
    return {"modes": modes, "sys": sys_lines, "apm": apm_lines, "gpu": gpu_lines}


def avg_of(g, key):
    t = g[key]
    return t["wsum"] / t["w"] if t["w"] else None


def fmt(v, digits=1):
    return "-" if v is None else f"{v:.{digits}f}"


def timed_text(g):
    out = []
    for key in TIMED:
        a, p = avg_of(g, key), p95(g[key]["maxes"])
        out.append(f"{LABEL[key]} {fmt(a)}" + ("" if key in ("limit", "wait_submit") else f"/{fmt(p)}"))
    return " ".join(out)


def group_lines(mode, tag, g):
    draws = f"{sum(g['draws']) / len(g['draws']):.0f}" if g["draws"] else "-"
    head = f"mode {mode}" + ("" if tag == "-" else f" apm {tag}")
    top = sorted(g["fns"].items(), key=lambda kv: -kv[1])[:5]
    return [
        f"{head}: {g['windows']} windows, {g['frames']} frames, undrawn {g['undrawn']}, draws {draws}",
        f"  avg/p95 of window max (ms): {timed_text(g)}",
        f"  res: tex+ {g['tex_n']:.0f} {g['tex_mb']:.1f}MB {g['tex_ms']:.0f}ms (rt {g['tex_rt_ms']:.0f}ms) "
        f"upd {g['upd_n']:.0f} {g['upd_mb']:.1f}MB {g['upd_ms']:.0f}ms prog+ {g['prog_n']:.0f} shader+ "
        f"{g['shader_n']:.0f} {g['progshader_ms']:.0f}ms",
        f"  io: open {g['open_n']:.0f} {g['open_ms']:.1f}ms stat {g['stat_n']:.0f} {g['stat_ms']:.1f}ms extract "
        f"{g['extract_n']:.0f} {g['extract_mb']:.1f}MB {g['extract_ms']:.0f}ms reads {g['read_n']:.0f} "
        f"{g['read_mb']:.1f}MB {g['read_ms']:.0f}ms (max {g['read_max_ms']:.0f}ms) decode {g['decode_n']:.0f} "
        f"{g['decode_ms']:.0f}ms",
        f"  interp: {g['interp_calls']:.0f} calls {g['interp_steps']:.0f} steps {g['interp_ms']:.1f}ms "
        f"(max {g['interp_max']:.1f}ms)" + (f", {g['fn_lost']} calls not named" if g["fn_lost"] else "") +
        ("; top " + " ".join(f"{va} {ms:.1f}ms" for va, ms in top) if top else ""),
    ]


def num_avg(values):
    nums = [float(v) for v in values if v != "-"]
    return sum(nums) / len(nums) if nums else None


def sys_lines_text(rows):
    if not rows:
        return ["sys: no sys lines"]
    clocks = sorted({f"{r[0]}/{r[1]}/{r[2]} MHz {r[4]}" for r in rows})
    confs = sorted({r[3] for r in rows})
    cpu = " ".join(f"{name} {fmt(num_avg(r[i] for r in rows), 0)}"
                   for name, i in (("game", 5), ("render", 6), ("main", 7), ("feeder", 8)))
    idle = " ".join(f"c{c} {fmt(num_avg(r[9 + c] for r in rows), 0)}" for c in range(3))
    mixes = [stat(r[12]) for r in rows]
    mixes = [m for m in mixes if m]
    mix = (f"{sum(m[0] for m in mixes) / len(mixes):.1f} avg, {max(m[1] for m in mixes):.1f} max ms per block"
           if mixes else "-")
    return [f"sys: {len(rows)} windows; clocks {', '.join(clocks)}; apm conf {', '.join(confs)}",
            f"  cpu% avg: {cpu} | idle% avg: {idle} | audio mix {mix}, underruns {sum(int(r[13]) for r in rows)}"]


def battle_split(modes):
    """mode 1's windows per apm tag: the clock experiment's paired comparison"""
    tags = modes.get(1, {})
    if len(tags) < 2:
        return []
    out = ["battle clock split (mode 1): tag windows frames | work avg/p95max | bgfx.frame avg/p95max | gpu avg/p95max"]
    for tag in sorted(tags):
        g = tags[tag]
        cells = " | ".join(f"{fmt(avg_of(g, k))}/{fmt(p95(g[k]['maxes']))}" for k in ("work", "frame", "gpu"))
        label = {"-": "- (docked or untagged)", "mixed": "mixed (a switch inside the window)"}.get(tag, tag)
        out.append(f"  {label:10s} {g['windows']:4d} {g['frames']:6d} | {cells}")
    return out


def report(r):
    out = []
    for line in r["gpu"][:1]:
        out.append(line)
    for mode in sorted(r["modes"]):
        for tag in sorted(r["modes"][mode]):
            out.extend(group_lines(mode, tag, r["modes"][mode][tag]))
    out.extend(sys_lines_text(r["sys"]))
    if r["apm"]:
        out.append("apm experiment:")
        out.extend("  " + a for a in r["apm"])
    out.extend(battle_split(r["modes"]))
    return out


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("log")
    ap.add_argument("--from", dest="start")
    ap.add_argument("--to", dest="end")
    a = ap.parse_args(argv)
    with open(a.log, errors="replace") as f:
        r = analyse(f.read().splitlines(), a.start, a.end)
    if not r["modes"]:
        print("perf_report: no 'nx: perf: mode' lines (FF7_PERF=1 not set?)", file=sys.stderr)
        return 2
    print("\n".join(report(r)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
