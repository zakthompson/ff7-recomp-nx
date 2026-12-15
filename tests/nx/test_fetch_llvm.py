"""tools/nx/fetch_llvm.py: the minimum of an LLVM release (clang, ld.lld, clang's headers, the licence), checked against
tools/release/llvm.json's sha256, on a small fake release archive (no download)."""
import hashlib
import importlib.util
import io
import json
import os
import tarfile

import pytest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
_spec = importlib.util.spec_from_file_location("fetch_llvm", os.path.join(ROOT, "tools", "nx", "fetch_llvm.py"))
fetch_llvm = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(fetch_llvm)

LICENSE = b"Apache License v2.0 with LLVM Exceptions (stand-in)\n"


def sha(b):
    return hashlib.sha256(b).hexdigest()


def make_archive(path, top, members):
    """members: {rel: bytes, or ("link", target), or None for a folder}."""
    with tarfile.open(path, "w:xz", preset=0) as tf:
        for rel, v in members.items():
            info = tarfile.TarInfo(f"{top}/{rel}")
            if v is None:
                info.type, info.mode = tarfile.DIRTYPE, 0o755
                tf.addfile(info)
            elif isinstance(v, tuple):
                info.type, info.linkname = tarfile.SYMTYPE, v[1]
                tf.addfile(info)
            else:
                info.size, info.mode = len(v), 0o755
                tf.addfile(info, io.BytesIO(v))
    with open(path, "rb") as f:
        return sha(f.read())


UNIX = {"bin/": None, "bin/clang": ("link", "clang-23"), "bin/clang-23": b"clang binary", "bin/ld.lld": ("link", "lld"),
        "bin/lld": b"lld binary", "bin/llvm-ar": b"not wanted", "lib/clang/23/include/": None,
        "lib/clang/23/include/stddef.h": b"/* stddef */", "lib/clang/23/include/arm_neon.h": b"/* neon */",
        "lib/libLLVM.so": b"not wanted"}
WINDOWS = {"bin/clang.exe": b"clang exe", "bin/ld.lld.exe": b"lld exe", "bin/lld.exe": b"lld exe",
           "bin/llvm-ar.exe": b"not wanted", "lib/clang/23/include/stddef.h": b"/* stddef */"}


@pytest.fixture
def release(tmp_path):
    """A manifest like tools/release/llvm.json for two fake archives; returns (manifest path, {os: archive})."""
    lic = tmp_path / "LICENSE.TXT"
    lic.write_bytes(LICENSE)
    archives = {"linux-x64": str(tmp_path / "LLVM-Linux.tar.xz"), "windows-x64": str(tmp_path / "LLVM-win.tar.xz")}
    m = {"version": "23.1.5", "release": "https://example.invalid/llvm", "headers": "lib/clang/23/include",
         "license": {"url": lic.as_uri(), "sha256": sha(LICENSE)},
         "assets": {
             "linux-x64": {"url": "https://example.invalid/linux.tar.xz", "top": "LLVM-Linux",
                           "sha256": make_archive(archives["linux-x64"], "LLVM-Linux", UNIX),
                           "files": {"bin/clang": "bin/clang", "bin/clang-23": "bin/clang-23",
                                     "bin/ld.lld": "bin/ld.lld", "bin/lld": "bin/lld"}},
             "windows-x64": {"url": "https://example.invalid/win.tar.xz", "top": "LLVM-win",
                             "sha256": make_archive(archives["windows-x64"], "LLVM-win", WINDOWS),
                             "files": {"bin/clang.exe": "bin/clang.exe", "bin/lld.exe": "bin/ld.lld.exe"}}}}
    for a in m["assets"].values():
        a["size"] = None
    mp = tmp_path / "llvm.json"
    mp.write_text(json.dumps(m))
    return str(mp), archives


def tree(d):
    out = {}
    for dp, dn, fn in os.walk(d):
        for n in fn + [x for x in dn if os.path.islink(os.path.join(dp, x))]:
            p = os.path.join(dp, n)
            rel = os.path.relpath(p, d).replace(os.sep, "/")
            out[rel] = ("link", os.readlink(p)) if os.path.islink(p) else open(p, "rb").read()
    return out


def test_unpacks_the_minimum(release, tmp_path):
    manifest, archives = release
    dest = tmp_path / "llvm"
    assert fetch_llvm.main(["--os", "linux-x64", "--dest", str(dest), "--archive", archives["linux-x64"],
                            "--manifest", manifest]) == 0
    got = tree(dest)
    assert got.pop(fetch_llvm.STAMP).startswith(b"linux-x64 ")
    assert got == {"bin/clang": ("link", "clang-23"), "bin/clang-23": b"clang binary", "bin/ld.lld": ("link", "lld"),
                   "bin/lld": b"lld binary", "lib/clang/23/include/stddef.h": b"/* stddef */",
                   "lib/clang/23/include/arm_neon.h": b"/* neon */", "LICENSE.TXT": LICENSE}
    assert os.access(dest / "bin" / "clang-23", os.X_OK)
    assert os.path.isfile(archives["linux-x64"])   # an --archive given is the caller's: kept


def test_windows_lld_becomes_ld_lld_exe(release, tmp_path):
    manifest, archives = release
    dest = tmp_path / "llvm"
    assert fetch_llvm.main(["--os", "windows-x64", "--dest", str(dest), "--archive", archives["windows-x64"],
                            "--manifest", manifest]) == 0
    got = tree(dest)
    got.pop(fetch_llvm.STAMP)
    assert got == {"bin/clang.exe": b"clang exe", "bin/ld.lld.exe": b"lld exe",
                   "lib/clang/23/include/stddef.h": b"/* stddef */", "LICENSE.TXT": LICENSE}


