"""release.yml's text: the steps that carry both kits (S1b Task 8). Text checks of the YAML only; the workflow itself
runs on GitHub."""
import os
import re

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
