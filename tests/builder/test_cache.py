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


def test_ctrl_c_stops_the_compile_pool(kit_dir, llvm_dir, tmp_path):
    """Ctrl-C mid-compile (the KeyboardInterrupt the main thread gets while it waits; here from its progress line):
    it propagates at once, no queued source starts, the compile still running is stopped rather than waited for, and no
    x.o.tmp is left. jobs=2: recomp_0001.c sleeps (fakecc's #sleep) while recomp_0000.c finishes and logs."""
    kit = open_kit(kit_dir, str(tmp_path / "work"))
    tc = find_toolchain({}, llvm_dir)
    g, obj = gen_dir(tmp_path, 10), tmp_path / "obj"
    write(str(g / "recomp_0001.c"), b"#sleep\nint f1;\n")

    def log(msg):
        raise KeyboardInterrupt

    t0 = time.monotonic()
    with pytest.raises(KeyboardInterrupt):
        compile_guest(kit, tc, str(g), str(obj), 2, False, log=log)
    took = time.monotonic() - t0
    started = [c for c in fakecc_calls(llvm_dir, "clang") if "-c" in c]
    assert len(started) < 10, f"{len(started)} compiles started: the queued ones ran after the Ctrl-C"
    assert not [n for n in os.listdir(obj) if n.endswith(".tmp")]
    assert took < SLEEP_SECONDS / 2, f"{took:.0f}s: the running compile was waited for"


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
