#!/usr/bin/env python3
"""FF7_PERF=1's summary from an nx.log (the "nx: perf: ..." lines of src/nx/nx_perf.c, S1c).

  perf_report.py <nx.log> [--from LINE_RE] [--to LINE_RE]

Per game mode, and inside a mode per tag (FF7_PERF_APM_ALT tags each battle's windows with the apm configuration in
effect, FF7_GL_NOFINISH every window with "finish keep|skip|mixed"; untagged windows are "-"): windows, drawn and
undrawn frames; at which refresh the pictures were seen (repeats: the one before stayed for one more, S1c Task 38; in older logs, S1c
Task 37, the refreshes the queue calls fell in, which the GPU's end was not part of); for work, limit, bgfx.frame, rt submit, flip, swap, finish, cmds, waitSubmit and gpu the
frame-weighted average and the p95 of the windows' maxima; the render thread's swap-to-swap intervals per bucket;
an external world
mesh's copies drawn (kept, shadow; S1c Task 19); a field's frame split into its background tiles, its models and FFNx's
drawing of them, with the work of an undrawn frame (S1c Task 34), and FF7_FIELD_NATIVE=alt's, FF7_PACE=alt's and
FF7_SCENE_FORMAT=alt's and FF7_BATTLE_RES=alt's two turns side by side; the GPU's time in each render pass (FF7_GPU_PASSES, real ms), and those formats and sizes, per
boot (nx.log goes on from one to the next, and the launcher's CRT settings can differ; each names the last ones logged) and
GPU clock, the windows in which it changed apart, with the formats' difference between neighbouring turns and its standard error; resource and io totals; the interpreter's calls, steps and time and its top functions summed over the windows. Then
the sys lines (clocks and apm configurations seen, cpu% and idle% averages, the render thread's cores, the audio mix,
underruns), the GPU timer's rate check, the experiments' own lines, Switch 1's battle clock (FF7_BATTLE_CLOCK and
FF7_MAP_CLOCK, S1c Tasks 14 and 36: its "nx: battle clock: ..." lines and a summary per battle and per visit to the lit
world map: boosts, seconds at 460.8 MHz, frames judged), and the
two splits: mode 1's windows per apm
configuration (battle clock split) and per glFinish state (battle finish split), side by side. Last the hitches (a
game frame, or the render frame made of it, over 50 ms; "nx: perf: hitch ..." lines): a count per mode with the file
calls' average time and failures (and, from S1c Task 18, the writes, closes and seeks, the battle's .p
regeneration "pgen" and the .p files served from memory "pmem"), the load frames that waited for their texture uploads
(FF7_GL_LOAD_DRAIN, S1c Task 33), the slowest ten (by the game frame, or its own render frame when longer; with the
render maxima of the two frames before its own, which a long bgfx.frame waited on), the failed file calls of the named
slowest by path prefix (the first two folders), and the bgfx command types of the render frames over 50 ms.
Logs from before the swap/finish split and the present buckets (the first measurement build), from before the
failed-open count and the hitch lines, hitch rt lines without the "prev" group, and hitch files lines without the
write/close/seek and pgen/pmem parts, still parse.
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
SHOWN = r"-?[\d.]+/-?[\d.]+"
MODE_RE = re.compile(
    r"nx: perf: mode (?P<mode>-?\d+) n (?P<n>\d+) undrawn (?P<undrawn>\d+) \| work (?P<work>" + STAT + r") limit (?P<limit>" +
    AVG + r") bgfx\.frame (?P<frame>" + STAT + r") \| rt submit (?P<submit>" + STAT + r") flip (?P<flip>" + STAT +
    r")(?: swap (?P<swap>" + STAT + r") finish (?P<finish>" + STAT + r"))? cmds (?P<cmds>" + STAT +
    r") waitSubmit (?P<wait_submit>" + AVG + r") \| gpu (?P<gpu>" + STAT + r") \| draws (?P<draws>-|\d+)"
    r"(?: \| present (?P<present>-|\d+/\d+/\d+/\d+/\d+))?"
    r"(?: \| refresh ok (?P<rok>\d+) repeat (?P<rrep>\d+) double (?P<rdbl>\d+) margin (?P<rmar>" + STAT + r")(?: gpu late (?P<rlate>\d+))?)?"
    r"(?: \| shown ok (?P<sok>\d+) repeat (?P<srep>\d+) lost (?P<slost>\d+) room (?P<sroom>" + SHOWN + r") early (?P<searly>" + SHOWN +
    r") queue (?P<squeue>[\d.]+) start (?P<sstart>-?[\d.]+) two (?P<stwo>\d+) gpu late (?P<slate>\d+))?"
    r"(?: \| wmesh kept (?P<wkept>\d+) shadow (?P<wshadow>\d+) of (?P<wof>\d+)(?: draws (?P<wdraws>\d+)\+(?P<wsdraws>\d+))?)?"
    r"(?: \| terrain (?P<terrain>" + STAT + r") blocks (?P<tblocks>[\d.]+))?"
    r"(?: \| lit (?P<lset>lean|ffnx|both): lean (?P<llean>[\d.]+) full (?P<lfull>[\d.]+) box (?P<lbox>\d+))?"
    r"(?: \| field tiles (?P<ftiles>\d+) (?P<ftms>[\d.]+) models (?P<fmodels>\d+)/(?P<fparts>\d+) (?P<fmms>[\d.]+) draw (?P<fdms>[\d.]+) undrawn (?P<fund>" + AVG + r"))?(?: \| apm (?P<apm>0x[0-9A-F]{8}|mixed))?"
    r"(?: \| finish (?P<fin>skip|keep|mixed))?(?: \| native (?P<nat>on|off|part|none|mixed))?(?: \| pace (?P<pace>lock|edge|none|mixed))?"
    r"(?: \| scene (?P<scene>rgba16|rgb10a2|full|screen))?"
    r"(?: \| pass n (?P<p_n>\d+) shadow (?P<p_shadow>" + STAT + r") scene (?P<p_scene>" + STAT + r") menu (?P<p_menu>" + STAT + r") post (?P<p_post>" + STAT +
    r") over (?P<p_over>" + STAT + r") other (?P<p_other>" + STAT + r") sum (?P<p_sum>" + AVG + r") prims (?P<prims>-|\d+))?\s*$")
PASSES = ("shadow", "scene", "menu", "post", "over", "other")
# the GPU's MHz, as the sys line writes it, of the apm configurations the battle clock and its experiment set handheld (nx_perf.c's table)
APM_GPU = {"0x00020001": "307", "0x00020003": "307", "0x00020004": "384", "0x00020005": "307", "0x00020006": "384",
           "0x92220007": "460", "0x92220008": "460"}
CHANGED = "changed"
BOOT_LINE = "==== nx boot ===="
CRT_RE = re.compile(r"launcher: setting crt_(\w+) = '?(.*?)'?\s*$")
CRT_KEYS = ("filter", "style", "curvature", "vignette")
CRT_STYLES = {"0": "Classic", "1": "TV", "2": "Sharp monitor", "3": "Soft TV"}   # settings_rows.cpp
# the settings that draw the scene in two ways in turns: what the "| scene" tag names in each, the report's words
TURNS = ((("rgba16", "rgb10a2"), "scene formats", "format", "FF7_SCENE_FORMAT"), (("full", "screen"), "battle sizes", "size", "FF7_BATTLE_RES"))
PAIRS_MIN = 4   # fewer pairs of neighbouring turns say nothing about their spread
RES_RE = re.compile(
    r"nx: perf: mode (-?\d+) res: tex\+ (\d+) ([\d.]+)MB (\d+)ms \(rt (\d+)ms\) upd (\d+) ([\d.]+)MB (\d+)ms "
    r"prog\+ (\d+) shader\+ (\d+) (\d+)ms \| io open (\d+) ([\d.]+)ms(?: \(failed (\d+)\))? stat (\d+) ([\d.]+)ms extract (\d+) ([\d.]+)MB "
    r"(\d+)ms reads (\d+) ([\d.]+)MB (\d+)ms max (\d+)ms decode (\d+) (\d+)ms(?: \| tbuf\+ (\d+) ([\d.]+)MB ([\d.]+)ms)?")
# the OpenGL driver's buffers (S1c Task 32), last on the res line and not on every one
BO_RE = re.compile(r" \| bo hit (\d+) ([\d.]+)MB ([\d.]+)ms made (\d+) ([\d.]+)MB ([\d.]+)ms del (\d+) ([\d.]+)ms\s*$")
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
BCLK_BATTLE_RE = re.compile(r"nx: battle clock: (battle|map visit) (\d+): 384 MHz, boosted (\d+) time\(s\), ([\d.]+) s at 460\.8 MHz"
                            r"(?:, (\d+) frame\(s\) judged)?$")
GPU_RE = re.compile(r"nx: perf: gpu timer.*")
HITCH_RE = re.compile(
    r"nx: perf: hitch mode (?P<mode>-?\d+) field (?P<field>-|\d+) battle (?P<battle>-|\d+) frame (?P<frame>[\d.]+) ms \| "
    r"work (?P<work>[\d.]+) limit (?P<limit>[\d.]+) bgfx\.frame (?P<bfr>[\d.]+) \| timed (?P<timed>[\d.]+) "
    r"unattributed (?P<unattr>[\d.]+)"
    r"(?: \| drain (?P<dn>\d+)/(?P<dmb>[\d.]+)/(?P<dms>[\d.]+) finish (?P<dfin>[\d.]+))?")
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
            "read_ms", "read_max_ms", "decode_n", "decode_ms", "tbuf_n", "tbuf_mb", "tbuf_ms")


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
    g = {"windows": 0, "frames": 0, "undrawn": 0, "draws": [], "wmesh": [], "wmesh_draws": [], "terrain": [], "lit": [], "field": [], "refresh": [], "passes": [], "fns": {}, "interp_calls": 0.0, "interp_steps": 0.0,
         "interp_ms": 0.0, "interp_max": 0.0, "fn_lost": 0, "present": [0] * len(PRESENT)}
    for k in TIMED:
        g[k] = {"wsum": 0.0, "w": 0, "maxes": []}
    for k in RES_KEYS:
        g[k] = 0.0
    return g


def tag_key(apm, fin, scene=None):
    """a window's group within its mode: its apm tag (as before FF7_GL_NOFINISH), "finish X", "APM finish X" or "-"; with
    FF7_SCENE_FORMAT its format, or FF7_BATTLE_RES=alt its size, after them, "scene X" """
    if fin:
        apm = f"finish {fin}" if apm == "-" else f"{apm} finish {fin}"
    if scene:
        apm = f"scene {scene}" if apm == "-" else f"{apm} scene {scene}"
    return apm


def tag_head(tag):
    if tag == "-":
        return ""
    return f" {tag}" if tag.startswith(("finish", "scene")) else f" apm {tag}"


FIELD_KEYS = ("tiles", "tiles_ms", "models", "parts", "models_ms", "draw_ms")


def field_row(m, frames):
    """a field window's frame split (S1c Task 34), or None: its averages are per game frame, drawn or not"""
    if not m.group("ftiles"):
        return None
    undrawn = int(m.group("undrawn"))
    row = dict(zip(FIELD_KEYS, (float(m.group(k)) for k in ("ftiles", "ftms", "fmodels", "fparts", "fmms", "fdms"))))
    return dict(row, game_frames=frames + undrawn, undrawn=undrawn, undrawn_ms=(stat(m.group("fund")) or (None,))[0])


