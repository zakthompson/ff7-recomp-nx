"""The builder's caches: the lift (keyed by the exe and the kit's lifter), the guest objects (x.o.tmp renamed to x.o)
and the response file that hands the objects to the link."""
import json
import os
import shlex
import sys
import time

import pytest

from conftest import FAKE_LIFT_SOURCES, fake_python, fakecc_calls, write
from fakecc import SLEEP_SECONDS, fake_object, gnu_tokenize
from ff7nx import check
from ff7nx.compile import compile_guest
from ff7nx.kit import Kit, open_kit
from ff7nx.lift import ensure_lift, lift_key
from ff7nx.link import write_rsp
from ff7nx.toolchain import ToolchainError, find_toolchain


def kit_of(liftversion):
    return Kit(root="/k", version="v", nacp_version="n", liftversion=liftversion, compileversion="c" * 16,
               toolchain={}, nacp={})


def test_lift_key_changes_with_exe_and_kit():
    a, b = "a" * 40, "b" * 40
    assert lift_key(a, kit_of("1" * 16)) == "a" * 12 + "-" + "1" * 16
    assert lift_key(a, kit_of("1" * 16)) != lift_key(b, kit_of("1" * 16))
    assert lift_key(a, kit_of("1" * 16)) != lift_key(a, kit_of("2" * 16))


def lift(kit_dir, steam_install, work, logs):
    kit = open_kit(kit_dir, str(work))
    inst = check.check_install(str(steam_install))
    return kit, inst, ensure_lift(kit, inst, str(work), [sys.executable], log=logs.append)


def test_lift_runs_the_kits_scripts(kit_dir, steam_install, tmp_path, monkeypatch):
    monkeypatch.setenv("FAKE_LIFT_LOG", str(tmp_path / "lift.log"))
    logs = []
    kit, inst, recomp = lift(kit_dir, steam_install, tmp_path / "work", logs)
    key = lift_key(inst.sha1, kit)
    assert recomp == str(tmp_path / "work" / "lift" / key / "recomp")
    assert sorted(n for n in os.listdir(recomp) if n.endswith(".c")) == sorted(FAKE_LIFT_SOURCES)
    (call,) = [json.loads(line) for line in open(tmp_path / "lift.log")]
    assert call["PCRECOMP"] == os.path.join(kit_dir, "lift", "pcrecomp")
    a = call["argv"]
    assert a[2] == os.path.join(kit_dir, "lift", "config", "catalog.json.gz")
    assert a[4:6] == ["--chunk-bytes", "600000"]
    cfg = os.path.join(kit_dir, "lift", "config", "ffnx_manifests")
    assert a[6:] == ["--manifests", ",".join(os.path.join(cfg, f"ffnx_manifest_l{i}.json") for i in (1, 2))]
    assert os.path.basename(a[1]) == "ff7_en.exe"   # the lift names the exe as the SD card does
    assert any(line.startswith("lift: done in ") for line in logs)
    logs.clear()
    assert lift(kit_dir, steam_install, tmp_path / "work", logs)[2] == recomp
    assert logs == [f"lift: cached ({recomp})"]
    assert len(open(tmp_path / "lift.log").readlines()) == 1


def test_stale_lift_tmp_removed(kit_dir, steam_install, tmp_path):
    work = tmp_path / "work"
    kit = open_kit(kit_dir, str(work))
    inst = check.check_install(str(steam_install))
    key = lift_key(inst.sha1, kit)
    write(str(work / "lift" / f"{key}.tmp" / "recomp" / "stray.c"), b"left by an interrupted lift")
    logs = []
    recomp = ensure_lift(kit, inst, str(work), [sys.executable], log=logs.append)
    assert f"lift: removed an unfinished lift ({key}.tmp)" in logs
    assert "stray.c" not in os.listdir(recomp) and "recomp_0000.c" in os.listdir(recomp)
    assert not (work / "lift" / f"{key}.tmp").exists()


def test_lift_needs_capstone_and_pefile(kit_dir, steam_install, tmp_path):
    bare = fake_python(tmp_path / "bare-python")   # a python without site-packages: no capstone, no pefile
    work = tmp_path / "work"
    kit = open_kit(kit_dir, str(work))
    inst = check.check_install(str(steam_install))
    with pytest.raises(ToolchainError) as e:
        ensure_lift(kit, inst, str(work), [str(bare)], log=lambda m: None)
    assert f'"{bare}" -m pip install capstone pefile' in str(e.value)
    assert not (work / "lift").exists()


