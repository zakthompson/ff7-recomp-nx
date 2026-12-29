"""The window's one bar for the whole run, the running step's title and the time it may still take, made of the
builder's event lines (events.py). Plain Python with no Qt, so that it is tested without one.

The bar has a fixed share for each step and never goes back. The time left is for the running step only, since nothing
in a build tells how fast the card or the Wi-Fi will be, and only once this run has done enough of the step to judge
its speed. Until a build has shown its first one, its translate and build steps say there how long a first build takes
(Bar.time_text). The time left is the longest of three answers: at the step's average speed, and at those of the last
minute and of the last 20 seconds, which soon show the real speed where the average still holds files that an earlier
run had sent. All are measured up to the newest count, so that a standstill does not stretch them. An event that makes
no sense here changes nothing: the window must not fail over a line it did not expect.
"""
import collections
import math
import time

from . import consoles

STEPS = ("translate", "build", "prepare", "send")
WEIGHTS = {"translate": 15, "build": 65, "prepare": 5, "send": 15}   # parts of 100: about each one's share of the time
TIMED = ("build", "send")        # the other two are over too soon for a time to help
MIN_SECONDS, MIN_PERCENT = 20, 3   # this much of a step, done by this run, before its speed says anything
# what counts as done this soon after a step's first event was found done, not made: a resumed send passes the files
# that the card has at once. Speeds are judged from there
SETTLE = 5
SHORT, RECENT = 20, 60   # the recent speeds: of the last 20 seconds, and of the last minute
GAP = 30   # seconds without a count: a standstill. Nothing is said, and what was before is not counted again
SENDING = {"sd": "Copying to the SD card", "ftp": "Sending over Wi-Fi"}
FIRST_BUILD = "The first build takes about 20 minutes, or longer on a slower PC. Later ones take a few minutes."


def _count(value):
    """Whether value is a number to count with (an event's done or total). The limit also leaves out NaN, infinity and
    integers too large to divide."""
    return isinstance(value, (int, float)) and abs(value) <= 2 ** 63


class Bar:
    """send_only: the run only sends what an earlier one built, so that step is the whole bar."""

    def __init__(self, send_only=False, console="switch1", target="sd", clock=time.monotonic):
        self.send_only, self.clock = send_only, clock
        names = ("Translating the game", f"Building the game for {consoles.get(console).player}", "Preparing the files",
                 SENDING[target])
        self._titles = dict(zip(STEPS, names if send_only else
                                [f"Step {n} of {len(STEPS)}: {name}" for n, name in enumerate(names, 1)]))
        # The last step event's name, which outcome.describe needs. A run that only sends is in that step from the
        # start: it may fail before it can say so
        self.step = "send" if send_only else ""
        self.fraction = 0.0   # 0 to 1
        self._estimated = False   # time_text has said a time: FIRST_BUILD doesn't come back
        self._forget()

    def _forget(self):
        """Drop what the time left is judged by."""
        self._began = None   # the clock at the step's first count
        self._base = None    # (clock, done) from which this run's speed is judged
        self._seen = collections.deque()   # (clock, done) since then, the first one a minute old or more if any is
        self._total = self._pause = 0      # _pause: the longest time between two counts since the base

    @property
    def title(self) -> str:
        return self._titles[self.step or STEPS[0]]   # before the first step the builder only checks: the first's title

    def feed(self, event: dict):
        what, step = event.get("event"), event.get("step")
        if what == "end":
            self._forget()
        elif not isinstance(step, str) or step not in STEPS:
            return
        elif what == "step":
            self.step = step
            self._forget()
            self._reach(step, 0)
        elif what == "progress" and step == self.step:
            self._progress(event.get("done"), event.get("total"))

    def _progress(self, done, total):
        if not (_count(done) and _count(total)) or total <= 0:
            return
        done = min(max(done, 0), total)
        self._reach(self.step, done / total)
        now = self.clock()
        last, before = self._seen[-1] if self._seen else (now, None)
        if done == before and total == self._total:
            return   # no news
        # a count that fell, or another total, is other work; after a standstill no speed is measured across it
        if self._began is None or done < before or total != self._total or now - last > GAP:
            self._began = now
        self._total = total
        if now - self._began <= SETTLE:
            self._base, self._pause = (now, done), 0
            self._seen.clear()
        else:
            self._pause = max(self._pause, now - last)
        self._seen.append((now, done))
        while len(self._seen) > 1 and self._seen[1][0] <= now - RECENT:
            self._seen.popleft()

    def _reach(self, step, part):
        """The bar at part (0 to 1) of step, unless it is further already."""
        if self.send_only:
            at = part if step == "send" else 0
        else:
            at = (sum(WEIGHTS[s] for s in STEPS[:STEPS.index(step)]) + WEIGHTS[step] * part) / 100
        self.fraction = max(self.fraction, float(at))

    def _ref(self, age):
        """The newest count that is age seconds older than the newest of all, to measure a recent speed from; the base
        while there is none. It reaches back to at least twice the longest pause it spans, so that a window is never
        mostly standstill."""
        last = later = self._seen[-1][0]
        pause = 0
        for then, count in reversed(self._seen):
            pause, later = max(pause, later - then), then
            if last - then >= max(age, 2 * pause):
                return then, count
        return self._base

    @property
    def time_text(self) -> str:
        """What the window says where the time left stands: time_left, or FIRST_BUILD while a build that is translating
        or compiling has not had one to show."""
        left = self.time_left
        self._estimated = self._estimated or bool(left)
        if self._estimated or self.send_only or (self.step or STEPS[0]) not in ("translate", "build"):
            return left
        return FIRST_BUILD

    @property
    def time_left(self) -> str:
        """What the running step may still take; "" when that can't be judged."""
        if self.step not in TIMED or self._base is None:
            return ""
        now, total = self.clock(), self._total
        (since, start), (last, done) = self._base, self._seen[-1]
        if now - last > GAP or now - since < MIN_SECONDS or (done - start) * 100 < MIN_PERCENT * total or done >= total:
            return ""
        if 2 * self._pause > last - since:   # mostly standstill so far: no speed to go by
            return ""
        # Seconds for each thing done, up to the newest count: the slowest of the average and the recent speeds
        slowest = (last - since) / (done - start)
        for age in (SHORT, RECENT):
            then, before = self._ref(age)
            slowest = max(slowest, (last - then) / (done - before))
        left = round((total - done) * slowest, 3)   # rounded: a float's last digit must not add a minute
        if left <= 60:
            return "Less than a minute left in this step"
        return f"About {math.ceil(left / 60)} minutes left in this step"
