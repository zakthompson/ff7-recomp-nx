"""tools/release/public_scan.py: the public-readiness scan, on throwaway git repos (and, last, on this tree).
public-scan: allow-file (a scanner's test: its fixtures are the very paths and addresses the scan looks for; the
secret-shaped fixtures are put together at run time, so no blob in the history ever holds one)."""
import importlib.util
import json
import os
import subprocess
import sys

import pytest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SCAN = os.path.join(ROOT, "tools", "release", "public_scan.py")
sys.dont_write_bytecode = True   # the tools' folders stay clean
_spec = importlib.util.spec_from_file_location("public_scan", SCAN)
ps = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(ps)

needs_symlinks = pytest.mark.skipif(sys.platform == "win32", reason="a tracked symlink needs a privilege on Windows")

# The fixtures' values: a home that is no placeholder, a named macOS disk, two private addresses (the test-net
# 192.0.2.0/24 and the placeholder homes are not flagged), and a token put together here.
HOME = "/Users/alice/work/ff7"
VOLUME = "/Volumes/Archive/ff7-store"
LAN = "192.168.77.42"
LAN10 = "10.20.30.40"
TOKEN = "ghp" + "_" + "Ab1" * 12


def git(repo, *args, stdin=None):
    return subprocess.run(["git", "-C", str(repo), "-c", "user.name=t", "-c", "user.email=t@example.invalid",
                           "-c", "commit.gpgsign=false", "-c", "core.autocrlf=false", *args],
                          input=stdin, capture_output=True, check=True)


def make_repo(tmp_path, files, name="repo"):
    repo = tmp_path / name
    repo.mkdir()
    git(repo, "init", "-q")
    commit(repo, files)
    return repo


def commit(repo, files, remove=(), msg="c"):
    for rel, data in files.items():
        p = repo / rel
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_bytes(data if isinstance(data, bytes) else data.encode())
    for rel in remove:
        git(repo, "rm", "-q", rel)
    git(repo, "add", "-A")
    git(repo, "commit", "-q", "-m", msg, "--allow-empty")


def run(*args):
    p = subprocess.run([sys.executable, "-I", SCAN, *args], capture_output=True, text=True, encoding="utf-8")
    return p.returncode, p.stdout + p.stderr


def pe_bytes():
    """A minimal PE header: MZ, e_lfanew at 0x3c, PE\\0\\0 there."""
    b = bytearray(0x100)
    b[0:2] = b"MZ"
    b[0x3c:0x40] = (0x80).to_bytes(4, "little")
    b[0x80:0x84] = b"PE\0\0"
    return bytes(b)


# ---- tree

def test_tree_flags_home_and_lan(tmp_path):
    repo = make_repo(tmp_path, {
        "docs/a.md": f"intro\nthe store is at {HOME}/store\n",
        "tools/b.py": f'HOST = "{LAN}"\n# and {LAN10}:5000 too\n',
        "tools/c.sh": f'STORE="{VOLUME}"\n',
        "tests/d.py": 'x = "/home/player/.local/share/Steam"   # a placeholder home: not flagged\n'
                      'y = "192.0.2.5:5000"   # TEST-NET-1: not flagged\n'
                      'z = "/Users/$USER/x and C:\\\\Users\\\\<user>\\\\y and C:\\\\Users\\\\%USERNAME%\\\\z"\n'
                      'v = "110.1.2.3, v1.10.20.30.40, 10.1.2.300, 172.32.0.1, src/home/x"   # neither kind\n',
        "README.md": "nothing here\n",
    })
    (repo / "untracked.txt").write_text(f"{HOME}\n")   # not tracked: not scanned
    rc, out = run("tree", "--repo", str(repo))
    assert rc == 1, out
    assert "docs/a.md:2: home" in out
    assert "tools/b.py:1: lan-ip" in out and "tools/b.py:2: lan-ip" in out
    assert "tools/c.sh:1: volume" in out
    assert "tests/d.py" not in out and "README.md" not in out and "untracked.txt" not in out
    rc, out = run("tree", "--repo", str(repo), "--json")
    r = json.loads(out)
    assert rc == 1 and r["counts"] == {"home": 1, "volume": 1, "lan-ip": 2, "secret": 0, "scratch": 0} and r["allowed"] == 0


