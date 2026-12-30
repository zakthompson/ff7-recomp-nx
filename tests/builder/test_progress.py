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


def done(name, n, total=100, **found):
    return {"event": "progress", "step": name, "done": n, "total": total, **found}


def bar(**kw):
    clock = Clock()
    return progress.Bar(clock=clock, **kw), clock


def creep(b, clock, name, first, last, seconds, total=100, **found):
    """Counts that go from first to last in seconds, one a second, as a step at work sends them."""
    began, steps = clock.now, max(1, round(seconds))
    b.feed(done(name, first, total, **found))
    for i in range(1, steps + 1):
        clock.now = began + seconds * i / steps
        b.feed(done(name, first + (last - first) * i / steps, total, **found))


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


@pytest.mark.parametrize("target, ends", [("sd", (0, 0.27, 0.85, 0.88, 1)), ("ftp", (0, 0.17, 0.57, 0.60, 1))])
def test_each_step_has_its_share(target, ends):
    b, _ = bar(target=target)
    for name, start, full in zip(progress.STEPS, ends, ends[1:]):
        b.feed(step(name))
        assert (b.step, b.fraction) == (name, pytest.approx(start))
        b.feed(done(name, 50))
        assert b.fraction == pytest.approx((start + full) / 2)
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
    assert b.fraction == pytest.approx(0.27)


def test_cached_build_jumps():
    b, _ = bar()
    b.feed(step("translate"))
    b.feed(step("build"))
    b.feed(step("prepare"))
    assert b.fraction >= 0.80


def test_no_time_before_20_seconds():
    b, clock = bar()
    b.feed(step("build"))
    creep(b, clock, "build", 0, 49, 19.9)
    assert b.time_left == ""
    clock.now += 0.2
    b.feed(done("build", 50))
    assert b.time_left == "Less than a minute left in this step"


def test_no_time_before_3_percent():
    b, clock = bar()
    b.feed(step("send"))
    creep(b, clock, "send", 0, 29, 600, 1000)
    assert b.time_left == ""
    creep(b, clock, "send", 29, 32, 60, 1000)
    assert b.time_left.startswith("About ")


def test_no_time_before_10_percent_of_the_build():
    """Its first objects take much longer than the rest."""
    b, clock = bar()
    b.feed(step("build"))
    creep(b, clock, "build", 0, 99, 100, 1000)
    assert (b.time_left, b.time_text) == ("", FIRST_BUILD)
    creep(b, clock, "build", 99, 200, 50, 1000)
    assert b.time_left.startswith("About ")


def test_a_build_that_goes_on_after_its_first_objects_is_soon_timed():
    b, clock = bar()
    b.feed(step("build"))
    creep(b, clock, "build", 350, 390, 30, 1000)
    assert b.time_left == "About 8 minutes left in this step"


@pytest.mark.parametrize("name", ["build", "send"])
def test_time_left_text(name):
    b, clock = bar()
    b.feed(step(name))
    creep(b, clock, name, 0, 30, 180)
    assert b.time_left == "About 7 minutes left in this step"


@pytest.mark.parametrize("seconds, text", [(50, "Less than a minute left in this step"),
                                           (61, "About 2 minutes left in this step"),
                                           (121, "About 3 minutes left in this step")])
def test_minutes_are_rounded_up(seconds, text):
    b, clock = bar()
    b.feed(step("build"))
    creep(b, clock, "build", 0, 50, seconds)   # half done: as long again
    assert b.time_left == text


@pytest.mark.parametrize("name", ["translate", "prepare"])
def test_no_time_for_the_short_steps(name):
    b, clock = bar()
    b.feed(step(name))
    creep(b, clock, name, 0, 50, 100)
    assert b.time_left == ""


def test_time_left_counts_what_this_run_did():
    b, clock = bar()
    b.feed(step("build"))
    creep(b, clock, "build", 80, 82, 100)   # found done at 80: neither speed nor the 3%
    assert b.time_left == ""
    creep(b, clock, "build", 82, 90, 400)   # 10 in 500 s, 10 to go
    assert b.time_left == "About 9 minutes left in this step"


def test_a_step_that_repeats_is_timed_anew():
    b, clock = bar()
    b.feed(step("send"))
    creep(b, clock, "send", 0, 50, 100)
    assert b.time_left
    b.feed(step("send"))
    assert b.time_left == ""
    creep(b, clock, "send", 0, 50, 10)
    assert b.time_left == ""


