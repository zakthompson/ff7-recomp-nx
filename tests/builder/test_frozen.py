"""builder/ff7nx/frozen.py and selftest.py: the builder as a frozen app (PyInstaller): the lift run by the app itself
(--run-script), the package's kit by default, --self-test, and player messages that name no repo path."""
import json
import os
import re
import sys

import pytest

import ff7nx_build
from conftest import NRO_DATA, ROOT, fake_ld, fake_python, make_fake_kit, make_fake_llvm, tool, write, zip_kit
from ff7nx import check, frozen, lift, stage, toolchain
from ff7nx.kit import open_kit
from ff7nx.kitformat import KitError
from ff7nx.toolchain import ToolchainError, find_toolchain


@pytest.fixture
def as_frozen(monkeypatch, tmp_path):
    """sys.frozen set, as PyInstaller's bootloader sets it; the app's folder <tmp>/pkg (sys.executable stays this
    Python: the fake LLVM's scripts run it)."""
    pkg = tmp_path / "pkg"
    pkg.mkdir()
    monkeypatch.setattr(sys, "frozen", True, raising=False)
    monkeypatch.setattr(frozen, "app_dir", lambda: str(pkg))
    return pkg


def test_lift_python_cmd_source_and_frozen(monkeypatch, tmp_path):
    monkeypatch.delattr(sys, "frozen", raising=False)
    assert not frozen.is_frozen()
    assert frozen.lift_python_cmd() == [sys.executable]
    assert frozen.app_dir() == ROOT
    exe = tmp_path / "pkg" / "ff7nx-builder"
    monkeypatch.setattr(sys, "frozen", True, raising=False)
    monkeypatch.setattr(sys, "executable", str(exe))
    assert frozen.is_frozen()
    assert frozen.lift_python_cmd() == [str(exe), "--run-script"]


@pytest.mark.parametrize("program", ["ff7-recomp-nx", "ff7nx-builder"])
@pytest.mark.parametrize("platform", ["darwin", "win32", "linux"])
def test_app_dir_of_both_programs(platform, program, tmp_path, monkeypatch):
    """The folder with llvm/ and kit/ is the same for the window and for the builder it starts. PyInstaller's
    sys._MEIPASS is Contents/Frameworks on macOS, else files/ for both (the builder's own folder). Gatekeeper may run a
    downloaded .app from a random folder: only the program's own path counts."""
    top = tmp_path / "AppTranslocation" / "5C1E" / "d"
    exe = program + (".exe" if platform == "win32" else "")
    if platform == "darwin":
        contents = top / "ff7-recomp-nx.app" / "Contents"
        path, inside, want = contents / "MacOS" / exe, contents / "Frameworks", contents / "Resources"
    else:
        want = inside = top / "ff7-recomp-nx-1.0.0" / "files"
        path = (inside if program == "ff7nx-builder" else inside.parent) / exe
    write(str(path))
    for d in (inside, want):
        d.mkdir(parents=True, exist_ok=True)
    monkeypatch.setattr(sys, "platform", platform)
    monkeypatch.setattr(sys, "frozen", True, raising=False)
    monkeypatch.setattr(sys, "executable", str(path))
    monkeypatch.setattr(sys, "_MEIPASS", str(inside), raising=False)
    assert frozen.app_dir() == toolchain.app_dir() == os.path.realpath(want)


@pytest.mark.parametrize("is_frozen", [False, True])
def test_icon(is_frozen, tmp_path, monkeypatch):
    if is_frozen:
        monkeypatch.setattr(sys, "frozen", True, raising=False)
        monkeypatch.setattr(sys, "_MEIPASS", str(tmp_path), raising=False)
        assert frozen.icon() == str(tmp_path / "icon" / "ff7-recomp-nx.png")
    else:
        monkeypatch.delattr(sys, "frozen", raising=False)
        with open(frozen.icon(), "rb") as f:
            assert f.read(8) == b"\x89PNG\r\n\x1a\n"


SCRIPT = r'''import json, os, sys
import helper_beside_the_script
with open(os.environ["RUN_SCRIPT_LOG"], "w") as f:
    json.dump({"argv": sys.argv, "name": __name__, "path": sys.path[:4], "helper": helper_beside_the_script.X,
               "bytecode": sys.dont_write_bytecode}, f)
code = os.environ.get("RUN_SCRIPT_EXIT")
if code == "raise":
    raise RuntimeError("the script failed")
if code == "text":
    sys.exit("a message")
if code is not None:
    sys.exit(int(code))
'''


