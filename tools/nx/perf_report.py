#!/usr/bin/env python3
"""FF7_PERF=1's summary from an nx.log (the "nx: perf: ..." lines of src/nx/nx_perf.c, S1c).

  perf_report.py <nx.log> [--from LINE_RE] [--to LINE_RE]

Per game mode, and inside a mode per tag (FF7_PERF_APM_ALT tags each battle's windows with the apm configuration in
effect, FF7_GL_NOFINISH every window with "finish keep|skip|mixed"; untagged windows are "-"): windows, drawn and
undrawn frames; for work, limit, bgfx.frame, rt submit, flip, swap, finish, cmds, waitSubmit and gpu the
frame-weighted average and the p95 of the windows' maxima; the render thread's swap-to-swap intervals per bucket;
an external world
mesh's copies drawn (kept, shadow; S1c Task 19); resource and io totals; the interpreter's calls, steps and time and its top functions summed over the windows. Then
the sys lines (clocks and apm configurations seen, cpu% and idle% averages, the render thread's cores, the audio mix,
underruns), the GPU timer's rate check, the experiments' own lines, Switch 1's battle clock (FF7_BATTLE_CLOCK, S1c Task
14: its "nx: battle clock: ..." lines and a summary per battle: boosts, seconds at 460.8 MHz, frames judged), and the
two splits: mode 1's windows per apm
configuration (battle clock split) and per glFinish state (battle finish split), side by side; before them Switch 1's
CPU boost (FF7_LOAD_BOOST, S1c Task 21): its "nx: load boost: ..." lines, the length of
the stalls per mode and of the battle entries, boosted against not (with FF7_PERF=1's stall lines), and, when a frame was
boosted, the same for the hitch frames alone. Last the hitches (a
game frame, or the render frame made of it, over 50 ms; "nx: perf: hitch ..." lines): a count per mode with the file
calls' average time and failures (and, from S1c Task 18, the writes, closes and seeks, the battle's .p
regeneration "pgen" and the .p files served from memory "pmem"), the slowest ten (by the game frame, or its own render frame when longer; with the
render maxima of the two frames before its own, which a long bgfx.frame waited on), the failed file calls of the named
slowest by path prefix (the first two folders), and the bgfx command types of the render frames over 50 ms.
Logs from before the swap/finish split and the present buckets (the first measurement build), from before the
failed-open count and the hitch lines, hitch rt lines without the "prev" group, and hitch files lines without the
write/close/seek and pgen/pmem parts, or hitch lines without the boost and after parts, still parse.
--from starts at the first line matching the regex (inclusive), --to stops at the first line after that which
matches (exclusive). Exit 0, or 2 when there are no perf lines.
"""
import argparse
import math
import re
import statistics
import sys

STAT = r"(?:-/-|[\d.]+/[\d.]+)"
AVG = r"(?:-|[\d.]+)"
MODE_RE = re.compile(
    r"nx: perf: mode (?P<mode>-?\d+) n (?P<n>\d+) undrawn (?P<undrawn>\d+) \| work (?P<work>" + STAT + r") limit (?P<limit>" +
    AVG + r") bgfx\.frame (?P<frame>" + STAT + r") \| rt submit (?P<submit>" + STAT + r") flip (?P<flip>" + STAT +
    r")(?: swap (?P<swap>" + STAT + r") finish (?P<finish>" + STAT + r"))? cmds (?P<cmds>" + STAT +
    r") waitSubmit (?P<wait_submit>" + AVG + r") \| gpu (?P<gpu>" + STAT + r") \| draws (?P<draws>-|\d+)"
    r"(?: \| present (?P<present>-|\d+/\d+/\d+/\d+/\d+))?(?: \| wmesh kept (?P<wkept>\d+) shadow (?P<wshadow>\d+) of (?P<wof>\d+))?"
    r"(?: \| terrain (?P<terrain>" + STAT + r") blocks (?P<tblocks>[\d.]+))?"
    r"(?: \| lit (?P<lset>lean|ffnx|both): lean (?P<llean>[\d.]+) full (?P<lfull>[\d.]+) box (?P<lbox>\d+))?(?: \| apm (?P<apm>0x[0-9A-F]{8}|mixed))?"
    r"(?: \| finish (?P<fin>skip|keep|mixed))?\s*$")
RES_RE = re.compile(
    r"nx: perf: mode (-?\d+) res: tex\+ (\d+) ([\d.]+)MB (\d+)ms \(rt (\d+)ms\) upd (\d+) ([\d.]+)MB (\d+)ms "
    r"prog\+ (\d+) shader\+ (\d+) (\d+)ms \| io open (\d+) ([\d.]+)ms(?: \(failed (\d+)\))? stat (\d+) ([\d.]+)ms extract (\d+) ([\d.]+)MB "
    r"(\d+)ms reads (\d+) ([\d.]+)MB (\d+)ms max (\d+)ms decode (\d+) (\d+)ms")
INTERP_RE = re.compile(
    r"nx: perf: mode (-?\d+) interp: (\d+) fn ([\d.]+[KM]?) calls ([\d.]+[KM]?) steps ([\d.]+)ms max ([\d.]+)ms"
    r"(?: \((\d+) calls of further functions not named\))?(?:; top((?: 0x[0-9A-F]{8} [\d.]+ms)+))?")
