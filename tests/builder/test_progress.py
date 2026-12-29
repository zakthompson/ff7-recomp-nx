"""builder/ff7nx/progress.py: one bar for the whole run, the steps' titles and the time left."""
import math

import pytest

from ff7nx import outcome, progress


class Clock:
    def __init__(self, now=1000.1):
        self.now = now

    def __call__(self):
        return self.now


def step(name):
    return {"event": "step", "step": name}


def done(name, n, total=100):
    return {"event": "progress", "step": name, "done": n, "total": total}


def bar(**kw):
    clock = Clock()
    return progress.Bar(clock=clock, **kw), clock


def test_a_new_bar():
    b = progress.Bar()
    assert (b.fraction, b.title, b.time_left, b.step) == (0.0, "Step 1 of 4: Translating the game", "", "")


@pytest.mark.parametrize("target, title", [("sd", "Copying to the SD card"), ("ftp", "Sending over Wi-Fi")])
def test_a_new_send_only_bar_is_in_its_send_step(target, title):
    """A Try again that fails before its first event (no card, no console) still reads as a failed send."""
    b = progress.Bar(send_only=True, target=target)
    assert (b.fraction, b.title, b.step) == (0.0, title, "send")
    kind = "card_gone" if target == "sd" else "unreachable"
    ending = outcome.describe({"kind": kind, "message": "why"}, b.step, target, "linux")
    assert ending.retry and ending.title.startswith("The files weren't ")
    stopped = outcome.describe({"kind": "stopped"}, b.step, target, "linux")
    assert stopped.retry and "Press Try again" in stopped.text


def test_each_step_has_its_share():
    b, _ = bar()
    for name, start, half, full in (("translate", 0, 0.075, 0.15), ("build", 0.15, 0.475, 0.80),
                                    ("prepare", 0.80, 0.825, 0.85), ("send", 0.85, 0.925, 1.0)):
        b.feed(step(name))
        assert (b.step, b.fraction) == (name, pytest.approx(start))
        b.feed(done(name, 50))
        assert b.fraction == pytest.approx(half)
        b.feed(done(name, 100))
        assert b.fraction == pytest.approx(full)
    assert b.fraction == 1.0


@pytest.mark.parametrize("console, name", [("switch1", "Switch"), ("switch2", "Switch 2")])
@pytest.mark.parametrize("target, sending", [("sd", "Copying to the SD card"), ("ftp", "Sending over Wi-Fi")])
def test_titles(console, name, target, sending):
    b, _ = bar(console=console, target=target)
    titles = []
    for s in ("translate", "build", "prepare", "send"):
        b.feed(step(s))
        titles.append(b.title)
    assert titles == ["Step 1 of 4: Translating the game", f"Step 2 of 4: Building the game for {name}",
                      "Step 3 of 4: Preparing the files", f"Step 4 of 4: {sending}"]


@pytest.mark.parametrize("target, title", [("sd", "Copying to the SD card"), ("ftp", "Sending over Wi-Fi")])
def test_send_only_is_the_whole_bar(target, title):
    b, _ = bar(send_only=True, target=target)
    b.feed(step("send"))
    assert (b.title, b.fraction) == (title, 0.0)
    b.feed(done("send", 50))
    assert b.fraction == 0.5
    b.feed(done("send", 100))
    assert b.fraction == 1.0


def test_bar_never_goes_back():
    b, _ = bar()
    seen = []
    for event in (done("build", 90), step("build"), done("build", 60), done("build", 10), step("build"),
                  step("translate"), done("translate", 1), step("nonsense"), done("nonsense", 100), done("send", 100),
                  done("build", 500), done("build", -5), done("build", 1, 0), done("build", 0, -3),
                  {"event": "progress", "step": "build"}, done("build", "7"), done("build", None, None),
                  done("build", float("nan")), done("build", 1, float("inf")), done("build", 10 ** 400, 10 ** 400),
                  step(["build"]), step(None), {"event": "step"}, {"event": ["step"]}, {}, step("send"),
                  done("send", 7, 0), step("prepare")):
        b.feed(event)
        assert 0.0 <= b.fraction <= 1.0
        assert b.time_left == ""
        seen.append(b.fraction)
    assert seen == sorted(seen)
    assert seen[0] == 0.0   # progress before any step
    assert b.step == "prepare"


@pytest.mark.parametrize("n, total", [(1.5, 10 ** 400), (10 ** 400, 10 ** 400), (1, float("inf")),
                                      (float("nan"), 100)])
def test_a_count_too_large_to_divide_is_ignored(n, total):
    b, _ = bar()
    b.feed(step("build"))
    b.feed(done("build", n, total))
    assert b.fraction == pytest.approx(0.15)


def test_cached_build_jumps():
    b, _ = bar()
    b.feed(step("translate"))
    b.feed(step("build"))
    b.feed(step("prepare"))
    assert b.fraction >= 0.80


def test_no_time_before_20_seconds():
    b, clock = bar()
    b.feed(step("build"))
    b.feed(done("build", 0))
    clock.now += 19.9
    b.feed(done("build", 50))
    assert b.time_left == ""
    clock.now += 0.2
    assert b.time_left == "Less than a minute left in this step"


def test_no_time_before_3_percent():
    b, clock = bar()
    b.feed(step("build"))
    b.feed(done("build", 0, 1000))
    clock.now += 600
    b.feed(done("build", 29, 1000))
    assert b.time_left == ""
    b.feed(done("build", 30, 1000))
    assert b.time_left.startswith("About ")