@pytest.mark.parametrize("code,want", [(None, 0), ("7", 7), ("0", 0), ("raise", 1), ("text", 1)])
def test_run_script_sets_argv_and_exit_code(code, want, tmp_path, monkeypatch, capsys):
    tools = tmp_path / "kit" / "lift" / "tools"
    script = tools / "run_lift.py"
    write(str(script), SCRIPT.encode())
    write(str(tools / "helper_beside_the_script.py"), b"X = 'found'\n")
    pcrecomp = tmp_path / "kit" / "lift" / "pcrecomp"
    monkeypatch.setenv("PCRECOMP", str(pcrecomp))
    monkeypatch.setenv("RUN_SCRIPT_LOG", str(tmp_path / "log.json"))
    if code is None:
        monkeypatch.delenv("RUN_SCRIPT_EXIT", raising=False)
    else:
        monkeypatch.setenv("RUN_SCRIPT_EXIT", code)
    argv0, path0 = list(sys.argv), list(sys.path)
    assert ff7nx_build.main(["--run-script", str(script), "lift", "a b", "--chunk-bytes", "1"]) == want
    got = json.loads((tmp_path / "log.json").read_text())
    assert got["argv"] == [str(script), "lift", "a b", "--chunk-bytes", "1"]
    assert got["name"] == "__main__" and got["helper"] == "found" and got["bytecode"] is True
    # as `python SCRIPT` puts the script's folder first; PCRECOMP's tools/ next, as run_lift.py would
    assert got["path"][0] == str(tools)
    assert got["path"][1:4] == [str(pcrecomp / "tools" / s) for s in ("pe", "disasm", "lift")]
    assert sys.argv == argv0 and sys.path == path0   # restored: main() is called in-process by the tests
    err = capsys.readouterr().err
    if code == "raise":
        assert "RuntimeError: the script failed" in err
    if code == "text":
        assert "a message" in err
    assert "--run-script" not in capsys.readouterr().out


def test_run_script_hidden_from_help(capsys):
    assert ff7nx_build.main(["--help"]) == 0
    out = capsys.readouterr().out
    assert "--run-script" not in out and "--self-test" in out


def test_run_script_needs_a_script(capsys):
    assert ff7nx_build.main(["--run-script"]) == 64
    assert "--run-script SCRIPT" in capsys.readouterr().err


def test_default_kit_one(tmp_path):
    k = str(tmp_path / "kit" / "kit-switch2-v1.0.0.zip")
    write(k)
    write(str(tmp_path / "kit" / "README.txt"))
    write(str(tmp_path / "kit-switch2-v0.9.zip"))   # beside kit/, not in it
    assert frozen.default_kit(str(tmp_path), "switch2") == k


def test_default_kit_none(tmp_path):
    assert frozen.default_kit(str(tmp_path), "switch2") is None
    write(str(tmp_path / "kit" / "other.zip"))
    assert frozen.default_kit(str(tmp_path), "switch2") is None


def test_default_kit_per_console(tmp_path):
    """S1b Task 7: the package's kit/ holds both consoles' kits; each console finds its own. With only the other
    console's there, there is none, and the message names the console's kit-switch1-*.zip."""
    k1, k2 = (str(tmp_path / "kit" / f"kit-{c}-v0.2.0.zip") for c in ("switch1", "switch2"))
    write(k1)
    write(k2)
    assert frozen.default_kit(str(tmp_path), "switch1") == k1
    assert frozen.default_kit(str(tmp_path), "switch2") == k2
    os.unlink(k1)
    assert frozen.default_kit(str(tmp_path), "switch1") is None
    assert frozen.default_kit(str(tmp_path), "switch2") == k2
    msg = frozen.no_kit_message(str(tmp_path), "switch1")
    assert "kit-switch1-*.zip" in msg and "switch2" not in msg, msg
    with pytest.raises(KitError, match="unknown console"):
        frozen.default_kit(str(tmp_path), "switch3")


def test_default_kit_several_refused(tmp_path):
    for v in ("v1.0.0", "v1.0.1"):
        write(str(tmp_path / "kit" / f"kit-switch2-{v}.zip"))
    with pytest.raises(KitError) as e:
        frozen.default_kit(str(tmp_path), "switch2")
    msg = str(e.value)
    assert "kit-switch2-v1.0.0.zip" in msg and "kit-switch2-v1.0.1.zip" in msg and "--kit" in msg, msg


@pytest.fixture
def install(steam_install):
    write(str(steam_install / "ff7" / "workingdir" / "ff7input.cfg"), b"cfg")
    return steam_install


def test_build_uses_the_packages_kit(install, tmp_path, monkeypatch, capsys):
    app = tmp_path / "app"
    zk = zip_kit(make_fake_kit(tmp_path), str(app / "kit" / "kit-switch2-v0.0.0-test.zip"))
    llvm = make_fake_llvm(app)
    monkeypatch.setattr(frozen, "app_dir", lambda: str(app))
    assert ff7nx_build.main(["--ff7", str(install), "--out", str(tmp_path / "out")], env={}) == 0
    out = capsys.readouterr().out
    assert f"[builder] kit: --kit not given: the package's {zk}" in out
    assert f"from {llvm}" in out


