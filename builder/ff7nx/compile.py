"""The guest compile: every recomp_*.c of the lift (the set cmake/ff7core.cmake globs) to an object, with clang and the
kit's compile.args, in a pool of `jobs` threads (FF7NX_JOBS, else 3: ruling M4a-R15).

Objects are cached in <work>/obj/<lift_key>-<COMPILEVERSION>-clang<this clang's version>-<g|nog>/: each is compiled
to x.o.tmp and renamed to x.o when the compiler succeeds, so an existing x.o is whole and is reused. The objects
never go into an archive: the link reads them through a response file (M4a-R11, link.py).
"""
import glob
import os
import re
import subprocess
import threading
import time
from concurrent.futures import ThreadPoolExecutor, as_completed
from dataclasses import dataclass

from .kit import compile_cmd
from .toolchain import blocked, package_dir
from .util import tail


class CompileError(Exception):
    """A guest compile failed; the message holds the compiler's last lines."""


@dataclass
class CompileReport:
    objs: list
    compiled: int
    reused: int
    seconds: float


def obj_dir_for(work, lift_key, kit, tc, debug):
    """The object cache: the lift, the kit's COMPILEVERSION (its headers, compile.args and the kit's LLVM) and this
    machine's clang (another LLVM than the kit's makes its own objects). A newer kit with the same LIFTVERSION and
    COMPILEVERSION reuses every object."""
    clang = re.sub(r"[^A-Za-z0-9._+-]", "_", tc.llvm_version)
    return os.path.join(os.path.abspath(work), "obj",
                        f"{lift_key}-{kit.compileversion}-clang{clang}-{'g' if debug else 'nog'}")


def guest_sources(gen_dir):
    return sorted(glob.glob(os.path.join(glob.escape(gen_dir), "recomp_*.c")))


def compile_guest(kit, tc, gen_dir, obj_dir, jobs: int, debug: bool, log=lambda m: None) -> CompileReport:
    t0 = time.time()
    srcs = guest_sources(gen_dir)
    if not srcs:
        raise CompileError(f"no recomp_*.c in {gen_dir}: the lift is empty")
    if jobs < 1:
        raise ValueError(f"jobs must be at least 1, not {jobs}")
    os.makedirs(obj_dir, exist_ok=True)
    objs, todo = [], []
    for s in srcs:
        o = os.path.join(obj_dir, os.path.basename(s)[:-2] + ".o")
        objs.append(o)
        if not os.path.isfile(o):
            todo.append((s, o))
    reused = len(srcs) - len(todo)
    stop = threading.Event()
    lock = threading.Lock()
    failures = []
    running = set()   # the compilers running now: a Ctrl-C (or any exception here) kills them, not waits for them
    step = max(1, len(todo) // 10)

    def one(src, obj):
        if stop.is_set():
            return False
        tmp = obj + ".tmp"
        try:
            p = subprocess.Popen(compile_cmd(kit, tc, gen_dir, src, tmp, debug), stdout=subprocess.PIPE,
                                 stderr=subprocess.STDOUT, text=True, errors="replace")
            with lock:
                running.add(p)
                if stop.is_set():   # stopped while this one started
                    p.kill()
            try:
                output = p.communicate()[0]
            finally:
                with lock:
                    running.discard(p)
            code = p.returncode
            # a signal: a SIGKILL is Gatekeeper's or memory pressure (unless this run is stopping: then it may be ours)
            if code is not None and code < 0 and not stop.is_set():
                output = (output or "") + "\n" + blocked(tc.clang, code, None, package_dir(tc), midrun=True)
        except OSError as e:
            code, output = None, blocked(tc.clang, None, e, package_dir(tc))
        if code != 0:
            if os.path.lexists(tmp):
                os.unlink(tmp)
            with lock:
                failures.append((src, code, output))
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
            elif stop.is_set():
                for g in futures:
                    g.cancel()
    except BaseException:   # Ctrl-C (KeyboardInterrupt) while waiting: nothing new starts, the running compilers die
        stop.set()          # (a console's Ctrl-C reaches them too; a SIGINT sent to the builder alone does not)
        with lock:
            for p in running:
                p.kill()
        raise
    finally:   # the queued compiles never start; the running ones end now (each removes its x.o.tmp)
        pool.shutdown(wait=True, cancel_futures=True)
    if failures:
        src, code, output = failures[0]
        n, lines = tail(output)
        how = "not run" if code is None else f"signal {-code}" if code < 0 else f"exit {code}"
        raise CompileError(f"{os.path.basename(src)} failed ({how}); the compiler's last {n} lines:\n{lines}"
                           + f"\n{compiled} objects were compiled before it stopped; they are kept for the next run")
    return CompileReport(objs=objs, compiled=compiled, reused=reused, seconds=time.time() - t0)
