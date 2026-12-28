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
    # S1c Task 30: the draws its pieces took once neighbours are joined, for the picture and the shadow map
    r = mod.analyse([line.format(1000, 280, " draws 300+70"), line.format(1100, 300, " draws 340+80")])
    assert "wmesh kept 1050 shadow 290 of 19683 in 320+75 draws" in "\n".join(mod.report(r))
    r = mod.analyse([line.format(1000, 280, ""), line.format(1100, 300, " draws 340+80")])
    assert "wmesh kept 1050 shadow 290 of 19683\n" in "\n".join(mod.report(r))   # an older log among them: no average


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


def test_field_frame_split():
    """S1c Task 34: a field's frame line split into tiles, models, FFNx's drawing and the undrawn frames; FF7_FIELD_NATIVE=alt's
    two turns side by side, from the windows that had one of them only"""
    mod = load()
    line = ("nx: perf: mode 0 n {} undrawn {} | work {} limit 3.0 bgfx.frame 1.0/2.0 | rt submit 3.0/4.0 flip 1.0/2.0 "
            "swap 1.0/2.0 finish 0.0/0.0 cmds 0.3/0.5 waitSubmit 2.0 | gpu 6.0/7.0 | draws 156 | present -{} | field tiles {} {} "
            "models {}/{} {} draw {} undrawn {}{}")
    r = mod.analyse([line.format(100, 100, "20.0/30.0", "", 1464, 2.4, 13, 205, 6.0, 4.0, 10.0, ""),
                     line.format(300, 0, "12.0/20.0", " | lit lean: lean 281.0 full 0.0 box 9000", 1464, 1.2, 13, 205, 4.0, 2.0, "-", " | apm 0x92220008")])
    text = "\n".join(mod.report(r))
    assert "mode 0: 1 windows, 100 frames, undrawn 100, draws 156, field tiles 1464 in 2.4 ms, models 13/205 in 6.0 ms, draw 4.0 ms, an undrawn frame 10.0 ms" in text
    assert "field tiles 1464 in 1.2 ms, models 13/205 in 4.0 ms, draw 2.0 ms\n" in text   # nothing undrawn: not said
    assert "native code in turns" not in text
    rows = [line.format(100, 100, "20.0/30.0", "", 1464, 2.4, 13, 205, 6.0, 4.0, 10.0, " | native off"),
            line.format(200, 100, "14.0/22.0", "", 1464, 0.6, 13, 205, 6.0, 4.0, 8.0, " | finish skip | native on"),
            line.format(200, 100, "13.0/22.0", "", 1464, 0.6, 13, 205, 6.0, 4.0, 8.0, " | finish skip | native on"),
            line.format(2, 0, "1600.0/3200.0", "", 1464, 0.6, 13, 205, 6.0, 4.0, "-", " | native on"),   # a load
            line.format(200, 100, "16.0/22.0", "", 1464, 1.0, 13, 205, 6.0, 4.0, 9.0, " | native mixed")]
    text = "\n".join(mod.report(mod.analyse(rows)))
    assert "native code in turns (FF7_FIELD_NATIVE=alt): mode turn windows frames | median work an interval | tiles models draw undrawn, ms" in text
    assert "  0 native 3 402 | 14.0 | 0.6 6.0 4.0 8.0" in text
    assert "  0 lifted 1 100 | 20.0 | 2.4 6.0 4.0 10.0" in text
    assert "  1 window(s) with both left out" in text
    # Task 35's turns are in battles too: no field part there
    b = rows[1].replace("mode 0", "mode 1").split(" | field")[0] + " | native on"
    assert "  1 native 1 200 | 14.0 | - - - -" in "\n".join(mod.report(mod.analyse([b])))
    # a mod's patch kept some functions lifted: said so. All of them: that turn is no native one, and nothing is compared
    part = [rows[0], rows[1].replace("native on", "native part")]
    text = "\n".join(mod.report(mod.analyse(part)))
    assert "  0 partly native 1 200 | 14.0 | 0.6 6.0 4.0 8.0" in text and "  0 native" not in text
    none = [rows[0], rows[1].replace("native on", "native none"), rows[2].replace("native on", "native none")]
    text = "\n".join(mod.report(mod.analyse(none)))
    assert "  0 lifted 1 100 | 20.0" in text and "0 native" not in text
    assert "  2 window(s) of the native turn ran lifted code only (ff7.log says why, \"is not native\"): left out" in text


def test_refresh_counts():
    """S1c Task 37: the refreshes each mode's queue calls fell in, summed over its windows; logs without the part as before"""
    mod = load()
    line = ("nx: perf: mode 2 n 300 undrawn 0 | work 8.0/9.0 limit 8.5 bgfx.frame 0.2/0.3 | rt submit 5.2/14.9 flip 0.2/0.4 "
            "swap 0.2/0.4 finish 0.0/0.0 cmds 0.1/0.3 waitSubmit 11.1 | gpu 7.7/9.3 | draws 263 | present 296/3/1/0/0{} | wmesh kept 260 "
            "shadow 182 of 19683 draws 110+103 | terrain 1.9/2.4 blocks 25.0 | lit lean: lean 128.1 full 0.0 box 12000 | apm 0x00020004 | finish skip")
    text = "\n".join(mod.report(mod.analyse([line.format("")])))
    assert "refreshes:" not in text and "mode 2 apm 0x00020004 finish skip: 1 windows" in text
    rows = [line.format(" | refresh ok 298 repeat 2 double 0 margin 3.9/0.4 gpu late 2"),
            line.format(" | refresh ok 199 repeat 0 double 1 margin 6.9/2.0 gpu late 0"), line.format("")]
    text = "\n".join(mod.report(mod.analyse(rows)))
    assert "  refreshes: 500 queue calls, 2 repeat(s) (0.40%), 1 double; margin 5.1 ms, least 0.4; gpu late 2" in text
    assert "terrain 1.9 ms" in text and "lit lean 128.1" in text          # the parts after it are still read
    text = "\n".join(mod.report(mod.analyse([line.format(" | refresh ok 299 repeat 0 double 0 margin 12.7/11.9")])))
    assert "  refreshes: 299 queue calls, 0 repeat(s) (0.00%), 0 double; margin 12.7 ms, least 11.9\n" in text
    assert "frame timing" not in text