def test_build_with_two_package_kits_refused(install, tmp_path, monkeypatch, capsys):
    app = tmp_path / "app"
    for v in ("a", "b"):
        write(str(app / "kit" / f"kit-switch2-{v}.zip"))
    monkeypatch.setattr(frozen, "app_dir", lambda: str(app))
    assert ff7nx_build.main(["--ff7", str(install), "--out", str(tmp_path / "out")], env={}) == 3
    err = capsys.readouterr().err
    assert "[builder] kit: refused: " in err and "kit-switch2-a.zip" in err and "kit-switch2-b.zip" in err


def self_test_app(tmp_path, monkeypatch):
    app = tmp_path / "app"
    zip_kit(make_fake_kit(tmp_path), str(app / "kit" / "kit-switch2-v0.0.0-test.zip"))
    make_fake_llvm(app)
    monkeypatch.setattr(frozen, "app_dir", lambda: str(app))
    return app


CHECKS = ["import capstone, pefile", "clang compiles", "ld.lld -r", "write_nro", "the kit opens",
          "the lift's Python runs a script"]


def checks(out):
    return [line for line in out.splitlines() if line.startswith("[builder] self-test: ") and "/6 " in line]


def test_self_test_reports_each_check(tmp_path, monkeypatch, capsys):
    app = self_test_app(tmp_path, monkeypatch)
    assert ff7nx_build.main(["--self-test"], env={}) == 0
    out = capsys.readouterr().out
    got = checks(out)
    assert len(got) == 6, out
    for i, (line, what) in enumerate(zip(got, CHECKS), 1):
        assert line.startswith(f"[builder] self-test: {i}/6 {what}") and ": PASS" in line, line
    assert "[builder] self-test: all 6 checks passed" in out
    calls = [json.loads(x) for x in open(app / "llvm" / "fakecc.log")]
    cc = next(c for c in calls if c[0] == "clang" and "-c" in c)
    assert "--target=aarch64-none-elf" in cc and "-g" not in cc   # the kit's compile.args, as the build uses them
    assert any(os.path.normpath(a).endswith(os.path.join("include", "portable_guest.h")) for a in cc)   # mixed \ / on Windows
    ld = next(c for c in calls if c[0] == "ld.lld" and c[1:] != ["--version"])
    assert ld[1] == "-r"
    # one check failing fails only itself, and the exit
    fake_ld(app / "llvm" / "bin" / "ld.lld", 1, "ld.lld: error: broken")   # answers --version, fails the -r
    assert ff7nx_build.main(["--self-test"], env={}) == 1
    out = capsys.readouterr().out
    got = checks(out)
    assert [("FAIL" in g) for g in got] == [False, False, True, False, False, False], got
    assert "[builder] self-test: 1 of 6 checks failed" in out



# ---- check 6: the lift's Python (the frozen app's --run-script) runs a script ----

def test_self_test_lift_python_through_run_script(tmp_path, monkeypatch, capsys):
    """The frozen lift's command form, [exe, --run-script], here the source builder's: the script imports capstone
    and pefile from a folder with a non-ASCII name and prints a non-ASCII line and its path, read back whole."""
    self_test_app(tmp_path, monkeypatch)
    monkeypatch.setattr(frozen, "lift_python_cmd",
                        lambda: [sys.executable, os.path.join(ROOT, "builder", "ff7nx_build.py"), "--run-script"])
    assert ff7nx_build.main(["--self-test"], env={}) == 0
    got = checks(capsys.readouterr().out)
    assert got[5].startswith("[builder] self-test: 6/6 the lift's Python runs a script"), got[5]
    assert ": PASS (" in got[5] and "ff7nx_build.py --run-script: capstone " in got[5], got[5]


@pytest.mark.parametrize("child, why", [
    ("import sys; print('ModuleNotFoundError: capstone'); sys.exit(3)",
     ["on the script failed (exit 3)", "ModuleNotFoundError: capstone"]),
    ("print('ff7nx self-test ?? ?? ?')", ["the script printed ", "(not UTF-8?)"]),
    # B12: stderr is not read for the lines, but shown when the check fails
    ("import sys; print('ff7nx self-test ?? ?? ?'); print('UnicodeEncodeError: cp1252', file=sys.stderr)",
     ["the script printed ", "(not UTF-8?); its last 1 lines on stderr:", "  | UnicodeEncodeError: cp1252"]),
    ("import sys; print('started'); sys.exit('ModuleNotFoundError: No module named pefile')",
     ["on the script failed (exit 1); its last 2 lines:", "  | started", "  | ModuleNotFoundError: No module named pefile"]),
])
def test_self_test_lift_python_fails_alone(child, why, tmp_path, monkeypatch, capsys):
    """A lift Python that cannot import the packages, or prints the line damaged: check 6 FAILs and says why; the
    other five still PASS; exit 1."""
    self_test_app(tmp_path, monkeypatch)
    monkeypatch.setattr(frozen, "lift_python_cmd", lambda: [sys.executable, "-c", child])
    assert ff7nx_build.main(["--self-test"], env={}) == 1
    out = capsys.readouterr().out
    got = checks(out)
    assert [("FAIL" in g) for g in got] == [False] * 5 + [True], got
    assert all(w in out for w in why), out
    assert "[builder] self-test: 1 of 6 checks failed" in out