def field_avg(rows):
    """the rows' averages, weighted by game frames; undrawn_ms by the undrawn frames (None: there were none)"""
    n = sum(r["game_frames"] for r in rows)
    out = {k: sum(r[k] * r["game_frames"] for r in rows) / max(n, 1) for k in FIELD_KEYS}
    und = [r for r in rows if r["undrawn_ms"] is not None and r["undrawn"]]
    out["undrawn_ms"] = sum(r["undrawn_ms"] * r["undrawn"] for r in und) / sum(r["undrawn"] for r in und) if und else None
    return out


def window_clocks(windows):
    """each window's "clock": the GPU's MHz all through it, as its sys line has them; CHANGED; None: not known. The sys line has one
    reading, up to 5 s old, so it alone does not show a change. The apm tags of the window's mode lines do: they are taken at every frame.
    A reading that is not its tag's clock is an old one, unless the whole log has one clock (something else holds it then). Without tags
    (docked, or the battle clock off) the readings before and after, of the same boot, must be the same."""
    reads = [w["read"] for w in windows]
    several = len({r for r in reads if r}) > 1
    for i, w in enumerate(windows):
        own, tags = reads[i], w["tags"]
        tag = next(iter(tags), "-") if len(tags) < 2 else "mixed"   # none: no line of it had a frame
        if tag == "mixed":
            w["clock"] = CHANGED
        elif not own:
            w["clock"] = None
        elif tag == "-":
            near = [n["read"] for n in windows[max(i - 1, 0):i] + windows[i + 1:i + 2] if n["read"] and n["boot"] is w["boot"]]
            w["clock"] = own if all(r == own for r in near) else CHANGED
        else:
            w["clock"] = CHANGED if several and APM_GPU.get(tag, own) != own else own