def test_pace_turns():
    """FF7_PACE=alt: the two turns' refreshes side by side per mode, from the windows that had one of them only"""
    mod = load()
    line = ("nx: perf: mode {} n 300 undrawn 0 | work 8.0/9.0 limit 8.5 bgfx.frame 0.2/0.3 | rt submit 5.2/14.9 flip 0.2/0.4 "
            "swap 0.2/0.4 finish 0.0/0.0 cmds 0.1/0.3 waitSubmit 11.1 | gpu 7.7/9.3 | draws 263 | present 296/3/1/0/0{} | finish skip{}")
    rf = " | refresh ok {} repeat {} double {} margin {}/{} gpu late {}"
    rows = [line.format(2, rf.format(300, 0, 0, 12.7, 11.2, 0), " | native on | pace lock"),
            line.format(2, rf.format(296, 2, 2, 12.5, 0.3, 1), " | pace lock"),
            line.format(2, rf.format(200, 50, 50, 1.1, 0.0, 3), " | pace edge"),
            line.format(2, rf.format(270, 3, 3, 7.0, 0.1, 0), " | pace mixed"),
            line.format(2, "", " | pace edge"),                               # the turn began in the window's last second
            line.format(1, rf.format(300, 0, 0, 12.7, 12.0, 0), " | pace lock")]
    text = "\n".join(mod.report(mod.analyse(rows)))
    assert "frame timing in turns (FF7_PACE): mode turn windows | refreshes" in text
    assert "  2 lock 2 | 600 queue calls, 2 repeat(s) (0.33%), 2 double; margin 12.6 ms, least 0.3; gpu late 1" in text
    assert "  2 edge 1 | 300 queue calls, 50 repeat(s) (16.67%), 50 double; margin 1.1 ms, least 0.0; gpu late 3" in text
    assert "  1 lock 1 | 300 queue calls" in text and "  1 window(s) with both left out" in text
    # windows in which no turn was held: left out, and counted
    none = line.format(2, rf.format(100, 100, 100, 8.0, 0.0, 9), " | pace none")
    text = "\n".join(mod.report(mod.analyse(rows + [none, none])))
    assert "  2 edge 1 | 300 queue calls" in text and "  2 lock 2 | 600 queue calls" in text
    assert "  2 window(s) in which the frames were not held left out (ff7.log says why: \"is not held\", or \"in reserve\")" in text
    text = "\n".join(mod.report(mod.analyse([rows[0], none])))   # FF7_PACE=1, and it did not hold everywhere
    assert "frame timing in turns" in text and "  1 window(s) in which the frames were not held left out" in text
    # the lock alone (FF7_PACE=1): nothing to set side by side
    assert "frame timing in turns" not in "\n".join(mod.report(mod.analyse([rows[0], rows[5]])))


PASS_LINE = ("nx: perf: mode {} n {} undrawn 0 | work 8.0/9.0 limit 8.5 bgfx.frame 0.2/0.3 | rt submit 5.2/14.9 flip 0.2/0.4 "
             "swap 0.2/0.4 finish 0.0/0.0 cmds 0.1/0.3 waitSubmit 11.1 | gpu {}/9.3 | draws 263 | present 296/3/1/0/0{} | finish skip | pace lock{}{}")
PASS_PART = " | pass n {} shadow {} scene {} menu {} post {} over {} other {} sum {} prims {}"
SYS_LINE = ("nx: perf: sys 1020/{}/1331 MHz apm conf 0x00020004 handheld | cpu% game 60 render 70 (core 1, by core 2/86/2) main 2 feeder 8 | "
            "idle% c0 20 c1 30 c2 90 | audio mix 1.0/2.0 ms per 10 ms block, underruns 0")
SCENE_HEAD = ("scene formats in turns (FF7_SCENE_FORMAT), to compare in one boot at one GPU clock only: mode clock format windows frames | gpu avg "
              "(times 1.63: real ms) | passes avg, real ms: shadow scene menu post over other sum | prims")
NO_BOOT = "boot not in the log, CRT: style not in the log"


def scene_window(fmt, scene_ms, clock, apm="0x00020004", mode=1, gpu=8.0):
    """a window with one mode's line and its sys line; every pass but the scene's is 1 ms"""
    one = "1.00/1.00"
    part = PASS_PART.format(300, one, f"{scene_ms:.2f}/{scene_ms:.2f}", one, one, one, "-/-", f"{scene_ms + 4:.2f}", 40000)
    return [PASS_LINE.format(mode, 300, gpu, f" | apm {apm}" if apm else "", f" | scene {fmt}", part), SYS_LINE.format(clock)]


def scene_table(mod, lines):
    """the formats' table under its head; of a log without a boot line also without the one part's heading"""
    text = mod.report(mod.analyse(lines))
    if SCENE_HEAD not in text:
        return text
    at = text.index(SCENE_HEAD) + 1
    return text[at + (text[at] == "  " + NO_BOOT):]


