"""The guest compile: every recomp_*.c of the lift (the set cmake/ff7core.cmake globs) to an object, with clang and the
kit's compile.args, in a pool of `jobs` threads (FF7NX_JOBS, else 3: ruling M4a-R15).

Objects are cached in <work>/obj/<lift_key>-<COMPILEVERSION>-clang<this clang's version>-<g|nog>/: each is compiled
to x.o.tmp and renamed to x.o when the compiler succeeds, so an existing x.o is whole and is reused. What a killed
clang left there (TEMPORARY) goes at the next compile. The objects never go into an archive: the link reads them through
a response file (M4a-R11, link.py).
"""
import contextlib
import glob
import os
import re
import subprocess
import threading
import time
from concurrent.futures import ThreadPoolExecutor, as_completed
from dataclasses import dataclass

from .kit import compile_cmd
from .toolchain import SIGKILL, Blocked, blocked, blocked_hint, package_dir
from .util import tail

WINDOWS = os.name == "nt"
TASKKILL_TIMEOUT = 10


class CompileError(Exception):
    """A guest compile failed; the message holds the compiler's last lines."""


class CompilerBlocked(Blocked, CompileError):
    """The system refused to run the compiler, or killed it."""


def kill_tree(p):
    """Stop a running compiler and whatever it started. On Windows that is taskkill /T first (by parent process: a
    launcher in front of clang, such as pip's t64.exe, would leave its child running when killed alone), then p
    itself. Elsewhere p alone: it stays in the builder's process group, so a terminal's Ctrl-C (and a closed window's
    hang-up) already reaches everything it started, and clang runs its cc1 in-process (no child of its own)."""
    if WINDOWS and p.poll() is None:   # p's handle is open while p is referenced: its pid is not reused
        taskkill = os.path.join(os.environ.get("SystemRoot") or r"C:\Windows", "System32", "taskkill.exe")
        try:
            subprocess.run([taskkill, "/F", "/T", "/PID", str(p.pid)], stdin=subprocess.DEVNULL,
                           stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=TASKKILL_TIMEOUT)
        except (OSError, subprocess.SubprocessError):   # p.kill below still ends the compiler itself
            pass
    p.kill()


@dataclass
class CompileReport:
    objs: list
    compiled: int
    reused: int
    seconds: float


# an object cache's folder name, as obj_dir_for makes it (<sha1[:12]>-<LIFTVERSION> is the lift key)
OBJ_DIR_NAME = re.compile(r"[0-9a-f]{12}-.+-clang[A-Za-z0-9._+-]+-(?:g|nog)")

# clang's own temporary file for x.o.tmp: LLVM puts eight random hexadecimal digits before the suffix, and .tmp after it
TEMPORARY = re.compile(r"recomp_.*\.o-[0-9a-f]{8}\.tmp\.tmp")


def obj_dir_for(work, lift_key, kit, tc, debug):
    """The object cache: the lift, the kit's COMPILEVERSION (its headers, compile.args and the kit's LLVM) and this
    machine's clang (another LLVM than the kit's makes its own objects). A newer kit with the same LIFTVERSION and
    COMPILEVERSION reuses every object; a successful build removes the others (prune.py)."""
    clang = re.sub(r"[^A-Za-z0-9._+-]", "_", tc.llvm_version)
    return os.path.join(os.path.abspath(work), "obj",
                        f"{lift_key}-{kit.compileversion}-clang{clang}-{'g' if debug else 'nog'}")


def guest_sources(gen_dir):
    return sorted(glob.glob(os.path.join(glob.escape(gen_dir), "recomp_*.c")))


def _remove_temporaries(obj_dir):
    for name in os.listdir(obj_dir):
        if TEMPORARY.fullmatch(name):
            with contextlib.suppress(OSError):   # it is in nobody's way
                os.unlink(os.path.join(obj_dir, name))