def test_self_test_lift_python_warning_on_stderr_passes(tmp_path, monkeypatch, capsys):
    """B12: a warning the lift's Python prints while importing (a DeprecationWarning, on stderr, before the script's
    lines) is not the script's output: check 6 reads stdout alone and PASSes."""
    self_test_app(tmp_path, monkeypatch)
    child = ("import sys; print('selftest_lift.py:3: DeprecationWarning: an old module', file=sys.stderr, flush=True); "
             "print(sys.argv[2]); print('path ' + sys.argv[1]); print('capstone 5, pefile 2023')")
    monkeypatch.setattr(frozen, "lift_python_cmd", lambda: [sys.executable, "-c", child])
    assert ff7nx_build.main(["--self-test"], env={}) == 0
    out = capsys.readouterr().out
    got = checks(out)
    assert ": PASS (" in got[5] and got[5].endswith(": capstone 5, pefile 2023)"), got[5]
    assert "[builder] self-test: all 6 checks passed" in out


@pytest.mark.parametrize("is_frozen", [False, True])
def test_self_test_lift_python_utf8_mode(is_frozen, tmp_path, monkeypatch):
    """A source run's child gets PYTHONUTF8=1 (to match the app); the frozen app's child gets no PYTHONUTF8, so only
    the EXE's UTF-8 mode is checked. Neither gets the caller's PYTHONIOENCODING. Bytecode is off, as in the lift."""
    import subprocess

    from ff7nx import selftest
    monkeypatch.setenv("PYTHONUTF8", "0")
    monkeypatch.setenv("PYTHONIOENCODING", "latin-1")
    if is_frozen:
        monkeypatch.setattr(sys, "frozen", True, raising=False)
    else:
        monkeypatch.delattr(sys, "frozen", raising=False)
    monkeypatch.setattr(frozen, "lift_python_cmd", lambda: ["app", "--run-script"])
    seen = {}

    def fake_run(cmd, env, **kw):
        seen.update(cmd=cmd, env=env)
        out = f"{cmd[-1]}\r\npath {cmd[-2]}\r\ncapstone 5, pefile 2023\r\n".encode("utf-8")
        return subprocess.CompletedProcess(cmd, 0, out)

    monkeypatch.setattr(selftest.subprocess, "run", fake_run)
    assert selftest._lift_python(str(tmp_path)) == "app --run-script: capstone 5, pefile 2023"
    assert seen["cmd"][:2] == ["app", "--run-script"] and seen["cmd"][-1] == selftest.LIFT_TEXT
    assert os.path.dirname(seen["cmd"][-2]) == os.path.join(str(tmp_path), selftest.LIFT_DIR)
    env = seen["env"]
    assert env["PYTHONDONTWRITEBYTECODE"] == "1"
    assert "PYTHONIOENCODING" not in env
    assert env.get("PYTHONUTF8") == (None if is_frozen else "1")

def test_build_uses_the_consoles_package_kit(install, tmp_path, monkeypatch, capsys):
    """A package holding both kits: --console switch1 builds with kit-switch1-*.zip, no --console with Switch 2's."""
    app = tmp_path / "app"
    z1 = zip_kit(make_fake_kit(tmp_path, name="k1", console="switch1"), str(app / "kit" / "kit-switch1-v0.0.0-test.zip"))
    z2 = zip_kit(make_fake_kit(tmp_path, name="k2", console="switch2"), str(app / "kit" / "kit-switch2-v0.0.0-test.zip"))
    make_fake_llvm(app)
    monkeypatch.setattr(frozen, "app_dir", lambda: str(app))
    argv = ["--ff7", str(install), "--out", str(tmp_path / "out")]
    assert ff7nx_build.main(argv + ["--console", "switch1"], env={}) == 0
    out = capsys.readouterr().out
    assert f"[builder] kit: --kit not given: the package's {z1}" in out and "for the Switch 1 (" in out
    assert ff7nx_build.main(argv, env={}) == 0
    out = capsys.readouterr().out
    assert f"[builder] kit: --kit not given: the package's {z2}" in out and "for the Switch 2 (" in out
    # the kits share a VERSION and one --work: the switch re-unpacks, and says so
    assert "holds another kit of version v0.0.0-test" in out


