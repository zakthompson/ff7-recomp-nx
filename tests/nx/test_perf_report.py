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
"""
import importlib.util
import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
TOOL = os.path.join(ROOT, "tools", "nx", "perf_report.py")
SAMPLE = os.path.join(ROOT, "tests", "nx", "data", "perf_sample.log")


def load():
    spec = importlib.util.spec_from_file_location("perf_report", TOOL)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def analysed(**kw):
    with open(SAMPLE) as f:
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