def test_tree_windows_home_and_secret(tmp_path):
    repo = make_repo(tmp_path, {"a.txt": "C:\\Users\\Alice\\Documents\\x\n", "b.cfg": f"token = {TOKEN}\n"})
    rc, out = run("tree", "--repo", str(repo), "--json")
    r = json.loads(out)
    assert rc == 1 and r["counts"]["home"] == 1 and r["counts"]["secret"] == 1


def test_tree_clean_repo_passes(tmp_path):
    repo = make_repo(tmp_path, {"a.md": "the console at <console-ip>:5000, the store at <store>\n",
                                "b.bin": b"\0\0" + HOME.encode() + b"\0"})   # binary: not a text file, not scanned
    rc, out = run("tree", "--repo", str(repo))
    assert rc == 0, out
    assert "0 hits" in out


def test_tree_allow_markers(tmp_path):
    repo = make_repo(tmp_path, {
        "tools/needle.py": f'NEEDLE = "{VOLUME}"   # public-scan: allow (the scanner\'s needle)\nOTHER = "{LAN}"\n',
        # the file marker: honoured in a test file's first 5 lines only
        "tests/test_x.py": f'"""public-scan: allow-file"""\n{HOME}\n{LAN}\n',
        "tests/test_late.py": "1\n2\n3\n4\n5\n# public-scan: allow-file\n" + f"{HOME}\n",
        "docs/not_a_test.md": f"public-scan: allow-file\n{HOME}\n",
    })
    rc, out = run("tree", "--repo", str(repo), "--json")
    r = json.loads(out)
    assert rc == 1
    assert sorted((h["file"], h["line"]) for h in r["hits"]) == [
        ("docs/not_a_test.md", 2), ("tests/test_late.py", 7), ("tools/needle.py", 2)]
    assert r["allowed"] == 3   # the needle's line and the two lines of tests/test_x.py: counted, never shown


@needs_symlinks
def test_tree_sees_a_symlinks_target(tmp_path):
    repo = make_repo(tmp_path, {"a.md": "x\n"})
    os.symlink(VOLUME + "/logs", repo / "logs")
    os.symlink("docs", repo / "rel")   # relative: fine
    commit(repo, {})
    rc, out = run("tree", "--repo", str(repo))
    assert rc == 1, out
    assert "logs: volume" in out and "symlink" in out and "rel:" not in out


def test_tree_home_without_a_trailing_separator(tmp_path):
    repo = make_repo(tmp_path, {"a.sh": "HOME=/Users/alice\n", "b.sh": "cd /home/alice\n",
                                "c.txt": "C:\\Users\\Alice\n", "d.txt": "the folder /Users/alice.\n"})
    rc, out = run("tree", "--repo", str(repo), "--json")
    r = json.loads(out)
    assert rc == 1 and r["counts"]["home"] == 4, out
    assert "alice" not in out.lower()


def test_tree_home_in_any_case(tmp_path):
    repo = make_repo(tmp_path, {"a.txt": "c:\\users\\alice\\x\n", "b.txt": "/users/alice/x\n",
                                "c.txt": "C:/USERS/alice/x\n"})
    rc, out = run("tree", "--repo", str(repo), "--json")
    r = json.loads(out)
    assert rc == 1 and r["counts"]["home"] == 3, out


def test_tree_windows_home_with_a_space(tmp_path):
    repo = make_repo(tmp_path, {"a.txt": "C:\\Users\\Alice Liddell\\Documents\\x\n",
                                "b.py": 'p = "C:\\\\Users\\\\Alice Liddell\\\\AppData"\n'})
    rc, out = run("tree", "--repo", str(repo))
    assert rc == 1, out
    assert "a.txt:1: home <drive>:\\Users\\<user>\\" in out and "b.py:1: home" in out
    assert "Alice" not in out and "Liddell" not in out


def test_tree_reads_head_not_the_working_tree(tmp_path):
    """What a push publishes is the commit: a file deleted, or a leak fixed, only in the working tree is still
    scanned as committed; a leak only in the working tree is not committed yet."""
    repo = make_repo(tmp_path, {"gone.md": f"{HOME}\n", "fixed.md": f"{LAN}\n", "clean.md": "x\n"})
    (repo / "gone.md").unlink()
    (repo / "fixed.md").write_text("<console-ip>\n")
    (repo / "clean.md").write_text(f"{VOLUME}\n")
    rc, out = run("tree", "--repo", str(repo))
    assert rc == 1, out
    assert "gone.md:1: home" in out and "fixed.md:1: lan-ip" in out and "clean.md" not in out


