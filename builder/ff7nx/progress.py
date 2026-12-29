"""The window's one bar for the whole run, the running step's title and the time it may still take, made of the
builder's event lines (events.py). Plain Python with no Qt, so that it is tested without one.

The bar has a fixed share for each step and never goes back. The time left is for the running step only, since nothing
in a build tells how fast the card or the Wi-Fi will be, and only once this run has done enough of the step to judge its
speed. An event that makes no sense here changes nothing: the window must not fail over a line it did not expect.
"""
import math
import time

from . import consoles

STEPS = ("translate", "build", "prepare", "send")
WEIGHTS = {"translate": 15, "build": 65, "prepare": 5, "send": 15}   # parts of 100: about each one's share of the time
TIMED = ("build", "send")        # the other two are over too soon for a time to help
MIN_SECONDS, MIN_PERCENT = 20, 3   # this much of a step, done by this run, before its speed says anything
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
        self.step = ""        # the last step event's name: outcome.describe needs it
        self.fraction = 0.0   # 0 to 1
        self._first = self._last = None   # the step's (clock, done, total): where this run started in it, and now

    @property
    def title(self) -> str:
        return self._titles.get(self.step, "")

    def feed(self, event: dict):
        what, step = event.get("event"), event.get("step")
        if what == "end":
            self._first = self._last = None
        elif not isinstance(step, str) or step not in STEPS:
            return
        elif what == "step":
            self.step, self._first, self._last = step, None, None
            self._reach(step, 0)
        elif what == "progress" and step == self.step:
            self._progress(event.get("done"), event.get("total"))

    def _progress(self, done, total):
        if not (_count(done) and _count(total)) or total <= 0:
            return
        done = min(max(done, 0), total)
        now = (self.clock(), done, total)
        # a count that fell, or another total, is other work: it is timed from here
        if self._first is None or done < self._last[1] or total != self._last[2]:
            self._first = now
        self._last = now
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
        """What the running step may still take, at its average speed in this run; "" when that can't be judged."""
        if self.step not in TIMED or self._first is None:
            return ""
        (since, start, _), (_, done, total) = self._first, self._last
        seconds = self.clock() - since
        if seconds < MIN_SECONDS or (done - start) * 100 < MIN_PERCENT * total or done >= total:
            return ""
        # rounded first: a float's last digit must not add a minute
        left = round(seconds * ((total - done) / total) / ((done - start) / total), 3)
        if left <= 60:
            return "Less than a minute left in this step"
        return f"About {math.ceil(left / 60)} minutes left in this step"