def test_wrong_sha256_refused_nothing_written(release, tmp_path, capsys):
    manifest, archives = release
    with open(archives["linux-x64"], "ab") as f:
        f.write(b"tampered")
    dest = tmp_path / "llvm"
    assert fetch_llvm.main(["--os", "linux-x64", "--dest", str(dest), "--archive", archives["linux-x64"],
                            "--manifest", manifest]) == 1
    assert "sha256" in capsys.readouterr().err
    assert not dest.exists() and not os.path.exists(str(dest) + ".tmp")


def test_second_run_keeps_the_fetched_llvm(release, tmp_path, capsys):
    manifest, archives = release
    dest = tmp_path / "llvm"
    argv = ["--os", "linux-x64", "--dest", str(dest), "--archive", archives["linux-x64"], "--manifest", manifest]
    assert fetch_llvm.main(argv) == 0
    stamp = os.stat(dest / "bin" / "clang-23").st_mtime_ns
    capsys.readouterr()
    os.remove(archives["linux-x64"])   # not read again
    assert fetch_llvm.main(argv) == 0
    assert "already there" in capsys.readouterr().out
    assert os.stat(dest / "bin" / "clang-23").st_mtime_ns == stamp


def test_missing_member_refused(release, tmp_path, capsys):
    manifest, archives = release
    m = json.load(open(manifest))
    m["assets"]["linux-x64"]["files"]["bin/clang-24"] = "bin/clang-24"
    with open(manifest, "w") as f:
        json.dump(m, f)
    dest = tmp_path / "llvm"
    assert fetch_llvm.main(["--os", "linux-x64", "--dest", str(dest), "--archive", archives["linux-x64"],
                            "--manifest", manifest]) == 1
    assert "bin/clang-24" in capsys.readouterr().err and not dest.exists()


def test_the_real_manifest_names_three_assets():
    with open(os.path.join(ROOT, "tools", "release", "llvm.json")) as f:
        m = json.load(f)
    assert sorted(m["assets"]) == ["linux-x64", "macos-arm64", "windows-x64"]
    for name, a in m["assets"].items():
        assert a["url"].startswith(f"https://github.com/llvm/llvm-project/releases/download/llvmorg-{m['version']}/")
        assert len(a["sha256"]) == 64 and a["top"] and a["url"].endswith(".tar.xz")
        exe = ".exe" if name == "windows-x64" else ""
        assert set(a["files"].values()) >= {f"bin/clang{exe}", f"bin/ld.lld{exe}"}
    assert m["headers"] == f"lib/clang/{m['version'].split('.')[0]}/include"


def test_refuses_non_empty_dest_without_stamp(release, tmp_path, capsys):
    """A slip like --dest . or --dest ~/tools must not delete that folder: only a folder holding .fetched is replaced."""
    manifest, archives = release
    dest = tmp_path / "tools"
    (dest / "mine").mkdir(parents=True)
    (dest / "mine" / "notes.txt").write_text("keep me\n")
    assert fetch_llvm.main(["--os", "linux-x64", "--dest", str(dest), "--archive", archives["linux-x64"],
                            "--manifest", manifest]) == 1
    err = capsys.readouterr().err
    assert str(dest) in err and fetch_llvm.STAMP in err
    assert (dest / "mine" / "notes.txt").read_text() == "keep me\n" and sorted(os.listdir(dest)) == ["mine"]
    assert not os.path.exists(str(dest) + ".tmp")


def test_empty_dest_is_used(release, tmp_path):
    manifest, archives = release
    dest = tmp_path / "llvm"
    dest.mkdir()
    assert fetch_llvm.main(["--os", "linux-x64", "--dest", str(dest), "--archive", archives["linux-x64"],
                            "--manifest", manifest]) == 0
    assert (dest / "bin" / "clang-23").is_file()


def test_replaces_stamped_dest(release, tmp_path):
    """A folder this script fetched (another asset here) is replaced whole: nothing of the old one stays."""
    manifest, archives = release
    dest = tmp_path / "llvm"
    assert fetch_llvm.main(["--os", "windows-x64", "--dest", str(dest), "--archive", archives["windows-x64"],
                            "--manifest", manifest]) == 0
    assert (dest / "bin" / "clang.exe").is_file()
    assert fetch_llvm.main(["--os", "linux-x64", "--dest", str(dest), "--archive", archives["linux-x64"],
                            "--manifest", manifest]) == 0
    got = tree(dest)
    assert got.pop(fetch_llvm.STAMP).startswith(b"linux-x64 ")
    assert "bin/clang.exe" not in got and got["bin/clang-23"] == b"clang binary"


@pytest.mark.parametrize("bad", ["lib/clang/23/include/../../../../evil.h", "../evil.h",
                                 "lib/clang/23/include/C:evil.h"])
def test_member_outside_its_folder_refused(bad, release, tmp_path, capsys):
    """A member path with a .. part (top/../x) or a ':' (a Windows drive or stream) is refused; nothing is written."""
    manifest, _ = release
    archive = str(tmp_path / "bad.tar.xz")
    m = json.load(open(manifest))
    m["assets"]["linux-x64"]["sha256"] = make_archive(archive, "LLVM-Linux", dict(UNIX, **{bad: b"evil"}))
    with open(manifest, "w") as f:
        json.dump(m, f)
    dest = tmp_path / "out" / "llvm"
    assert fetch_llvm.main(["--os", "linux-x64", "--dest", str(dest), "--archive", archive,
                            "--manifest", manifest]) == 1
    assert "not a plain path" in capsys.readouterr().err
    assert not dest.exists() and not os.path.exists(str(dest) + ".tmp")
    assert not [p for p in tmp_path.rglob("evil.h")]