def test_self_test_picks_the_console_kit(tmp_path, monkeypatch, capsys):
    """P10 (Task 8's release.yml runs --self-test --console switch1 and --console switch2): with both kits in the
    package's kit/, each finds its console's kit, and check 5 names the console. A --kit of the other console FAILs
    check 5 with the build's refusal."""
    app = tmp_path / "app"
    z1 = zip_kit(make_fake_kit(tmp_path, name="k1", console="switch1"), str(app / "kit" / "kit-switch1-v0.0.0-test.zip"))
    z2 = zip_kit(make_fake_kit(tmp_path, name="k2", console="switch2"), str(app / "kit" / "kit-switch2-v0.0.0-test.zip"))
    make_fake_llvm(app)
    monkeypatch.setattr(frozen, "app_dir", lambda: str(app))
    for argv, title, zk in ((["--console", "switch1"], "Switch 1", z1), (["--console", "switch2"], "Switch 2", z2),
                            ([], "Switch 2", z2)):
        assert ff7nx_build.main(["--self-test"] + argv, env={}) == 0, argv
        out = capsys.readouterr().out
        kit_line = checks(out)[4]
        assert kit_line == (f"[builder] self-test: 5/6 the kit opens and its manifest checks: PASS (version v0.0.0-test, "
                            f"the {title} kit, {zk})"), kit_line
    assert ff7nx_build.main(["--self-test", "--kit", z2, "--console", "switch1"], env={}) == 1
    kit_line = checks(capsys.readouterr().out)[4]
    assert kit_line == ("[builder] self-test: 5/6 the kit opens and its manifest checks: FAIL: this kit is for the "
                        "Switch 2 (kit-switch2-v0.0.0-test.zip), but the build is for the Switch 1: use "
                        "kit-switch1-<VERSION>.zip, or --console switch2"), kit_line


def test_self_test_without_kit_or_llvm(tmp_path, monkeypatch, capsys):
    monkeypatch.setattr(frozen, "app_dir", lambda: str(tmp_path / "empty"))
    assert ff7nx_build.main(["--self-test"], env={}) == 1
    got = checks(capsys.readouterr().out)
    assert all("PASS" in got[i] for i in (0, 3, 5)), got   # the packages, write_nro and the lift's Python need neither
    assert all("FAIL" in got[i] for i in (1, 2, 4)), got


def test_self_test_names_kit_and_llvm(tmp_path, monkeypatch, capsys):
    monkeypatch.setattr(frozen, "app_dir", lambda: str(tmp_path / "empty"))
    kit = make_fake_kit(tmp_path)
    llvm = make_fake_llvm(tmp_path)
    assert ff7nx_build.main(["--self-test", "--kit", kit, "--llvm", llvm], env={}) == 0


def test_self_test_data_ships(monkeypatch, tmp_path):
    monkeypatch.delattr(sys, "frozen", raising=False)
    assert frozen.selftest_data() == NRO_DATA
    monkeypatch.setattr(sys, "frozen", True, raising=False)
    monkeypatch.setattr(sys, "_MEIPASS", str(tmp_path), raising=False)
    assert frozen.selftest_data() == os.path.join(str(tmp_path), "ff7nx", "selftest")
    for n in frozen.SELFTEST_FILES:
        assert os.path.isfile(os.path.join(NRO_DATA, n)), n


# ---- the lift, frozen: the app runs the kit's scripts itself; no dependency probe ----

def test_lift_through_run_script(kit_dir, steam_install, tmp_path, monkeypatch):
    """The frozen lift's command, [exe, --run-script], here the source builder's: the kit's three scripts run and
    the lift is whole."""
    monkeypatch.setenv("FAKE_LIFT_LOG", str(tmp_path / "lift.log"))
    kit = open_kit(kit_dir, str(tmp_path / "work"))
    inst = check.check_install(str(steam_install))
    cmd = [sys.executable, os.path.join(ROOT, "builder", "ff7nx_build.py"), "--run-script"]
    recomp = lift.ensure_lift(kit, inst, str(tmp_path / "work"), cmd, log=lambda m: None)
    assert "recomp_0000.c" in os.listdir(recomp) and "recomp_retn.c" in os.listdir(recomp)
    assert "recomp_extents.c" in os.listdir(recomp)
    call = json.loads(open(tmp_path / "lift.log").readline())
    assert call["PCRECOMP"] == os.path.join(kit_dir, "lift", "pcrecomp")
    assert not any("__pycache__" in dn for dn, _, _ in os.walk(kit_dir))


def test_frozen_lift_skips_the_dependency_probe(kit_dir, steam_install, tmp_path, monkeypatch):
    bare = fake_python(tmp_path / "bare-python")   # no capstone, no pefile: the probe would refuse it
    kit = open_kit(kit_dir, str(tmp_path / "work"))
    inst = check.check_install(str(steam_install))
    monkeypatch.setattr(lift, "missing_deps", lambda cmd: pytest.fail("probed while frozen"))
    monkeypatch.setattr(sys, "frozen", True, raising=False)
    recomp = lift.ensure_lift(kit, inst, str(tmp_path / "work"), [str(bare)], log=lambda m: None)
    assert "recomp_0000.c" in os.listdir(recomp)


