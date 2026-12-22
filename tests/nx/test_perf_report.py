"""tools/nx/perf_report.py: FF7_PERF=1's per-mode summary from an nx.log (S1c).

Hand-worked numbers for tests/nx/data/perf_sample.log:
  mode 0, untagged: 2 windows, 400 frames (300+100), undrawn 2.
    work avg (5.0*300 + 11.0*100)/400 = 6.5; window maxima [9, 30] -> p95 (nearest rank, 2 values) = 30.
    gpu: only the first window has a value: avg 12.0, p95 14.0. waitSubmit: 1.0 (the second window shows -).
    res/io sums: tex+ 2 4.0MB 30ms, reads 12 2.5MB 15ms, read max 5ms; open 6 2.0ms.
    interp: 129 calls, 1005000 steps, 8.0ms; top 0x006CC446 5.0ms, 0x006C2025 1.0+2.0 = 3.0ms; 4 calls not named.
  mode 1: two tags, one window each: 0x00020003 (work 9.0/20.0, gpu 15.0/18.0) and 0x92220008 (work 6.0/12.0,
    gpu 11.0/13.0): the battle clock split.
  sys: 3 windows; cpu% game avg (60+80+50)/3 = 63, render (70+60)/2 = 65; underruns 2; audio mix avg 1.7, max 6.0.
  That log is the first measurement build's format (no swap/finish, present, finish tag or render core): it still parses.

Hand-worked numbers for tests/nx/data/perf2_sample.log (FF7_GL_NOFINISH=alt, the second build's format):
  mode 1 per finish tag: keep 1 window 250 frames, skip 2 windows 580 frames (280+300). The mixed window (270 frames) is
  mode 0's, the field window after a battle: a battle's own windows are all keep or all skip (the switch comes on its
  first frame, before that frame is tagged).
    skip: work (9.0*280 + 8.0*300)/580 = 8.48 -> 8.5, maxima [14, 12] -> p95 14.0; bgfx.frame (0.5*280+0.4*300)/580 =
    0.45 -> 0.4, p95 2.0; submit (3.3*280+3.0*300)/580 = 3.14 -> 3.1/4.0; flip (1.2*280+1.0*300)/580 = 1.10 -> 1.1/2.0;
    swap (1.1*280+1.0*300)/580 = 1.05 -> 1.0/1.8; finish 0.0/0.0; gpu (8.4*280+7.0*300)/580 = 7.68 -> 7.7/11.0;
    waitSubmit (2.0*280+3.0*300)/580 = 2.52 -> 2.5; present 560/20/0/0/0 -> 0.00% over 25 ms.
    keep: present 150/80/20/0/0 -> 20/250 = 8.00% over 25 ms. mode 0 mixed: 200/60/10/0/0 -> 10/270 = 3.70%.
  hitches: 612 (mode 0, frame), the render-only 21.9 ms frame whose own render frame took 6.3+398+22 = 426.3, the
    406 ms frame whose bgfx.frame (390) waited on that render frame (prev, at -2), then 120: in that order by cost.
  no apm tag anywhere: no battle clock split.
  sys: render core c1 in 2 windows, c2 in 1; by core avg (2+0+0)/3 = 1, (86+96+10)/3 = 64, (2+0+50)/3 = 17.
"""
import importlib.util
import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
TOOL = os.path.join(ROOT, "tools", "nx", "perf_report.py")
SAMPLE = os.path.join(ROOT, "tests", "nx", "data", "perf_sample.log")
SAMPLE2 = os.path.join(ROOT, "tests", "nx", "data", "perf2_sample.log")


def load():
    spec = importlib.util.spec_from_file_location("perf_report", TOOL)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def analysed(path=SAMPLE, **kw):
    with open(path) as f:
        return load().analyse(f.read().splitlines(), **kw)


def test_modes_and_tags():
    r = analysed()
    assert sorted(r["modes"]) == [0, 1]
    assert sorted(r["modes"][0]) == ["-"]
    assert sorted(r["modes"][1]) == ["0x00020003", "0x92220008"]
    g = r["modes"][0]["-"]
    assert (g["windows"], g["frames"], g["undrawn"]) == (2, 400, 2)


def test_weighted_average_and_p95():
    mod = load()
    g = analysed()["modes"][0]["-"]
    assert abs(mod.avg_of(g, "work") - 6.5) < 1e-9
    assert mod.p95(g["work"]["maxes"]) == 30.0
    assert mod.avg_of(g, "gpu") == 12.0 and g["gpu"]["maxes"] == [14.0]
    assert mod.avg_of(g, "wait_submit") == 1.0
    assert mod.p95([float(i) for i in range(1, 101)]) == 95.0
    assert mod.p95([]) is None