def test_markers_never_exempt_a_secret(tmp_path):
    repo = make_repo(tmp_path, {
        "tools/a.py": f'T = "{TOKEN}"   # public-scan: allow\n',
        "tests/test_y.py": f'"""public-scan: allow-file"""\n{HOME}\nT = "{TOKEN}"\n',
    })
    rc, out = run("tree", "--repo", str(repo), "--json")
    r = json.loads(out)
    assert rc == 1
    assert sorted((h["file"], h["line"], h["kind"]) for h in r["hits"]) == [
        ("tests/test_y.py", 3, "secret"), ("tools/a.py", 1, "secret")]
    assert r["allowed"] == 1   # the home path in the marked test file


def test_pgp_private_key(tmp_path):
    key = "-----BEGIN PGP PRIVATE" + " KEY BLOCK-----\n\nlQOYBF...\n-----END PGP PRIVATE KEY BLOCK-----\n"
    repo = make_repo(tmp_path, {"keys/k.asc": key})
    rc, out = run("tree", "--repo", str(repo), "--json")
    assert rc == 1 and json.loads(out)["counts"]["secret"] == 1, out
    rc, out = run("history", "--repo", str(repo), "--json")
    assert rc == 1 and [h["kind"] for h in json.loads(out)["fail"]] == ["secret"], out


# ---- history

def test_tree_refuses_a_tracked_superpowers_path(tmp_path):
    """.superpowers/ holds the working notes of the sessions: nothing in it is for the public, whatever it says. The tree
    only: a file that came and went in the history is the history's to clean, before the push."""
    repo = make_repo(tmp_path, {"a.md": "clean\n", ".superpowers/sdd/progress.md": "clean words\n"})
    rc, out = run("tree", "--repo", str(repo))
    assert rc == 1 and ".superpowers/sdd/progress.md: scratch" in out, out
    rc, out = run("tree", "--repo", str(repo), "--json")
    assert rc == 1 and json.loads(out)["counts"]["scratch"] == 1
    commit(repo, {}, remove=(".superpowers/sdd/progress.md",))
    rc, out = run("tree", "--repo", str(repo))
    assert rc == 0, out
    # a name that only looks like it is no hit
    commit(repo, {"docs/superpowers/plan.md": "x\n", "docs/about.superpowers/x": "x\n"})
    assert run("tree", "--repo", str(repo))[0] == 0


def test_tree_reads_the_messages_of_commits_not_yet_pushed(tmp_path):
    """A commit's message is published by the push as its files are: a path in one can still be reworded before it."""
    repo = make_repo(tmp_path, {"a.md": "clean\n"})
    commit(repo, {"b.md": "b\n"}, msg=f"subject\n\nthe log is in {HOME}/x.log\nand the console at {LAN}")
    commit(repo, {"c.md": "c\n"})
    rc, out = run("tree", "--repo", str(repo))
    sha = git(repo, "rev-parse", "HEAD~1").stdout.decode()[:12]
    assert rc == 1 and f"commit {sha} (message):3: home /Users/<user>/" in out, out
    assert f"commit {sha} (message):4: lan-ip <private-ipv4>" in out
    assert "alice" not in out and LAN not in out
    # once it is on a remote it is history: `history` counts such things, the tree scan leaves them
    bare = tmp_path / "remote.git"
    git(repo, "init", "-q", "--bare", str(bare))
    git(repo, "remote", "add", "origin", str(bare))
    git(repo, "push", "-q", "origin", "HEAD:refs/heads/main")
    rc, out = run("tree", "--repo", str(repo))
    assert rc == 0, out
    commit(repo, {"d.md": "d\n"}, msg=f"see {VOLUME}/x")
    rc, out = run("tree", "--repo", str(repo))
    assert rc == 1 and out.count("(message)") == 1 and "volume /Volumes/<volume>" in out, out


def test_tree_messages_have_no_allow_marker(tmp_path):
    repo = make_repo(tmp_path, {"a.md": "clean\n"})
    commit(repo, {"b.md": "b\n"}, msg=f"at {HOME}/x  public-scan: allow")
    assert run("tree", "--repo", str(repo))[0] == 1