def test_a_count_that_falls_is_timed_anew():
    b, clock = bar()
    b.feed(step("build"))
    creep(b, clock, "build", 0, 50, 100)
    b.feed(done("build", 0))
    assert b.time_left == ""
    creep(b, clock, "build", 0, 30, 180)
    assert b.time_left == "About 7 minutes left in this step"


@pytest.mark.parametrize("last", [done("build", 100), {"event": "end", "code": 130, "kind": "stopped", "message": ""},
                                  step("prepare")])
def test_no_time_once_the_step_is_over(last):
    b, clock = bar()
    b.feed(step("build"))
    creep(b, clock, "build", 0, 50, 100)
    assert b.time_left
    b.feed(last)
    assert b.time_left == ""


def run(b, clock, start, rate, seconds, total, **found):
    """One send event a second for seconds, from start at rate a second: (seconds gone, done, the text) after each."""
    began = clock.now
    for t in range(1, seconds + 1):
        clock.now = began + t
        n = start + rate * t
        b.feed(done("send", n, total, **found))
        yield t, n, b.time_left


def minutes(seconds):
    return "Less than a minute left in this step" if seconds <= 60 else \
        f"About {math.ceil(seconds / 60)} minutes left in this step"


@pytest.mark.parametrize("skip", [1, 10, 60])
def test_a_resumed_send_reads_the_real_speed(skip):
    """The files that the card has go by in no time, or in a minute on a slow PC, which reads them all."""
    b, clock = bar()
    b.feed(step("send"))
    b.feed(done("send", 0, 3000))
    for i in range(1, skip + 1):
        clock.now += 1
        b.feed(done("send", 2000 * i / skip, 3000, found=2000 * i / skip))
        assert b.time_left == ""
    for t, n, text in run(b, clock, 2000, 5, 199, 3000, found=2000):
        if t != 20:   # the clock's last digit decides
            assert text == (minutes((3000 - n) / 5) if t > 20 else ""), t


def test_files_that_the_card_has_between_the_sent_ones():
    """Neither their size nor their time makes the speed."""
    b, clock = bar()
    b.feed(step("send"))
    b.feed(done("send", 0, 10000))
    n = found = 0
    for _ in range(10):
        clock.now += 3
        n, found = n + 400, found + 400
        b.feed(done("send", n, 10000, found=found))
        *_, (_, n, text) = run(b, clock, n, 5, 20, 10000, found=found)
    assert text == minutes((10000 - n) / 5)


@pytest.mark.parametrize("found", [-1, 10 ** 6, "7", None, float("nan"), [1]])
def test_a_count_of_found_files_that_makes_no_sense(found):
    b, clock = bar()
    b.feed(step("send"))
    creep(b, clock, "send", 0, 50, 100, found=found)
    assert b.fraction <= 0.94 and (b.time_left == "" or b.time_left == "About 2 minutes left in this step")


@pytest.mark.parametrize("rate", [0.2, 2, 40])
def test_a_stretch_at_another_speed_counts_as_its_time(rate):
    """The real console sent a big file at 1.5 MB/s and a few small ones at a tenth of that: the last 20 seconds alone
    made 83 minutes of 17."""
    b, clock = bar()
    b.feed(step("send"))
    b.feed(done("send", 0, 10000))
    list(run(b, clock, 0, 10, 300, 10000))
    *_, (_, n, text) = run(b, clock, 3000, rate, 20, 10000)
    assert text == minutes((10000 - n) * 320 / n)   # the step's average, 320 s so far


def test_an_even_step_reads_as_its_average():
    b, clock = bar()
    b.feed(step("send"))
    b.feed(done("send", 0, 3000))
    for t, n, text in run(b, clock, 0, 5, 590, 3000):
        if t > 20:
            assert text == minutes((3000 - n) / 5), t


def test_no_time_when_the_newest_count_is_old():
    b, clock = bar()
    b.feed(step("send"))
    b.feed(done("send", 0, 3000))
    list(run(b, clock, 0, 5, 100, 3000))
    said = b.time_left
    clock.now += 29
    assert b.time_left == said != ""
    b.feed(done("send", 500, 3000))   # the same count again is no news
    clock.now += 2
    assert b.time_left == ""