def test_res_io_interp_totals():
    g = analysed()["modes"][0]["-"]
    assert (g["tex_n"], g["tex_mb"], g["tex_ms"]) == (2, 4.0, 30)
    assert (g["read_n"], g["read_mb"], g["read_ms"], g["read_max_ms"]) == (12, 2.5, 15, 5)
    assert (g["open_n"], g["open_ms"]) == (6, 2.0)
    assert (g["interp_calls"], g["interp_steps"], g["interp_ms"], g["fn_lost"]) == (129, 1005000, 8.0, 4)
    assert g["fns"] == {"0x006CC446": 5.0, "0x006C2025": 3.0}


def test_count_text():
    mod = load()
    assert mod.count("950") == 950 and mod.count("12.3K") == 12300 and mod.count("1.1M") == 1100000


def test_report_text():
    mod = load()
    out = "\n".join(mod.report(analysed()))
    assert "nx: perf: gpu timer: available" in out
    assert "mode 0: 2 windows, 400 frames, undrawn 2, draws 400" in out
    assert "work 6.5/30.0 limit 2.5 bgfx.frame 8.5/12.0" in out
    assert "top 0x006CC446 5.0ms 0x006C2025 3.0ms" in out
    assert "mode 1 apm 0x92220008: 1 windows, 300 frames" in out
    assert "cpu% avg: game 63 render 65 main 2 feeder 9" in out
    assert "underruns 2" in out and "audio mix 1.7 avg, 6.0 max ms per block" in out
    assert "apm battle 2: config 0x92220008 (1020/460.8/1331.2 MHz) rc 0x0" in out
    assert "battle clock split (mode 1)" in out
    assert "0x00020003    1    200 | 9.0/20.0 | 9.0/11.0 | 15.0/18.0" in out
    assert "0x92220008    1    300 | 6.0/12.0 | 7.0/9.0 | 11.0/13.0" in out
    # the first build's format: no split of its own, no present or render-core lines
    assert "battle finish split" not in out and "present (" not in out and "render thread:" not in out


def test_from_to():
    r = analysed(start=r"\[   22\.010\]", end=r"apm battle")
    assert sorted(r["modes"]) == [0, 1]
    assert r["modes"][0]["-"]["frames"] == 100
    assert sorted(r["modes"][1]) == ["0x00020003"]


def test_cli_exit_codes(tmp_path):
    ok = subprocess.run([sys.executable, TOOL, SAMPLE], capture_output=True, text=True)
    assert ok.returncode == 0 and "battle clock split" in ok.stdout
    empty = tmp_path / "empty.log"
    empty.write_text("nx: frames: mode 0 n 1 p50 16.7ms p99 16.7ms max 16.7ms >25ms 0 (\n")
    bad = subprocess.run([sys.executable, TOOL, str(empty)], capture_output=True, text=True)
    assert bad.returncode == 2


def test_finish_tags_and_split():
    mod = load()
    r = analysed(SAMPLE2)
    assert sorted(r["modes"][1]) == ["finish keep", "finish skip"]
    assert sorted(r["modes"][0]) == ["finish keep", "finish mixed"]
    assert sorted(r["by_finish"][1]) == ["keep", "skip"] and sorted(r["by_apm"][1]) == ["-"]
    assert r["by_finish"][0]["mixed"]["frames"] == 270
    g = r["by_finish"][1]["skip"]
    assert (g["windows"], g["frames"]) == (2, 580)
    assert abs(mod.avg_of(g, "flip") - (1.2 * 280 + 1.0 * 300) / 580) < 1e-9
    assert g["finish"]["maxes"] == [0.0, 0.0] and g["swap"]["maxes"] == [1.8, 1.4]
    assert g["present"] == [560, 20, 0, 0, 0] and mod.present_over25(g) == 0.0
    assert abs(mod.present_over25(r["by_finish"][1]["keep"]) - 8.0) < 1e-9
    out = "\n".join(mod.report(r))
    assert "battle clock split" not in out
    assert "battle finish split (mode 1)" in out
    assert "  keep          1    250 | 9.0/20.0 | 6.0/12.0 | 3.3/4.0 | 15.0/20.0 | 1.0/1.5 | 13.9/18.0 | 8.5/11.0 | 0.2 | 8.00" in out
    assert "  skip          2    580 | 8.5/14.0 | 0.4/2.0 | 3.1/4.0 | 1.1/2.0 | 1.0/1.8 | 0.0/0.0 | 7.7/11.0 | 2.5 | 0.00" in out
    split = out.split("battle finish split (mode 1)")[1]
    assert "mixed" not in split.split("\n\n")[0]   # no battle window is mixed
    assert "mode 0 finish mixed: 1 windows, 270 frames, undrawn 4" in out
    assert "mode 1 finish skip: 2 windows, 580 frames, undrawn 0, draws 575" in out
    assert "flip 1.1/2.0 swap 1.0/1.8 finish 0.0/0.0 cmds 0.3/0.5 waitSubmit 2.5 gpu 7.7/11.0" in out
    assert "present (swap to swap, ms <=17.5/<=25/<=34/<=50/>50): 150/80/20/0/0, 8.00% over 25 ms" in out
    assert "glFinish (FF7_GL_NOFINISH):" in out and "  nx: perf: glfinish battle 2: skip" in out