SYS_RE = re.compile(
    r"nx: perf: sys (\S+)/(\S+)/(\S+) MHz apm conf (\S+) (handheld|docked|-) \| cpu% game (\S+) render (\S+)"
    r"(?: \(core (\S+), by core (\S+)/(\S+)/(\S+)\))? main (\S+) "
    r"feeder (\S+) \| idle% c0 (\S+) c1 (\S+) c2 (\S+) \| audio mix (\S+) ms per 10 ms block, underruns (\d+)")
SYS_KEYS = ("cpu", "gpu", "emc", "conf", "dock", "game", "render", "core", "rc0", "rc1", "rc2", "main", "feeder", "i0",
            "i1", "i2", "mix", "underruns")
APM_RE = re.compile(r"nx: perf: apm .*")
FIN_RE = re.compile(r"nx: perf: glfinish.*")
BCLK_RE = re.compile(r"nx: battle clock: .*")
BCLK_BATTLE_RE = re.compile(r"nx: battle clock: battle (\d+): 384 MHz, boosted (\d+) time\(s\), ([\d.]+) s at 460\.8 MHz"
                            r"(?:, (\d+) frame\(s\) judged)?$")
BOOST_RE = re.compile(r"nx: load boost: .*")
BOOST_STALL_RE = re.compile(
    r"nx: load boost: stall (\d+): (?:length ([\d.]+) ms|cut short), (not boosted|boosted)(?:, at the cap)?, "
    r"mode (-?\d+) battle (-?\d+) #(\d+), gap (?:([\d.]+) ms|-), after (\d+) max ([\d.]+) ms")
BOOST_JOIN_MS = 100.0   # stalls of one mode and battle closer than this are one load in two
BOOST_RUN_RE = re.compile(r"nx: load boost: this run: \d+ stall\(s\), (\d+) boosted, ([\d.]+) s boosted")
GPU_RE = re.compile(r"nx: perf: gpu timer.*")
HITCH_RE = re.compile(
    r"nx: perf: hitch mode (?P<mode>-?\d+) field (?P<field>-|\d+) battle (?P<battle>-|\d+) frame (?P<frame>[\d.]+) ms \| "
    r"work (?P<work>[\d.]+) limit (?P<limit>[\d.]+) bgfx\.frame (?P<bfr>[\d.]+) \| timed (?P<timed>[\d.]+) "
    r"unattributed (?P<unattr>[\d.]+)"
    r"(?: \| boost (?:on|off) (?P<boost>[\d.]+) \| after (?P<after_n>\d+) max (?P<after>[\d.]+))?")
HFILES_RE = re.compile(r"nx: perf: hitch files: (.*)")
HRT_RE = re.compile(r"nx: perf: hitch rt: (.*)")
HFILE_RE = re.compile(r"nx: perf: hitch file ([\d.]+) (\S+) (ok|fail) (.*?)\s*$")
HLOST_RE = re.compile(r"nx: perf: (\d+) hitch\(es\) not logged")
FILE_KINDS = ("fopen", "stat", "access", "find", "scan")

TIMED = ("work", "limit", "frame", "submit", "flip", "swap", "finish", "cmds", "wait_submit", "gpu")
LABEL = {"work": "work", "limit": "limit", "frame": "bgfx.frame", "submit": "submit", "flip": "flip", "swap": "swap",
         "finish": "finish", "cmds": "cmds", "wait_submit": "waitSubmit", "gpu": "gpu"}
