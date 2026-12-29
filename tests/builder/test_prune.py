"""B11: a successful build removes the work folder's kits and object folders it did not use (ff7nx/prune.py); a
failed one removes nothing; only the builder's own folder names go, never through a link."""
import os
import sys

import pytest

import ff7nx_build
from conftest import make_fake_kit, write, zip_kit
from ff7nx import prune


@pytest.fixture
def install(steam_install):
    write(str(steam_install / "ff7" / "workingdir" / "ff7input.cfg"), b"cfg")
    return steam_install


def kits(tmp_path):
    """Two zip kits as a kit update gives them: v1, then v2 with another COMPILEVERSION (a changed header), the same
    lifter."""
    v1 = zip_kit(make_fake_kit(tmp_path / "k1", version="v1"), str(tmp_path / "kit-switch2-v1.zip"))
    v2 = zip_kit(make_fake_kit(tmp_path / "k2", version="v2", extra={"include/newlib/added.h": b"/* new */\n"}),
                str(tmp_path / "kit-switch2-v2.zip"))
    return v1, v2


def build(kit, install, tmp_path, llvm_dir):
    return ff7nx_build.main(["--kit", kit, "--ff7", str(install), "--out", str(tmp_path / "out"),
                             "--llvm", llvm_dir], env={})


def log_lines(tmp_path):
    return (tmp_path / "out" / "builder.log").read_text(encoding="utf-8").splitlines()


def test_kit_update_removes_the_old_kit_and_objects(install, llvm_dir, tmp_path, capsys):
    v1, v2 = kits(tmp_path)
    work = tmp_path / "out" / ".work"
    assert build(v1, install, tmp_path, llvm_dir) == 0
    assert not [x for x in log_lines(tmp_path) if x.startswith("[builder] work: ")]   # nothing old yet
    (old_obj,) = os.listdir(work / "obj")
    # the builder's names only: anything else in kit/ and obj/ (and the rest of the work folder) stays
    write(str(work / "kit" / "my notes" / "a.txt"))
    write(str(work / "kit" / "README.txt"))
    write(str(work / "obj" / "keep-me" / "x.o"))
    lifts = sorted(os.listdir(work / "lift"))
    assert build(v2, install, tmp_path, llvm_dir) == 0
    assert sorted(os.listdir(work / "kit")) == ["README.txt", "my notes", "v2"]
    (new_obj,) = [n for n in os.listdir(work / "obj") if n != "keep-me"]
    assert new_obj != old_obj and (work / "obj" / "keep-me" / "x.o").is_file()
    assert sorted(os.listdir(work / "lift")) == lifts   # the lift is not this fix's (same LIFTVERSION: reused)
    log = log_lines(tmp_path)
    removed = [x for x in log if x.startswith("[builder] work: ")]
    assert removed == [f"[builder] work: removed {work / 'kit' / 'v1'} (an older kit, unpacked, 0 MB)",
                       f"[builder] work: removed {work / 'obj' / old_obj} (objects of another kit or LLVM, 0 MB)"], log
    assert log.index(removed[-1]) == len(log) - 2 and log[-1].startswith("[builder] done in ")
    assert removed[0] in capsys.readouterr().out   # on the screen too
    # the same kit again: nothing more to remove
    assert build(v2, install, tmp_path, llvm_dir) == 0
    assert not [x for x in log_lines(tmp_path) if x.startswith("[builder] work: ")]


def test_failed_build_removes_nothing(install, llvm_dir, tmp_path, monkeypatch):
    v1, v2 = kits(tmp_path)
    work = tmp_path / "out" / ".work"
    assert build(v1, install, tmp_path, llvm_dir) == 0
    before = {d: sorted(os.listdir(work / d)) for d in ("kit", "obj")}

    def link_fails(*a, **k):
        raise ff7nx_build.link.LinkError("ld.lld failed")

    monkeypatch.setattr(ff7nx_build.link, "link_nro", link_fails)
    assert build(v2, install, tmp_path, llvm_dir) == ff7nx_build.EXIT_BUILD
    assert sorted(os.listdir(work / "kit")) == sorted(before["kit"] + ["v2"])
    assert set(before["obj"]) < set(os.listdir(work / "obj"))
    assert not [x for x in log_lines(tmp_path) if x.startswith("[builder] work: ")]