def boot_text(boot):
    """which boot, and the CRT settings in force in it: the launcher logs one when it is changed, so what the log lacks is not known"""
    crt = boot["crt"]
    known = [f"crt_{k} = '{crt[k]}' ({CRT_STYLES.get(crt[k], '?')})" if k == "style" else f"crt_{k} = {crt[k]}" for k in CRT_KEYS if k in crt]
    if "style" not in crt:
        known.insert(0, "style not in the log")
    missing = [f"crt_{k}" for k in CRT_KEYS if k not in crt and k != "style"] if crt else []
    return ((f"boot {boot['n']} (log line {boot['line']})" if boot["n"] else "boot not in the log") + ", CRT: " + ", ".join(known) +
            (f"; not in the log: {', '.join(missing)}" if missing else ""))


def boots_of(windows):
    """the windows' boots, in the log's order. One in which a CRT setting was logged after a window counts as two"""
    out = []
    for w in windows:
        if not any(b is w["boot"] for b in out):
            out.append(w["boot"])
    return out


def clock_order(clock):
    """the steady clocks by their MHz, then the windows it changed in, then those without one"""
    return (0, int(clock)) if clock and clock.isdigit() else (1 if clock == CHANGED else 2, 0)


def passes_row(m, frames, window):
    """a window's GPU passes (FF7_GPU_PASSES), or None: (avg, max) per pass, None for one no frame had; None too when nothing was
    measured. n: the frames measured; frames: those drawn; window: whose clock they ran at"""
    if not m.group("p_n") or not int(m.group("p_n")):
        return None
    return dict({k: stat(m.group("p_" + k)) for k in PASSES}, n=int(m.group("p_n")), frames=frames, window=window, sum=float(m.group("p_sum")),
                prims=None if m.group("prims") == "-" else int(m.group("prims")))