def test_gpu_passes_and_scene_formats():
    """FF7_GPU_PASSES=1: the passes' averages, weighted by the frames measured; FF7_SCENE_FORMAT=alt: the two formats side by side per mode, passes too"""
    mod = load()
    ps, sysl = PASS_PART, SYS_LINE.format(384)
    apm = " | apm 0x00020004"
    rows = [PASS_LINE.format(1, 300, 8.0, apm, " | scene rgba16", ps.format(100, "1.00/1.20", "6.00/7.00", "0.50/0.60", "4.00/4.10", "0.20/0.30", "-/-", "11.70", 40000)), sysl,
            PASS_LINE.format(1, 100, 9.0, apm, " | scene rgba16", ps.format(100, "1.00/1.40", "8.00/9.00", "0.50/0.60", "4.00/4.20", "0.20/0.30", "0.40/9.00", "14.10", 44000)), sysl,
            PASS_LINE.format(1, 200, 6.0, apm, " | scene rgb10a2", ps.format(200, "1.00/1.20", "4.00/5.00", "0.25/0.30", "3.00/3.10", "0.20/0.30", "-/-", "8.45", 40000)),
            PASS_LINE.format(3, 50, 2.0, apm, " | scene rgba16", ps.format(0, "-/-", "-/-", "-/-", "-/-", "-/-", "-/-", "-", 900)), sysl]
    text = "\n".join(mod.report(mod.analyse(rows)))
    assert SCENE_HEAD in text, text
    # by the frames measured, 100 and 100, not by those drawn, 300 and 100: scene (6 + 8)/2, other (0 + 0.4)/2, sum (11.7 + 14.1)/2;
    # gpu and prims are of the drawn frames: (8*300 + 9*100)/400, (40000*300 + 44000*100)/400
    assert "  1 384 rgba16 2 400 | 8.2 | 1.00 7.00 0.50 4.00 0.20 0.20 12.90 | 41000" in text, text
    assert "  1 384 rgb10a2 1 200 | 6.0 | 1.00 4.00 0.25 3.00 0.20 - 8.45 | 40000" in text, text
    assert ("  passes at 384 MHz, 200 frames, real ms avg/max: shadow 1.00/1.40 scene 7.00/9.00 menu 0.50/0.60 post 4.00/4.20 over 0.20/0.30 "
            "other 0.20/9.00 sum 12.90, prims 41000") in text, text
    # the passes alone: no formats' table; neither: nothing of it
    alone = PASS_LINE.format(1, 300, 8.0, "", "", ps.format(290, "1.00/1.20", "6.00/7.00", "0.50/0.60", "4.00/4.10", "0.20/0.30", "-/-", "11.70", 40000))
    text = "\n".join(mod.report(mod.analyse([alone])))
    assert "scene formats" not in text and "mode 1 finish skip: 1 windows" in text
    assert "  passes, GPU clock not known, 290 frames, real ms avg/max: " in text and "other - sum 11.70, prims 40000" in text
    text = "\n".join(mod.report(mod.analyse([PASS_LINE.format(1, 300, 8.0, "", "", "")])))
    assert "passes" not in text and "scene" not in text and "mode 1 finish skip: 1 windows" in text


def test_scene_formats_are_compared_at_one_gpu_clock():
    """The battle clock's boost (384 -> 460.8 MHz) makes the same pass a sixth shorter: averages are per clock, and a window in which the clock
    changed is in none of them"""
    mod = load()
    boost = "0x92220008"
    lines = (scene_window("rgba16", 8, 384) + scene_window("rgba16", 6.7, 460, boost) + scene_window("rgba16", 7.5, 460, "mixed") +
             scene_window("rgb10a2", 7, 384) + scene_window("rgb10a2", 7.2, 384, "mixed"))
    table = scene_table(mod, lines)
    rows = [t for t in table if " minus " not in t]
    assert [t.split(" | ")[0].strip() for t in rows[:5]] == ["1 384 rgba16 1 300", "1 384 rgb10a2 1 300", "1 460 rgba16 1 300",
                                                            "1 changed rgba16 1 300", "1 changed rgb10a2 1 300"], table
    assert " | 1.00 8.00 1.00 " in rows[0] and " | 1.00 7.00 1.00 " in rows[1] and " | 1.00 6.70 1.00 " in rows[2]
    assert rows[5] == "  changed: the GPU's clock changed in the window, or its reading does not fit the window: not to be compared"
    # the modes' own lines too
    text = "\n".join(mod.report(mod.analyse(lines)))
    assert "  passes at 384 MHz, 300 frames" in text and "  passes at 460 MHz, 300 frames" in text
    assert "  passes, GPU clock changed, not to be compared, 300 frames" in text
    # the formats never at the same clock: said, with the setting that holds it
    table = scene_table(mod, scene_window("rgba16", 6.7, 460, boost) + scene_window("rgb10a2", 7, 384))
    assert "  mode 1: the two formats never ran at the same clock: nothing to compare (FF7_BATTLE_CLOCK=1 and FF7_MAP_CLOCK=1 hold it)" in table


SIZE_HEAD = SCENE_HEAD.replace("scene formats", "battle sizes").replace("FF7_SCENE_FORMAT", "FF7_BATTLE_RES").replace("clock format windows", "clock size windows")


