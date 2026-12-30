"""tools/nx_check.sh: which build its steps run on, what it says about skipped ones, and what it exits with.

The script runs in a made-up tree: every tools/ and tests/ script it names is a stand-in that writes its name to a list
(and fails when told to), so nothing is built and no game is run. The stand-in of the headless FFNx build writes the
native tests' programs, as the real one links them: the ones there before say "old", so a run shows which it tested.
"""
import os
import re
import shutil
import stat
import subprocess
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
SCRIPT = ROOT / "tools" / "nx_check.sh"
NATIVES = ("ff7_world_native_test", "ff7_field_native_test", "ff7_matrix_native_test")
# the steps that run what tools/build_headless_mac.sh --ffnx builds
ON_THE_BUILD = ("sdl_names", "m3_field", "world_native", "field_native", "matrix_native", "time_cycle")

pytestmark = pytest.mark.skipif(shutil.which("bash") is None or os.name == "nt", reason="needs bash")

STAND_IN = """#!/bin/bash
echo "$(basename "$0") $*${FF7_WORLDMAP_PROFILE:+ [profile]}${FF7_FFNX_TOML_SET:+ [toml $FF7_FFNX_TOML_SET]}" >> "$CALLS"
case " $FAILING " in *" $(basename "$0") "*) echo "stand-in: told to fail"; exit 1 ;; esac
"""
BUILD = STAND_IN + """
case "$*" in *--ffnx*)
  mkdir -p "$ROOTDIR/build/headless-mac-ffnx"
  for n in %s ff7_headless; do
    printf '#!/bin/bash\\necho "%%s fresh" >> "$CALLS"\\n' $n > "$ROOTDIR/build/headless-mac-ffnx/$n"
    chmod +x "$ROOTDIR/build/headless-mac-ffnx/$n"
  done ;;
*)
  mkdir -p "$ROOTDIR/build/headless-mac"
  printf '#!/bin/bash\\necho "ff7_savestate_files_test fresh" >> "$CALLS"\\n' > "$ROOTDIR/build/headless-mac/ff7_savestate_files_test"
  chmod +x "$ROOTDIR/build/headless-mac/ff7_savestate_files_test" ;;
esac
""" % " ".join(NATIVES)
PYTHON = """#!/bin/bash
case "$*" in
  *"import pytest"*) exit 0 ;;
  *"-m pytest"*)
    echo "pytest $*" >> "$CALLS"
    case " $* " in *" -rs "*) echo "SKIPPED [1] tests/nx/test_a.py:9: no llvm here" ;; esac
    echo "768 passed, 1 skipped in 1.00s" ;;
  *) echo "python $*" >> "$CALLS" ;;
esac
"""


def put(path, text, exe=False):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text)
    if exe:
        path.chmod(path.stat().st_mode | stat.S_IXUSR)


@pytest.fixture
def tree(tmp_path):
    root = tmp_path / "repo"
    text = SCRIPT.read_text()
    put(root / "tools/nx_check.sh", text)
    for rel in sorted(set(re.findall(r"\b((?:tools|tests)/[\w/]+\.sh)\b", text))):
        if rel != "tools/nx_check.sh":
            put(root / rel, BUILD if rel == "tools/build_headless_mac.sh" else STAND_IN, exe=True)
    store = tmp_path / "store"
    put(root / "tools/env.sh", 'PY="$FF7_NX_STORE/venv/bin/python3"; export PY\n')
    for venv in ("venv", "venv-gui"):
        put(store / venv / "bin/python3", PYTHON, exe=True)
    for name in ("docker", "cmake", "ninja"):
        put(tmp_path / "bin" / name, "#!/bin/bash\nexit 0\n", exe=True)
    for rel in ("game/ff7_en.exe", "game/data/field/flevel.lgp", "build/shaders/FFNx.flat.vk.frag",
                "generated/recomp/recomp_dispatch.c", "src/ffnx_port/a.cpp"):
        put(root / rel, "x")
    for n in NATIVES + ("ff7_headless",):
        put(root / "build/headless-mac-ffnx" / n, f'#!/bin/bash\necho "{n} old" >> "$CALLS"\n', exe=True)
    dkp = tmp_path / "dkp"
    put(dkp / "devkitA64/bin/aarch64-none-elf-gcc", "#!/bin/bash\n", exe=True)
    for rel in ("libounce/cmake/Switch2.cmake", "cmake/Switch.cmake", "libnx/lib/libnx.a"):
        put(dkp / rel, "x")
    (tmp_path / "install").mkdir()

    def run(*args, failing="", **more):
        calls = tmp_path / "calls.txt"
        calls.write_text("")
        env = {"PATH": f"{tmp_path / 'bin'}:/usr/bin:/bin", "HOME": str(tmp_path), "FF7_NX_STORE": str(store),
               "FF7_INSTALL": str(tmp_path / "install"), "DEVKITPRO": str(dkp), "CALLS": str(calls),
               "ROOTDIR": str(root), "FAILING": failing, **more}
        p = subprocess.run(["bash", str(root / "tools/nx_check.sh"), *args], env=env, capture_output=True, text=True)
        return p, calls.read_text().splitlines()
    run.root, run.store = root, store
    return run