def gen_dir(tmp_path, n=3):
    g = tmp_path / "gen"
    for i in range(n):
        write(str(g / f"recomp_{i:04d}.c"), f"int f{i};\n".encode())
    write(str(g / "recomp_funcs.h"), b"/* funcs */\n")
    return g


def test_partial_object_not_reused(kit_dir, llvm_dir, tmp_path):
    kit = open_kit(kit_dir, str(tmp_path / "work"))
    tc = find_toolchain({}, llvm_dir)
    g, obj = gen_dir(tmp_path), tmp_path / "obj"
    write(str(obj / "recomp_0000.o.tmp"), b"half an object")
    rep = compile_guest(kit, tc, str(g), str(obj), 2, False)
    assert (rep.compiled, rep.reused) == (3, 0)
    assert rep.objs == [str(obj / f"recomp_{i:04d}.o") for i in range(3)]
    assert (obj / "recomp_0000.o").read_bytes() == fake_object(b"int f0;\n")
    assert not (obj / "recomp_0000.o.tmp").exists()


def test_the_compilers_own_temporary_files_go(kit_dir, llvm_dir, tmp_path):
    """clang writes x.o.tmp by way of a name of its own, which stays when it is killed. Only those go, and one that
    can't be removed (here a folder) stops nothing."""
    kit = open_kit(kit_dir, str(tmp_path / "work"))
    tc = find_toolchain({}, llvm_dir)
    g, obj = gen_dir(tmp_path), tmp_path / "obj"
    kept = ["notes.o-f4a8c7dd.tmp.tmp", "recomp_0000.o-f4a8c7dd.tmp.tmp.txt", "recomp_0000.o-mine.tmp.tmp",
            "recomp_0002.o-00000000.tmp.tmp"]
    for name in ("recomp_0000.o-f4a8c7dd.tmp.tmp", "recomp_0001.o-01234567.tmp.tmp", *kept[:-1]):
        write(str(obj / name), b"")
    (obj / kept[-1]).mkdir()
    for _ in range(2):   # also when there is nothing to compile
        write(str(obj / "recomp_0243.o-f4a8c7dd.tmp.tmp"), b"")
        compile_guest(kit, tc, str(g), str(obj), 2, False)
        assert sorted(os.listdir(obj)) == sorted([*kept, *(f"recomp_{i:04d}.o" for i in range(3))])


def test_reuse_counts(kit_dir, llvm_dir, tmp_path):
    kit = open_kit(kit_dir, str(tmp_path / "work"))
    tc = find_toolchain({}, llvm_dir)
    g, obj = gen_dir(tmp_path, 4), tmp_path / "obj"
    first = compile_guest(kit, tc, str(g), str(obj), 3, False)
    assert (first.compiled, first.reused) == (4, 0)
    second = compile_guest(kit, tc, str(g), str(obj), 3, False)
    assert (second.compiled, second.reused) == (0, 4) and second.objs == first.objs


def test_compile_failure_stops_and_shows_tail(kit_dir, llvm_dir, tmp_path):
    from ff7nx.compile import CompileError
    kit = open_kit(kit_dir, str(tmp_path / "work"))
    tc = find_toolchain({}, llvm_dir)
    g, obj = gen_dir(tmp_path, 1), tmp_path / "obj"
    write(str(g / "recomp_0000.c"), b"#error refused\n")
    with pytest.raises(CompileError) as e:
        compile_guest(kit, tc, str(g), str(obj), 1, False)
    msg = str(e.value)
    assert "recomp_0000.c" in msg and "error: #error" in msg
    assert "noise line 11" in msg and "noise line 10" not in msg   # the last 20 lines only
    assert not os.listdir(obj)


def gcc_buildargv(text):
    """libiberty's buildargv (GCC's @file rule): whitespace separates arguments; single and double quotes group;
    a backslash takes the next character as it is, inside quotes too."""
    out, cur, have, sq, dq, bs = [], [], False, False, False, False
    for ch in text:
        if bs:
            cur.append(ch)
            bs, have = False, True
        elif ch == "\\":
            bs = True
        elif sq:
            if ch == "'":
                sq = False
            else:
                cur.append(ch)
        elif dq:
            if ch == '"':
                dq = False
            else:
                cur.append(ch)
        elif ch == "'":
            sq = have = True
        elif ch == '"':
            dq = have = True
        elif ch.isspace():
            if have:
                out.append("".join(cur))
            cur, have = [], False
        else:
            cur.append(ch)
            have = True
    if have:
        out.append("".join(cur))
    return out