def test_battle_sizes_are_compared_as_the_formats_are():
    """FF7_BATTLE_RES=alt: the same table and the same difference between neighbours, by the same code: the formats' lines with the names changed"""
    mod = load()
    log = [w for i in range(5) for w in (("a", 8.0 + 0.01 * (i % 3)), ("b", 5.0 + 0.02 * (i % 2)))]

    def lines(a, b):
        return sum((scene_window(a if n == "a" else b, ms, 384) for n, ms in log), [])

    text = mod.report(mod.analyse(lines("full", "screen")))
    assert SIZE_HEAD in text and SCENE_HEAD not in text, text
    formats = mod.report(mod.analyse(lines("rgba16", "rgb10a2")))
    table = "\n".join(text[text.index(SIZE_HEAD) + 1:])
    assert "screen minus full over 9 pairs" in table
    assert table == "\n".join(formats[formats.index(SCENE_HEAD) + 1:]).replace("rgba16", "full").replace("rgb10a2", "screen"), text
    # never at the same clock: said with this one's word
    text = mod.report(mod.analyse(scene_window("full", 6.7, 460, "0x92220008") + scene_window("screen", 7, 384)))
    assert "  mode 1: the two sizes never ran at the same clock: nothing to compare (FF7_BATTLE_CLOCK=1 and FF7_MAP_CLOCK=1 hold it)" in text
    # two boots of one log, one with each setting: two tables, neither with the other's windows
    text = mod.report(mod.analyse([BOOT.format(1)] + lines("rgba16", "rgb10a2") + [BOOT.format(2)] + lines("full", "screen")))
    a, b = text.index(SCENE_HEAD), text.index(SIZE_HEAD)
    assert a < b and not any("full" in t or "boot 2" in t for t in text[a:b]) and not any("rgb" in t or "boot 1" in t for t in text[b:])


def test_a_window_whose_clock_changed_is_found():
    """By the apm tags of all its modes, by a reading that is not the tag's clock (the pump reads every 5 s, so it can be the last window's), and
    without tags by the readings before and after it"""
    mod = load()

    def clocks(lines):
        return [w["clock"] for w in mod.analyse(lines)["windows"]]

    a, b = scene_window("rgba16", 8, 384), scene_window("rgba16", 8, 460, "0x92220008")
    assert clocks(a + b) == ["384", "460"]
    # the field at stock, then the battle: two tags in one window
    assert clocks(scene_window("rgba16", 8, 384, "0x00020003", mode=0)[:1] + a + b) == ["changed", "460"]
    # an old reading: the tag says 460.8, the reading still 384
    assert clocks(a + scene_window("rgba16", 8, 384, "0x92220008") + b) == ["384", "changed", "460"]
    # a clock held by something else (one reading all through) is what it is, whatever the tag says
    assert clocks(scene_window("rgba16", 8, 768) + scene_window("rgba16", 8, 768, "0x92220008")) == ["768", "768"]
    # docked or without the policy: no tags
    plain = [scene_window("rgba16", 8, c, None) for c in (307, 307, 768, 768)]
    assert clocks(sum(plain, [])) == ["307", "changed", "changed", "768"]
    # no sys line: a mode's second line begins the next window; a clock that was not read
    assert clocks(a[:1] + a) == [None, "384"] and clocks(scene_window("rgba16", 8, "-")) == [None]


BOOT = "==== nx boot ==== (clock {}; previous run exited cleanly; log open, marker written)"
CRT_SET = "launcher: setting crt_{} = {}"


def post_window(post, fmt=None):
    """a battle window at 384 MHz with this post time, every other pass 1 ms"""
    one = "1.00/1.00"
    part = PASS_PART.format(300, one, one, one, f"{post:.2f}/{post:.2f}", one, "-/-", f"{post + 4:.2f}", 40000)
    return [PASS_LINE.format(1, 300, 8.0, " | apm 0x00020004", f" | scene {fmt}" if fmt else "", part), SYS_LINE.format(384)]


def test_passes_are_kept_apart_by_boot():
    """nx.log goes on from boot to boot, and a CRT style is a launcher setting, so another style is another boot: 1.00 ms of post in one and 3.00
    in the next are not 2.00. Each part names its boot and the settings in force: the last ones logged, in whatever boot"""
    mod = load()
    log = ([BOOT.format(1), CRT_SET.format("filter", "true"), CRT_SET.format("style", "'2'"), CRT_SET.format("style", "'0'")] +
           [BOOT.format(2)] + post_window(1) + [BOOT.format(3), CRT_SET.format("style", "'1'"), BOOT.format(4)] + post_window(3))
    text = mod.report(mod.analyse(log))
    first = text.index("  GPU passes, boot 2 (log line 5), CRT: crt_filter = true, crt_style = '0' (Classic); not in the log: crt_curvature, crt_vignette")
    second = text.index("  GPU passes, boot 4 (log line 10), CRT: crt_filter = true, crt_style = '1' (TV); not in the log: crt_curvature, crt_vignette")
    assert second == first + 2, text
    assert "300 frames" in text[first + 1] and " post 1.00/1.00 " in text[first + 1] and " post 3.00/3.00 " in text[second + 1], text
    assert "post 2.00" not in "\n".join(text)
    # the other numbers of a mode are over both boots, as ever: said
    said = "GPU passes and scene formats are kept apart by boot; every other number is over all the boots of the log"
    assert said in text
    # from the middle of a boot on: still that boot, and the settings from before the part that is read
    text = mod.report(mod.analyse(log, start="nx: perf: sys"))
    assert any(t.startswith("  GPU passes, boot 4 (log line 10), CRT: crt_filter = true, crt_style = '1' (TV)") for t in text), text
    assert said not in text
    # nothing known (nx.log begins anew at 4 MB), or not the style
    text = mod.report(mod.analyse([BOOT.format(1)] + post_window(1)))
    assert "  GPU passes, boot 1 (log line 1), CRT: style not in the log" in text, text
    text = mod.report(mod.analyse([CRT_SET.format("curvature", "false"), BOOT.format(1)] + post_window(1)))
    assert "  GPU passes, boot 1 (log line 2), CRT: style not in the log, crt_curvature = false; not in the log: crt_filter, crt_vignette" in text, text
    # a log without passes says nothing of it
    text = "\n".join(mod.report(mod.analyse([BOOT.format(1), PASS_LINE.format(1, 300, 8.0, "", "", ""), BOOT.format(2),
                                             PASS_LINE.format(1, 300, 8.0, "", "", "")])))
    assert "boot" not in text and "mode 1 finish skip: 2 windows" in text