def test_failed_script_named(kit_dir, steam_install, tmp_path):
    kit = open_kit(make_fake_kit(tmp_path, name="bad", lift_error=False,
                                 extra={"lift/tools/gen_extents.py": b"import sys\nsys.exit(3)\n"}),
                   str(tmp_path / "work"))
    inst = check.check_install(str(steam_install))
    cmd = [sys.executable, os.path.join(ROOT, "builder", "ff7nx_build.py"), "--run-script"]
    with pytest.raises(lift.LiftError, match=r"^gen_extents\.py failed \(exit 3\)"):
        lift.ensure_lift(kit, inst, str(tmp_path / "work"), cmd, log=lambda m: None)


def test_frozen_lift_steps_in_player_words(kit_dir, steam_install, tmp_path, monkeypatch):
    """Frozen, the lift's lines and errors name its steps in words, not its scripts (run_lift.py and the others); a
    source run keeps the script names (test_failed_script_named)."""
    bad = make_fake_kit(tmp_path, name="bad", lift_error=False,
                        extra={"lift/tools/gen_extents.py": b"import sys\nsys.exit(3)\n"})
    monkeypatch.setattr(sys, "frozen", True, raising=False)
    cmd = [sys.executable, os.path.join(ROOT, "builder", "ff7nx_build.py"), "--run-script"]
    inst = check.check_install(str(steam_install))
    logs = []
    with pytest.raises(lift.LiftError) as e:
        lift.ensure_lift(open_kit(bad, str(tmp_path / "work")), inst, str(tmp_path / "work"), cmd, log=logs.append)
    steps = [m for m in logs if not m.startswith("lift: | ")]
    assert [m.split(":")[1].strip() for m in steps if m.startswith("lift: step ")] == \
        ["step 1 of 3", "step 2 of 3", "step 3 of 3"], steps
    assert str(e.value).startswith("the lift's step 3 of 3 (")
    for m in steps + [str(e.value)]:
        assert ".py" not in m and "callee-pop" not in m and "manifests" not in m, m


# ---- player messages, frozen: no repo path (a player has no repo) ----

REPO_HINTS = ("tools/", "fetch_llvm", ".py", "bash ", "pip install")


def no_repo_hint(msg):
    return not any(h in msg for h in REPO_HINTS)


def test_frozen_toolchain_messages(as_frozen, tmp_path):
    pkg = as_frozen
    with pytest.raises(ToolchainError) as e:   # no llvm/ in the package
        find_toolchain({}, None)
    assert "unzip the whole package again" in str(e.value) and no_repo_hint(str(e.value)), e.value
    llvm = make_fake_llvm(pkg)                 # the package's llvm/ without ld.lld
    os.remove(tool(llvm, "ld.lld"))
    with pytest.raises(ToolchainError) as e:
        find_toolchain({}, None)
    assert "llvm/ folder is missing or incomplete" in str(e.value) and no_repo_hint(str(e.value)), e.value
    llvm = make_fake_llvm(pkg)                 # ... without clang's headers
    os.remove(os.path.join(llvm, "lib", "clang", "23", "include", "stddef.h"))
    with pytest.raises(ToolchainError) as e:
        find_toolchain({}, None)
    assert "unzip the whole package again" in str(e.value) and no_repo_hint(str(e.value)), e.value
    with pytest.raises(ToolchainError) as e:   # a named folder: the player's own choice
        find_toolchain({}, str(tmp_path / "nope"))
    assert "--llvm" in str(e.value) and no_repo_hint(str(e.value)), e.value


def test_source_toolchain_messages_keep_fetch_llvm(tmp_path, monkeypatch):
    monkeypatch.delattr(sys, "frozen", raising=False)
    monkeypatch.setattr(toolchain, "app_dir", lambda: str(tmp_path / "app"))
    with pytest.raises(ToolchainError, match="tools/nx/fetch_llvm.py"):
        find_toolchain({}, None)
    llvm = make_fake_llvm(tmp_path)
    os.remove(tool(llvm, "ld.lld"))
    with pytest.raises(ToolchainError, match="tools/nx/fetch_llvm.py"):
        find_toolchain({}, llvm)
    llvm = make_fake_llvm(tmp_path, name="llvm2")
    os.remove(os.path.join(llvm, "lib", "clang", "23", "include", "stddef.h"))
    with pytest.raises(ToolchainError, match="tools/nx/fetch_llvm.py"):
        find_toolchain({}, llvm)


