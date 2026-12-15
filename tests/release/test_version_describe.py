"""cmake/ff7nx_version.cmake: the git describe the fork's version comes from (src/nx/CMakeLists.txt), run with
`cmake -P` on throwaway repos, and its output through tools/nx/make_kit.py's version_names. A release tag on the
commit of its tested candidate is the version whatever the two tags' dates or kinds (docs/RELEASING.md)."""
import importlib.util
import os
import shutil
import subprocess
import sys

import pytest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.dont_write_bytecode = True   # the tools' folders stay clean

pytestmark = pytest.mark.skipif(not (shutil.which("git") and shutil.which("cmake")), reason="needs git and cmake")

spec = importlib.util.spec_from_file_location("make_kit", os.path.join(ROOT, "tools", "nx", "make_kit.py"))
make_kit = importlib.util.module_from_spec(spec)
spec.loader.exec_module(make_kit)

DAY1, DAY3 = "2026-12-15T10:00:00Z", "2026-12-17T10:00:00Z"


@pytest.fixture
def repo(tmp_path, monkeypatch):
    """A repo with upstream's v2.0.10 and one commit after it; git(…) runs git in it, with no user or system config."""
    (tmp_path / "gitconfig").write_text("")
    monkeypatch.setenv("GIT_CONFIG_NOSYSTEM", "1")
    monkeypatch.setenv("GIT_CONFIG_GLOBAL", str(tmp_path / "gitconfig"))
    for k in ("AUTHOR", "COMMITTER"):
        monkeypatch.setenv(f"GIT_{k}_NAME", "t")
        monkeypatch.setenv(f"GIT_{k}_EMAIL", "t@example.invalid")
    r = tmp_path / "repo"
    r.mkdir()

    def git(*args, date=None):
        env = dict(os.environ, GIT_COMMITTER_DATE=date) if date else None
        return subprocess.run(["git", "-C", str(r), *args], check=True, capture_output=True, text=True,
                              env=env).stdout.strip()

    git("init", "-q")
    git("commit", "-q", "--allow-empty", "-m", "base")
    git("tag", "-a", "v2.0.10", "-m", "upstream")
    git("commit", "-q", "--allow-empty", "-m", "c1")
    git.path = r
    return git


def describe(repo, tmp_path):
    harness, out = tmp_path / "harness.cmake", tmp_path / "describe.txt"
    module = os.path.join(ROOT, "cmake", "ff7nx_version.cmake").replace("\\", "/")
    harness.write_text(f'include("{module}")\nff7nx_git_describe("${{REPO}}" d)\nfile(WRITE "${{OUT}}" "${{d}}")\n')
    r = subprocess.run(["cmake", f"-DREPO={str(repo.path).replace(os.sep, '/')}",
                        f"-DOUT={str(out).replace(os.sep, '/')}", "-P", str(harness)], capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    return out.read_text()


def test_no_nx_tag_the_hash(repo, tmp_path):
    d = describe(repo, tmp_path)
    assert d == repo("rev-parse", "--short=7", "HEAD")
    assert make_kit.version_names(d)[0] == f"0.0.0-g{d}"


def test_candidate_alone(repo, tmp_path):
    repo("tag", "-a", "nx-v0.1.0-rc1", "-m", "rc", date=DAY1)
    assert describe(repo, tmp_path) == "nx-v0.1.0-rc1"
    assert make_kit.version_names("nx-v0.1.0-rc1")[0] == "0.1.0-rc1"


@pytest.mark.parametrize("how", ["annotated, after the rc", "annotated, the rc dated after it", "lightweight",
                                 "annotated, the same second"])
def test_release_tag_beside_its_candidate(how, repo, tmp_path):
    """nx-v0.1.0 on nx-v0.1.0-rc1's commit: 0.1.0 every way. git describe alone gives the rc for the second and
    third (it takes the newer annotated tag, and an annotated tag over a lightweight one)."""
    rc_date, final = {"annotated, after the rc": (DAY1, ("-a", DAY3)),
                      "annotated, the rc dated after it": (DAY3, ("-a", DAY1)),
                      "lightweight": (DAY1, None),
                      "annotated, the same second": (DAY1, ("-a", DAY1))}[how]
    repo("tag", "-a", "nx-v0.1.0-rc1", "-m", "rc", date=rc_date)
    if final:
        repo("tag", final[0], "nx-v0.1.0", "-m", "release", date=final[1])
    else:
        repo("tag", "nx-v0.1.0")
    assert describe(repo, tmp_path) == "nx-v0.1.0"
    assert make_kit.version_names(describe(repo, tmp_path)) == ("0.1.0", "0.1.0")
    if how in ("annotated, the rc dated after it", "lightweight"):   # what the plain describe would have said
        assert repo("describe", "--tags", "--match", "nx-v*") == "nx-v0.1.0-rc1"


def test_release_tag_dirty(repo, tmp_path):
    repo("tag", "-a", "nx-v0.1.0-rc1", "-m", "rc", date=DAY3)
    repo("tag", "-a", "nx-v0.1.0", "-m", "release", date=DAY1)
    (repo.path / "f").write_text("x")
    repo("add", "f")
    assert describe(repo, tmp_path) == "nx-v0.1.0-dirty"


def test_after_the_tags_and_the_next_candidate(repo, tmp_path):
    repo("tag", "-a", "nx-v0.1.0-rc1", "-m", "rc", date=DAY1)
    repo("tag", "-a", "nx-v0.1.0", "-m", "release", date=DAY3)
    repo("commit", "-q", "--allow-empty", "-m", "c2")
    h = repo("rev-parse", "--short", "HEAD")
    assert describe(repo, tmp_path) == f"nx-v0.1.0-1-g{h}"
    repo("tag", "-a", "nx-v0.2.0-rc1", "-m", "rc")   # the next version's candidate: not the older release
    assert describe(repo, tmp_path) == "nx-v0.2.0-rc1"