def test_a_pause_counts_ten_seconds():
    """Two minutes without a count (the player's Wi-Fi was off): the speed is known again at the next one, and is not
    taken for a tenth of what it is."""
    b, clock = bar()
    b.feed(step("send"))
    b.feed(done("send", 0, 3000))
    list(run(b, clock, 0, 5, 100, 3000))
    clock.now += 119
    assert b.time_left == ""
    clock.now += 1
    b.feed(done("send", 505, 3000))
    assert b.time_left == minutes(2495 * 110 / 505)
    *_, (_, n, text) = run(b, clock, 505, 5, 21, 3000)
    assert text == minutes((3000 - n) * (100 + 10 + 21) / n)


def test_counts_that_come_slowly_are_no_pauses():
    b, clock = bar()
    b.feed(step("build"))
    for i in range(21):   # a slow PC: an object every 9 s
        b.feed(done("build", i))
        clock.now += 9
    assert b.time_left == minutes(80 * 9)


def seconds_said(text):
    """The most a text allows: "About 3 minutes ..." 180, "Less than a minute ..." 60."""
    return 60 if text.startswith("Less") else 60 * int(text.split()[1])


def send(skip, stall_at, stall):
    """3000 MB: 2000 found on the card in skip seconds (none if skip is 0), then 10 MB/s, or 5 after a skip, with
    nothing for stall seconds from stall_at. Five counts a second, as the builder sends them: (seconds, true seconds
    left, the text) once a second."""
    b, clock = bar(send_only=True)
    b.feed(step("send"))
    b.feed(done("send", 0, 3000))
    began, n, tick, rate, found = clock.now, 0, 0, 5 if skip else 10, 0
    while n < 3000:
        tick += 1
        t = tick / 5
        clock.now = began + t
        if t <= skip:
            n = found = min(2000, n + 2000 / skip / 5)
            b.feed(done("send", n, 3000, found=found))
        elif not stall_at <= t < stall_at + stall:
            n = min(3000, n + rate / 5)
            b.feed(done("send", n, 3000, found=found))
        if tick % 5 == 0:
            to_wait = max(0, stall_at + stall - t) if t >= stall_at else 0
            yield t, (3000 - n) / rate + to_wait, b.time_left


@pytest.mark.parametrize("stall_at", [8, 21, 25, 45, 60, 150])
@pytest.mark.parametrize("stall", [5, 15, 19, 25, 29, 31, 45, 120])
def test_a_stall_brings_no_wild_time(stall_at, stall):
    spoke_after = False
    for t, truth, text in send(0, stall_at, stall):
        if text:
            assert seconds_said(text) <= 2 * truth + 60, (t, truth, text)
            spoke_after |= t > stall_at + stall
        if stall_at + 31 <= t < stall_at + stall:
            assert text == "", t
    assert spoke_after


@pytest.mark.parametrize("skip", [1, 4, 5, 8, 20, 40])
def test_a_resumed_send_is_soon_right(skip):
    for t, truth, text in send(skip, 10 ** 9, 0):
        if t >= skip + 30 and truth > 60:
            assert text and truth / 2 <= seconds_said(text) <= 2 * truth + 60, (t, truth, text)
        if text:   # never wrong
            assert truth / 2 <= seconds_said(text) <= 2 * truth + 60, (t, truth, text)


# ---- what stands where the time left is said ----------------------------------------------------------------------
FIRST_BUILD = ("The first build takes about 20 minutes, or longer on a slower PC. Later ones take a few minutes.")


def test_how_long_a_first_build_takes_is_said_until_there_is_an_estimate():
    b, clock = bar()
    assert b.time_text == FIRST_BUILD   # the check, before the first step
    b.feed(step("translate"))
    assert b.time_text == FIRST_BUILD
    b.feed(step("build"))
    creep(b, clock, "build", 0, 2, 10)
    assert (b.time_left, b.time_text) == ("", FIRST_BUILD)
    creep(b, clock, "build", 2, 20, 90)
    assert b.time_left and b.time_text == b.time_left
    clock.now += 60   # a standstill: nothing is said, and the sentence doesn't come back
    assert (b.time_left, b.time_text) == ("", "")
    b.feed(step("translate"))
    assert b.time_text == ""


@pytest.mark.parametrize("name", ["prepare", "send"])
def test_how_long_a_first_build_takes_is_not_said_after_the_build(name):
    b, _ = bar()
    b.feed(step(name))
    assert b.time_text == ""


def test_how_long_a_first_build_takes_is_not_said_when_only_sending():
    b, _ = bar(send_only=True)
    assert b.time_text == ""
    b.feed(step("send"))
    assert b.time_text == ""