def test_rate_and_render_core_lines():
    mod = load()
    out = "\n".join(mod.report(analysed(SAMPLE2)))
    lines = out.splitlines()
    assert lines[0].startswith("nx: perf: gpu timer: available")
    assert lines[1].startswith("nx: perf: gpu timer rate: 3070000000 / 5000000000 = 0.6140 (glGetInteger64v")
    assert lines[2].startswith("nx: perf: gpu timer rate: 3071000000 / 5000000000 = 0.6142 (glQueryCounter")
    assert "render thread: last seen on (windows) c1 2, c2 1; its cpu% by core c0/c1/c2 avg 1/64/17" in out
    assert "cpu% avg: game 55 render 82 main 2 feeder 8" in out


def test_both_tags_group_apart():
    """a window with both tags (FF7_GL_NOFINISH=1 next to the apm experiment) is grouped by both"""
    mod = load()
    line = ("nx: perf: mode 1 n 100 undrawn 0 | work 5.0/9.0 limit 3.0 bgfx.frame 1.0/2.0 | rt submit 3.0/4.0 flip 1.0/2.0 "
            "swap 1.0/2.0 finish 0.0/0.0 cmds 0.3/0.5 waitSubmit 2.0 | gpu 6.0/7.0 | draws 500 | present - | apm 0x92220008 "
            "| finish skip")
    r = mod.analyse([line])
    assert sorted(r["modes"][1]) == ["0x92220008 finish skip"]
    assert sorted(r["by_apm"][1]) == ["0x92220008"] and sorted(r["by_finish"][1]) == ["skip"]
    assert r["modes"][1]["0x92220008 finish skip"]["present"] == [0, 0, 0, 0, 0]
    assert "mode 1 apm 0x92220008 finish skip: 1 windows" in "\n".join(mod.report(r))


def test_external_world_mesh():
    """S1c Task 19: an external world mesh's copies on the frame line, averaged over the windows, next to the tags"""
    mod = load()
    line = ("nx: perf: mode 2 n 100 undrawn 0 | work 5.0/9.0 limit 3.0 bgfx.frame 1.0/2.0 | rt submit 3.0/4.0 flip 1.0/2.0 "
            "swap 1.0/2.0 finish 0.0/0.0 cmds 0.3/0.5 waitSubmit 2.0 | gpu 6.0/7.0 | draws 1500 | present - | wmesh kept {} "
            "shadow {} of 19683{}")
    r = mod.analyse([line.format(1000, 280, ""), line.format(1100, 300, "")])
    assert "mode 2: 2 windows, 200 frames, undrawn 0, draws 1500, wmesh kept 1050 shadow 290 of 19683" in "\n".join(mod.report(r))
    r = mod.analyse([line.format(1000, 280, " | finish skip")])
    assert "mode 2 finish skip: 1 windows, 100 frames, undrawn 0, draws 1500, wmesh kept 1000 shadow 280 of 19683" in \
        "\n".join(mod.report(r))


def test_world_map_terrain():
    """S1c Task 22: the terrain function's time and blocks on the frame line, with and without an external world mesh"""
    mod = load()
    line = ("nx: perf: mode 2 n {} undrawn 0 | work 5.0/9.0 limit 3.0 bgfx.frame 1.0/2.0 | rt submit 3.0/4.0 flip 1.0/2.0 "
            "swap 1.0/2.0 finish 0.0/0.0 cmds 0.3/0.5 waitSubmit 2.0 | gpu 6.0/7.0 | draws 1500 | present -{} | terrain {} blocks {}{}")
    r = mod.analyse([line.format(100, "", "14.0/16.0", "16.0", ""), line.format(300, "", "22.0/24.0", "24.0", "")])
    assert "mode 2: 2 windows, 400 frames, undrawn 0, draws 1500, terrain 20.0 ms (max 24.0), 22.0 blocks" in "\n".join(mod.report(r))
    r = mod.analyse([line.format(100, " | wmesh kept 1000 shadow 0 of 19683", "4.0/5.0", "20.5", " | finish skip")])
    assert "wmesh kept 1000 shadow 0 of 19683, terrain 4.0 ms (max 5.0), 20.5 blocks" in "\n".join(mod.report(r))