PRESENT = ("<=17.5", "<=25", "<=34", "<=50", ">50")   # nx_perf.c's present buckets, ms
RES_KEYS = ("tex_n", "tex_mb", "tex_ms", "tex_rt_ms", "upd_n", "upd_mb", "upd_ms", "prog_n", "shader_n", "progshader_ms",
            "open_n", "open_ms", "open_failed", "stat_n", "stat_ms", "extract_n", "extract_mb", "extract_ms", "read_n", "read_mb",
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
    g = {"windows": 0, "frames": 0, "undrawn": 0, "draws": [], "wmesh": [], "terrain": [], "lit": [], "fns": {}, "interp_calls": 0.0, "interp_steps": 0.0,
         "interp_ms": 0.0, "interp_max": 0.0, "fn_lost": 0, "present": [0] * len(PRESENT)}
    for k in TIMED:
        g[k] = {"wsum": 0.0, "w": 0, "maxes": []}
    for k in RES_KEYS:
        g[k] = 0.0
    return g


def tag_key(apm, fin):
    """a window's group within its mode: its apm tag (as before FF7_GL_NOFINISH), "finish X", "APM finish X" or "-" """
    if not fin:
        return apm
    return f"finish {fin}" if apm == "-" else f"{apm} finish {fin}"


def tag_head(tag):
    if tag == "-":
        return ""
    return f" {tag}" if tag.startswith("finish") else f" apm {tag}"


def add_mode_line(g, m, frames):
    g["windows"] += 1
    g["frames"] += frames
    g["undrawn"] += int(m.group("undrawn"))
    for key in TIMED:
        s = stat(m.group(key) or "-")
        if s is None:
            continue
        g[key]["wsum"] += s[0] * frames
        g[key]["w"] += frames
        if s[1] is not None:
            g[key]["maxes"].append(s[1])
    if m.group("draws") != "-":
        g["draws"].append(int(m.group("draws")))
    if m.group("wkept"):
        g["wmesh"].append(tuple(int(m.group(k)) for k in ("wkept", "wshadow", "wof")))
    if m.group("tblocks"):
        g["terrain"].append((frames, *stat(m.group("terrain")), float(m.group("tblocks"))))
    if m.group("lset"):
        g["lit"].append((frames, m.group("lset"), float(m.group("llean")), float(m.group("lfull")), int(m.group("lbox")),
                         *((stat(m.group(k)) or (0.0,))[0] for k in ("gpu", "submit", "work"))))
    if m.group("present") and m.group("present") != "-":
        for i, v in enumerate(m.group("present").split("/")):
            g["present"][i] += int(v)


def hitch_files(h, body):
    """a hitch's "files:" line into h: per kind (count, ms, failed), and the other parts' (count, ms)"""
    for kind, n, ms, fail in re.findall(r"\b(" + "|".join(FILE_KINDS) + r") (\d+)/([\d.]+) \(fail (\d+)\)", body):
        h["files"][kind] = (int(n), float(ms), int(fail))
    # the path index (S1c): FFNx reads answered "missing" from memory, and its folder listings (count, ms, entries typed
    # with a stat); not in the logs from before it
    m = re.search(r"\babsent (\d+) list (\d+)/([\d.]+) \(untyped (\d+)\)", body)
    if m:
        h["absent"] = int(m.group(1))
        h["list"] = (int(m.group(2)), float(m.group(3)), int(m.group(4)))
    m = re.search(r"map (\d+)/([\d.]+) \(rel (\d+)/([\d.]+), missing (\d+)\)", body)
    if m:
        h["map"] = (int(m.group(1)), float(m.group(2)), int(m.group(5)))
    for key, pat in (("modstat", r"mod stat (\d+)/([\d.]+)"), ("extract", r"extract (\d+)/[\d.]+/([\d.]+)"),
                     ("reads", r"reads (\d+)/[\d.]+/([\d.]+)"), ("lzss", r"lzss (\d+)/([\d.]+)"),
                     ("tex_game", r"tex game (\d+)/([\d.]+)"), ("tex_mod", r" mod (\d+)/[\d.]+/([\d.]+)")):
        m = re.search(pat, body)
        if m:
            h[key] = (int(m.group(1)), float(m.group(2)))
    # FFNx nx-0024: mod textures taken from the kept ones (count, MB); only on the lines where some were
    m = re.search(r"\(png \d+/[\d.]+\) kept (\d+)/([\d.]+)", body)
    if m:
        h["tex_kept"] = (int(m.group(1)), float(m.group(2)))
    # S1c Task 18 (FFNx nx-0025): writes and closes (count, ms), seeks (count), the battle's .p regeneration (count, ms)
    # and the .p files served from memory (created, read); not in the logs from before it
    m = re.search(r"\bwrite (\d+)/([\d.]+) close (\d+)/([\d.]+) seek (\d+)", body)
    if m:
        h["write"] = (int(m.group(1)), float(m.group(2)))
        h["close"] = (int(m.group(3)), float(m.group(4)))
        h["seek"] = int(m.group(5))
    m = re.search(r"\bpgen (\d+)/([\d.]+) pmem (\d+)/(\d+)", body)
    if m:
        h["pgen"] = (int(m.group(1)), float(m.group(2)))
        h["pmem"] = (int(m.group(3)), int(m.group(4)))
    m = re.search(r"interp ([\d.]+)", body)
    if m:
        h["interp"] = float(m.group(1))


HRT_BODY_RE = re.compile(
    r"submit (?P<submit>[\d.]+) cmds (?P<cmds>[\d.]+) flip (?P<flip>[\d.]+) "
    r"(?:\| prev (?P<prev>\d+) max submit (?P<p_submit>[\d.]+) cmds (?P<p_cmds>[\d.]+) flip (?P<p_flip>[\d.]+) )?"
    r"\| next (?P<next>\d+) max submit (?P<m_submit>[\d.]+) cmds (?P<m_cmds>[\d.]+) flip (?P<m_flip>[\d.]+) \| "
    r"cmds by type \((?P<most>[+-]\d+)\):(?P<types>.*)")


def hitch_rt(h, body):
    """the rt line: its own render frame, the two before it (prev, fix round 1; absent in older logs), the maxima over
    its own and the next ones, and the command split of the frame with the most command time (at -2..+10)"""
    m = HRT_BODY_RE.match(body)
    if not m:
        return
    f = lambda k: float(m.group(k))
    prev = int(m.group("prev")) if m.group("prev") else 0
    h["rt"] = {"submit": f("submit"), "cmds": f("cmds"), "flip": f("flip"),
               "prev": prev, "prev_submit": f("p_submit") if prev else 0.0, "prev_cmds": f("p_cmds") if prev else 0.0,
               "prev_flip": f("p_flip") if prev else 0.0,
               "next": int(m.group("next")), "max_submit": f("m_submit"), "max_cmds": f("m_cmds"),
               "max_flip": f("m_flip"), "most_at": int(m.group("most")),
               "types": {t: (int(n), float(ms)) for t, n, ms in re.findall(r" (\S+) (\d+)/([\d.]+)", m.group("types"))}}


def hitch_render(h):
    """its own render frame's time (submit + cmds + flip), 0 when it was not found"""
    rt = h["rt"]
    return rt["submit"] + rt["cmds"] + rt["flip"] if rt else 0.0


def hitch_cost(h):
    """what makes it a hitch: the game frame, or its own render frame when that is longer (a render-only stall)"""
    return max(h["frame"], hitch_render(h))


def analyse(lines, start=None, end=None):
    """{"modes": {mode: {tag: group}}, "by_apm": {mode: {apm tag: group}}, "by_finish": {mode: {finish tag: group}},
    "sys": [dict], "apm": [lines], "finish": [lines], "gpu": [lines], "hitches": [dict], "hitches_lost": n}"""
    started = start is None
    modes, by_apm, by_fin = {}, {}, {}
    sys_lines, apm_lines, fin_lines, gpu_lines = [], [], [], []
    bclk_lines, bclk_battles, boost_lines = [], [], []
    hitches, hitches_lost = [], 0
    current = {}   # mode -> the groups its latest mode line went to (its res and interp lines follow it)
    for line in lines:
        if not started:
            if not re.search(start, line):
                continue
            started = True
        elif end is not None and re.search(end, line):
            break
        m = MODE_RE.search(line)
        if m:
            mode, frames = int(m.group("mode")), int(m.group("n"))
            apm, fin = m.group("apm") or "-", m.group("fin")
            groups = [modes.setdefault(mode, {}).setdefault(tag_key(apm, fin), new_group()),
                      by_apm.setdefault(mode, {}).setdefault(apm, new_group()),
                      by_fin.setdefault(mode, {}).setdefault(fin or "-", new_group())]
            current[mode] = groups
            for g in groups:
                add_mode_line(g, m, frames)
            continue
        m = HITCH_RE.search(line)
        if m:
            h = {k: m.group(k) for k in ("field", "battle")}
            h.update({k: float(m.group(k)) for k in ("frame", "work", "limit", "bfr", "timed", "unattr")})
            h.update({"mode": int(m.group("mode")), "files": {}, "ops": [], "rt": None})
            if m.group("boost"):   # S1c Task 21; not in the logs from before it
                h["boost"] = float(m.group("boost"))
                h["after"] = (int(m.group("after_n")), float(m.group("after")))
            hitches.append(h)
            continue
        m = HFILES_RE.search(line)
        if m and hitches:
            hitch_files(hitches[-1], m.group(1))
            continue
        m = HRT_RE.search(line)
        if m and hitches:
            hitch_rt(hitches[-1], m.group(1))
            continue
        m = HFILE_RE.search(line)
        if m and hitches:
            hitches[-1]["ops"].append((float(m.group(1)), m.group(2), m.group(3) == "fail", m.group(4)))
            continue
        m = HLOST_RE.search(line)
        if m:
            hitches_lost += int(m.group(1))
            continue
        m = RES_RE.search(line)
        if m:
            for g in current.get(int(m.group(1)), []):
                if m.group(14) is not None:
                    g["open_failed_seen"] = True
                for key, val in zip(RES_KEYS, m.groups()[1:]):
                    if val is None:
                        continue
                    if key == "read_max_ms":
                        g[key] = max(g[key], float(val))
                    else:
                        g[key] += float(val)
            continue
        m = INTERP_RE.search(line)
        if m:
            for g in current.get(int(m.group(1)), []):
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
            sys_lines.append(dict(zip(SYS_KEYS, (v if v is not None else "-" for v in m.groups()))))
            continue
        m = BCLK_RE.search(line)
        if m:
            bclk_lines.append(m.group(0))
            b = BCLK_BATTLE_RE.search(line)
            if b:
                bclk_battles.append({"k": int(b.group(1)), "boosts": int(b.group(2)), "boost_s": float(b.group(3)),
                                     "judged": int(b.group(4)) if b.group(4) is not None else None})
            continue
        m = BOOST_RE.search(line)
        if m:
            boost_lines.append(m.group(0))
            continue
        m = APM_RE.search(line)
        if m:
            apm_lines.append(m.group(0))
            continue
        m = FIN_RE.search(line)
        if m:
            fin_lines.append(m.group(0))
            continue
        m = GPU_RE.search(line)
        if m:
            gpu_lines.append(m.group(0))
    return {"modes": modes, "by_apm": by_apm, "by_finish": by_fin, "sys": sys_lines, "apm": apm_lines,
            "finish": fin_lines, "gpu": gpu_lines, "hitches": hitches, "hitches_lost": hitches_lost,
            "bclk": bclk_lines, "bclk_battles": bclk_battles, "boost": boost_lines}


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


def present_over25(g):
    """the share of swap-to-swap intervals over 25 ms, in percent (None: no presents counted)"""
    total = sum(g["present"])
    return 100.0 * sum(g["present"][2:]) / total if total else None


def present_text(g):
    if not sum(g["present"]):
        return None
    cells = "/".join(str(v) for v in g["present"])
    return f"  present (swap to swap, ms {'/'.join(PRESENT)}): {cells}, {present_over25(g):.2f}% over 25 ms"


def terrain_text(g):
    """the world map's terrain function (S1c Task 22): its average ms and blocks a frame, its longest"""
    n = sum(t[0] for t in g["terrain"])
    if not n:
        return ""
    ms, blocks = (sum(t[0] * t[k] for t in g["terrain"]) / n for k in (1, 3))
    return f", terrain {ms:.1f} ms (max {max(t[2] for t in g['terrain']):.1f}), {blocks:.1f} blocks"


def lit_text(g):
    """the lit draws (S1c Task 24): through the lean and FFNx's full program, a frame, and the light's last box"""
    n = sum(w[0] for w in g["lit"])
    if not n:
        return ""
    lean, full = (sum(w[0] * w[k] for w in g["lit"]) / n for k in (2, 3))
    return f", lit lean {lean:.1f} full {full:.1f}, box {g['lit'][-1][4]}"


def lit_sets(g):
    """FF7_LIGHT_LEAN=alt: the two sets' averages, from the windows that had one of them only"""
    parts = []
    for name in ("lean", "ffnx"):
        ws = [w for w in g["lit"] if w[1] == name]
        n = sum(w[0] for w in ws)
        if not n:
            return []
        gpu, submit, work = (sum(w[0] * w[k] for w in ws) / n for k in (5, 6, 7))
        parts.append(f"{name} {len(ws)} windows, {n} frames: gpu {gpu:.1f} submit {submit:.1f} work {work:.1f}")
    both = sum(1 for w in g["lit"] if w[1] == "both")
    return ["  lit sets: " + "; ".join(parts) + (f" ({both} window(s) with both left out)" if both else "")]


def group_lines(mode, tag, g):
    draws = f"{sum(g['draws']) / len(g['draws']):.0f}" if g["draws"] else "-"
    head = f"mode {mode}" + tag_head(tag)
    top = sorted(g["fns"].items(), key=lambda kv: -kv[1])[:5]
    present = present_text(g)
    return [
        f"{head}: {g['windows']} windows, {g['frames']} frames, undrawn {g['undrawn']}, draws {draws}" +
        (", wmesh kept {:.0f} shadow {:.0f} of {}".format(*(sum(w[k] for w in g["wmesh"]) / len(g["wmesh"]) for k in (0, 1)),
                                                          g["wmesh"][-1][2]) if g["wmesh"] else "") + terrain_text(g) + lit_text(g),
        f"  avg/p95 of window max (ms): {timed_text(g)}",
    ] + ([present] if present else []) + lit_sets(g) + [
        f"  res: tex+ {g['tex_n']:.0f} {g['tex_mb']:.1f}MB {g['tex_ms']:.0f}ms (rt {g['tex_rt_ms']:.0f}ms) "
        f"upd {g['upd_n']:.0f} {g['upd_mb']:.1f}MB {g['upd_ms']:.0f}ms prog+ {g['prog_n']:.0f} shader+ "
        f"{g['shader_n']:.0f} {g['progshader_ms']:.0f}ms",
        f"  io: open {g['open_n']:.0f} {g['open_ms']:.1f}ms" +
        (f" (failed {g['open_failed']:.0f})" if g.get("open_failed_seen") else "") + f" stat {g['stat_n']:.0f} {g['stat_ms']:.1f}ms extract "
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
    clocks = sorted({f"{r['cpu']}/{r['gpu']}/{r['emc']} MHz {r['dock']}" for r in rows})
    confs = sorted({r["conf"] for r in rows})
    cpu = " ".join(f"{name} {fmt(num_avg(r[name] for r in rows), 0)}" for name in ("game", "render", "main", "feeder"))
    idle = " ".join(f"c{c} {fmt(num_avg(r[f'i{c}'] for r in rows), 0)}" for c in range(3))
    mixes = [stat(r["mix"]) for r in rows]
    mixes = [m for m in mixes if m]
    mix = (f"{sum(m[0] for m in mixes) / len(mixes):.1f} avg, {max(m[1] for m in mixes):.1f} max ms per block"
           if mixes else "-")
    out = [f"sys: {len(rows)} windows; clocks {', '.join(clocks)}; apm conf {', '.join(confs)}",
           f"  cpu% avg: {cpu} | idle% avg: {idle} | audio mix {mix}, underruns {sum(int(r['underruns']) for r in rows)}"]
    cores = {}
    for r in rows:
        if r["core"] != "-":
            cores[r["core"]] = cores.get(r["core"], 0) + 1
    if cores:
        seen = ", ".join(f"c{c} {n}" for c, n in sorted(cores.items()))
        by_core = "/".join(fmt(num_avg(r[f"rc{c}"] for r in rows), 0) for c in range(3))
        out.append(f"  render thread: last seen on (windows) {seen}; its cpu% by core c0/c1/c2 avg {by_core}")
    return out


def battle_split(by_apm):
    """mode 1's windows per apm tag: the clock experiment's paired comparison"""
    tags = by_apm.get(1, {})
    if len(tags) < 2:
        return []
    out = ["battle clock split (mode 1): tag windows frames | work avg/p95max | bgfx.frame avg/p95max | gpu avg/p95max"]
    for tag in sorted(tags):
        g = tags[tag]
        cells = " | ".join(f"{fmt(avg_of(g, k))}/{fmt(p95(g[k]['maxes']))}" for k in ("work", "frame", "gpu"))
        label = {"-": "- (docked or untagged)", "mixed": "mixed (a switch inside the window)"}.get(tag, tag)
        out.append(f"  {label:10s} {g['windows']:4d} {g['frames']:6d} | {cells}")
    return out


def finish_split(by_finish):
    """mode 1's windows per glFinish tag: FF7_GL_NOFINISH=alt's paired comparison"""
    tags = by_finish.get(1, {})
    if len(tags) < 2:
        return []
    keys = ("work", "frame", "submit", "flip", "swap", "finish", "gpu")
    out = ["battle finish split (mode 1): tag windows frames | " +
           " | ".join(f"{LABEL[k]} avg/p95max" for k in keys) + " | waitSubmit avg | present >25ms %"]
    for tag in sorted(tags):
        g = tags[tag]
        cells = " | ".join(f"{fmt(avg_of(g, k))}/{fmt(p95(g[k]['maxes']))}" for k in keys)
        label = {"-": "- (untagged)", "mixed": "mixed (a switch inside the window)"}.get(tag, tag)
        out.append(f"  {label:10s} {g['windows']:4d} {g['frames']:6d} | {cells} | {fmt(avg_of(g, 'wait_submit'))} | "
                   f"{fmt(present_over25(g), 2)}")
    return out


def path_prefix(path, parts=2):
    """the first `parts` folders of a path ("direct/battle/rtaa.p" -> "direct/battle")"""
    bits = [b for b in path.split("/") if b]
    return "/".join(bits[:parts]) if len(bits) > parts else "/".join(bits[:-1]) or path


def hitches_text(hitches, lost):
    """the hitch lines: a count per mode, the slowest, the failed file calls by path prefix, the render side"""
    if not hitches and not lost:
        return []
    out = [f"hitches (a game frame or its render frame over 50 ms): {len(hitches)} logged" +
           (f", {lost} not logged (no room)" if lost else "")]
    by_mode = {}
    for h in hitches:
        by_mode.setdefault(h["mode"], []).append(h)
    for mode in sorted(by_mode):
        hs = by_mode[mode]
        n = len(hs)
        game = sum(1 for h in hs if h["frame"] > 50.0)
        files = {k: sum(h["files"].get(k, (0, 0.0, 0))[1] for h in hs) / n for k in FILE_KINDS}
        fails = {k: sum(h["files"].get(k, (0, 0.0, 0))[2] for h in hs) / n for k in FILE_KINDS}
        part = " ".join(f"{k} {files[k]:.1f}ms (fail {fails[k]:.0f})" for k in FILE_KINDS)
        if any("absent" in h for h in hs):
            lists = [h.get("list", (0, 0.0, 0)) for h in hs]
            part += (f" absent {sum(h.get('absent', 0) for h in hs) / n:.0f} list {sum(v[0] for v in lists) / n:.1f}/"
                     f"{sum(v[1] for v in lists) / n:.1f}ms (untyped {sum(v[2] for v in lists) / n:.1f})")
        if any("write" in h for h in hs):   # S1c Task 18
            def avg2(key, i):
                return sum(h.get(key, (0, 0))[i] for h in hs) / n
            part += (f" write {avg2('write', 0):.1f}/{avg2('write', 1):.1f}ms close {avg2('close', 0):.1f}/"
                     f"{avg2('close', 1):.1f}ms seek {sum(h.get('seek', 0) for h in hs) / n:.0f} pgen "
                     f"{avg2('pgen', 0):.1f}/{avg2('pgen', 1):.1f}ms pmem {avg2('pmem', 0):.1f}/{avg2('pmem', 1):.1f}")
        out.append(f"  mode {mode}: {n} ({game} game frames over 50 ms, {n - game} render-only); frame avg/max "
                   f"{sum(h['frame'] for h in hs) / n:.0f}/{max(h['frame'] for h in hs):.0f} ms, unattributed avg "
                   f"{sum(h['unattr'] for h in hs) / n:.0f} ms; per hitch avg: {part}")
    out.append("  slowest (ms; by the game frame, or its own render frame when longer): frame render mode scene | work "
               "bgfx.frame timed unattributed | fopen/stat fail | reads lzss tex game/mod | rt max submit/cmds/flip of "
               "the 2 before its own (a long bgfx.frame waited on them), then of its own and the next")
    for h in sorted(hitches, key=lambda h: -hitch_cost(h))[:10]:
        f = h["files"]
        fail = "/".join(str(f.get(k, (0, 0.0, 0))[2]) for k in ("fopen", "stat"))
        def pair(key):
            v = h.get(key)
            return f"{v[1]:.0f}" if v else "-"
        rt = h["rt"]
        if rt:
            prev = f"{rt['prev_submit']:.0f}/{rt['prev_cmds']:.0f}/{rt['prev_flip']:.0f}" if rt["prev"] else "-"
            rts = f"prev {prev} own+next {rt['max_submit']:.0f}/{rt['max_cmds']:.0f}/{rt['max_flip']:.0f}"
            render = f"{hitch_render(h):7.1f}"
        else:
            rts, render = "-", "      -"
        out.append(f"    {h['frame']:7.1f} {render} {h['mode']:3d} field {h['field']} battle {h['battle']} | "
                   f"{h['work']:.0f} {h['bfr']:.0f} {h['timed']:.0f} {h['unattr']:.0f} | {fail} | {pair('reads')} "
                   f"{pair('lzss')} {pair('tex_game')}/{pair('tex_mod')} | {rts}")
    prefixes = {}
    for h in hitches:
        for ms, kind, failed, path in h["ops"]:
            if failed:
                key = (path_prefix(path), kind)
                n, t = prefixes.get(key, (0, 0.0))
                prefixes[key] = (n + 1, t + ms)
    if prefixes:
        out.append("  failed file calls by path prefix (of the slowest named per hitch): prefix kind calls ms")
        for (prefix, kind), (n, t) in sorted(prefixes.items(), key=lambda kv: (-kv[1][1], kv[0]))[:10]:
            out.append(f"    {prefix} {kind} {n} {t:.1f}")
    slow_rt = [h for h in hitches if h["rt"] and max(h["rt"]["max_cmds"], h["rt"]["max_submit"], h["rt"]["max_flip"]) > 50]
    if slow_rt:
        types = {}
        for h in slow_rt:
            for t, (n, ms) in h["rt"]["types"].items():
                tn, tms = types.get(t, (0, 0.0))
                types[t] = (tn + n, tms + ms)
        cells = " ".join(f"{t} {n}/{ms:.1f}" for t, (n, ms) in sorted(types.items(), key=lambda kv: -kv[1][1]))
        out.append(f"  render frames over 50 ms after {len(slow_rt)} hitch(es); their most-command frames by type "
                   f"(n/ms): {cells}")
    return out


def battle_clock_text(lines, battles):
    """the battle clock's own lines, then per battle its boosts, seconds at 460.8 MHz and frames judged, and the totals"""
    if not lines:
        return []
    out = ["battle clock (FF7_BATTLE_CLOCK):"]
    out.extend("  " + a for a in lines)
    if battles:
        out.append("battle clock per battle:   battle  boosts  s@460.8  judged")
        for b in battles:
            judged = "-" if b["judged"] is None else str(b["judged"])
            out.append(f"  {b['k']:>29}  {b['boosts']:>6}  {b['boost_s']:>7.1f}  {judged:>6}")
        boosted = sum(1 for b in battles if b["boosts"])
        out.append(f"  {len(battles)} battle(s), {boosted} boosted, {sum(b['boosts'] for b in battles)} boost(s), "
                   f"{sum(b['boost_s'] for b in battles):.1f} s at 460.8 MHz")
    return out


def boost_loads(lines):
    """the stall lines as loads, and how many stalls were cut short: a load is a stall with those of the same mode and
    battle that follow within BOOST_JOIN_MS (a frame between them was good; more likely with the boost). Its length runs
    from the first one's beginning to the last one's end, the gaps included, so it is the same time whether the load came
    as one stall or two. on: its first stall's arm; mixed: the others' differ (alt switches at every stall)."""
    loads, cut, run, last = [], 0, 0, 0
    joinable = False
    for m in filter(None, map(BOOST_STALL_RE.search, lines)):
        n, on, mode, k = int(m.group(1)), m.group(3) == "boosted", int(m.group(4)), int(m.group(6))
        gap = float(m.group(7)) if m.group(7) else None
        if n <= last:   # another start in the same log: its stalls and battles count from 1 again
            run, joinable = run + 1, False
        last = n
        if m.group(2) is None:
            cut, joinable = cut + 1, False
            loads.append({"run": run, "mode": mode, "k": k, "ms": None})
            continue
        ms, after = float(m.group(2)), float(m.group(9))
        prev = loads[-1] if joinable else None
        if prev and gap is not None and gap <= BOOST_JOIN_MS and (prev["mode"], prev["k"]) == (mode, k):
            prev["ms"] += gap + ms
            prev["after"] = after
            prev["mixed"] |= on != prev["on"]
        else:
            loads.append({"run": run, "mode": mode, "k": k, "ms": ms, "on": on, "after": after, "mixed": False})
        joinable = True
    return loads, cut


def boost_stalls(lines):
    """FF7_LOAD_BOOST's stalls, boosted against not: whole lengths from the stall lines, so nothing is lost under the hitch
    lines' 50 ms. Then the battle entries: each battle's first load, without the run's first battle (cold files)."""
    loads, cut = boost_loads(lines)
    whole = [d for d in loads if d["ms"] is not None]
    if not whole:
        return []
    arms = ((False, "off"), (True, "on"))
    def after(g):
        return f"{fmt(statistics.median(d['after'] for d in g), 0)}/{fmt(max(d['after'] for d in g), 0)}"
    out = [f"CPU boost stalls (from the stalled frame's first tick to the first good drawn frame's; stalls within "
           f"{BOOST_JOIN_MS:.0f} ms are one load): mode boost loads | median ms | longest ms | longest of the next 5 frames, "
           "median/max ms"]
    for mode in sorted({d["mode"] for d in whole}):
        for on, name in arms:
            g = [d for d in whole if d["mode"] == mode and d["on"] == on]
            if g:
                out.append(f"  mode {mode:2d} {name:3s} {len(g):4d} | {fmt(statistics.median(d['ms'] for d in g), 0)} | "
                           f"{fmt(max(d['ms'] for d in g), 0)} | {after(g)}")
    entries = {}
    for d in loads:
        if d["mode"] == 1 and d["k"] > 1:
            entries.setdefault((d["run"], d["k"]), d)
    entries = [d for d in entries.values() if d["ms"] is not None]
    if entries:
        cells, medians = [], []
        for on, name in arms:
            g = [d for d in entries if d["on"] == on]
            if g:
                medians.append(statistics.median(d["ms"] for d in g))
                cells.append(f"{name} {len(g)}, median {medians[-1]:.0f} ms, next 5 {after(g)} ms")
            else:
                cells.append(f"{name} 0")
        verdict = ""
        if len(medians) == 2:
            won = medians[0] - medians[1]
            verdict = f": boosted {abs(won):.0f} ms {'shorter' if won >= 0 else 'longer'}"
        out.append("  battle entries (each battle's first load, without the run's first battle): " + "; ".join(cells) + verdict)
    mixed = sum(1 for d in whole if d["mixed"])
    if mixed or cut:
        out.append(f"  {mixed} load(s) of stalls from both arms (counted for the first stall's), {cut} stall(s) cut short "
                   "(left out)")
    return out


def boost_split(hitches, lines):
    """the stalled frames per mode, boosted against not (FF7_LOAD_BOOST=alt's comparison): game frames over 50 ms with 40
    ms or more of the game's own work, so neither render-only hitches nor frames that only waited for the GPU. after: the
    longest interval of the 5 drawn frames after it, the price of the boost's slow GPU. Then, from the run's line, the
    boosted time outside them: what each boost runs on for after its last stalled frame (and stalled frames too short for
    a hitch line)."""
    hs = [h for h in hitches if "boost" in h and h["frame"] > 50.0 and h["work"] >= 40.0]
    if not any(h["boost"] > 0 for h in hs):
        return []
    out = ["CPU boost split of the hitch frames, not for a verdict: a boosted frame that drops under 50 ms has no line here "
           "(whole stalls: above). Frames over 50 ms with 40 ms or more of own work: mode boost frames | median ms | median "
           "unattributed ms | longest of the next 5 frames, median/max ms | median ms boosted"]
    for mode in sorted({h["mode"] for h in hs}):
        for on in (False, True):
            g = [h for h in hs if h["mode"] == mode and (h["boost"] > 0) == on]
            if not g:
                continue
            after = [h["after"][1] for h in g if h["after"][0]]
            cells = [fmt(statistics.median(h[k] for h in g), 0) for k in ("frame", "unattr")]
            cells.append(f"{fmt(statistics.median(after), 0)}/{fmt(max(after), 0)}" if after else "-/-")
            cells.append(fmt(statistics.median(h["boost"] for h in g), 0) if on else "-")
            out.append(f"  mode {mode:2d} {'on' if on else 'off':3s} {len(g):4d} | " + " | ".join(cells))
    runs = [m for m in map(BOOST_RUN_RE.search, lines) if m]
    n = sum(int(m.group(1)) for m in runs)
    if n:
        beyond = 1000.0 * sum(float(m.group(2)) for m in runs) - sum(h["boost"] for h in hs)
        out.append(f"  boosted outside these frames: {beyond:.0f} ms over {n} boosted stall(s), {beyond / n:.0f} ms each")
    return out


def report(r):
    out = []
    timer = [g for g in r["gpu"] if not g.startswith("nx: perf: gpu timer rate")]
    out.extend(timer[:1])
    out.extend(g for g in r["gpu"] if g.startswith("nx: perf: gpu timer rate"))
    for mode in sorted(r["modes"]):
        for tag in sorted(r["modes"][mode]):
            out.extend(group_lines(mode, tag, r["modes"][mode][tag]))
    out.extend(sys_lines_text(r["sys"]))
    if r["apm"]:
        out.append("apm experiment:")
        out.extend("  " + a for a in r["apm"])
    if r["finish"]:
        out.append("glFinish (FF7_GL_NOFINISH):")
        out.extend("  " + a for a in r["finish"])
    out.extend(battle_clock_text(r.get("bclk", []), r.get("bclk_battles", [])))
    if r.get("boost") and any("FF7_LOAD_BOOST=0" not in a for a in r["boost"]):
        out.append("CPU boost (FF7_LOAD_BOOST):")
        out.extend("  " + a for a in r["boost"])
    out.extend(boost_stalls(r.get("boost", [])))
    out.extend(boost_split(r.get("hitches", []), r.get("boost", [])))
    out.extend(battle_split(r["by_apm"]))
    out.extend(finish_split(r["by_finish"]))
    out.extend(hitches_text(r.get("hitches", []), r.get("hitches_lost", 0)))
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