def test_frozen_stage_messages(as_frozen, steam_install, tmp_path):
    write(str(steam_install / "ff7" / "workingdir" / "ff7input.cfg"), b"cfg")
    inst = check.check_install(str(steam_install))
    nro = tmp_path / "x.nro"
    sd = tmp_path / "kitsd"
    cases = [  # (nro, shaders, misc): each missing in turn
        (str(tmp_path / "none.nro"), str(sd / "shaders"), str(sd)),
        (str(nro), str(sd / "shaders"), str(sd)),
        (str(nro), str(sd / "shaders"), str(sd)),
    ]
    write(str(nro), b"nro")
    msgs = []
    for i, (n, sh, misc) in enumerate(cases):
        if i == 2:
            write(str(sd / "shaders" / "FFNx.flat.vk.frag"), b"FSH")
        with pytest.raises(stage.StageError) as e:
            stage.stage_sd(stage.StageSources(install=inst, nro=n, shaders=sh, misc=misc), str(tmp_path / "out"))
        msgs.append(str(e.value))
    assert all(no_repo_hint(m) for m in msgs), msgs
    assert "download it again" in msgs[1] and "download it again" in msgs[2], msgs


def test_frozen_push_only_hint_names_the_app(as_frozen, tmp_path, capsys):
    (tmp_path / "out").mkdir()
    assert ff7nx_build.main(["--push-only", "--out", str(tmp_path / "out"), "--ftp", "h:1"], env={}) == 1
    err = capsys.readouterr().err
    assert "ff7nx-builder --ff7 DIR --out that folder" in err and no_repo_hint(err), err


# ---- fix round 1: a self-test that always reports, UTF-8 mode, freeze_support, the package's missing kit ----

def test_self_test_survives_an_unexpected_error(tmp_path, monkeypatch, capsys):
    """capstone imports but Cs() raises its own error (not an ImportError): check 1 FAILs, the other five still
    report, and the exit is 1."""
    capstone = pytest.importorskip("capstone")

    class CsError(Exception):
        pass

    def boom(*a, **k):
        raise CsError("ERROR: Unsupported architecture (CS_ERR_ARCH)")

    self_test_app(tmp_path, monkeypatch)
    monkeypatch.setattr(capstone, "Cs", boom)
    assert ff7nx_build.main(["--self-test"], env={}) == 1
    out = capsys.readouterr().out
    got = checks(out)
    assert len(got) == 6, out
    assert "1/6 import capstone, pefile: FAIL: CsError: ERROR: Unsupported architecture" in got[0], got[0]
    assert all(": PASS" in g for g in got[1:]), got
    assert "[builder] self-test: 1 of 6 checks failed" in out


def test_self_test_survives_a_cleanup_error(tmp_path, monkeypatch, capsys):
    """Windows: Defender holds selftest.o while the temporary folder is removed (PermissionError, WinError 32). The
    six lines and the summary are printed all the same; the leftover folder is named; a check failing (here: no
    LLVM) still gives exit 1, and a cleanup error alone does not fail the checks."""
    monkeypatch.setattr("tempfile.tempdir", str(tmp_path / "temp"))
    (tmp_path / "temp").mkdir()
    real_unlink = os.unlink

    def held(path, *a, **k):
        if os.path.basename(str(path)) == "selftest.o":
            raise PermissionError(13, "The process cannot access the file because it is being used by another "
                                      "process")
        return real_unlink(path, *a, **k)

    app = self_test_app(tmp_path, monkeypatch)
    monkeypatch.setattr(os, "unlink", held)
    assert ff7nx_build.main(["--self-test"], env={}) == 0
    out = capsys.readouterr().out
    assert len(checks(out)) == 6 and all(": PASS" in g for g in checks(out)), out
    assert "[builder] self-test: all 6 checks passed" in out
    assert "could not be removed" in out and str(tmp_path / "temp") in out, out
    fake_ld(app / "llvm" / "bin" / "ld.lld", 1)   # and with a failing check too (the -r): exit 1, six lines
    assert ff7nx_build.main(["--self-test"], env={}) == 1
    out = capsys.readouterr().out
    assert len(checks(out)) == 6 and "could not be removed" in out, out


def test_self_test_lines_printed_as_checks_finish(tmp_path, monkeypatch):
    """Each line is logged as soon as its check is done: a check that never returns (here: write_nro raising
    KeyboardInterrupt, which the self-test must not swallow) leaves the earlier lines printed."""
    from ff7nx import selftest
    self_test_app(tmp_path, monkeypatch)
    lines = []

    def stop(*a, **k):
        raise KeyboardInterrupt

    monkeypatch.setattr(selftest, "write_nro", stop)
    with pytest.raises(KeyboardInterrupt):
        selftest.run({}, log=lines.append)
    assert [x.split(":")[1].strip()[:3] for x in lines] == ["1/6", "2/6", "3/6"], lines