def test_stopped_build_removes_nothing(install, llvm_dir, tmp_path, monkeypatch):
    v1, v2 = kits(tmp_path)
    work = tmp_path / "out" / ".work"
    assert build(v1, install, tmp_path, llvm_dir) == 0

    def stopped(*a, **k):
        raise KeyboardInterrupt

    monkeypatch.setattr(ff7nx_build.stage, "stage_sd", stopped)
    assert build(v2, install, tmp_path, llvm_dir) == ff7nx_build.EXIT_STOPPED
    assert "v1" in os.listdir(work / "kit") and len(os.listdir(work / "obj")) == 2


def obj_name(compileversion="c" * 16, debug=False):
    return f"{'a' * 12}-{'1' * 16}-{compileversion}-clang23.1.5-{'g' if debug else 'nog'}"


def kit_folder(path, version=None, manifest=False):
    """A folder as kit._unpack leaves it: VERSION (its text version, when given), MANIFEST.sha256 (manifest) and a
    file; 5 bytes besides VERSION."""
    if version is not None:
        write(str(path / "VERSION"), f"{version}\n".encode())
    if manifest:
        write(str(path / "MANIFEST.sha256"), b"")
    write(str(path / "sd" / "f"), b"12345")


def obj_folder(path):
    """A folder as the compile leaves it: objects, an unfinished x.o.tmp and the temporary file of a clang that was
    killed; 5 bytes."""
    write(str(path / "recomp_0000.o"), b"123")
    write(str(path / "recomp_0001.o.tmp"), b"45")
    write(str(path / "recomp_0002.o-f4a8c7dd.tmp.tmp"), b"")


def test_prune_names_and_keeps(tmp_path):
    work = tmp_path / "work"
    keep_kit, keep_obj = work / "kit" / "v3", work / "obj" / obj_name()
    kit_folder(keep_kit, "v3")
    kit_folder(work / "kit" / "v1", "v1")
    kit_folder(work / "kit" / "v2.tmp", "v2")
    kit_folder(work / "kit" / "a b", "a b")   # not a version's name
    for d in (keep_obj, work / "obj" / obj_name("d" * 16), work / "obj" / obj_name(debug=True),
              work / "obj" / "not-an-obj-folder"):
        obj_folder(d)
    for d in (work / "lift" / "x", work / "link"):
        write(str(d / "f"), b"12345")
    logs = []
    assert prune.prune_work(str(work), str(keep_kit), str(keep_obj), log=logs.append) == 4 * 5 + 2 * len("v1\n")
    assert sorted(os.listdir(work / "kit")) == ["a b", "v3"]
    assert sorted(os.listdir(work / "obj")) == sorted([obj_name(), "not-an-obj-folder"])
    assert sorted(os.listdir(work)) == ["kit", "lift", "link", "obj"]
    assert len(logs) == 4 and all(m.startswith("removed ") for m in logs), logs
    # a work folder without kit/ or obj/ (a folder kit, a first build that failed early): nothing to do
    assert prune.prune_work(str(tmp_path / "empty"), None, None, log=logs.append) == 0 and len(logs) == 4