def test_rsp_quotes_spaces(tmp_path):
    objs = [str(tmp_path / "FINAL FANTASY VII" / "recomp_0000.o"), str(tmp_path / 'say "hi"' / "x.o"),
            str(tmp_path / "back\\slash" / "it's.o")]
    rsp = tmp_path / "guest.rsp"
    write_rsp(objs, str(rsp))
    text = rsp.read_text()
    assert len(text.splitlines()) == 3
    assert gcc_buildargv(text) == objs
    assert shlex.split(text) == objs
    assert gnu_tokenize(text) == objs   # ld.lld's reading with --rsp-quoting=posix (fakecc.py's)


@pytest.mark.skipif(sys.platform == "win32", reason='a folder name cannot hold " on Windows')
def test_rsp_with_gcc(tmp_path):
    """The host's real GCC-style driver reads it too (clang follows GCC's rule)."""
    import shutil
    import subprocess
    cc = shutil.which("cc")
    if not cc:
        pytest.skip("no host cc")
    d = tmp_path / 'a dir with "quotes"'
    write(str(d / "main.c"), b"int main(void){return 0;}\n")
    rsp = tmp_path / "args.rsp"
    write_rsp([str(d / "main.c")], str(rsp))
    r = subprocess.run([cc, "-fsyntax-only", f"@{rsp}"], capture_output=True, text=True)
    assert r.returncode == 0, r.stderr


def test_first_failure_stops_new_work(kit_dir, llvm_dir, tmp_path):
    """jobs=1: the second of eight sources fails, so the six after it are never compiled (no new work after a
    failure); the one before it is kept."""
    from ff7nx.compile import CompileError
    kit = open_kit(kit_dir, str(tmp_path / "work"))
    tc = find_toolchain({}, llvm_dir)
    g, obj = gen_dir(tmp_path, 8), tmp_path / "obj"
    write(str(g / "recomp_0001.c"), b"#error refused\n")
    with pytest.raises(CompileError) as e:
        compile_guest(kit, tc, str(g), str(obj), 1, False)
    assert "recomp_0001.c failed" in str(e.value) and "1 objects were compiled before it stopped" in str(e.value)
    compiled = [json.loads(line)[-3] for line in open(os.path.join(llvm_dir, "fakecc.log"))
                if json.loads(line)[0] == "clang" and "-c" in json.loads(line)]
    assert [os.path.basename(c) for c in compiled] == ["recomp_0000.c", "recomp_0001.c"], compiled
    assert sorted(os.listdir(obj)) == ["recomp_0000.o"]


def _ended(pid, seconds=5):
    """Whether the process pid has ended (waiting up to seconds for it). Windows: OpenProcess and a wait on it (no
    os.kill(pid, 0) there: that would end it); POSIX: signal 0 (the builder reaped its own children)."""
    if os.name == "nt":
        import ctypes
        k32 = ctypes.WinDLL("kernel32", use_last_error=True)
        k32.OpenProcess.restype = ctypes.c_void_p
        k32.WaitForSingleObject.argtypes = (ctypes.c_void_p, ctypes.c_uint32)
        k32.CloseHandle.argtypes = (ctypes.c_void_p,)
        h = k32.OpenProcess(0x00100000 | 0x1000, False, pid)   # SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION
        if not h:
            return True   # no such process
        try:
            return k32.WaitForSingleObject(h, seconds * 1000) == 0   # WAIT_OBJECT_0: it ended
        finally:
            k32.CloseHandle(h)
    deadline = time.monotonic() + seconds
    while True:
        try:
            os.kill(pid, 0)
        except ProcessLookupError:
            return True
        if time.monotonic() > deadline:
            return False
        time.sleep(0.1)