def compile_guest(kit, tc, gen_dir, obj_dir, jobs: int, debug: bool, log=lambda m: None,
                  on_progress=None) -> CompileReport:
    """The objects of gen_dir's sources, those missing in obj_dir compiled now. on_progress(done, total) counts
    all of them, so that a build that goes on starts where the last one was: (those reused, total) at once, then after
    each."""
    t0 = time.time()
    srcs = guest_sources(gen_dir)
    if not srcs:
        raise CompileError(f"no recomp_*.c in {gen_dir}: the lift is empty")
    if jobs < 1:
        raise ValueError(f"jobs must be at least 1, not {jobs}")
    os.makedirs(obj_dir, exist_ok=True)
    _remove_temporaries(obj_dir)
    objs, todo = [], []
    for s in srcs:
        o = os.path.join(obj_dir, os.path.basename(s)[:-2] + ".o")
        objs.append(o)
        if not os.path.isfile(o):
            todo.append((s, o))
    reused = len(srcs) - len(todo)
    stop = threading.Event()
    lock = threading.Lock()
    failures = []     # (src, returncode or None, output, killed by this run, the hint if the system blocked it)
    running = set()   # the compilers running now: a Ctrl-C (or any exception here) kills them, not waits for them
    killed = set()    # the compilers this run killed: their signal is not the system's
    step = max(1, len(todo) // 10)
    if on_progress:
        on_progress(reused, len(srcs))

    def one(src, obj):
        if stop.is_set():
            return False
        tmp = obj + ".tmp"
        ours, hint = False, None
        try:
            p = subprocess.Popen(compile_cmd(kit, tc, gen_dir, src, tmp, debug), stdin=subprocess.DEVNULL,
                                 stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace")
            with lock:
                running.add(p)
                late = stop.is_set()   # stopped while this one started
                if late:
                    killed.add(p)
            if late:   # outside the lock: taskkill may take a while, and the other workers need the lock
                kill_tree(p)
            try:
                output = p.communicate()[0]
            finally:
                with lock:
                    running.discard(p)
                    ours = p in killed
            code = p.returncode
            # a signal this run did not send: a SIGKILL is Gatekeeper's or memory pressure (said even when the run
            # is stopping by then)
            if code is not None and code < 0 and not ours:
                output = (output or "") + "\n" + blocked(tc.clang, code, None, package_dir(tc), midrun=True)
                if code == -SIGKILL:
                    hint = blocked_hint(tc.clang, code, None, package_dir(tc), midrun=True)
        except OSError as e:
            code, output = None, blocked(tc.clang, None, e, package_dir(tc))
            hint = blocked_hint(tc.clang, None, e, package_dir(tc))
        if code != 0:
            if os.path.lexists(tmp):
                os.unlink(tmp)
            with lock:
                failures.append((src, code, output, ours, hint))
            stop.set()
            return False
        os.replace(tmp, obj)
        return True

    compiled = 0
    pool = ThreadPoolExecutor(max_workers=jobs)
    try:
        futures = [pool.submit(one, s, o) for s, o in todo]
        for f in as_completed(futures):
            if f.cancelled():   # not started: a compile failed first
                continue
            if f.result():
                compiled += 1
                if compiled % step == 0 and compiled < len(todo):
                    log(f"compile: {compiled}/{len(todo)}")
                if on_progress:
                    on_progress(reused + compiled, len(srcs))
            elif stop.is_set():
                for g in futures:
                    g.cancel()
    except BaseException:   # Ctrl-C (KeyboardInterrupt) while waiting: nothing new starts, the running compilers die
        stop.set()          # with whatever they started (a console's Ctrl-C reaches them too; a SIGINT sent to the
        with lock:          # builder alone does not)
            victims = list(running)
            killed.update(victims)   # before the kill: the worker sees its compiler's signal was this run's
            # a compiler the system had killed before the stop (Gatekeeper): its hint is not lost with the error
            system = next((f for f in failures if f[1] == -SIGKILL and not f[3]), None)
        for p in victims:   # outside the lock (taskkill takes a while on Windows; the workers take the lock to end)
            kill_tree(p)
        if system:
            log("compile: before the stop, " + _failed(*system[:3]))
        raise
    finally:   # the queued compiles never start; the running ones end now (each removes its x.o.tmp)
        pool.shutdown(wait=True, cancel_futures=True)
    if failures:
        message = (_failed(*failures[0][:3])
                   + f"\n{compiled} objects were compiled before it stopped; they are kept for the next run")
        hint = failures[0][4]
        raise CompilerBlocked(message, hint) if hint else CompileError(message)
    return CompileReport(objs=objs, compiled=compiled, reused=reused, seconds=time.time() - t0)


def _failed(src, code, output):
    """`x.c failed (exit N | signal N | not run); the compiler's last n lines:` and those lines."""
    n, lines = tail(output)
    how = "not run" if code is None else f"signal {-code}" if code < 0 else f"exit {code}"
    return f"{os.path.basename(src)} failed ({how}); the compiler's last {n} lines:\n{lines}"
