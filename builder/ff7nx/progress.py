"""The window's one bar for the whole run, the running step's title and the time it may still take, made of the
builder's event lines (events.py). Plain Python with no Qt, so that it is tested without one.

The bar has a fixed share for each step and never goes back. The time left is for the running step only, since nothing
in a build tells how fast the card or the Wi-Fi will be, and only once this run has done enough of the step to judge
its speed. Until a build has shown its first one, its translate and build steps say there how long a first build takes
(Bar.time_text). The time left is the longer of two answers: at the step's average speed, and at that of the last 20
seconds, which soon shows the real speed where the average still holds files that an earlier run had sent. Both are
measured on a clock of work, which runs from count to count and on which a pause between two is at most PAUSE long: a
standstill then stretches neither by much. An event that makes no sense here changes nothing: the window must not fail
over a line it did not expect.
"""
import collections
import math
import time

from . import consoles

STEPS = ("translate", "build", "prepare", "send")
# parts of 100, by target: about each step's share of a first build's time (measured: 17 minutes, then some 2 for a card
# or 12 for Wi-Fi)
WEIGHTS = {"sd": {"translate": 27, "build": 58, "prepare": 3, "send": 12},
           "ftp": {"translate": 17, "build": 40, "prepare": 3, "send": 40}}
TIMED = ("build", "send")        # the other two are over too soon for a time to help
MIN_SECONDS, MIN_PERCENT = 20, 3   # this much of a step, done by this run, before its speed says anything
# Nor does it before this percentage of the step is done, whoever did it. Among the build's first objects are some that
# take ten times as long as the rest: huge functions with a thousand jumps, which the size of the source doesn't tell
JUDGED_FROM = {"build": 10, "send": 0}
# what counts as done this soon after a step's first event was found done, not made: a resumed send passes the files
# that the card has at once. Speeds are judged from there
SETTLE = 5
RECENT = 20   # seconds of work: the recent speed's
PAUSE = 10    # what a pause between two counts adds to the clock of work at most
STALE = 30    # seconds without a count: a standstill, during which nothing is said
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
        self._weights = WEIGHTS[target]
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
        self._seen = collections.deque()   # (work, done) for each count: all of the last RECENT, and the one before
        self._base = None   # the one from which this run's speed is judged
        self._total = 0
        self._last = None   # the clock at the newest count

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
        work, before = self._seen[-1] if self._seen else (0, None)
        if done == before and total == self._total:
            return   # no news
        if before is None or done < before or total != self._total:   # the first; or other work, which starts anew
            self._forget()
            work = 0
        else:
            work += min(now - self._last, PAUSE)
        self._last, self._total = now, total
        self._seen.append((work, done))
        if work <= SETTLE:
            self._base = work, done
        while len(self._seen) > 1 and self._seen[1][0] <= work - RECENT:
            self._seen.popleft()

    def _reach(self, step, part):
        """The bar at part (0 to 1) of step, unless it is further already."""
        if self.send_only:
            at = part if step == "send" else 0
        else:
            at = (sum(self._weights[s] for s in STEPS[:STEPS.index(step)]) + self._weights[step] * part) / 100
        self.fraction = max(self.fraction, float(at))

    @property
    def time_text(self) -> str:
        """What the window says where the time left stands: time_left, or FIRST_BUILD while a build that is translating
        or compiling has not had one to show. Reading it changes it: once it has said a time, FIRST_BUILD doesn't come
        back."""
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
        total = self._total
        (since, start), (work, done) = self._base, self._seen[-1]
        if (self.clock() - self._last > STALE or work - since < MIN_SECONDS or done >= total
                or (done - start) * 100 < MIN_PERCENT * total or done * 100 < JUDGED_FROM[self.step] * total):
            return ""
        then, before = self._seen[0]
        # seconds of work for each thing done: the slower of the average and the recent speed
        slower = max((work - since) / (done - start), (work - then) / (done - before))
        left = round((total - done) * slower, 3)   # rounded: a float's last digit must not add a minute
        if left <= 60:
            return "Less than a minute left in this step"
        return f"About {math.ceil(left / 60)} minutes left in this step"