def test_scene_formats_are_kept_apart_by_boot():
    mod = load()
    log = ([BOOT.format(1), CRT_SET.format("style", "'0'"), BOOT.format(2)] + post_window(1, "rgba16") + post_window(1, "rgb10a2") +
           [CRT_SET.format("style", "'1'"), BOOT.format(3)] + post_window(3, "rgba16"))
    table = scene_table(mod, log)
    assert table[0].startswith("  boot 2 (log line 3), CRT: crt_style = '0' (Classic)"), table
    assert table[1].startswith("  1 384 rgba16 1 300 | 8.0 | 1.00 1.00 1.00 1.00 1.00 - 5.00 |"), table
    assert table[2].startswith("  1 384 rgb10a2 1 300 | 8.0 | 1.00 1.00 1.00 1.00 1.00 - 5.00 |"), table
    assert table[4].startswith("  boot 3 (log line 9), CRT: crt_style = '1' (TV)"), table
    assert table[5].startswith("  1 384 rgba16 1 300 | 8.0 | 1.00 1.00 1.00 3.00 1.00 - 7.00 |"), table


def test_a_window_does_not_reach_over_a_boot():
    """a boot that ends between a mode's line and the sys line, and the clocks of the boot before"""
    mod = load()
    a = scene_window("rgba16", 8, 384)
    windows = mod.analyse([BOOT.format(1)] + a + a[:1] + [BOOT.format(2)] + scene_window("rgba16", 8, 384, mode=2))["windows"]
    assert [w["clock"] for w in windows] == ["384", None, "384"]
    docked, stock = scene_window("rgba16", 8, 768, None), scene_window("rgba16", 8, 307, None)
    windows = mod.analyse([BOOT.format(1)] + docked + [BOOT.format(2)] + stock)["windows"]
    assert [w["clock"] for w in windows] == ["768", "307"]


def minus(mod, lines):
    return [t for t in scene_table(mod, lines) if " minus " in t]


def test_the_formats_difference_and_its_spread():
    """The difference comes from neighbouring turns. A8.0 B7.5 A8.2 B7.5 A8.0: -0.5 -0.7 -0.7 -0.5, mean -0.60, their variance 0.04/3. Each turn between
    two others is in two pairs, so for turns that scatter alone the mean's is that times (2n - 1) / (n (n - 1)) = 7/12, not 1/4: 0.09"""
    mod = load()
    a, b = "rgba16", "rgb10a2"
    battle = (scene_window(a, 8.0, 384) + scene_window(b, 7.5, 384) + scene_window(a, 8.2, 384) + scene_window(b, 7.5, 384) + scene_window(a, 8.0, 384))
    line, = minus(mod, battle)
    assert line.startswith("  1 384 rgb10a2 minus rgba16 over 4 pairs of neighbouring turns (3 rgba16, 2 rgb10a2), mean +- standard error: "
                           "sum -0.60 +- 0.09, shadow 0.00 +- 0.00 (not resolved), scene -0.60 +- 0.09, menu 0.00"), line
    assert line.endswith(", gpu 0.00 +- 0.00 (not resolved)") and "other" not in line, line
    # three pairs say nothing, however well they agree
    line, = minus(mod, battle[:8])
    assert "over 3 pairs of neighbouring turns (2 rgba16, 2 rgb10a2), not resolved (fewer than 4 pairs)" in line, line
    line, = minus(mod, battle[:4])
    assert "over 1 pair of neighbouring turns (1 rgba16, 1 rgb10a2), not resolved (fewer than 4 pairs)" in line and "scene -0.50 +- -" in line, line
    # a turn is all its windows, by the frames measured; the window of a change has a line of each
    both = [scene_window(a, 8, 384)[0], *scene_window(b, 7, 384)]
    line, = minus(mod, scene_window(a, 8, 384) + both + scene_window(b, 7, 384))
    assert "over 1 pair of neighbouring turns (1 rgba16, 1 rgb10a2)" in line and "scene -1.00 +- -" in line, line
    # without FF7_GPU_PASSES: by the gpu column alone
    plain = [t for k, gpu in enumerate((8.0, 7.5, 8.2, 7.5, 8.0))
             for t in (PASS_LINE.format(1, 300, gpu, " | apm 0x00020004", f" | scene {(a, b)[k % 2]}", ""), SYS_LINE.format(384))]
    line, = minus(mod, plain)
    assert line.endswith("mean +- standard error: gpu -0.60 +- 0.09"), line