def result(p, step):
    """The step's result in the closing table."""
    table = p.stdout[p.stdout.index(" results (logs in "):]
    m = re.search(rf"^  {step} +\S+ +(.*)$", table, re.M)
    assert m, f"no step {step} in:\n{table}"
    return m.group(1)


@pytest.mark.parametrize("tier", ["--fast", "--full"])
def test_the_natives_and_headless_runs_use_this_runs_build(tree, tier):
    p, calls = tree(tier)
    assert p.returncode == 0, p.stdout + p.stderr
    builds = [i for i, c in enumerate(calls) if c.startswith("build_headless_mac.sh --ffnx")]
    assert len(builds) == 1, calls
    for n in NATIVES:
        assert [c for c in calls if c.startswith(n)] == [f"{n} fresh"]
    users = [i for i, c in enumerate(calls) if c.startswith(("test_sdl_names.sh", "run_headless_mac.sh --ffnx"))]
    assert users and min(users) > builds[0], calls


@pytest.mark.parametrize("tier", ["--fast", "--full"])
def test_nothing_runs_on_an_old_build_when_the_build_fails(tree, tier):
    p, calls = tree(tier, failing="build_headless_mac.sh")
    assert p.returncode == 1
    for step in ON_THE_BUILD:
        assert result(p, step).startswith("FAIL (not run: build_headless_mac_ffnx failed"), result(p, step)
    assert not [c for c in calls if c.endswith(" old") or c.startswith(("run_headless_mac.sh --ffnx", "run_headless_mac.sh --m3"))]


def test_a_tree_without_the_build_makes_it(tree):
    shutil.rmtree(tree.root / "build/headless-mac-ffnx")
    p, _ = tree("--fast")
    assert p.returncode == 0, p.stdout + p.stderr


def test_the_tests_pytest_skips_are_shown_with_their_reason(tree):
    p, _ = tree("--fast")
    assert "SKIPPED [1] tests/nx/test_a.py:9: no llvm here" in p.stdout
    assert p.stdout.splitlines()[-1].endswith("steps passed (pytest: 1 skipped, listed above)")


def test_the_windows_tests_need_their_venv_and_say_so(tree):
    p, calls = tree("--fast")
    assert result(p, "pytest_gui") == "PASS" and "pytest -m pytest -q -rs tests/builder/gui" in calls
    shutil.rmtree(tree.store / "venv-gui")
    p, calls = tree("--fast")
    assert p.returncode == 0, p.stdout + p.stderr
    assert result(p, "pytest_gui") == f"SKIPPED ({tree.store}/venv-gui missing: bash tools/nx/gui_venv.sh)"
    assert not [c for c in calls if c.endswith(" tests/builder/gui")]
    assert "steps passed, 1 SKIPPED (see the table)" in p.stdout.splitlines()[-1]


def test_skipped_steps_are_not_counted_as_passed(tree):
    p, calls = tree("--full")
    assert p.returncode == 0, p.stdout + p.stderr
    table = p.stdout[p.stdout.index(" results (logs in "):].splitlines()[2:-1]
    skipped = [r for r in table if "SKIPPED (" in r]
    passed = [r for r in table if r.endswith("PASS")]
    assert len(skipped) + len(passed) == len(table) and len(skipped) >= 3
    last = p.stdout.splitlines()[-1]
    assert f"{len(passed)} of {len(table)} steps passed, {len(skipped)} SKIPPED" in last
    assert "all" not in last
    assert result(p, "movie_quit").startswith("SKIPPED (build/ffmpeg-mac missing")


def test_a_failure_and_the_skips_are_both_counted(tree):
    p, _ = tree("--full", failing="test_mods.sh")
    assert p.returncode == 1
    assert re.search(r"1 of \d+ steps FAILED, \d+ SKIPPED", p.stdout.splitlines()[-1])