def test_lit_draws():
    """S1c Task 24: the lit draws on the frame line, and with FF7_LIGHT_LEAN=alt the two sets' times side by side"""
    mod = load()
    line = ("nx: perf: mode 2 n {} undrawn 0 | work 5.0/9.0 limit 3.0 bgfx.frame 1.0/2.0 | rt submit {}/40.0 flip 1.0/2.0 "
            "swap 1.0/2.0 finish 0.0/0.0 cmds 0.3/0.5 waitSubmit 2.0 | gpu {}/40.0 | draws 1500 | present -{} | lit {}: lean {} full {} box {}{}")
    lean = line.format(100, "4.0", "8.0", "", "lean", "250.0", "2.0", 12000, " | finish skip")
    full = line.format(300, "60.0", "26.0", "", "ffnx", "0.0", "252.0", 20000, " | finish skip")
    both = line.format(200, "30.0", "15.0", "", "both", "120.0", "130.0", 12000, " | finish skip")
    text = "\n".join(mod.report(mod.analyse([lean])))
    assert "draws 1500, lit lean 250.0 full 2.0, box 12000" in text and "lit sets" not in text
    text = "\n".join(mod.report(mod.analyse([lean, both, full, full])))
    assert "  lit sets: lean 1 windows, 100 frames: gpu 8.0 submit 4.0 work 5.0; ffnx 2 windows, 600 frames: gpu 26.0 submit 60.0 work 5.0 (1 window(s) with both left out)" in text
    r = mod.analyse([line.format(100, "4.0", "8.0", " | wmesh kept 200 shadow 74 of 19683 | terrain 4.0/5.0 blocks 20.5", "lean", "250.0", "0.0", 12000, "")])
    assert "wmesh kept 200 shadow 74 of 19683, terrain 4.0 ms (max 5.0), 20.5 blocks, lit lean 250.0 full 0.0, box 12000" in "\n".join(mod.report(r))


def test_hitches_and_failed_opens():
    r = analysed(SAMPLE2)
    hs = r["hitches"]
    assert len(hs) == 4 and r["hitches_lost"] == 1
    h = hs[0]
    assert (h["mode"], h["field"], h["battle"], h["frame"], h["unattr"]) == (0, "116", "-", 612.0, 388.0)
    assert h["files"]["fopen"] == (410, 180.0, 290) and h["files"]["scan"] == (31, 6.0, 31)
    assert h["map"] == (740, 12.0, 31) and h["lzss"] == (1, 38.0) and h["tex_game"] == (54, 71.0)
    assert h["rt"]["max_cmds"] == 41.0 and h["rt"]["types"]["tex+"] == (12, 30.0)
    assert h["ops"][0] == (41.0, "fopen", True, "direct/battle/rtaa.p") and len(h["ops"]) == 5
    assert h["rt"]["prev"] == 0 and h["rt"]["most_at"] == 0   # the first build's rt line (no prev): still parses
    assert hs[1]["rt"] is None and hs[2]["rt"]["types"]["tex-"] == (120, 390.0)
    # the pairing: the 406 ms frame's bgfx.frame wait, next to the render stall two before its own
    w = hs[3]
    assert (w["frame"], w["bfr"]) == (406.0, 390.0)
    assert (w["rt"]["prev"], w["rt"]["prev_cmds"], w["rt"]["max_cmds"], w["rt"]["most_at"]) == (2, 398.0, 0.5, -2)
    assert w["rt"]["types"]["tex-"] == (120, 390.0)
    g = r["by_apm"][0]["-"]
    assert g["open_failed"] == 2 and g.get("open_failed_seen")
    out = "\n".join(load().report(r))
    assert "hitches (a game frame or its render frame over 50 ms): 4 logged, 1 not logged (no room)" in out
    assert "  mode 0: 2 (2 game frames over 50 ms, 0 render-only); frame avg/max 366/612 ms" in out
    assert "  mode 1: 2 (1 game frames over 50 ms, 1 render-only)" in out
    assert "    direct/battle fopen 2 59.0\n    mods/Textures stat 2 26.0" in out
    assert "their most-command frames by type (n/ms): tex- 120/390.0 fb 2/6.0" in out
    assert "  io: open 5 1.5ms (failed 2) stat" in out
    slowest = out.split("  slowest (ms;")[1].splitlines()
    assert slowest[1].split()[:2] == ["612.0", "67.0"]
    assert slowest[2].split()[:2] == ["21.9", "426.3"]   # render-only: ranked by its render frame
    assert slowest[3].split()[:2] == ["406.0", "4.6"] and "| 16 390 0 16 |" in slowest[3]
    assert slowest[3].endswith("| prev 6/398/22 own+next 3/0/1")
    assert slowest[4].split()[:2] == ["120.0", "-"]