def test_ctrl_c_stops_the_compile_pool(kit_dir, llvm_dir, tmp_path):
    """Ctrl-C mid-compile (the KeyboardInterrupt the main thread gets while it waits; here from its progress line):
    it propagates at once, no queued source starts, the compile still running is stopped rather than waited for, with
    whatever it started (B13: on Windows the fake clang is pip's launcher, and the sleeping Python whose pid fakecc
    writes is its child, so this checks taskkill /T there; elsewhere that pid is the fake clang itself), and no x.o.tmp
    is left. jobs=2: the sources after recomp_0000.c sleep (fakecc's #sleep) while it finishes and logs; the Ctrl-C comes
    once the sleeping one has written its pid."""
    kit = open_kit(kit_dir, str(tmp_path / "work"))
    tc = find_toolchain({}, llvm_dir)
    g, obj = gen_dir(tmp_path, 10), tmp_path / "obj"
    # every source after recomp_0000.c sleeps: both workers are held while the Ctrl-C waits for a pid (Windows starts
    # the launcher's Python slowly), so queued sources are still queued when it comes
    for i in range(1, 10):
        write(str(g / f"recomp_{i:04d}.c"), b"#sleep\nint f%d;\n" % i)
    sleeping = os.path.join(llvm_dir, "fakecc.log.sleeping")

    def pids():
        try:
            with open(sleeping) as f:
                return [int(x) for x in f.read().split()]
        except (OSError, ValueError):   # not written yet, or mid-write
            return []

    def log(msg):
        deadline = time.monotonic() + 10
        while not pids() and time.monotonic() < deadline:
            time.sleep(0.05)
        raise KeyboardInterrupt

    t0 = time.monotonic()
    with pytest.raises(KeyboardInterrupt):
        compile_guest(kit, tc, str(g), str(obj), 2, False, log=log)
    took = time.monotonic() - t0
    started = [c for c in fakecc_calls(llvm_dir, "clang") if "-c" in c]
    assert len(started) < 10, f"{len(started)} compiles started: the queued ones ran after the Ctrl-C"
    assert not [n for n in os.listdir(obj) if n.endswith(".tmp")]
    assert took < SLEEP_SECONDS / 2, f"{took:.0f}s: the running compile was waited for"
    running = pids()
    assert running, "the sleeping compile never wrote its pid: nothing was checked"
    assert all(_ended(pid) for pid in running), f"the sleeping compiler {running} is still running after the Ctrl-C"


def test_kill_tree_on_windows_runs_taskkill(monkeypatch):
    """B13: on Windows a stopped compiler is ended with its process tree (taskkill /F /T, by its pid), then killed
    itself; a taskkill that cannot run is no error. Elsewhere it is killed alone (the terminal's Ctrl-C reaches its
    process group)."""
    import subprocess

    from ff7nx import compile as cmod

    class P:
        pid, killed, ended = 4242, 0, False

        def poll(self):
            return 1 if self.ended else None

        def kill(self):
            self.killed += 1

    calls = []
    monkeypatch.setattr(cmod.subprocess, "run", lambda cmd, **kw: calls.append(cmd))
    monkeypatch.setenv("SystemRoot", r"C:\Windows")
    monkeypatch.setattr(cmod, "WINDOWS", True)
    p = P()
    cmod.kill_tree(p)
    assert len(calls) == 1 and calls[0][1:] == ["/F", "/T", "/PID", "4242"], calls
    assert calls[0][0].endswith("taskkill.exe") and p.killed == 1

    def missing(cmd, **kw):
        raise FileNotFoundError(2, "No such file")
    monkeypatch.setattr(cmod.subprocess, "run", missing)
    cmod.kill_tree(p)
    assert p.killed == 2
    monkeypatch.setattr(cmod.subprocess, "run", lambda *a, **k: (_ for _ in ()).throw(subprocess.TimeoutExpired("t", 1)))
    cmod.kill_tree(p)
    assert p.killed == 3
    p.ended = True   # already ended: no taskkill (nothing left to walk), the kill is a no-op
    monkeypatch.setattr(cmod.subprocess, "run", lambda *a, **k: pytest.fail("taskkill for an ended compiler"))
    cmod.kill_tree(p)
    p.ended = False

    monkeypatch.setattr(cmod, "WINDOWS", False)
    monkeypatch.setattr(cmod.subprocess, "run", lambda *a, **k: pytest.fail("taskkill outside Windows"))
    cmod.kill_tree(p)
    assert p.killed == 5


