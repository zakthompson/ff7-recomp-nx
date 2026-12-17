"""release.yml's text: the steps that carry both kits (S1b Task 8). Text checks of the YAML only; the workflow itself
runs on GitHub."""
import os
import re
import shutil
import subprocess
import textwrap
import zipfile

import pytest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
YML = open(os.path.join(ROOT, ".github", "workflows", "release.yml"), encoding="utf-8").read()
KITS = ("kit-switch1-$V.zip", "kit-switch2-$V.zip")


def job(name):
    """The text of one job: from its `  name:` line to the next job's."""
    m = re.search(rf"^  {re.escape(name)}:\n(.*?)(?=^  [A-Za-z0-9_-]+:\n|\Z)", YML, re.S | re.M)
    assert m, f"no job {name}"
    return m.group(1)


def test_draft_job_checks_both_kits():
    draft = job("draft")
    for kit in KITS:
        assert f'"{kit}"' in draft, kit
    assert 'grep -qx "$kit" assets.txt' in draft and 'unzip -p "kit/$kit" VERSION' in draft


def test_each_package_job_downloads_both_kits():
    for name in ("package", "macos-sign"):
        text = job(name)
        for kit in KITS:
            assert f'--pattern "{kit}"' in text, (name, kit)


def test_each_make_package_line_has_two_kits():
    calls = re.findall(r"make_package\.py --os.*", YML.replace("\\\n", " "))
    assert len(calls) == 2, calls   # the package job (Linux, Windows) and macos-sign
    for c in calls:
        assert c.count("--kit ") == 2, c
        assert all(f"/{kit}" in c for kit in KITS), c


def test_package_jobs_self_test_both_consoles():
    for name in ("package", "macos-sign"):
        text = job(name)
        assert "--self-test --console switch1" in text, name
        assert "--self-test --console switch2" in text, name


def test_checksums_expect_five_assets():
    ck = job("checksums")
    assert "-eq 5" in ck and "-eq 4" not in ck
    assert "the five assets' checksums" in ck
    for kit in KITS:
        assert f'--pattern "{kit}"' in ck, kit
    assert "five assets" in YML.split("\nname: release")[0]
    assert "four assets" not in YML


def test_header_names_both_kits():
    head = YML.split("\nname: release")[0]
    assert "kit-switch1-<V>.zip" in head and "kit-switch2-<V>.zip" in head
    assert "build_kit.sh --console switch1" in head


def test_draft_job_reads_each_kits_console():
    draft = job("draft")
    assert 'unzip -p "kit/$kit" CONSOLE' in draft
    assert "tr -d '\\r\\n'" in draft
    assert "${kc:-switch2}" in draft   # a kit with no CONSOLE file counts as switch2


DEVELOPMENT = open(os.path.join(ROOT, "docs", "DEVELOPMENT.md"), encoding="utf-8").read()


def test_development_package_command_takes_two_kits():
    flat = DEVELOPMENT.replace("\n   ", " ")
    calls = re.findall(r"make_package\.py --os.*", flat)
    assert calls, "DEVELOPMENT.md has no make_package.py command"
    for c in calls:
        assert c.count("--kit ") == 2 and "kit-switch1-<V>.zip" in c and "kit-switch2-<V>.zip" in c, c
    assert "--self-test --console switch1" in DEVELOPMENT and "--console switch2" in DEVELOPMENT


def test_releasing_gates_publishing_on_both_consoles():
    releasing = open(os.path.join(ROOT, "docs", "RELEASING.md"), encoding="utf-8").read()
    assert releasing.index("## Both consoles before publishing") < releasing.index("## The release")
    assert releasing.count("Both consoles before publishing") >= 4   # the section, the candidate step, the release and its publish step


def _kit_check_loop():
    """The draft job's per-kit VERSION and CONSOLE check: its second `for kit` loop, as the step's shell runs it."""
    draft = job("draft")
    start = draft.index('          for kit in "kit-switch1-$V.zip" "kit-switch2-$V.zip"; do\n            kv=')
    end = draft.index("\n          done\n", start) + len("\n          done\n")
    return textwrap.dedent(draft[start:end])


def _make_kit(path, console=None, version="0.2.0"):
    with zipfile.ZipFile(path, "w") as z:
        z.writestr("VERSION", version + "\n")
        if console:
            z.writestr("CONSOLE", console + "\n")


def _run_check(tmp_path, *kits):
    """Run the loop under `bash -eo pipefail` (GitHub's shell: bash) with the given kits in ./kit/; the loop is cut to
    the kits named."""
    (tmp_path / "kit").mkdir(exist_ok=True)
    script = _kit_check_loop()
    names = " ".join(f'"{k}"' for k in kits)
    script = script.replace('"kit-switch1-$V.zip" "kit-switch2-$V.zip"', names, 1)
    return subprocess.run(["bash", "-eo", "pipefail", "-c", script], cwd=tmp_path, env={**os.environ, "V": "0.2.0"},
                          capture_output=True, text=True)


needs_unzip = pytest.mark.skipif(shutil.which("unzip") is None or shutil.which("bash") is None,
                                 reason="the draft job's shell check needs bash and unzip")


@needs_unzip
def test_draft_console_check_runs(tmp_path):
    (tmp_path / "kit").mkdir()
    _make_kit(tmp_path / "kit" / "kit-switch1-0.2.0.zip", "switch1")
    _make_kit(tmp_path / "kit" / "kit-switch2-0.2.0.zip")   # no CONSOLE file: a switch2 kit
    r = _run_check(tmp_path, "kit-switch1-0.2.0.zip", "kit-switch2-0.2.0.zip")
    assert r.returncode == 0, (r.stdout, r.stderr)


@needs_unzip
def test_draft_console_check_refuses_a_kit_without_console_named_switch1(tmp_path):
    (tmp_path / "kit").mkdir()
    _make_kit(tmp_path / "kit" / "kit-switch1-0.2.0.zip")
    r = _run_check(tmp_path, "kit-switch1-0.2.0.zip")
    assert r.returncode == 1, (r.returncode, r.stdout, r.stderr)
    assert r.stdout.strip().splitlines() == [
        "::error::kit-switch1-0.2.0.zip's CONSOLE is switch2, not switch1: the kit is named for the other console"]


@needs_unzip
def test_draft_console_check_refuses_an_unreadable_kit(tmp_path):
    (tmp_path / "kit").mkdir()
    (tmp_path / "kit" / "kit-switch2-0.2.0.zip").write_bytes(b"not a zip")
    assert _run_check(tmp_path, "kit-switch2-0.2.0.zip").returncode != 0
