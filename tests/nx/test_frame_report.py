"""tools/nx/frame_report.py: per-mode frame statistics from an nx.log, M3-R2's bar with movie windows left out.

Hand-worked numbers for tests/nx/data/frames_sample.log:
  mode 0: 4 windows, 350 frames (100+75+75+100); two are movie windows (p50 66.7 ms): 150 frames.
          over 25 ms: 0+75+75+1 = 151 raw -> 151/350 = 43.14%; without the movie windows 1/200 = 0.50% -> PASS.
          p50 median of [16.7, 66.7, 66.7, 16.7] = (16.7+66.7)/2 = 41.7; p99 median of [17.0,70.0,68.0,17.1] = (17.1+68.0)/2 = 42.55
  mode 1: 3 windows, 900 frames; over 25 ms: 0+3+0 = 3 -> 3/900 = 0.33% -> PASS; max 30.0
  mode 2: 3 windows, 900 frames; over 25 ms: 0 -> 0.00%
  Mode 1's three over-25 ms frames in one window are 1% of that window's 300 but 0.33% of the mode.
"""
import importlib.util
import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
TOOL = os.path.join(ROOT, "tools", "nx", "frame_report.py")
SAMPLE = os.path.join(ROOT, "tests", "nx", "data", "frames_sample.log")


def load():
    spec = importlib.util.spec_from_file_location("frame_report", TOOL)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def lines(**kw):
    with open(SAMPLE) as f:
        return load().analyse(f.read().splitlines(), **kw)


def test_per_mode_counts():
    r = lines()
    assert sorted(r) == [0, 1, 2]
    assert (r[0]["windows"], r[0]["frames"]) == (4, 350)
    assert (r[1]["windows"], r[1]["frames"]) == (3, 900)
    assert (r[2]["windows"], r[2]["frames"]) == (3, 900)


def test_percentiles_and_max():
    r = lines()
    assert r[0]["p50"] == 41.7 and r[0]["p99"] == 42.55
    assert r[0]["max"] == 72.0
    assert r[1]["max"] == 30.0
    assert r[1]["p50"] == 16.7


def test_raw_and_movie_excluded_percentages():
    r = lines()
    assert (r[0]["over"], round(r[0]["pct_raw"], 2)) == (151, 43.14)
    assert (r[0]["movie_windows"], r[0]["movie_frames"]) == (2, 150)
    assert (r[0]["over_ex"], r[0]["frames_ex"], round(r[0]["pct_ex"], 2)) == (1, 200, 0.50)
    assert round(r[1]["pct_raw"], 2) == 0.33 and round(r[1]["pct_ex"], 2) == 0.33
    assert r[1]["movie_windows"] == 0
    assert round(r[2]["pct_ex"], 2) == 0.00


def test_movie_window_bounds():
    mod = load()
    assert mod.is_movie_window(64.0) and mod.is_movie_window(70.0) and mod.is_movie_window(66.7)
    assert not mod.is_movie_window(63.9) and not mod.is_movie_window(70.1) and not mod.is_movie_window(16.7)


def run(*args):
    return subprocess.run([sys.executable, TOOL, *args], capture_output=True, text=True)


def test_cli_pass_fail():
    # lower the bar by slicing: only mode 1's window with the 3 slow frames and its neighbours is 0.33%; a one-window
    # slice is 1% -> over the bar
    p = run(SAMPLE)
    assert p.returncode == 0
    assert "mode 1" in p.stdout and "PASS" in p.stdout and "FAIL" not in p.stdout
    one = run(SAMPLE, "--from", r"p99 20\.1ms", "--to", r"p99 16\.9ms")
    # the slice holds the window with 3 slow frames of 300 (1.00%): not under 1% -> FAIL
    assert one.returncode == 1
    assert "FAIL" in one.stdout


def test_from_to_slicing():
    # from the dock line to the end: mode 0 (4 windows) and mode 2 (1 window); modes 1 gone
    r = lines(start=r"dock changed")
    assert sorted(r) == [0, 2]
    assert r[2]["windows"] == 1
    # --to is exclusive of the first matching line: up to the dock line is modes 1 and 2 only
    r = lines(end=r"dock changed")
    assert sorted(r) == [1, 2]
    assert r[2]["windows"] == 2
    # both
    r = lines(start=r"mode 2 n", end=r"dock changed")
    assert sorted(r) == [2] and r[2]["windows"] == 2


def test_no_frame_lines_is_an_error():
    p = run(SAMPLE, "--from", r"no such line")
    assert p.returncode == 2
    assert "no frame lines" in p.stderr


def test_a_mode_with_only_movie_windows_is_not_a_pass(tmp_path):
    """Nothing is left to judge without the movie windows: "n/a", and the mode counts neither for nor against."""
    frame = "nx: frames: mode {} n {} p50 {}ms p99 {}ms max {}ms >25ms {} (x)\n"
    movie, field = frame.format(3, 75, 66.7, 68.0, 70.0, 75), frame.format(1, 300, 16.7, 17.0, 20.0, 0)
    log = tmp_path / "nx.log"
    log.write_text(movie + field)
    p = run(str(log))
    assert p.returncode == 0
    shown = {ln.split(":")[0]: rest for ln, rest in zip(p.stdout.splitlines()[::2], p.stdout.splitlines()[1::2])}
    assert "PASS" in shown["mode 1"]
    assert "n/a" in shown["mode 3"] and "PASS" not in shown["mode 3"] and "0/0" not in shown["mode 3"]
    # a log with nothing but movies judged nothing: no pass
    log.write_text(movie)
    p = run(str(log))
    assert p.returncode == 2 and "nothing to judge" in p.stderr
    # and a failing mode still fails beside it
    log.write_text(movie + frame.format(1, 300, 16.7, 30.0, 40.0, 30))
    assert run(str(log)).returncode == 1
