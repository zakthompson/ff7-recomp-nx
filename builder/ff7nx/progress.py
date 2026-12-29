"""The window's one bar for the whole run, the running step's title and the time it may still take, made of the
builder's event lines (events.py). Plain Python with no Qt, so that it is tested without one.

The bar has a fixed share for each step and never goes back. The time left is for the running step only, since nothing
in a build tells how fast the card or the Wi-Fi will be, and only once this run has done enough of the step to judge its
speed. It is the longer of two answers: at the step's average speed, and at that of the last minute, which soon shows
the real speed where the average still holds files that an earlier run had sent. An event that makes no sense here
changes nothing: the window must not fail over a line it did not expect.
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
RECENT = 60   # "the last minute"
SENDING = {"sd": "Copying to the SD card", "ftp": "Sending over Wi-Fi"}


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
        self._forget()

    def _forget(self):
        """Drop what the time left is judged by."""
        self._began = None   # the clock at the step's first count
        self._base = None    # (clock, done) from which this run's speed is judged
        self._seen = collections.deque()   # (clock, done) since then, the first one a minute old or more if any is
        self._done = self._total = 0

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
        now = self.clock()
        # a count that fell, or another total, is other work: it is timed anew
        if self._began is None or done < self._done or total != self._total:
            self._began = now
        self._done, self._total = done, total
        if now - self._began <= SETTLE:
            self._base = (now, done)
            self._seen.clear()
        self._seen.append((now, done))
        while len(self._seen) > 1 and self._seen[1][0] <= now - RECENT:
            self._seen.popleft()
        self._reach(self.step, done / total)

    def _reach(self, step, part):
        """The bar at part (0 to 1) of step, unless it is further already."""
        if self.send_only:
            at = part if step == "send" else 0
        else:
            at = (sum(WEIGHTS[s] for s in STEPS[:STEPS.index(step)]) + WEIGHTS[step] * part) / 100
        self.fraction = max(self.fraction, float(at))

    @property
    def time_left(self) -> str:
        """What the running step may still take; "" when that can't be judged."""
        if self.step not in TIMED or self._base is None:
            return ""
        now, done, total = self.clock(), self._done, self._total
        since, start = self._base
        if now - since < MIN_SECONDS or (done - start) * 100 < MIN_PERCENT * total or done >= total:
            return ""
        # the newest count that is a minute old; in a younger step, where it is judged from
        then, before = next((seen for seen in reversed(self._seen) if seen[0] <= now - RECENT), self._base)
        if done <= before:   # nothing for a minute: no speed to go by
            return ""
        # rounded: a float's last digit must not add a minute
        left = round((total - done) * max((now - since) / (done - start), (now - then) / (done - before)), 3)
        if left <= 60:
            return "Less than a minute left in this step"
        return f"About {math.ceil(left / 60)} minutes left in this step"
