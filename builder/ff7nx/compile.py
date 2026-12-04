"""The guest compile: every recomp_*.c of the lift (the set cmake/ff7core.cmake globs) to an object, with the kit's
compile.args, in a pool of `jobs` threads (FF7NX_JOBS, else 3: ruling M4a-R15).

Objects are cached in <work>/obj/<lift_key>-<COMPILEVERSION>-gcc<this GCC's version>-<g|nog>/: each is compiled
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
from .toolchain import tool_env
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
    """The object cache: the lift, the kit's COMPILEVERSION (its headers, compile.args and the kit's GCC) and this
    machine's GCC (under --allow-toolchain-mismatch it differs from the kit's: its objects are its own)."""
    gcc = re.sub(r"[^A-Za-z0-9._+-]", "_", tc.gcc_version)
    return os.path.join(os.path.abspath(work), "obj",
                        f"{lift_key}-{kit.compileversion}-gcc{gcc}-{'g' if debug else 'nog'}")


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
    env = tool_env(tc)
    step = max(1, len(todo) // 10)

    def one(src, obj):
        if stop.is_set():
            return False
        tmp = obj + ".tmp"
        try:
            r = subprocess.run(compile_cmd(kit, tc, gen_dir, src, tmp, debug), stdout=subprocess.PIPE,
                               stderr=subprocess.STDOUT, text=True, errors="replace", env=env)
            code, output = r.returncode, r.stdout
        except OSError as e:
            code, output = None, f"{tc.gcc} could not be run: {e.strerror}"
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
    with ThreadPoolExecutor(max_workers=jobs) as pool:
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
    if failures:
        src, code, output = failures[0]
        n, lines = tail(output)
        how = f"exit {code}" if code is not None else "not run"
        raise CompileError(f"{os.path.basename(src)} failed ({how}); the compiler's last {n} lines:\n{lines}"
                           + f"\n{compiled} objects were compiled before it stopped; they are kept for the next run")
    return CompileReport(objs=objs, compiled=compiled, reused=reused, seconds=time.time() - t0)