def test_old_logs_have_no_hitches():
    r = analysed()
    assert r["hitches"] == [] and r["hitches_lost"] == 0
    out = "\n".join(load().report(r))
    assert "hitches" not in out and "(failed" not in out



def test_hitch_absent_and_listings():
    """S1c Task 3: the files line's "absent n list n/ms (untyped n)" (the path index's answers and its listings) is read,
    shown per mode, and a line without it (the logs before) still parses"""
    lines = [
        "nx: perf: hitch mode 2 field - battle 324 frame 600.0 ms | work 590.0 limit 0.0 bgfx.frame 10.0 | timed 300.0 "
        "unattributed 290.0",
        "nx: perf: hitch files: fopen 12/4.0 (fail 1) stat 3/1.0 (fail 0) access 0/0.0 (fail 0) find 0/0.0 (fail 0) "
        "scan 0/0.0 (fail 0) absent 3 list 1/2.0 (untyped 7) | map 400/20.0 (rel 300/15.0, missing 380) | mod stat "
        "0/0.0 extract 0/0.0/0.0 | reads 10/0.1/2.0 | lzss 0/0.0 | tex game 0/0.0 mod 0/0.0/0.0 (png 0/0.0) | "
        "interp 0.0",
        "nx: perf: hitch mode 2 field - battle 324 frame 100.0 ms | work 90.0 limit 0.0 bgfx.frame 10.0 | timed 30.0 "
        "unattributed 60.0",
        "nx: perf: hitch files: fopen 2/1.0 (fail 0) stat 0/0.0 (fail 0) access 0/0.0 (fail 0) find 0/0.0 (fail 0) "
        "scan 0/0.0 (fail 0) absent 101 list 0/0.0 (untyped 0) | map 10/1.0 (rel 1/0.1, missing 0) | mod stat 0/0.0 "
        "extract 0/0.0/0.0 | reads 0/0.0/0.0 | lzss 0/0.0 | tex game 0/0.0 mod 0/0.0/0.0 (png 0/0.0) | interp 0.0",
    ]
    mod = load()
    r = mod.analyse(lines)
    a, b = r["hitches"]
    assert a["absent"] == 3 and a["list"] == (1, 2.0, 7) and a["files"]["fopen"] == (12, 4.0, 1)
    assert a["files"]["stat"] == (3, 1.0, 0) and a["map"] == (400, 20.0, 380)
    assert b["absent"] == 101 and b["list"] == (0, 0.0, 0)
    out = "\n".join(mod.report(r))
    assert "per hitch avg: fopen 2.5ms (fail 0) stat 0.5ms (fail 0) access 0.0ms (fail 0) find 0.0ms (fail 0) scan " \
           "0.0ms (fail 0) absent 52 list 0.5/1.0ms (untyped 3.5)" in out
    old = analysed(SAMPLE2)["hitches"][0]
    assert "absent" not in old and "list" not in old
    assert "absent" not in "\n".join(mod.report(analysed(SAMPLE2)))


def test_hitch_kept_textures():
    """S1c Task 11: the files line's "kept n/MB" after the mod texture loads (FFNx nx-0024) is read; a line without it
    (no kept texture taken, or the logs before) has none, and the other parts read as before"""
    base = ("nx: perf: hitch files: fopen 2/1.0 (fail 0) stat 0/0.0 (fail 0) access 0/0.0 (fail 0) find 0/0.0 (fail 0) "
            "scan 0/0.0 (fail 0) absent 1 list 0/0.0 (untyped 0) | map 10/1.0 (rel 1/0.1, missing 0) | mod stat 0/0.0 "
            "extract 0/0.0/0.0 | reads 0/0.0/0.0 | lzss 0/0.0 | tex game 17/10.4 mod 2/0.0/1.1 (png 0/0.0)")
    head = ("nx: perf: hitch mode 1 field 125 battle 324 frame 120.0 ms | work 110.0 limit 0.0 bgfx.frame 10.0 | timed "
            "30.0 unattributed 80.0")
    mod = load()
    r = mod.analyse([head, base + " kept 16/6.0 | interp 0.0", head, base + " | interp 0.0"])
    a, b = r["hitches"]
    assert a["tex_kept"] == (16, 6.0) and a["tex_mod"] == (2, 1.1) and a["tex_game"] == (17, 10.4) and a["interp"] == 0.0
    assert "tex_kept" not in b and b["tex_mod"] == (2, 1.1)
    mod.report(r)