def passes_avg(rows):
    """the rows' averages, or None: per pass (None: no window had it) and the sum by the frames measured, the primitives by those drawn; the
    longest per pass; n: the frames measured. The rows of one clock only: the caller's part"""
    n = sum(r["n"] for r in rows)
    if not n:
        return None
    out = {k: sum((r[k] or (0.0,))[0] * r["n"] for r in rows) / n if any(r[k] for r in rows) else None for k in PASSES}
    out["max"] = {k: max((r[k][1] for r in rows if r[k]), default=None) for k in PASSES}
    out["n"], out["sum"] = n, sum(r["sum"] * r["n"] for r in rows) / n
    drawn = sum(r["frames"] for r in rows)
    out["prims"] = sum((r["prims"] or 0) * r["frames"] for r in rows) / drawn if drawn else None
    return out


def refresh_row(m):
    """a window's refreshes, or None: what the rows of refresh_text need. S1c Task 38: how the pictures were seen; Task 37's logs: the
    refreshes the queue calls fell in"""
    if m.group("sok"):
        room, early = ([float(v) for v in m.group(k).split("/")] for k in ("sroom", "searly"))
        return {"n": [int(m.group(k)) for k in ("sok", "srep", "slost")], "room": room, "early": early, "queue": float(m.group("squeue")),
                "start": float(m.group("sstart")), "two": int(m.group("stwo")), "late": int(m.group("slate"))}
    if m.group("rok"):
        late = m.group("rlate")
        return {"n": [int(m.group(k)) for k in ("rok", "rrep", "rdbl")], "margin": stat(m.group("rmar")), "late": None if late is None else int(late)}
    return None


def seen_text(rows):
    """Task 38's rows summed: pictures, repeats and their share, lost ones, when the GPU was done; the queue calls' place from window to
    window, as a mean of places on a circle would need the pictures"""
    n = sum(sum(r["n"]) for r in rows)
    mean = lambda get: sum(get(r) * sum(r["n"]) for r in rows) / n   # noqa: E731
    repeats, queue = sum(r["n"][1] for r in rows), [r["queue"] for r in rows]
    return (f"{n} pictures, {repeats} repeat(s) ({100.0 * repeats / n:.2f}%), {sum(r['n'][2] for r in rows)} lost; GPU done "
            f"{mean(lambda r: r['room'][0]):.1f} ms before the refresh (least {min(r['room'][1] for r in rows):.1f}), "
            f"{mean(lambda r: r['early'][0]):.1f} after one (least {min(r['early'][1] for r in rows):.1f}); queue call at {min(queue):.1f} to "
            f"{max(queue):.1f}, GPU begins {mean(lambda r: r['start']):.1f} after it; two waiting {sum(r['two'] for r in rows)}; gpu late "
            f"{sum(r['late'] for r in rows)}")


def refresh_text(rows):
    """the rows summed; Task 37's: queue calls, repeats and their share, doubles, the margin"""
    if "room" in rows[0]:
        return seen_text([r for r in rows if "room" in r])
    rows = [r for r in rows if "margin" in r]
    n = sum(sum(r["n"]) for r in rows)
    repeats = sum(r["n"][1] for r in rows)
    late = [r["late"] for r in rows if r["late"] is not None]
    return (f"{n} queue calls, {repeats} repeat(s) ({100.0 * repeats / n:.2f}%), {sum(r['n'][2] for r in rows)} double; margin "
            f"{sum(r['margin'][0] * sum(r['n']) for r in rows) / n:.1f} ms, least {min(r['margin'][1] for r in rows):.1f}" +
            (f"; gpu late {sum(late)}" if late else ""))