STOCK = ("worldmap", "worldmap_return", "worldmap_battle", "worldmap_clock", "worldmap_camera", "worldmap_camera_setting", "worldmap_auto")


def test_the_first_field_scripts_run(tree):
    names = ("savestate_mod", "quickmenu", "boosters", "hotkeys", "getdir", "movie_disc")
    p, calls = tree("--full")
    for s in names:
        assert calls.count(f"run_headless_mac.sh --m3 {s}") == 1 and result(p, "m3_" + s) == "PASS"
    p, calls = tree("--fast")
    assert not [c for c in calls for s in names if c.endswith("--m3 " + s)]


def test_the_save_states_with_mod_files_run_on_their_build(tree):
    p, calls = tree("--full")
    assert result(p, "savestate_files") == "PASS" and calls.count("ff7_savestate_files_test fresh") == 1
    p, calls = tree("--full", failing="build_headless_mac.sh")
    assert result(p, "savestate_files").startswith("FAIL (not run: build_headless_mac failed")


def test_the_world_map_runs_need_a_save_and_say_so(tree):
    p, calls = tree("--full")
    for step in (*STOCK, "worldmap_mesh", "worldmap_return_mesh"):
        assert result(p, step).startswith("SKIPPED (FF7_WORLDMAP_SAVE not set"), result(p, step)
    assert result(p, "battle_res").startswith("SKIPPED (FF7_WORLDMAP_SAVE not set") and not [c for c in calls if "check_battle_res" in c]
    assert not [c for c in calls if "--m3 worldmap" in c]


def test_the_world_map_runs(tree):
    save = tree.root / "save00.ff7"
    save.write_text("x")
    p, calls = tree("--full", FF7_WORLDMAP_SAVE=str(save))
    assert [c for c in calls if "--m3 worldmap" in c] == [
        f"run_headless_mac.sh --m3 {s}" for s in STOCK]
    assert result(p, "worldmap_return") == "PASS"
    assert result(p, "battle_res") == "PASS" and calls.count("python tools/nx/check_battle_res.py --long") == 1
    assert result(p, "worldmap_return_mesh").startswith("SKIPPED (FF7_WORLDMAP_PROFILE not set")
    # with a mod's world mesh: the stock runs stay stock, the mesh runs get the mod and its FFNx options
    p, calls = tree("--full", FF7_WORLDMAP_SAVE=str(save), FF7_WORLDMAP_PROFILE=str(save))
    runs = [c for c in calls if "--m3 worldmap" in c]
    assert [c for c in runs if "[" not in c] == [
        f"run_headless_mac.sh --m3 {s}" for s in STOCK]
    mesh = [c for c in runs if "[profile]" in c]
    assert [c.split()[2] for c in mesh] == ["worldmap", "worldmap_return"]
    assert all("enable_worldmap_external_mesh=true" in c for c in mesh)
    assert "SKIPPED (FF7_WORLDMAP" not in p.stdout


@pytest.mark.parametrize("line", ["FF7_WORLDMAP_PROFILE=/x/profile.xml\n", 'export FF7_WORLDMAP_PROFILE="/x/profile.xml"\n',
                                  ': "${FF7_WORLDMAP_PROFILE:=/x/profile.xml}"\n'])
def test_a_mod_profile_in_env_local_is_refused(tree, line):
    """Every script reads tools/env.local.sh again, so a profile set there would put the mod into the stock map runs."""
    put(tree.root / "tools/env.local.sh", line)
    for given in ({}, {"FF7_WORLDMAP_PROFILE": "/y/profile.xml"}):
        p, calls = tree("--full", **given)
        assert p.returncode == 2 and not calls, p.stdout + p.stderr
        assert "tools/env.local.sh sets FF7_WORLDMAP_PROFILE" in p.stderr


def test_env_local_without_a_mod_profile_is_fine(tree):
    save = tree.root / "save00.ff7"
    save.write_text("x")
    put(tree.root / "tools/env.local.sh", "#FF7_WORLDMAP_PROFILE=/x/profile.xml\nFF7NX_JOBS=3\n")
    p, _ = tree("--full", FF7_WORLDMAP_SAVE=str(save), FF7_WORLDMAP_PROFILE=str(save))
    assert p.returncode == 0, p.stdout + p.stderr
    assert result(p, "worldmap_return_mesh") == "PASS"
