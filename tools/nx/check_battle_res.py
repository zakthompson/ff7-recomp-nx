#!/usr/bin/env python3
"""FF7_BATTLE_RES in the running game (patches/ffnx/nx-0048): headless runs whose FFNx.log says at which moments the scene's size changes.

  FF7_WORLDMAP_SAVE=<a save file whose slot 1 starts on the world map> tools/nx/check_battle_res.py [--long]

Two runs side by side, one left in the hand and one docked and undocked again and again (FF7_TEST_DOCK_FRAMES), on the build of
tools/build_headless_mac.sh --ffnx. By default tools/run_headless_mac.sh's "worldmap_battle_res": one battle, left for the title after some
seconds; about a minute and a half. --long: "worldmap_battle", two battles fought to their end, so the size goes back at the results screen; some
minutes (tools/nx_check.sh --full runs this one). The Noop renderer draws nothing: this is about sizes and moments, not about the picture.
Exit 0: as it must be, 1: not, or a run failed, 77: no save given.
"""
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
USUAL, SMALL = "1708x960", "1280x720"
MADE = re.compile(r"FF7_BATTLE_RES=screen: battles are drawn at (\d+x\d+)(?:, the size of the picture on the screen, everything else at (\d+x\d+)| as everything else: (docked))")
CHANGE = re.compile(r"FF7_BATTLE_RES: from here (\d+x\d+) \(mode (\d+)\)")
OVER = "[BATTLE] End of current battle"   # FFNx's own line, docked too: a battle that ends there logs no change
BATTLE = 1


def judge(lines, battles, docks):
    """What is wrong in a run's FFNx.log, [] when nothing is. battles: how many were begun; docks: the run was docked and undocked"""
    wrong = []
    docked = None      # until the start line
    small = False
    begun = 0          # changes to the small size that a battle's first clear made, no undock's
    cut = False        # a dock came while the small size was in use: the battle goes on after the undock
    seen = 0           # docks in a battle that were followed by the small size again
    for line in lines:
        if OVER in line:
            cut = False
            continue
        m = MADE.search(line)
        if m:
            size, usual, dock = m.groups()
            if docked is None and (dock or (size, usual) != (SMALL, USUAL)):
                return [f"the start line is not {SMALL} in battles, {USUAL} else: {line.strip()}"]
            if dock and not docks:
                wrong.append("docked, in a run that nobody docks")
            if not dock and (size, usual) != (SMALL, USUAL):
                wrong.append(f"other sizes in the hand: {line.strip()}")
            docked = bool(dock)
            cut = cut or small
            small = False
            continue
        m = CHANGE.search(line)
        if not m:
            continue
        size, mode = m.group(1), int(m.group(2))
        if docked is not False:
            wrong.append(f"a change while docked, or before the start line: {line.strip()}")
        elif size == SMALL:
            if mode != BATTLE:
                wrong.append(f"{SMALL} outside a battle, in mode {mode}")
            if small:
                wrong.append(f"{SMALL} twice")
            if cut:
                seen += 1
            else:
                begun += 1
            small, cut = True, False
        elif size == USUAL:
            if mode == BATTLE:
                wrong.append(f"{USUAL} within a battle, in mode {mode}")
            if not small:
                wrong.append(f"{USUAL} twice")
            small = False
        else:
            wrong.append(f"a size that is neither: {size}")
    if docked is None:
        return ["no start line of FF7_BATTLE_RES"]
    if small:
        wrong.append(f"the run ends at {SMALL}")
    if docks:
        if not seen:
            wrong.append(f"docked and undocked run: no dock in a battle, or not {SMALL} again after an undock in it. Both must come within one battle, "
                         "at a fixed period of frames, so short battles can miss it: try another save")
    elif begun != battles:
        wrong.append(f"{begun} battles began at {SMALL}, not {battles}")
    return wrong


def main(argv):
    if argv not in ([], ["--long"]):
        sys.exit(__doc__)
    if not os.environ.get("FF7_WORLDMAP_SAVE"):
        print("check_battle_res: not run: FF7_WORLDMAP_SAVE names no save file whose slot 1 starts on the world map")
        return 77
    script, battles, every = ("worldmap_battle", 2, "300") if argv else ("worldmap_battle_res", 1, "20")
    runs = {}
    for name, docks in (("in the hand", False), ("docked and undocked", True)):
        env = {k: v for k, v in os.environ.items() if k not in ("FF7_WORLDMAP_PROFILE", "FF7_FFNX_TOML_SET", "FF7_TEST_DOCK_FRAMES")}
        env.update(FF7_BATTLE_RES="screen", FF7_RUN_TIMEOUT="1200")
        if docks:
            env["FF7_TEST_DOCK_FRAMES"] = every
        out = tempfile.TemporaryFile("w+", errors="replace")   # not a pipe: the one that is not read yet would stop when it is full
        runs[name] = docks, out, subprocess.Popen(["bash", str(ROOT / "tools/run_headless_mac.sh"), "--m3", script], env=env,
                                                  stdout=out, stderr=subprocess.STDOUT)
    bad = 0
    for name, (docks, out, p) in runs.items():
        p.wait()
        out.seek(0)
        said = out.read()
        logs = re.findall(r"FFNx\.log: (.*?/headless-mac-\d+\.FFNx\.log)", said)
        lines = Path(logs[-1]).read_text(errors="replace").splitlines() if logs else []
        wrong = judge(lines, battles, docks)
        if p.returncode:
            wrong.insert(0, f"the run failed (exit {p.returncode})")
            print("\n".join(said.splitlines()[-15:]))
        print(f"check_battle_res: {script}, {name}: {'ok' if not wrong else 'WRONG'} ({Path(logs[-1]).name if logs else 'no log'})")
        for w in wrong:
            print(f"  {w}")
        for line in lines:
            if CHANGE.search(line) or (MADE.search(line) and wrong):
                print("  " + line.split("INFO: ")[-1])
        bad += bool(wrong)
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