def add_mode_line(g, m, frames, window, late=False):
    """late: the line has no frame, only what came late from frames of a window before"""
    g["windows"] += not late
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
        g["wmesh_draws"].append(tuple(int(m.group(k)) for k in ("wdraws", "wsdraws")) if m.group("wdraws") else None)
    if m.group("tblocks"):
        g["terrain"].append((frames, *stat(m.group("terrain")), float(m.group("tblocks"))))
    if m.group("lset"):
        g["lit"].append((frames, m.group("lset"), float(m.group("llean")), float(m.group("lfull")), int(m.group("lbox")),
                         *((stat(m.group(k)) or (0.0,))[0] for k in ("gpu", "submit", "work"))))
    row = field_row(m, frames)
    if row:
        g["field"].append(row)
    row = refresh_row(m)
    if row:
        g["refresh"].append(row)
    row = passes_row(m, frames, window)
    if row:
        g["passes"].append(row)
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
    bclk_lines, bclk_battles, bclk_visits = [], [], []
    hitches, hitches_lost = [], 0
    scenes = []   # FF7_SCENE_FORMAT's and FF7_BATTLE_RES=alt's windows: mode, format or size, window, frames, gpu, the passes
    windows = []  # each window's boot, apm tags, modes and GPU clock (window_clocks); its mode lines come first, its sys line last
    boot = {"n": 0, "line": 0, "crt": {}}   # the boot a line belongs to; a new one at each boot line and each CRT setting
    latest = {}   # mode, format -> the groups its latest line with a frame went to
    lines_of = None   # the modes and formats of the window whose sys line is still to come
    pace = []     # FF7_PACE's windows: mode, turn, the refreshes
    native = []   # FF7_FIELD_NATIVE=alt's windows: mode, turn, frames, work, the field split
    current = {}   # mode -> the groups its latest mode line went to (its res and interp lines follow it)
    for number, line in enumerate(lines, 1):
        m = CRT_RE.search(line)   # these two before --from too: the settings stay in force
        if m:
            boot = dict(boot, crt=dict(boot["crt"], **{m.group(1): m.group(2)}))
        elif BOOT_LINE in line:
            boot = dict(boot, n=boot["n"] + 1, line=number)
            lines_of = None   # the last window had no sys line
        if not started:
            if not re.search(start, line):
                continue
            started = True
        elif end is not None and re.search(end, line):
            break
        m = MODE_RE.search(line)
        if m:
            mode, frames = int(m.group("mode")), int(m.group("n"))
            apm, fin, scene = m.group("apm") or "-", m.group("fin"), m.group("scene")
            # n 0 with a format or passes: what came late from the turn or the mode before. Its frames had their tags on a line before this one
            late = not frames and bool(scene or m.group("p_n"))
            groups = latest.get((mode, scene)) if late else None
            if not groups:
                groups = [modes.setdefault(mode, {}).setdefault(tag_key(apm, fin, scene), new_group())]
                if not late:
                    groups += [by_apm.setdefault(mode, {}).setdefault(apm, new_group()), by_fin.setdefault(mode, {}).setdefault(fin or "-", new_group())]
            if frames:
                latest[(mode, scene)] = groups
            current[mode] = groups
            if lines_of is None or (mode, scene) in lines_of:   # the next window's (the last one had no sys line, when lines_of is set)
                lines_of = set()
                windows.append({"at": len(windows), "boot": boot, "tags": set(), "modes": set(), "read": None, "clock": None})
            lines_of.add((mode, scene))
            if frames:   # tags are taken at a frame: a line without one has none, which is no change of the clock
                windows[-1]["tags"].add(apm)
                windows[-1]["modes"].add(mode)
            if scene:
                scenes.append((mode, scene, windows[-1], frames, (stat(m.group("gpu")) or (None,))[0], passes_row(m, frames, windows[-1])))
            if m.group("pace"):
                pace.append((mode, m.group("pace"), refresh_row(m)))
            if m.group("nat"):
                native.append((mode, m.group("nat"), frames, (stat(m.group("work")) or (0.0,))[0], field_row(m, frames)))
            for g in groups:
                add_mode_line(g, m, frames, windows[-1], late)
            continue
        m = HITCH_RE.search(line)
        if m:
            h = {k: m.group(k) for k in ("field", "battle")}
            h.update({k: float(m.group(k)) for k in ("frame", "work", "limit", "bfr", "timed", "unattr")})
            h.update({"mode": int(m.group("mode")), "files": {}, "ops": [], "rt": None})
            if m.group("dn"):   # S1c Task 33: it waited for its texture uploads (FF7_GL_LOAD_DRAIN)
                h["drain"] = (int(m.group("dn")),) + tuple(float(m.group(k)) for k in ("dmb", "dms", "dfin"))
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
            bo = BO_RE.search(line)
            for g in current.get(int(m.group(1)), []):
                if bo:
                    g["bo"] = [a + b for a, b in zip(g.get("bo", [0] * 8), (float(v) for v in bo.groups()))]
                if m.group(14) is not None:
                    g["open_failed_seen"] = True
                if m.group(26) is not None:   # bgfx nx-0008's tbuf+ (OpenGL ES): not on every window's line
                    g["tbuf_seen"] = True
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
            if lines_of is not None:
                windows[-1]["read"] = None if m.group(2) == "-" else m.group(2)
                lines_of = None
            continue
        m = BCLK_RE.search(line)
        if m:
            bclk_lines.append(m.group(0))
            b = BCLK_BATTLE_RE.search(line)
            if b:
                (bclk_battles if b.group(1) == "battle" else bclk_visits).append(
                    {"k": int(b.group(2)), "boosts": int(b.group(3)), "boost_s": float(b.group(4)),
                     "judged": int(b.group(5)) if b.group(5) is not None else None})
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
    window_clocks(windows)
    return {"modes": modes, "windows": windows, "by_apm": by_apm, "by_finish": by_fin, "sys": sys_lines, "apm": apm_lines,
            "finish": fin_lines, "native": native, "pace": pace, "scenes": scenes, "gpu": gpu_lines, "hitches": hitches, "hitches_lost": hitches_lost,
            "bclk": bclk_lines, "bclk_battles": bclk_battles, "bclk_visits": bclk_visits}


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


def field_text(g):
    """a field's frame split (S1c Task 34): averages per game frame, FFNx's drawing taken out of the models"""
    if not g["field"]:
        return ""
    a = field_avg(g["field"])
    return (f", field tiles {a['tiles']:.0f} in {a['tiles_ms']:.1f} ms, models {a['models']:.0f}/{a['parts']:.0f} in {a['models_ms']:.1f} ms, "
            f"draw {a['draw_ms']:.1f} ms" + (f", an undrawn frame {a['undrawn_ms']:.1f} ms" if a["undrawn_ms"] is not None else ""))