@pytest.mark.skipif(sys.platform == "win32", reason="a signal kill (SIGKILL) is POSIX's")
def test_ctrl_c_keeps_the_system_kill_hint(kit_dir, llvm_dir, tmp_path, monkeypatch):
    """B13: a compiler the system killed (macOS's Gatekeeper: SIGKILL) before a Ctrl-C keeps its hint: the stop logs
    that failure with the quarantine line, where the error it would have raised is lost to the Ctrl-C. The compile the
    builder itself killed at the stop (also SIGKILL) is not said to be the system's."""
    from concurrent.futures import as_completed

    from ff7nx import compile as cmod
    monkeypatch.setattr(sys, "platform", "darwin")   # toolchain.blocked's hint is macOS's
    kit = open_kit(kit_dir, str(tmp_path / "work"))
    tc = find_toolchain({}, llvm_dir)
    g, obj = gen_dir(tmp_path, 4), tmp_path / "obj"
    write(str(g / "recomp_0000.c"), b"#sigkill\nint f0;\n")
    write(str(g / "recomp_0001.c"), b"#sleep\nint f1;\n")

    def ctrl_c_after_the_first(fs):   # the killed compile ends first; Ctrl-C while the sleeping one runs
        it = as_completed(fs)
        yield next(it)
        raise KeyboardInterrupt

    monkeypatch.setattr(cmod, "as_completed", ctrl_c_after_the_first)
    logs = []
    t0 = time.monotonic()
    with pytest.raises(KeyboardInterrupt):
        compile_guest(kit, tc, str(g), str(obj), 2, False, log=logs.append)
    assert time.monotonic() - t0 < SLEEP_SECONDS / 2, "the sleeping compile was waited for"
    (line,) = [m for m in logs if m.startswith("compile: before the stop, ")]
    assert line.startswith("compile: before the stop, recomp_0000.c failed (signal 9)"), line
    assert "was killed by signal 9" in line and "xattr -dr com.apple.quarantine" in line, line
    assert "recomp_0001.c" not in "\n".join(logs)


def test_obj_dir_keyed_by_this_clang(kit_dir, tmp_path):
    """The object cache names this machine's clang (and -g): objects another LLVM made are not reused."""
    from conftest import make_fake_llvm
    from ff7nx.compile import obj_dir_for
    kit = open_kit(kit_dir, str(tmp_path / "work"))
    tc_a = find_toolchain({}, make_fake_llvm(tmp_path / "a", "23.1.5"))
    tc_b = find_toolchain({}, make_fake_llvm(tmp_path / "b", "23.1.6"))
    a = obj_dir_for(str(tmp_path / "work"), "k", kit, tc_a, False)
    b = obj_dir_for(str(tmp_path / "work"), "k", kit, tc_b, True)
    assert os.path.basename(a) == f"k-{kit.compileversion}-clang23.1.5-nog", a
    assert os.path.basename(b) == f"k-{kit.compileversion}-clang23.1.6-g", b


def test_comma_in_kit_path_refused(steam_install, tmp_path):
    from conftest import make_fake_kit
    from ff7nx.kitformat import KitError
    kit_dir = make_fake_kit(tmp_path, name="kit,1")
    work = tmp_path / "work"
    kit = open_kit(kit_dir, str(work))
    inst = check.check_install(str(steam_install))
    with pytest.raises(KitError, match=r"holds a ',' .*--manifests list cannot carry"):
        ensure_lift(kit, inst, str(work), [sys.executable], log=lambda m: None)
    assert not (work / "lift").exists()


def test_compile_and_link_need_no_devkitpro(kit_dir, llvm_dir, tmp_path):
    """Exit test Q-M4a-4 run 1 failed for want of $DEVKITPRO; LLVM needs no environment at all: the compile and the
    link run with this process's (the tests' has no $DEVKITPRO)."""
    from ff7nx.link import link_nro
    assert "DEVKITPRO" not in os.environ
    kit = open_kit(kit_dir, str(tmp_path / "work"))
    tc = find_toolchain({}, llvm_dir)
    rep = compile_guest(kit, tc, str(gen_dir(tmp_path)), str(tmp_path / "obj"), 2, False)
    assert rep.compiled == 3
    lr = link_nro(kit, tc, rep.objs, str(tmp_path / "link"))
    assert os.path.isfile(lr.nro)


def test_lift_without_symlink_privilege(kit_dir, steam_install, tmp_path, monkeypatch):
    def nosymlink(*a, **k):
        raise OSError(1314, "A required privilege is not held by the client")
    monkeypatch.setattr(os, "symlink", nosymlink)
    monkeypatch.setenv("FAKE_LIFT_LOG", str(tmp_path / "lift.log"))
    logs = []
    kit, inst, recomp = lift(kit_dir, steam_install, tmp_path / "work", logs)
    call = json.loads(open(tmp_path / "lift.log").readline())
    assert call["argv"][1].endswith(os.path.join(lift_key(inst.sha1, kit) + ".tmp", "ff7_en.exe"))
    assert "recomp_0000.c" in os.listdir(recomp)
    assert not os.path.exists(os.path.join(os.path.dirname(os.path.dirname(recomp)), "ff7_en.exe"))
    assert not os.path.exists(os.path.join(os.path.dirname(recomp), "ff7_en.exe"))