def test_hitch_write_close_pgen_pmem():
    """S1c Task 18: the files line's "write n/ms close n/ms seek n" (FFNx write_file, close_file, seek_file and
    lgp_seek_file) and "pgen n/ms pmem c/r" (the battle's .p regeneration, the .p files served from memory, FFNx
    nx-0025) are read and shown per mode; a line without them (the logs before) has none, and the rest reads as before"""
    head = ("nx: perf: hitch mode 1 field - battle 320 frame 280.0 ms | work 270.0 limit 0.0 bgfx.frame 10.0 | timed "
            "200.0 unattributed 70.0")
    new_line = ("nx: perf: hitch files: fopen 12/20.0 (fail 4) stat 9/14.0 (fail 0) access 0/0.0 (fail 0) find 0/0.0 "
                "(fail 0) scan 0/0.0 (fail 0) write 160/4.2 close 16/9.6 seek 210 absent 170 list 0/0.0 (untyped 0) | "
                "map 275/3.8 (rel 100/1.0, missing 4) | mod stat 0/0.0 extract 0/0.0/0.0 | pgen 1/61.5 pmem 16/16 | "
                "reads 478/1.0/39.1 | lzss 0/0.0 | tex game 15/8.4 mod 4/0.0/0.1 (png 0/0.0) kept 11/8.5 | interp 0.0")
    old_line = ("nx: perf: hitch files: fopen 44/120.6 (fail 4) stat 41/64.5 (fail 0) access 0/0.0 (fail 0) find 0/0.0 "
                "(fail 0) scan 0/0.0 (fail 0) absent 170 list 0/0.0 (untyped 0) | map 275/3.8 (rel 100/1.0, missing 4) | "
                "mod stat 0/0.0 extract 0/0.0/0.0 | reads 478/1.0/39.1 | lzss 0/0.0 | tex game 15/8.4 mod 4/0.0/0.1 "
                "(png 0/0.0) kept 11/8.5 | interp 0.0")
    mod = load()
    r = mod.analyse([head, new_line, head, old_line])
    a, b = r["hitches"]
    assert a["write"] == (160, 4.2) and a["close"] == (16, 9.6) and a["seek"] == 210
    assert a["pgen"] == (1, 61.5) and a["pmem"] == (16, 16)
    assert a["files"]["fopen"] == (12, 20.0, 4) and a["absent"] == 170 and a["tex_kept"] == (11, 8.5)
    assert a["tex_mod"] == (4, 0.1) and a["reads"] == (478, 39.1)
    for k in ("write", "close", "seek", "pgen", "pmem"):
        assert k not in b
    assert b["files"]["fopen"] == (44, 120.6, 4) and b["tex_mod"] == (4, 0.1)
    out = "\n".join(mod.report(r))
    assert " write 80.0/2.1ms close 8.0/4.8ms seek 105 pgen 0.5/30.8ms pmem 8.0/8.0" in out
    assert "pgen" not in "\n".join(mod.report(mod.analyse([head, old_line])))


BCLK_LOG = """\
[    1.000] nx: battle clock: FF7_BATTLE_CLOCK=2 (unset: Switch 1's default): handheld battles run at 0x00020004
[    5.000] nx: perf: mode 1 n 300 undrawn 0 | work 6.0/12.0 limit 1.0 bgfx.frame 7.0/9.0 | gpu 11.0/13.0 | draws 300 | apm mixed
[    9.000] nx: battle clock: battle 1 (left): 0x00020003 (1020/307.2/1331.2 MHz) rc 0x0 (late frames 0 of the last 30)
[    9.001] nx: battle clock: battle 1: 384 MHz, boosted 2 time(s), 6.5 s at 460.8 MHz, 590 frame(s) judged
[   20.000] nx: battle clock: battle 2: 384 MHz, boosted 0 time(s), 0.0 s at 460.8 MHz, 0 frame(s) judged
[   20.001] nx: battle clock: battle 2: no frame judged in 400 frames: the battle clock saw no frame ends
[   30.000] nx: battle clock: battle 3: 384 MHz, boosted 1 time(s), 0.5 s at 460.8 MHz
"""