def test_a_drift_is_not_a_difference():
    """Two unbroken battles in which the picture gets dearer all the time, the format changed every two windows and without any effect: the bare
    averages differ, the difference must not count as one"""
    mod = load()
    for step, first in ((0.2, 0), (-0.2, 0), (0.2, 1), (0.05, 0)):
        lines = []
        for battle in range(2):
            for k in range(12):
                lines += scene_window(("rgba16", "rgb10a2")[(k // 2 + first) % 2], 8 + step * k, 384)
            lines += scene_window("rgba16", 3, 307, "0x00020003", mode=0)
        table = scene_table(mod, lines)
        cells = [float(t.split(" | ")[2].split()[1]) for t in table if t.startswith("  1 384 rgb") and " minus " not in t]
        assert abs(cells[0] - cells[1]) > 0.09, table
        line, = [t for t in table if t.startswith("  1 384") and " minus " in t]
        assert "over 10 pairs of neighbouring turns (6 rgba16, 6 rgb10a2)" in line, line
        sum_, scene = (line[line.index(k):].split(",")[0] for k in ("sum ", "scene "))
        assert sum_.endswith("(not resolved)") and scene.endswith("(not resolved)"), line


def test_turns_of_two_battles_are_no_neighbours():
    """nor those with a window of another clock between them, or one that held another mode too: only an unbroken stretch has the same picture"""
    mod = load()
    a, b = scene_window("rgba16", 8, 384), scene_window("rgb10a2", 7, 384)
    field = scene_window("rgba16", 3, 307, "0x00020003", mode=0)
    boost = scene_window("rgba16", 6.7, 460, "0x92220008")
    for between in (field, boost, [scene_window("rgba16", 9, 384, mode=0)[0], *a]):
        line = [t for t in minus(mod, a + between + b) if t.startswith("  1 384")][0]
        assert "over 0 pairs of neighbouring turns" in line and "not resolved (fewer than 4 pairs)" in line and "+-" not in line.split("pairs)")[-1], line
    # formats that were set, one a boot: side by side, but nothing said of a difference
    table = scene_table(mod, [BOOT.format(1)] + a + [BOOT.format(2)] + b)
    assert not [t for t in table if " minus " in t] and sum(t.startswith("  1 384 ") for t in table) == 2, table


def test_a_late_result_does_not_spoil_its_window():
    """The GPU's results come some frames later: a turn's (or a mode's) last ones land in a window without a frame of it, on a line with n 0 and no
    tags. The window keeps its clock, the frames count for their own format, and no group of untagged windows comes of it"""
    mod = load()
    one = "1.00/1.00"
    a, b = scene_window("rgba16", 8, 384), scene_window("rgb10a2", 7, 384)
    late = ("nx: perf: mode 1 n 0 undrawn 0 | work -/- limit - bgfx.frame -/- | rt submit -/- flip -/- swap -/- finish -/- cmds -/- waitSubmit - | "
            "gpu {} | draws - | present - | scene rgba16") + PASS_PART.format(100, one, "4.00/4.00", one, one, one, "-/-", "8.00", "-")
    lines = a + [b[0], late.format("-/-"), b[1]] + b
    r = mod.analyse(lines)
    assert [w["clock"] for w in r["windows"]] == ["384"] * 3
    assert sorted(r["modes"][1]) == ["0x00020004 finish skip scene rgb10a2", "0x00020004 finish skip scene rgba16"]
    assert sorted(r["by_apm"][1]) == ["0x00020004"] and sorted(r["by_finish"][1]) == ["skip"]
    assert r["modes"][1]["0x00020004 finish skip scene rgba16"]["windows"] == 1
    table = scene_table(mod, lines)
    # (8*300 + 4*100)/400
    assert table[0].startswith("  1 384 rgba16 1 300 | 8.0 | 1.00 7.00 1.00 "), table
    assert table[1].startswith("  1 384 rgb10a2 2 600 | 8.0 | 1.00 7.00 1.00 "), table
    assert "over 1 pair of neighbouring turns (1 rgba16, 1 rgb10a2)" in table[2], table   # no turn of its own either
    assert not any(t.startswith("  changed") for t in table), table
    text = "\n".join(mod.report(r))
    assert "untagged" not in text and "  passes at 384 MHz, 400 frames" in text, text
    # a gpu time without a drawn frame has no weight; nothing of its format before it (a log cut short); a line without passes
    r = mod.analyse([b[0], late.format("8.0/9.0"), b[1]])
    assert [w["clock"] for w in r["windows"]] == ["384"] and sorted(r["by_apm"][1]) == ["0x00020004"]
    text = "\n".join(mod.report(r))
    assert "mode 1 scene rgba16: 0 windows, 0 frames" in text and "    passes at 384 MHz, 100 frames" in text and "sum 8.00, prims -" in text, text
    assert "untagged" not in text and SCENE_HEAD not in text, text
    table = scene_table(mod, [BOOT.format(1), b[0], late.format("8.0/9.0"), b[1], BOOT.format(2)] + a)
    assert table[1] == "  1 384 rgba16 0 0 | - | 1.00 4.00 1.00 1.00 1.00 - 8.00 | -" and table[2].startswith("  1 384 rgb10a2 1 300 | "), table
    r = mod.analyse(a + [b[0], late.format("-/-").split(" | pass")[0], b[1]])
    assert [w["clock"] for w in r["windows"]] == ["384"] * 2 and sorted(r["by_apm"][1]) == ["0x00020004"]


def test_shown_pictures():
    """S1c Task 38: at which refresh the pictures were seen, per mode and per turn; Task 37's lines are still read (above)"""
    mod = load()
    line = ("nx: perf: mode {} n 300 undrawn 0 | work 8.0/9.0 limit 8.5 bgfx.frame 0.2/0.3 | rt submit 5.2/14.9 flip 0.2/0.4 "
            "swap 0.2/0.4 finish 0.0/0.0 cmds 0.1/0.3 waitSubmit 11.1 | gpu 7.7/9.3 | draws 263 | present 296/3/1/0/0{} | terrain 1.9/2.4 blocks 25.0"
            " | finish skip | pace {}")
    sh = " | shown ok {} repeat {} lost {} room {}/{} early {}/{} queue {} start {} two {} gpu late {}"
    rows = [line.format(2, sh.format(299, 1, 0, 10.7, 0.1, 6.0, 1.0, 10.2, -0.3, 0, 2), "lock"),
            line.format(2, sh.format(100, 0, 0, 9.7, 4.0, 7.0, 3.0, 9.8, 0.1, 100, 0), "lock"),
            line.format(2, sh.format(250, 25, 25, 8.4, 0.0, 8.3, 0.0, 4.3, -0.3, 1, 0), "edge"),
            line.format(2, sh.format(250, 25, 25, 8.4, 0.0, 8.3, 0.0, 4.3, -0.3, 1, 0), "none")]
    text = "\n".join(mod.report(mod.analyse(rows)))
    lock = ("400 pictures, 1 repeat(s) (0.25%), 0 lost; GPU done 10.4 ms before the refresh (least 0.1), 6.2 after one (least 1.0); "
            "queue call at 9.8 to 10.2, GPU begins -0.2 after it; two waiting 100; gpu late 2")
    assert "  2 lock 2 | " + lock in text, text
    assert "  2 edge 1 | 300 pictures, 25 repeat(s) (8.33%), 25 lost; GPU done 8.4 ms before the refresh (least 0.0), 8.3 after one" in text
    assert "  1 window(s) in which the frames were not held left out" in text
    assert "  refreshes: 1000 pictures, 51 repeat(s) (5.10%), 50 lost" in text and "terrain 1.9 ms" in text
    # FF7_PACE at 0: per mode only
    text = "\n".join(mod.report(mod.analyse([r.rsplit(" | pace", 1)[0] for r in rows[:2]])))
    assert "  refreshes: " + lock in text and "frame timing" not in text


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
    assert "battle clock (FF7_BATTLE_CLOCK, FF7_MAP_CLOCK):" in out
    assert "battle clock on the map" not in out
    assert "  nx: battle clock: battle 2: no frame judged in 400 frames" in out
    assert "3 battle(s), 2 boosted, 3 boost(s), 7.0 s at 460.8 MHz" in out
    rows = [l.split() for l in out.splitlines() if l.startswith("   ") and l.split()[0].isdigit()]
    assert rows == [["1", "2", "6.5", "590"], ["2", "0", "0.0", "0"], ["3", "1", "0.5", "-"]]
    # a log without the battle clock: no section
    assert "battle clock (FF7" not in "\n".join(mod.report(analysed()))


MAP_CLOCK_LOG = BCLK_LOG + """\
[   40.000] nx: battle clock: map visit 1 (left): 0x00020003 (1020/307.2/1331.2 MHz) rc 0x0 (late frames 0 of the last 120)
[   40.001] nx: battle clock: map visit 1: 384 MHz, boosted 2 time(s), 12.5 s at 460.8 MHz, 2900 frame(s) judged
[   60.000] nx: battle clock: map visit 2: 384 MHz, boosted 0 time(s), 0.0 s at 460.8 MHz, 310 frame(s) judged
"""


def test_map_visits_are_summed_apart_from_battles():
    """FF7_MAP_CLOCK (S1c Task 36): visits to the lit map have their own rows and totals; the battles' do not change."""
    mod = load()
    r = mod.analyse(MAP_CLOCK_LOG.splitlines())
    assert [b["k"] for b in r["bclk_battles"]] == [1, 2, 3]
    assert r["bclk_visits"] == [{"k": 1, "boosts": 2, "boost_s": 12.5, "judged": 2900},
                                {"k": 2, "boosts": 0, "boost_s": 0.0, "judged": 310}]
    out = "\n".join(mod.report(r))
    assert "3 battle(s), 2 boosted, 3 boost(s), 7.0 s at 460.8 MHz" in out
    assert "2 map visit(s), 1 boosted, 2 boost(s), 12.5 s at 460.8 MHz" in out
    # visits without a battle: no battle rows
    only = "\n".join(mod.report(mod.analyse([l for l in MAP_CLOCK_LOG.splitlines() if "clock: battle " not in l])))
    assert "battle clock on the map:" in only and "per battle" not in only


OLD_BOOST_LOG = """\
[    1.000] nx: load boost: alt: every second stall (the 2nd, 4th, ...) runs with the CPU boost
[   10.000] nx: perf: hitch mode 3 field 0 battle 0 frame 4091.3 ms | work 810.4 limit 0.0 bgfx.frame 3280.9 | timed 475.7 unattributed 334.7 | boost off 0.0 | after 5 max 1522.7
[   10.001] nx: perf: hitch files: fopen 1/2.0 (fail 0) stat 0/0.0 (fail 0) absent 1 list 1/5.7 (untyped 0)
[   12.000] nx: perf: hitch mode 15 field 0 battle 0 frame 3055.5 ms | work 3037.5 limit 18.1 bgfx.frame 0.0 | timed 21.2 unattributed 3016.2 | boost on 2997.1 | after 5 max 25.8
[   12.500] nx: load boost: stall 2: length 3055 ms, boosted, mode 15 battle 0 #0, gap 0, after 5 max 25.8
[   13.000] nx: load boost: this run: 2 stall(s), 1 boosted, 3.0 s boosted, 0 stopped at the 3000 ms cap
"""


def test_old_logs_with_the_cpu_boost_still_parse():
    """Logs from before S1c Task 26 hold "nx: load boost: ..." lines and a "| boost on|off <ms> |" column on the hitch
    lines: the report reads the hitches and ignores the boost (Task 21's boost is gone)."""
    mod = load()
    r = mod.analyse(OLD_BOOST_LOG.splitlines())
    assert [(h["mode"], h["frame"]) for h in r["hitches"]] == [(3, 4091.3), (15, 3055.5)]
    out = "\n".join(mod.report(r))
    assert "hitches (a game frame or its render frame over 50 ms): 2 logged" in out


def test_tbuf_part_of_the_res_line():
    """bgfx nx-0008: the res line's optional "| tbuf+ N MB ms" (OpenGL ES) is summed over the windows and reported as the
    GL buffers made a frame; a log without it (Switch 2, the builds before) reads as before and prints no such line"""
    mod = load()
    res = ("nx: perf: mode 0 res: tex+ 0 0.0MB 0ms (rt 0ms) upd 0 0.0MB 0ms prog+ 0 shader+ 0 0ms | io open 0 0.0ms stat 0 0.0ms "
           "extract 0 0.0MB 0ms reads 0 0.0MB 0ms max 0ms decode 0 0ms{}")
    mode = ("nx: perf: mode 0 n {} undrawn 0 | work 6.0/9.0 limit 2.0 bgfx.frame 8.0/9.0 | rt submit 1.0/2.0 flip 1.0/2.0 "
            "cmds 0.3/0.5 waitSubmit 2.0 | gpu -/- | draws 100")
    interp = "nx: perf: mode 0 interp: 0 fn 0 calls 0 steps 0.0ms max 0.0ms"
    lines = [mode.format(100), res.format(" | tbuf+ 200 1600.0MB 590.5ms"), interp,
             mode.format(100), res.format(" | tbuf+ 4 3.0MB 0.8ms"), interp]
    r = mod.analyse(lines)
    g = r["modes"][0]["-"]
    assert (g["tbuf_n"], g["tbuf_mb"], g["tbuf_ms"]) == (204, 1603.0, 591.3)
    out = "\n".join(mod.report(r))
    assert "tbuf: 204 GL buffers made 1603.0MB 591.3ms of transient buffer updates (1.02 a frame)" in out
    r = mod.analyse([mode.format(100), res.format(""), interp])
    assert "tbuf:" not in "\n".join(mod.report(r))


def test_bo_part_of_the_res_line():
    """S1c Task 32: the res line's optional "| bo hit ... made ... del ..." (the OpenGL driver's buffers) is summed over the
    windows, after a tbuf or a kept part or alone; a log without it prints no such line"""
    mod = load()
    res = ("nx: perf: mode 0 res: tex+ 0 0.0MB 0ms (rt 0ms) upd 0 0.0MB 0ms prog+ 0 shader+ 0 0ms | io open 0 0.0ms stat 0 0.0ms "
           "extract 0 0.0MB 0ms reads 0 0.0MB 0ms max 0ms decode 0 0ms{}")
    mode = ("nx: perf: mode 0 n 100 undrawn 0 | work 6.0/9.0 limit 2.0 bgfx.frame 8.0/9.0 | rt submit 1.0/2.0 flip 1.0/2.0 "
            "cmds 0.3/0.5 waitSubmit 2.0 | gpu -/- | draws 100")
    interp = "nx: perf: mode 0 interp: 0 fn 0 calls 0 steps 0.0ms max 0.0ms"
    r = mod.analyse([mode, res.format(" | bo hit 90 30.0MB 9.0ms made 10 4.5MB 6.0ms del 95 4.0ms"), interp,
                     mode, res.format(" | tbuf+ 1 1.0MB 0.5ms | kept 2 3.5MB, aside 25.0MB | bo hit 0 0.0MB 0.0ms made 5 0.5MB 3.0ms del 0 0.0ms"),
                     interp])
    g = r["modes"][0]["-"]
    assert g["bo"] == [90, 30.0, 9.0, 15, 5.0, 9.0, 95, 4.0] and g["tbuf_n"] == 1
    out = "\n".join(mod.report(r))
    assert ("driver buffers: 90 used again 30.0MB (0.10 ms each), 15 made 5.0MB (0.60 ms each), 95 deleted (0.04 ms each): "
            "22 ms") in out
    r = mod.analyse([mode, res.format(""), interp])
    assert "driver buffers" not in "\n".join(mod.report(r))


def test_hitch_drain():
    """S1c Task 33 (FF7_GL_LOAD_DRAIN): a load frame that waited for its texture uploads has "| drain n/MB/ms finish ms" on
    its first line; the report counts them, and a hitch without it reads as before"""
    head = ("nx: perf: hitch mode 0 field 124 battle 324 frame {} ms | work 490.5 limit 0.0 bgfx.frame 16.1 | timed 418.7 "
            "unattributed 71.8{}")
    mod = load()
    r = mod.analyse([head.format("560.0", " | drain 25/18.0/53.4 finish 4.2"), head.format("506.6", "")])
    a, b = r["hitches"]
    assert a["drain"] == (25, 18.0, 53.4, 4.2) and a["frame"] == 560.0 and a["unattr"] == 71.8
    assert "drain" not in b
    assert ("waited for their texture uploads: 1, avg/max 53/53 ms (the GPU's finish avg 4 ms), avg 25 textures of 18.0 MB"
            in "\n".join(mod.report(r)))
    assert "waited for their" not in "\n".join(mod.report(mod.analyse([head.format("506.6", "")])))
