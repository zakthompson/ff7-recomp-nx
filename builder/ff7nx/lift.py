"""The player's lift: the kit's lifter (lift/tools/, lift/pcrecomp/, lift/config/) run on the player's ff7_en, as
tools/lift_local.sh runs it in the repo. It is cached in <work>/lift/<lift_key>/recomp: the key is the exe's SHA-1
and the kit's LIFTVERSION, so a kit with the same lifter keeps the lift. A lift is written to <key>.tmp and renamed
when whole; a <key>.tmp left by an interrupted run is deleted first (logged).

The scripts run under python_cmd (frozen.lift_python_cmd): this Python from source, the frozen app itself
(`ff7nx-builder --run-script`) in a player's package, whose capstone and pefile are bundled (no probe for them)."""
import collections
import glob
import os
import re
import shutil
import subprocess
import time

from . import frozen
from .compile import kill_tree
from .kitformat import LIFT, KitError
from .toolchain import ToolchainError
from .util import TAIL

# the lift's steps, frozen: a player's lines and errors name them in words, not by their scripts (a source run keeps
# the script names)
STEPS = {"run_lift.py": "translating the game's code to C", "gen_retn_table.py": "how each function returns",
         "gen_extents.py": "where each function ends"}
# How far the lift is, in parts of WHOLE by the time each thing takes (measured: 303 s in all). The lifter counts its
# functions from second 44 to 272, then writes for 15 s; the other two scripts take 2 and 15 s
WHOLE = 1000
COUNTED = (145, 895)       # where the lifter's count starts and ends
ENDS = (945, 950, 1000)    # where each script ends
COUNT = re.compile(r"\[\*\] (\d{1,9})/(\d{1,9}) lifted\b")   # the lifter's "[*] 1719/25257 lifted (20s)"
CHUNK_BYTES = 600000   # tools/lift_local.sh's --chunk-bytes: even files, so the parallel compiles finish together
DEPS = ("capstone", "pefile")
EXE_NAME = "ff7_en.exe"   # the name the lift sees (its files' headers name it), as on the SD card and in the repo


class LiftError(Exception):
    """A lift script failed; the message says which (its output was logged). output: its last lines."""

    def __init__(self, message, output=""):
        super().__init__(message)
        self.output = output


def lift_key(sha1: str, kit) -> str:
    return f"{sha1[:12]}-{kit.liftversion}"


def missing_deps(python_cmd):
    """The lift's Python packages that python_cmd's Python (its first word: a source run's interpreter; never asked
    of the frozen app, which bundles them) cannot import ([] when it has them all)."""
    python = python_cmd[0]
    probe = ("import importlib.util as u\n"
             f"print(' '.join(m for m in {DEPS!r} if u.find_spec(m) is None))")
    try:
        r = subprocess.run([python, "-c", probe], stdin=subprocess.DEVNULL, capture_output=True, text=True)
    except OSError as e:
        raise ToolchainError(f"the Python that runs the lift ({python}) could not be run: {e.strerror}") from None
    if r.returncode != 0:
        raise ToolchainError(f"the Python that runs the lift ({python}) failed: {r.stderr.strip()[-300:]}")
    return r.stdout.split()


def count_of(line):
    """How far the lift is (in parts of WHOLE) by a line of the lifter; None for one that is no count: another
    version's lifter may say it in other words."""
    m = COUNT.match(line)
    n, total = (int(m[1]), int(m[2])) if m else (0, 0)
    if not 0 < total >= n:
        return None
    first, last = COUNTED
    return first + (last - first) * n // total


def _run(python_cmd, script, args, env, log, what, on_line=None):
    """script run as python_cmd + [script, *args], its output logged, and each line given to on_line. what: the source
    run's line; frozen, the line and the errors name the step (STEPS) instead of the script."""
    name = os.path.basename(script)
    if frozen.is_frozen():
        n = list(STEPS).index(name) + 1
        log(f"lift: step {n} of {len(STEPS)}: {STEPS[name]}")
        label = f"the lift's step {n} of {len(STEPS)} ({STEPS[name]})"
    else:
        log(f"lift: {what}")
        label = name
    cmd = [*python_cmd, script, *args]
    # made before it starts anything: a stop may come when the script runs already, but Popen() hasn't returned it yet
    p = subprocess.Popen.__new__(subprocess.Popen)
    try:
        subprocess.Popen.__init__(p, cmd, env=env, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                                  stderr=subprocess.STDOUT, text=True, errors="replace")
    except OSError as e:
        raise LiftError(f"{label} could not be started: {e.strerror}") from None
    except KeyboardInterrupt:
        if getattr(p, "pid", None):
            kill_tree(p)
            p.wait()
        raise
    last = collections.deque(maxlen=TAIL)
    with p:
        try:
            for line in p.stdout:
                last.append(line)
                log("lift: | " + line.rstrip("\n"))
                if on_line:
                    on_line(line)
        except BaseException:   # a stop (--progress) that reached the builder alone; a terminal's goes to both
            kill_tree(p)
            raise
    if p.returncode != 0:
        raise LiftError(f"{label} failed (exit {p.returncode}); its output is above. The unfinished lift is removed "
                        "by the next run", "".join(last))