def test_battle_clock_lines_and_summary():
    """Switch 1's battle clock (S1c Task 14): its lines listed; per battle boosts, s at 460.8 MHz, frames judged
    (battle 3: a line without the judged count, "-"); totals 3 battles, 2 boosted, 3 boosts, 7.0 s."""
    mod = load()
    r = mod.analyse(BCLK_LOG.splitlines())
    assert len(r["bclk"]) == 6
    assert [b["k"] for b in r["bclk_battles"]] == [1, 2, 3]
    assert r["bclk_battles"][0] == {"k": 1, "boosts": 2, "boost_s": 6.5, "judged": 590}
    assert r["bclk_battles"][2]["judged"] is None
    out = "\n".join(mod.report(r))
    assert "battle clock (FF7_BATTLE_CLOCK):" in out
    assert "  nx: battle clock: battle 2: no frame judged in 400 frames" in out
    assert "3 battle(s), 2 boosted, 3 boost(s), 7.0 s at 460.8 MHz" in out
    rows = [l.split() for l in out.splitlines() if l.startswith("   ") and l.split()[0].isdigit()]
    assert rows == [["1", "2", "6.5", "590"], ["2", "0", "0.0", "0"], ["3", "1", "0.5", "-"]]
    # a log without the battle clock: no section
    assert "battle clock (FF7" not in "\n".join(mod.report(analysed()))


def boost_hitch(mode, frame, unattr, boost, after, n=5, work=None):
    work = frame if work is None else work
    return (f"nx: perf: hitch mode {mode} field 125 battle 324 frame {frame:.1f} ms | work {work:.1f} limit 0.0 "
            f"bgfx.frame {frame - work:.1f} "
            f"| timed 1.0 unattributed {unattr:.1f} | boost {'on' if boost else 'off'} {boost:.1f} | after {n} max {after:.1f}")


BOOST_LOG = [
    "nx: load boost: FF7_LOAD_BOOST=alt: every second stall (the 2nd, 4th, ...) runs with the CPU boost",
    boost_hitch(1, 478.0, 233.0, 0.0, 123.0), boost_hitch(1, 75.0, 55.0, 0.0, 123.0), boost_hitch(1, 123.0, 107.0, 0.0, 17.0),
    boost_hitch(1, 340.0, 140.0, 299.0, 80.0), boost_hitch(1, 80.0, 60.0, 80.0, 30.0),
    boost_hitch(0, 500.0, 90.0, 459.0, 16.8), boost_hitch(0, 60.0, 50.0, 0.0, 0.0, n=0),
    boost_hitch(1, 56.0, 8.0, 56.0, 20.0, work=9.0),   # the last one before the off: the slow GPU's, not a stalled frame
    boost_hitch(1, 21.9, 20.0, 0.0, 17.0),   # render-only (its render frame was the slow one): left out of the split
    "nx: load boost: this run: 4 stall(s), 2 boosted, 0.898 s boosted",
]


def test_load_boost_split():
    """FF7_LOAD_BOOST (S1c Task 21): the hitch line's "boost on|off ms | after n max ms", split per mode.
    mode 1 off: frames 478, 75, 123 -> median 123; unattributed 233, 55, 107 -> 107; after 123, 123, 17 -> median 123,
    max 123. on: 340, 80 -> 210; 140, 60 -> 100; 80, 30 -> 55, max 80; boosted share 299, 80 -> 189.5 -> 190.
    mode 0's off frame had no frame after it: "-".
    Boosted time outside the stalled frames: 898 - (299 + 80 + 459) = 60 ms over 2 boosted stalls, 30 each."""
    mod = load()
    r = mod.analyse(BOOST_LOG)
    assert len(r["hitches"]) == 9 and len(r["boost"]) == 2
    assert r["hitches"][3]["boost"] == 299.0 and r["hitches"][3]["after"] == (5, 80.0) and r["hitches"][3]["unattr"] == 140.0
    out = "\n".join(mod.report(r))
    assert "CPU boost (FF7_LOAD_BOOST):" in out
    assert "  nx: load boost: this run: 4 stall(s), 2 boosted, 0.898 s boosted" in out
    split = out.split("CPU boost split")[1].splitlines()[1:]
    assert [l.split() for l in split[:4]] == [
        ["mode", "0", "off", "1", "|", "60", "|", "50", "|", "-/-", "|", "-"],
        ["mode", "0", "on", "1", "|", "500", "|", "90", "|", "17/17", "|", "459"],
        ["mode", "1", "off", "3", "|", "123", "|", "107", "|", "123/123", "|", "-"],
        ["mode", "1", "on", "2", "|", "210", "|", "100", "|", "55/80", "|", "190"]]
    assert split[4] == "  boosted outside these frames: 60 ms over 2 boosted stall(s), 30 ms each"
    assert "a boosted frame that drops under 50 ms has no line here" in out
    # no run line (the log was cut, or --to): not said
    assert "outside these frames" not in "\n".join(mod.report(mod.analyse(BOOST_LOG[:-1])))