def native_turns(rows):
    """FF7_FIELD_NATIVE=alt: the two turns side by side per mode, from the windows that had one of them only. work: the median
    window's, which a window with a load in it does not move"""
    if not rows:
        return []
    out = ["native code in turns (FF7_FIELD_NATIVE=alt): mode turn windows frames | median work an interval | tiles models draw undrawn, ms"]
    for mode in sorted({r[0] for r in rows}):
        for turn, name in (("on", "native"), ("part", "partly native"), ("off", "lifted")):
            ws = [r for r in rows if r[0] == mode and r[1] == turn]
            frames = sum(r[2] for r in ws)
            if not frames:
                continue
            fields = [r[4] for r in ws if r[4]]
            a = field_avg(fields) if fields else {}
            out.append(f"  {mode} {name} {len(ws)} {frames} | {statistics.median(r[3] for r in ws):.1f} | " +
                       " ".join(fmt(a.get(k)) for k in ("tiles_ms", "models_ms", "draw_ms", "undrawn_ms")))
    mixed = sum(1 for r in rows if r[1] == "mixed")
    if mixed:
        out.append(f"  {mixed} window(s) with both left out")
    if any(r[1] == "part" for r in rows):
        out.append("  partly native: some functions ran lifted in that turn too (ff7.log says which, \"is not native\")")
    none = sum(1 for r in rows if r[1] == "none")
    if none:
        out.append(f"  {none} window(s) of the native turn ran lifted code only (ff7.log says why, \"is not native\"): left out")
    return out


def pace_turns(rows):
    """FF7_PACE=alt: the two turns' refreshes side by side per mode, from the windows that had one of them only and in which
    it held the frames"""
    if all(r[1] == "lock" for r in rows):
        return []
    out = ["frame timing in turns (FF7_PACE): mode turn windows | refreshes"]
    for mode in sorted({r[0] for r in rows}):
        for turn in ("lock", "edge"):
            ws = [r[2] for r in rows if r[0] == mode and r[1] == turn and r[2]]
            if ws:
                out.append(f"  {mode} {turn} {len(ws)} | {refresh_text(ws)}")
    mixed = sum(1 for r in rows if r[1] == "mixed")
    if mixed:
        out.append(f"  {mixed} window(s) with both left out")
    none = sum(1 for r in rows if r[1] == "none")
    if none:
        out.append(f"  {none} window(s) in which the frames were not held left out (ff7.log says why: \"is not held\", or \"in reserve\")")
    return out


def passes_text(g):
    """FF7_GPU_PASSES: the GPU's time in each pass, a frame; apart by boot, as each can have another CRT look, and a line per clock, as the same
    work takes longer at a slower one"""
    out = []
    for boot in boots_of(r["window"] for r in g["passes"]):
        rows = [r for r in g["passes"] if r["window"]["boot"] is boot]
        out.append(f"  GPU passes, {boot_text(boot)}")
        for clock in sorted({r["window"]["clock"] for r in rows}, key=clock_order):
            a = passes_avg([r for r in rows if r["window"]["clock"] == clock])
            head = ", GPU clock changed, not to be compared" if clock == CHANGED else f" at {clock} MHz" if clock else ", GPU clock not known"
            cells = " ".join(f"{k} -" if a[k] is None else f"{k} {a[k]:.2f}/{a['max'][k]:.2f}" for k in PASSES)
            out.append(f"    passes{head}, {a['n']} frames, real ms avg/max: {cells} sum {a['sum']:.2f}, prims {fmt(a['prims'], 0)}")
    return out


def gpu_avg(rows):
    """the format rows' gpu column, by the frames drawn, or None"""
    timed = [r for r in rows if r[4] is not None and r[3]]
    return sum(r[4] * r[3] for r in timed) / sum(r[3] for r in timed) if timed else None


def format_turns(rows):
    """one mode's format rows of one boot and clock as unbroken stretches, each a list of turns (format, its rows). A window that is missing (the
    mode was left, or the clock changed) ends a stretch, and one that held another mode too is left out: only what follows directly on something
    is like it but for the format"""
    out, last = [], None
    for r in rows:
        at = r[2]["at"]
        if not r[3] or len(r[2]["modes"]) > 1:
            continue
        if last is None or at > last + 1:
            out.append([])
        last = at
        if not out[-1] or out[-1][-1][0] != r[1]:
            out[-1].append((r[1], []))
        out[-1][-1][1].append(r)
    return out


def turns_difference(stretches, value, names):
    """(pairs, mean, standard error) of names[1] minus names[0] over all pairs of neighbouring turns; value: a turn's rows to its number, or
    None. Every pair, not every second one: a picture that gets dearer all the time then adds to one difference what it takes from the next.
    So a turn between two others is in two pairs, and the mean scatters more than pairs/variance says. For turns that scatter alone, with s2
    the differences' variance, n pairs and m times two pairs with a turn in common: s2 (n + m) / n^2 / (1 - m / (n (n - 1)))"""
    diffs, shared = [], 0
    for turns in stretches:
        values = [(name, value(rows)) for name, rows in turns]
        before = False
        for (name, v), (_, w) in zip(values, values[1:]):
            pair = v is not None and w is not None
            if pair:
                diffs.append(w - v if name == names[0] else v - w)
                shared += before
            before = pair
    n = len(diffs)
    if n < 2:
        return n, diffs[0] if diffs else None, None
    return n, sum(diffs) / n, math.sqrt(statistics.variance(diffs) * (n + shared) / n ** 2 / (1 - shared / (n * (n - 1))))