def ensure_lift(kit, install, work, python_cmd: list, log=print, on_progress=None) -> str:
    """<work>/lift/<key>/recomp, lifted now unless it is there; each lift script runs as python_cmd + [script, ...].
    on_progress(done, total): parts of WHOLE, by the lifter's own count and the end of each script; (0, WHOLE) before
    the first, never for a lift that is there. done never falls.
    ToolchainError when python_cmd (from source) lacks capstone or pefile (with the pip line), LiftError when a lift
    script fails."""
    key = lift_key(install.sha1, kit)
    base = os.path.join(os.path.abspath(work), "lift")
    final = os.path.join(base, key)
    recomp = os.path.join(final, "recomp")
    if os.path.isdir(recomp):
        log(f"lift: cached ({recomp})")
        return recomp
    missing = [] if frozen.is_frozen() else missing_deps(python_cmd)   # frozen: bundled
    if missing:
        python = python_cmd[0]
        raise ToolchainError(f"the lift needs the Python packages {' and '.join(missing)}, which {python} lacks. "
                             f'Install them: "{python}" -m pip install capstone pefile')
    lt = os.path.join(kit.root, LIFT)
    tools, cfg = os.path.join(lt, "tools"), os.path.join(lt, "config")
    catalog = os.path.join(cfg, "catalog.json.gz")
    manifests = sorted(glob.glob(os.path.join(cfg, "ffnx_manifests", "*.json")))
    if not manifests:
        raise KitError(f"the kit has no FFNx manifests in {os.path.join(cfg, 'ffnx_manifests')}: the kit is "
                       "damaged; download it again")
    comma = next((m for m in manifests if "," in m), None)
    if comma:   # run_lift.py takes them as one comma-separated list
        if frozen.is_frozen():   # a player's kit is unpacked under its work folder
            raise KitError(f"the kit's folder path holds a ',' ({os.path.dirname(comma)}), which the lift cannot "
                           "take: put the kit or --work (the kit is unpacked there) on a path without one")
        raise KitError(f"the kit's folder path holds a ',' ({os.path.dirname(comma)}), which the lifter's "
                       "--manifests list cannot carry: put the kit (a folder kit) or --work (a zip kit is unpacked "
                       "there) on a path without one")
    tmp = final + ".tmp"
    if os.path.lexists(tmp):
        shutil.rmtree(tmp)
        log(f"lift: removed an unfinished lift ({key}.tmp)")
    if os.path.lexists(final):   # a folder without recomp/: not a lift this builder finished
        shutil.rmtree(final)
        log(f"lift: removed an incomplete lift ({key}: no recomp/)")
    out = os.path.join(tmp, "recomp")
    os.makedirs(out)
    exe = os.path.join(tmp, EXE_NAME)
    try:
        os.symlink(install.exe, exe)
        copied = False
    except OSError:   # Windows without developer mode, or a filesystem without symlinks: a copy, removed after
        shutil.copyfile(install.exe, exe)
        copied = True
        log(f"lift: no symlinks here: {EXE_NAME} is a copy of the exe for the lift")
    # the kit stays as its manifest says: no __pycache__ written into it
    env = dict(os.environ, PCRECOMP=os.path.join(lt, "pcrecomp"), PYTHONDONTWRITEBYTECODE="1")
    reached = -1

    def reach(n):
        nonlocal reached
        if on_progress and n is not None and n > reached:
            reached = n
            on_progress(n, WHOLE)

    t0 = time.time()
    reach(0)
    _run(python_cmd, os.path.join(tools, "run_lift.py"),
         ["lift", exe, catalog, out, "--chunk-bytes", str(CHUNK_BYTES), "--manifests", ",".join(manifests)], env, log,
         f"lifting {install.exe} (as {EXE_NAME}) with the kit's lifter and its {len(manifests)} FFNx manifests",
         on_line=lambda line: reach(count_of(line)))
    reach(ENDS[0])
    _run(python_cmd, os.path.join(tools, "gen_retn_table.py"), [],
         dict(env, FF7_CATALOG=catalog, FF7_EXE=exe, FF7_RETN_OUT=os.path.join(out, "recomp_retn.c")), log,
         "the callee-pop table (gen_retn_table.py)")
    reach(ENDS[1])
    _run(python_cmd, os.path.join(tools, "gen_extents.py"), [out], env, log, "the function extents (gen_extents.py)")
    reach(ENDS[2])
    os.unlink(exe)
    os.rename(tmp, final)
    log(f"lift: done in {time.time() - t0:.0f}s ({recomp})")
    return recomp