def test_no_boost_split_without_a_boost():
    """nothing boosted (the default), or a log from before the boost column: no split, and the hitches read as before"""
    mod = load()
    r = mod.analyse([boost_hitch(1, 478.0, 233.0, 0.0, 123.0)])
    assert r["hitches"][0]["boost"] == 0.0 and "CPU boost" not in "\n".join(mod.report(r))
    old = analysed(SAMPLE2)
    assert "boost" not in old["hitches"][0] and "after" not in old["hitches"][0]
    assert "CPU boost" not in "\n".join(mod.report(old))


def stall(n, length, boosted, mode, k, gap=None, after=17.0, battle=322, cap=False):
    head = f"length {length:.1f} ms" if length is not None else "cut short"
    return (f"nx: load boost: stall {n}: {head}, {'boosted' if boosted else 'not boosted'}{', at the cap' if cap else ''}, "
            f"mode {mode} battle {battle} #{k}, gap {'-' if gap is None else f'{gap:.1f} ms'}, after 5 max {after:.1f} ms")


STALL_LOG = [
    stall(1, 900.0, False, 1, 1),                                       # the run's first battle: cold
    stall(2, 150.0, True, 0, 1, gap=9000.0),                            # back in the field
    stall(3, 690.0, False, 1, 2, gap=9000.0), stall(4, 60.0, True, 1, 2, gap=5000.0),   # battle 2: its entry, a later load
    stall(5, 700.0, False, 1, 3, gap=9000.0, after=20.0),
    stall(6, 340.0, True, 1, 4, gap=9000.0), stall(7, 100.0, False, 1, 4, gap=0.0, after=25.0),   # an entry in two stalls
    stall(8, 400.0, True, 1, 5, gap=9000.0, after=50.0),
    stall(9, None, False, 1, 6),                                        # HOME in the entry
    stall(10, 80.0, True, 1, 6, gap=None),
    stall(11, 170.0, False, 0, 6, gap=50.0),                            # another mode: another load, however close
    "nx: load boost: this run: 11 stall(s), 5 boosted, 1.030 s boosted, 0 stopped at the 3000 ms cap",
]


def test_boost_stalls():
    """FF7_LOAD_BOOST's stall lines: the whole stall in both arms, no 50 ms cut. Stalls of one mode and battle that follow
    each other within 100 ms are one load: 340 + 0 + 100 = 440 ms, counted for its first stall's arm.
    mode 1 off: 900, 690, 700 -> 700; on: 60, 440, 400, 80 -> 240. mode 0 off 170, on 150.
    Entries (the first load of battles 2 to 5; 1 is the run's first, 6's was cut short): off 690, 700 -> 695, after 17, 20
    -> 18.5/20; on 440, 400 -> 420, after 25, 50 -> 37.5/50; 275 ms shorter."""
    mod = load()
    r = mod.analyse(STALL_LOG)
    out = "\n".join(mod.report(r))
    part = out.split("CPU boost stalls")[1].splitlines()[1:]
    assert [l.split() for l in part[:4]] == [
        ["mode", "0", "off", "1", "|", "170", "|", "170", "|", "17/17"],
        ["mode", "0", "on", "1", "|", "150", "|", "150", "|", "17/17"],
        ["mode", "1", "off", "3", "|", "700", "|", "900", "|", "17/20"],
        ["mode", "1", "on", "4", "|", "240", "|", "440", "|", "21/50"]]
    assert part[4] == ("  battle entries (each battle's first load, without the run's first battle): off 2, median 695 ms, next 5 "
                       "18/20 ms; on 2, median 420 ms, next 5 38/50 ms: boosted 275 ms shorter")
    assert part[5] == "  1 load(s) of stalls from both arms (counted for the first stall's), 1 stall(s) cut short (left out)"
    # slower with the boost, and one arm alone
    slow = mod.analyse([stall(1, 500.0, False, 1, 2), stall(2, 600.0, True, 1, 3, gap=900.0)])
    assert "boosted 100 ms longer" in "\n".join(mod.report(slow))
    one = "\n".join(mod.report(mod.analyse([stall(2, 600.0, True, 1, 3, gap=900.0)])))
    assert "off 0; on 1, median 600 ms" in one and "shorter" not in one and "longer" not in one
    assert "CPU boost stalls" not in "\n".join(mod.report(mod.analyse(BOOST_LOG)))


def test_boost_stalls_restart():
    """a second start in one log counts its stalls and battles from 1 again: nothing is joined across it"""
    mod = load()
    r = mod.analyse([stall(1, 500.0, False, 1, 2), stall(2, 400.0, True, 1, 3, gap=900.0),
                     stall(1, 700.0, False, 1, 1), stall(2, 600.0, False, 1, 2, gap=10.0)])
    out = "\n".join(mod.report(r))
    assert "off 2, median 550 ms" in out and "on 1, median 400 ms" in out