@pytest.mark.parametrize("name", ["build", "send"])
def test_time_left_text(name):
    b, clock = bar()
    b.feed(step(name))
    b.feed(done(name, 0))
    clock.now += 180
    b.feed(done(name, 30))
    assert b.time_left == "About 7 minutes left in this step"


@pytest.mark.parametrize("seconds, text", [(60, "Less than a minute left in this step"),
                                           (61, "About 2 minutes left in this step"),
                                           (121, "About 3 minutes left in this step")])
def test_minutes_are_rounded_up(seconds, text):
    b, clock = bar()
    b.feed(step("build"))
    b.feed(done("build", 0))
    clock.now += seconds
    b.feed(done("build", 50))   # half done: as long again
    assert b.time_left == text


@pytest.mark.parametrize("name", ["translate", "prepare"])
def test_no_time_for_the_short_steps(name):
    b, clock = bar()
    b.feed(step(name))
    b.feed(done(name, 0))
    clock.now += 100
    b.feed(done(name, 50))
    assert b.time_left == ""


def test_time_left_counts_what_this_run_did():
    b, clock = bar()
    b.feed(step("build"))
    b.feed(done("build", 80))   # found done: neither speed nor the 3%
    clock.now += 100
    b.feed(done("build", 82))
    assert b.time_left == ""
    b.feed(done("build", 90))   # 10 in 100 s, 10 to go
    assert b.time_left == "About 2 minutes left in this step"


def test_a_step_that_repeats_is_timed_anew():
    b, clock = bar()
    b.feed(step("send"))
    b.feed(done("send", 0))
    clock.now += 100
    b.feed(done("send", 50))
    assert b.time_left
    b.feed(step("send"))
    assert b.time_left == ""
    b.feed(done("send", 0))
    clock.now += 10
    b.feed(done("send", 50))
    assert b.time_left == ""


def test_a_count_that_falls_is_timed_anew():
    b, clock = bar()
    b.feed(step("build"))
    b.feed(done("build", 50))
    clock.now += 100
    b.feed(done("build", 0))
    assert b.time_left == ""
    clock.now += 180
    b.feed(done("build", 30))
    assert b.time_left == "About 7 minutes left in this step"


@pytest.mark.parametrize("last", [done("build", 100), {"event": "end", "code": 130, "kind": "stopped", "message": ""},
                                  step("prepare")])
def test_no_time_once_the_step_is_over(last):
    b, clock = bar()
    b.feed(step("build"))
    b.feed(done("build", 0))
    clock.now += 100
    b.feed(done("build", 50))
    assert b.time_left
    b.feed(last)
    assert b.time_left == ""


def run(b, clock, start, rate, seconds, total):
    """One send event a second for seconds, from start at rate a second: (seconds gone, done, the text) after each."""
    began = clock.now
    for t in range(1, seconds + 1):
        clock.now = began + t
        n = start + rate * t
        b.feed(done("send", n, total))
        yield t, n, b.time_left


def minutes(seconds):
    return "Less than a minute left in this step" if seconds <= 60 else \
        f"About {math.ceil(seconds / 60)} minutes left in this step"


def test_a_resumed_send_reads_the_real_speed():
    b, clock = bar()
    b.feed(step("send"))
    b.feed(done("send", 0, 3000))
    clock.now += 1
    b.feed(done("send", 2000, 3000))   # the files the card has already
    said = []
    for t, n, text in run(b, clock, 2000, 5, 120, 3000):
        assert text in ("", minutes((3000 - n) / 5)), t
        said.append(bool(text))
    assert not any(said[:19]) and all(said[29:])


def test_a_long_skip_is_forgotten_after_a_minute():
    b, clock = bar()
    b.feed(step("send"))
    b.feed(done("send", 0, 3000))
    list(run(b, clock, 0, 100, 20, 3000))   # 20 s of files the card has
    for t, n, text in run(b, clock, 2000, 2, 100, 3000):
        if t > 60:
            assert text == minutes((3000 - n) / 2), t


def test_the_time_follows_a_slower_speed():
    b, clock = bar()
    b.feed(step("send"))
    b.feed(done("send", 0, 10000))
    list(run(b, clock, 0, 10, 300, 10000))
    *_, (_, n, text) = run(b, clock, 3000, 2, 61, 10000)
    assert text == minutes((10000 - n) / 2)


def test_a_faster_last_minute_does_not_outweigh_the_step():
    b, clock = bar()
    b.feed(step("send"))
    b.feed(done("send", 0, 10000))
    list(run(b, clock, 0, 2, 300, 10000))
    *_, (_, n, text) = run(b, clock, 600, 10, 61, 10000)
    assert text == minutes((10000 - n) / (n / 361))   # the step's average, 361 s so far


def test_an_even_step_reads_as_its_average():
    b, clock = bar()
    b.feed(step("send"))
    b.feed(done("send", 0, 3000))
    for t, n, text in run(b, clock, 0, 5, 590, 3000):
        if t > 25:   # 20 s after the few that count as found done
            assert text == minutes((3000 - n) / 5), t


def test_no_time_when_nothing_has_moved_for_a_minute():
    b, clock = bar()
    b.feed(step("send"))
    b.feed(done("send", 0, 3000))
    list(run(b, clock, 0, 5, 100, 3000))
    clock.now += 30
    assert b.time_left
    clock.now += 31
    assert b.time_left == ""