def _spec_call(name):
    import ast
    with open(os.path.join(ROOT, "builder", "ff7nx-builder.spec"), encoding="utf-8") as f:
        tree = ast.parse(f.read())
    return next(n for n in ast.walk(tree) if isinstance(n, ast.Call) and getattr(n.func, "id", None) == name), tree


def test_spec_runs_the_app_in_utf8_mode():
    """The frozen interpreter ignores PYTHONUTF8: the spec sets UTF-8 mode as a run-time option of the EXE."""
    import ast
    exe, tree = _spec_call("EXE")
    assert ast.unparse(exe.args[2]) == "OPTIONS"   # both programs'
    options = next(ast.literal_eval(n.value) for n in ast.walk(tree) if isinstance(n, ast.Assign)
                   and getattr(n.targets[0], "id", None) == "OPTIONS")
    assert ("X utf8=1", None, "OPTION") in options, options   # the bootloader reads -X utf8[=1], not utf8_mode


def test_spec_skips_gpl_and_gui_modules():
    import ast
    _, tree = _spec_call("EXE")
    skip = next(n.value for n in ast.walk(tree) if isinstance(n, ast.Assign)
                and getattr(n.targets[0], "id", None) == "STDLIB_SKIP")
    names = ast.literal_eval(skip)
    assert {"_tkinter", "tkinter", "readline", "curses", "_curses", "_curses_panel"} <= names, names
    analysis, _ = _spec_call("Analysis")
    excludes = next(k.value for k in analysis.keywords if k.arg == "excludes")
    assert "STDLIB_SKIP" in ast.unparse(excludes) and "readline" not in ast.unparse(excludes)


def test_spec_info_plist():
    """What macOS reads of the app. PyInstaller makes it an app without a window or a place in the Dock when one of its
    programs is a console program, unless told otherwise."""
    import ast
    bundle, _ = _spec_call("BUNDLE")
    kw = {k.arg: k.value for k in bundle.keywords}
    assert ast.literal_eval(kw["bundle_identifier"]) == "io.github.zakthompson.ff7-recomp-nx"
    plist = {ast.literal_eval(k): v for k, v in zip(kw["info_plist"].keys, kw["info_plist"].values)}
    assert {k: ast.literal_eval(v) for k, v in plist.items() if isinstance(v, ast.Constant)} == {
        "LSBackgroundOnly": False, "LSMinimumSystemVersion": "14.0", "NSHighResolutionCapable": True,
        "NSRemovableVolumesUsageDescription": "To copy the game to your SD card.",
        "NSLocalNetworkUsageDescription": "To send the game to your console over Wi-Fi."}


def test_the_releases_qt_is_the_tested_one():
    """tools/nx/gui_venv.sh's versions, which the window's tests run with, are the packages'."""
    def pins(*path):
        with open(os.path.join(ROOT, *path), encoding="utf-8") as f:
            return dict(re.findall(r"([\w-]+)==([\d.]+)", f.read()))

    tested, released = pins("tools", "nx", "gui_venv.sh"), pins("tools", "release", "requirements-release.in")
    names = {"PySide6-Essentials", "shiboken6", "certifi", "capstone", "pefile"}
    assert names <= set(released) and {n: tested[n] for n in names} == {n: released[n] for n in names}


def test_main_block_calls_freeze_support_first():
    """A kit lifter's multiprocessing (spawn) child is the app itself: freeze_support must run before argparse."""
    import ast
    with open(os.path.join(ROOT, "builder", "ff7nx_build.py"), encoding="utf-8") as f:
        tree = ast.parse(f.read())
    main_if = next(n for n in tree.body if isinstance(n, ast.If) and "__main__" in ast.unparse(n.test))
    assert ast.unparse(main_if.body[0]) == "multiprocessing.freeze_support()", ast.unparse(main_if)


@pytest.mark.parametrize("kitdir", ["missing", "empty"])
def test_frozen_package_without_kit(kitdir, as_frozen, install, tmp_path, capsys):
    if kitdir == "empty":
        (as_frozen / "kit").mkdir()
    assert ff7nx_build.main(["--ff7", str(install), "--out", str(tmp_path / "out")], env={}) == 3
    err = capsys.readouterr().err
    assert "the following arguments are required" not in err
    assert (f"[builder] kit: refused: the package's kit/ folder ({as_frozen / 'kit'}) holds no kit-switch2-*.zip: "
            "unzip the whole package again, or give --kit") in err, err


def test_source_run_without_kit_still_a_usage_error(install, tmp_path, monkeypatch, capsys):
    monkeypatch.delattr(sys, "frozen", raising=False)
    monkeypatch.setattr(frozen, "app_dir", lambda: str(tmp_path / "app"))
    assert ff7nx_build.main(["--ff7", str(install), "--out", str(tmp_path / "out")], env={}) == 64
    assert "the following arguments are required: --kit" in capsys.readouterr().err