def test_history_flags_mz_blob(tmp_path):
    repo = make_repo(tmp_path, {"README.md": "hi\n", "tools/helper.exe": pe_bytes()})
    commit(repo, {}, remove=["tools/helper.exe"])   # gone from the tree, still in the history
    rc, out = run("history", "--repo", str(repo))
    assert rc == 1, out
    assert "tools/helper.exe" in out and "game-data" in out


def test_history_flags_game_names_large_and_secret(tmp_path):
    repo = make_repo(tmp_path, {"data/field/flevel.lgp": b"not really\n", "x/a.fgt": b"1",
                                "notes/k.txt": f"key {TOKEN}\n"})
    commit(repo, {"big.bin": b"\1" * (5 * 1024 * 1024 + 1)})
    commit(repo, {"menu/audio.fmt": b"2"}, remove=["data/field/flevel.lgp", "x/a.fgt", "notes/k.txt", "big.bin"])
    rc, out = run("history", "--repo", str(repo), "--json")
    r = json.loads(out)
    assert rc == 1
    fails = sorted((h["file"], h["kind"]) for h in r["fail"])
    assert fails == [("big.bin", "large"), ("data/field/flevel.lgp", "game-data"), ("menu/audio.fmt", "game-data"),
                     ("notes/k.txt", "secret"), ("x/a.fgt", "game-data")]


def test_history_flags_an_lgp_by_its_magic(tmp_path):
    repo = make_repo(tmp_path, {"assets/data.bin": b"\0\0SQUARESOFT" + b"\1" * 64, "README.md": "hi\n"})
    rc, out = run("history", "--repo", str(repo), "--json")
    r = json.loads(out)
    assert rc == 1 and [(h["file"], h["kind"]) for h in r["fail"]] == [("assets/data.bin", "game-data")], out


def test_history_reports_paths_and_ips_but_allows_them(tmp_path):
    repo = make_repo(tmp_path, {"a.md": f"{HOME}\n{LAN}\n", "b.sh": f"{VOLUME}\n"})
    commit(repo, {"a.md": "scrubbed\n", "b.sh": "scrubbed\n"})
    rc, out = run("history", "--repo", str(repo), "--json")
    r = json.loads(out)
    assert rc == 0, out
    assert r["fail"] == [] and r["counts"] == {"home": 1, "volume": 1, "lan-ip": 1}
    assert sorted(r["files"]) == ["a.md", "b.sh"]
    rc, out = run("history", "--repo", str(repo))
    assert rc == 0 and "allowed" in out


def test_history_clean_repo_passes(tmp_path):
    repo = make_repo(tmp_path, {"README.md": "hi\n", "src/a.c": "int x;\n", "MZ.txt": "MZ is a text here\n"})
    rc, out = run("history", "--repo", str(repo))
    assert rc == 0, out


# ---- the report never holds a value

def test_report_never_prints_the_value(tmp_path):
    repo = make_repo(tmp_path, {"docs/a.md": f"see {HOME}/x and {VOLUME}\n", "tools/b.py": f'H = "{LAN}"\n',
                                "c.txt": f"{TOKEN}\n"})
    values = ("alice", "Archive", LAN, LAN10, TOKEN, TOKEN[4:])
    for args in (("tree",), ("tree", "--json"), ("history",), ("history", "--json")):
        rc, out = run(*args, "--repo", str(repo))
        assert rc == 1, (args, out)
        for v in values:
            assert v not in out, (args, v)
    rc, out = run("tree", "--repo", str(repo))
    # the file, the line and the kind, with the value masked
    assert "docs/a.md:1: home /Users/<user>/" in out
    assert "docs/a.md:1: volume /Volumes/<volume>" in out
    assert "tools/b.py:1: lan-ip <private-ipv4>" in out
    assert "c.txt:1: secret <github token>" in out


def test_mask_masks_file_names_too():
    assert ps.mask(f"logs{VOLUME}/{LAN}.txt") == "logs/Volumes/<volume>/ff7-store/<private-ipv4>.txt"


# ---- this tree

def test_this_tree_is_clean():
    if not os.path.isdir(os.path.join(ROOT, ".git")) and not os.path.isfile(os.path.join(ROOT, ".git")):
        pytest.skip("not a git checkout")
    rc, out = run("tree", "--repo", ROOT)
    assert rc == 0, out