def test_prune_leaves_a_players_lookalike_folders(tmp_path):
    """--work may be a player's own folder: a folder there named as the builder names its folders, but not holding
    what the builder puts there, stays (fix round 1). A kit folder is the builder's when its VERSION says its name; an
    unfinished <VERSION>.tmp when its VERSION says <VERSION> or it holds MANIFEST.sha256; an object folder when it
    holds only *.o and *.o.tmp files."""
    work = tmp_path / "work"
    kit_folder(work / "kit" / "v9", "v9")                         # this build's
    kit_folder(work / "kit" / "backup")                           # no VERSION
    kit_folder(work / "kit" / "v1-notes", "v1")                   # VERSION names another kit
    kit_folder(work / "kit" / "old.tmp")                          # an unpack's name, neither VERSION nor manifest
    kit_folder(work / "kit" / "v2.tmp", "v1")                     # VERSION names another kit
    write(str(work / "kit" / "v3" / "VERSION" / "x"), b"v3")      # VERSION a folder, not the kit's file
    kit_folder(work / "kit" / "v5.tmp", manifest=True)            # unfinished: the manifest came first
    kit_folder(work / "kit" / "v6.tmp", "v6")                     # unfinished: VERSION came first
    kit_folder(work / "kit" / "v7", "v7")                         # an older kit
    write(str(work / "kit" / "v8" / "VERSION"), b"\xff\xfe")      # not text
    obj_folder(work / "obj" / obj_name())                         # this build's
    mine = work / "obj" / obj_name("d" * 16)
    obj_folder(mine)
    write(str(mine / "notes.txt"), b"mine")                       # a file the compile never writes
    sub = work / "obj" / obj_name("e" * 16)
    obj_folder(sub)
    write(str(sub / "deeper" / "x.o"), b"o")                      # a folder the compile never makes
    (work / "obj" / obj_name("f" * 16)).mkdir()                   # empty (made, then the compile failed): the builder's
    obj_folder(work / "obj" / obj_name(debug=True))               # older objects
    logs = []
    prune.prune_work(str(work), str(work / "kit" / "v9"), str(work / "obj" / obj_name()), log=logs.append)
    assert sorted(os.listdir(work / "kit")) == ["backup", "old.tmp", "v1-notes", "v2.tmp", "v3", "v8", "v9"], logs
    assert sorted(os.listdir(work / "obj")) == sorted([obj_name(), obj_name("d" * 16), obj_name("e" * 16)]), logs
    assert (mine / "notes.txt").is_file() and (sub / "deeper" / "x.o").is_file()
    assert sorted(os.path.basename(m.split(" (")[0]) for m in logs) == sorted(
        ["v5.tmp", "v6.tmp", "v7", obj_name("f" * 16), obj_name(debug=True)]), logs


def test_prune_follows_no_link(tmp_path):
    """A link named as the builder names its folders (or kit/ itself a link) is not followed: what it points at
    stays."""
    outside = tmp_path / "outside"
    write(str(outside / "precious"))
    work = tmp_path / "work"
    (work / "obj").mkdir(parents=True)
    try:
        os.symlink(str(outside), str(work / "obj" / obj_name("d" * 16)), target_is_directory=True)
        os.symlink(str(outside), str(work / "kit"), target_is_directory=True)
    except OSError as e:   # Windows without the symlink privilege
        pytest.skip(f"no symlinks here: {e}")
    logs = []
    assert prune.prune_work(str(work), None, str(work / "obj" / obj_name()), log=logs.append) == 0
    assert (outside / "precious").is_file() and os.path.islink(work / "obj" / obj_name("d" * 16)), logs
    assert logs == []


def test_prune_failure_is_logged_and_skipped(tmp_path, monkeypatch):
    """A folder that cannot be removed (Windows: a file in use) is said and left; the others still go; no error."""
    work = tmp_path / "work"
    for v in ("v1", "v2", "v3"):
        kit_folder(work / "kit" / v, v)
    real = prune.shutil.rmtree

    def rmtree(path, *a, **k):
        if os.path.basename(path) == "v1":
            raise PermissionError(13, "The process cannot access the file because it is being used by another process")
        return real(path, *a, **k)

    monkeypatch.setattr(prune.shutil, "rmtree", rmtree)
    logs = []
    prune.prune_work(str(work), str(work / "kit" / "v3"), None, log=logs.append)
    assert sorted(os.listdir(work / "kit")) == ["v1", "v3"]
    assert logs[0] == (f"{work / 'kit' / 'v1'} (an older kit, unpacked) could not be removed (The process cannot "
                       "access the file because it is being used by another process): left for the next build"), logs
    assert logs[1].startswith(f"removed {work / 'kit' / 'v2'} ")


@pytest.mark.skipif(sys.platform == "win32", reason="a folder's permissions do not stop its removal on Windows")
def test_build_succeeds_when_a_removal_fails(install, llvm_dir, tmp_path, monkeypatch):
    v1, v2 = kits(tmp_path)
    work = tmp_path / "out" / ".work"
    assert build(v1, install, tmp_path, llvm_dir) == 0
    (work / "kit" / "v1" / "sd").chmod(0o500)   # its files cannot be unlinked
    try:
        assert build(v2, install, tmp_path, llvm_dir) == 0
    finally:
        (work / "kit" / "v1" / "sd").chmod(0o700)
    log = log_lines(tmp_path)
    assert any(x.startswith(f"[builder] work: {work / 'kit' / 'v1'} (an older kit, unpacked) could not be removed (")
               for x in log), log
    assert log[-1].startswith("[builder] done in ")
