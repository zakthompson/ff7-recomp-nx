"""tools/nx/check_battle_res.py: what it accepts and refuses in the log of a run (FF7_BATTLE_RES, patches/ffnx/nx-0048). No game here."""
import importlib.util
from pathlib import Path

import pytest

SPEC = importlib.util.spec_from_file_location("check_battle_res", Path(__file__).resolve().parents[2] / "tools/nx/check_battle_res.py")
check = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(check)

HAND = "[00000000] INFO: FF7_BATTLE_RES=screen: battles are drawn at 1280x720, the size of the picture on the screen, everything else at 1708x960"
DOCK = "[00000225] INFO: FF7_BATTLE_RES=screen: battles are drawn at 2562x1440 as everything else: docked"
SMALL = "[00000923] INFO: FF7_BATTLE_RES: from here 1280x720 (mode 1)"
BACK = "[00001822] INFO: FF7_BATTLE_RES: from here 1708x960 (mode 3)"
OVER = "[00001880] [BATTLE] End of current battle"


def test_good_runs():
    assert check.judge([HAND, "another line", SMALL, BACK], 1, False) == []
    assert check.judge([HAND, SMALL, BACK, SMALL, BACK], 2, False) == []
    # docked and undocked in the battle; it may end docked, with nothing to go back from
    assert check.judge([HAND, DOCK, HAND, SMALL, DOCK, HAND, SMALL, BACK, DOCK], 1, True) == []
    assert check.judge([HAND, SMALL, DOCK, HAND, SMALL, DOCK], 1, True) == []


@pytest.mark.parametrize("lines, battles, docks, word", [
    ([], 1, False, "no start line"),
    ([HAND], 1, False, "0 battles"),
    ([HAND, SMALL, BACK], 2, False, "1 battles"),
    ([HAND, SMALL], 1, False, "ends at 1280x720"),
    ([HAND, SMALL.replace("mode 1", "mode 12"), BACK], 1, False, "mode 12"),       # in the swirl
    ([HAND, SMALL, BACK.replace("mode 3", "mode 1")], 1, False, "mode 1"),         # in the fight
    ([HAND, SMALL.replace("1280", "1281"), BACK], 1, False, "1281x720"),
    ([HAND, SMALL, SMALL, BACK], 1, False, "twice"),
    ([HAND, SMALL, BACK, BACK], 1, False, "twice"),
    ([HAND.replace("1280x720", "1708x960")], 1, False, "start line"),
    ([DOCK, HAND, SMALL, BACK], 1, True, "start line"),
    ([HAND, SMALL, DOCK, HAND, SMALL, BACK], 1, False, "docked"),                  # nobody docked it
    ([HAND, SMALL, BACK], 1, True, "no dock"),
    ([HAND, SMALL, DOCK, SMALL, HAND, SMALL], 1, True, "docked"),
    ([HAND, SMALL, DOCK, HAND], 1, True, "after an undock"),                       # still in the battle, and never small again
    # the battle ends while docked: the next one's 1280x720 is no return in the same battle
    ([HAND, SMALL, DOCK, OVER, HAND, SMALL, BACK], 2, True, "after an undock"),
    ([HAND, SMALL, BACK], 2, True, "try another save"),
])
def test_bad_runs(lines, battles, docks, word):
    said = check.judge(lines, battles, docks)
    assert said and word in " ".join(said), said