def pass_avg(k):
    """a turn's rows to the pass's average (0: no frame had it), or None when nothing was measured"""
    def value(rows):
        a = passes_avg([r[5] for r in rows if r[5]])
        return None if a is None else a[k] or 0.0
    return value


def format_difference(rows, names):
    """what the format (or the size: names, of TURNS) does, from one mode's rows of one boot and steady clock"""
    stretches = format_turns(rows)
    numbers = []
    seen = [r[5] for r in rows if r[5]]
    for k in ("sum",) + PASSES:
        if any(r[k] is not None for r in seen):   # a pass no frame had: nothing to say
            numbers.append((k, 0.01, pass_avg(k)))
    numbers.append(("gpu", 0.1, gpu_avg))   # the last digit the log has
    found = [(name, digit, *turns_difference(stretches, value, names)) for name, digit, value in numbers]
    pairs = max(f[2] for f in found)
    count = ", ".join(f"{sum(t[0] == name for s in stretches for t in s)} {name}" for name in names)
    cells = []
    for name, digit, n, mean, error in found:
        if not n:
            continue
        # a difference the log's rounding can make is none either
        open_ = pairs >= PAIRS_MIN and (n < PAIRS_MIN or abs(mean) < 2 * error or abs(mean) <= digit * 1.001)
        cells.append(f"{name} {mean + 0.0:.2f} +- {fmt(error, 2)}" + (" (not resolved)" if open_ else ""))
    return (f"{names[1]} minus {names[0]} over {pairs} pair{'' if pairs == 1 else 's'} of neighbouring turns ({count})" +
            (f", not resolved (fewer than {PAIRS_MIN} pairs)" if pairs < PAIRS_MIN else "") +
            (", mean +- standard error: " + ", ".join(cells) if cells else ""))


def scene_formats(rows, names, title, word, knob):
    """one of TURNS, FF7_SCENE_FORMAT=alt or FF7_BATTLE_RES=alt: the two formats or sizes side by side per boot, mode and GPU clock; the line of a
    window names one, so none has both. The averages alone do not show what the setting does: the picture is another one in each turn. Under
    them the difference between neighbours"""
    rows = [r for r in rows if r[1] in names]
    if len({r[1] for r in rows if r[3]}) < 2:
        return []
    out = [f"{title} in turns ({knob}), to compare in one boot at one GPU clock only: mode clock {word} windows frames | gpu avg "
           "(times 1.63: real ms) | passes avg, real ms: " + " ".join(PASSES) + " sum | prims"]
    for boot in boots_of(r[2] for r in rows):
        out.append("  " + boot_text(boot))
        of_boot = [r for r in rows if r[2]["boot"] is boot and (r[3] or r[5])]
        for mode in sorted({r[0] for r in of_boot}):
            of_mode = [r for r in of_boot if r[0] == mode]
            fits = False
            for clock in sorted({r[2]["clock"] for r in of_mode}, key=clock_order):
                here = [r for r in of_mode if r[2]["clock"] == clock]
                for name in names:
                    ws = [r for r in here if r[1] == name]
                    if not ws:
                        continue
                    a = passes_avg([r[5] for r in ws if r[5]])
                    cells = " ".join(fmt(a[k], 2) for k in PASSES + ("sum",)) + f" | {fmt(a['prims'], 0)}" if a else "- | -"
                    out.append(f"  {mode} {clock or '-'} {name} {sum(1 for r in ws if r[3])} {sum(r[3] for r in ws)} | {fmt(gpu_avg(ws))} | {cells}")
                if clock_order(clock)[0] == 0 and len({r[1] for r in here if r[3]}) == 2:
                    fits = True
                    out.append(f"  {mode} {clock} {format_difference(here, names)}")
            if not fits and len({r[1] for r in of_mode if r[3]}) == 2:
                out.append(f"  mode {mode}: the two {word}s never ran at the same clock: nothing to compare (FF7_BATTLE_CLOCK=1 and FF7_MAP_CLOCK=1 hold it)")
    if any(r[2]["clock"] == CHANGED for r in rows):
        out.append("  changed: the GPU's clock changed in the window, or its reading does not fit the window: not to be compared")
    if any(r[2]["clock"] is None for r in rows):
        out.append("  -: the GPU's clock is not in the log: not to be compared")
    return out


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


def wmesh_draws_text(g):
    """an external world mesh's draws, picture + shadow map, when every window has them (its pieces are joined: nx-0030)"""
    d = g["wmesh_draws"]
    return " in {:.0f}+{:.0f} draws".format(*(sum(w[k] for w in d) / len(d) for k in (0, 1))) if d and None not in d else ""


