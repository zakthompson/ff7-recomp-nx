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