def bo_lines(g):
    """The OpenGL driver's buffers: out of its pool, made and deleted, with the time a call took."""
    if not g.get("bo"):
        return []
    hn, hmb, hms, mn, mmb, mms, dn, dms = g["bo"]
    each = lambda n, t: f"{t / n if n else 0:.2f} ms each"   # noqa: E731
    return [f"  driver buffers: {hn:.0f} used again {hmb:.1f}MB ({each(hn, hms)}), {mn:.0f} made {mmb:.1f}MB "
            f"({each(mn, mms)}), {dn:.0f} deleted ({each(dn, dms)}): {hms + mms + dms:.0f} ms"]


def group_lines(mode, tag, g):
    draws = f"{sum(g['draws']) / len(g['draws']):.0f}" if g["draws"] else "-"
    head = f"mode {mode}" + tag_head(tag)
    top = sorted(g["fns"].items(), key=lambda kv: -kv[1])[:5]
    present = present_text(g)
    return [
        f"{head}: {g['windows']} windows, {g['frames']} frames, undrawn {g['undrawn']}, draws {draws}" +
        (", wmesh kept {:.0f} shadow {:.0f} of {}".format(*(sum(w[k] for w in g["wmesh"]) / len(g["wmesh"]) for k in (0, 1)),
                                                          g["wmesh"][-1][2]) if g["wmesh"] else "") + wmesh_draws_text(g) + terrain_text(g) + lit_text(g) + field_text(g),
        f"  avg/p95 of window max (ms): {timed_text(g)}",
    ] + ([present] if present else []) + ([f"  refreshes: {refresh_text(g['refresh'])}"] if g["refresh"] else []) + passes_text(g) + lit_sets(g) + [
        f"  res: tex+ {g['tex_n']:.0f} {g['tex_mb']:.1f}MB {g['tex_ms']:.0f}ms (rt {g['tex_rt_ms']:.0f}ms) "
        f"upd {g['upd_n']:.0f} {g['upd_mb']:.1f}MB {g['upd_ms']:.0f}ms prog+ {g['prog_n']:.0f} shader+ "
        f"{g['shader_n']:.0f} {g['progshader_ms']:.0f}ms",
        *([f"  tbuf: {g['tbuf_n']:.0f} GL buffers made {g['tbuf_mb']:.1f}MB {g['tbuf_ms']:.1f}ms of transient buffer updates "
           f"({g['tbuf_n'] / max(g['frames'], 1):.2f} a frame)"] if g.get("tbuf_seen") else []),
        *bo_lines(g),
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
    drains = [h["drain"] for h in hitches if "drain" in h]
    if drains:
        n = len(drains)
        out.append(f"  waited for their texture uploads: {n}, avg/max {sum(d[2] for d in drains) / n:.0f}/"
                   f"{max(d[2] for d in drains):.0f} ms (the GPU's finish avg {sum(d[3] for d in drains) / n:.0f} ms), avg "
                   f"{sum(d[0] for d in drains) / n:.0f} textures of {sum(d[1] for d in drains) / n:.1f} MB")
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


def battle_clock_text(lines, battles, visits):
    """the battle clock's own lines, then per battle, and per visit to the lit world map, its boosts, seconds at 460.8 MHz
    and frames judged, and the totals of each"""
    if not lines:
        return []
    out = ["battle clock (FF7_BATTLE_CLOCK, FF7_MAP_CLOCK):"]
    out.extend("  " + a for a in lines)
    for head, what, rows in (("battle clock per battle:   battle", "battle(s)", battles),
                             ("battle clock on the map:    visit", "map visit(s)", visits)):
        if not rows:
            continue
        out.append(f"{head}  boosts  s@460.8  judged")
        for b in rows:
            judged = "-" if b["judged"] is None else str(b["judged"])
            out.append(f"  {b['k']:>29}  {b['boosts']:>6}  {b['boost_s']:>7.1f}  {judged:>6}")
        boosted = sum(1 for b in rows if b["boosts"])
        out.append(f"  {len(rows)} {what}, {boosted} boosted, {sum(b['boosts'] for b in rows)} boost(s), "
                   f"{sum(b['boost_s'] for b in rows):.1f} s at 460.8 MHz")
    return out


def report(r):
    out = []
    timer = [g for g in r["gpu"] if not g.startswith("nx: perf: gpu timer rate")]
    out.extend(timer[:1])
    out.extend(g for g in r["gpu"] if g.startswith("nx: perf: gpu timer rate"))
    apart = [p["window"] for tags in r["modes"].values() for g in tags.values() for p in g["passes"]] + [s[2] for s in r.get("scenes", [])]
    if len(boots_of(apart)) > 1:
        out.append("GPU passes and scene formats are kept apart by boot; every other number is over all the boots of the log")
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
    out.extend(battle_clock_text(r.get("bclk", []), r.get("bclk_battles", []), r.get("bclk_visits", [])))
    out.extend(battle_split(r["by_apm"]))
    out.extend(finish_split(r["by_finish"]))
    out.extend(native_turns(r.get("native", [])))
    out.extend(pace_turns(r.get("pace", [])))
    for turns in TURNS:
        out.extend(scene_formats(r.get("scenes", []), *turns))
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
