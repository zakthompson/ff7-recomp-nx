"""tools/release/pe_imports.py: the Windows package's LLVM imports only Windows' own DLLs, and its bundle those and the
ones it holds (.github/actions/freeze runs it on both). Real PE files: distlib's console-script launcher (t64.exe)
everywhere, and this Python on Windows."""
import importlib.util
import os
import shutil
import sys

import pytest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.dont_write_bytecode = True   # the tools' folders stay clean

spec = importlib.util.spec_from_file_location("pe_imports", os.path.join(ROOT, "tools", "release", "pe_imports.py"))
pi = importlib.util.module_from_spec(spec)
spec.loader.exec_module(pi)


@pytest.mark.parametrize("name", ["KERNEL32.dll", "ADVAPI32.dll", "ntdll.dll", "OLEAUT32.dll", "VERSION.dll",
                                  "SHELL32.dll", "ole32.dll", "ucrtbase.dll", "api-ms-win-crt-runtime-l1-1-0.dll",
                                  "API-MS-WIN-CORE-SYNCH-L1-2-0.DLL", "ext-ms-win-ntuser-window-l1-1-0.dll",
                                  "msvcrt.dll", "kernel32"])
def test_system_dlls(name):
    assert pi.system_dll(name)


@pytest.mark.parametrize("name", ["VCRUNTIME140.dll", "VCRUNTIME140_1.dll", "MSVCP140.dll", "vcomp140.dll",
                                  "concrt140.dll", "python312.dll", "libstdc++-6.dll", "LLVM-C.dll", "zlib1.dll",
                                  "api-ms.dll"])
def test_not_system_dlls(name):
    assert not pi.system_dll(name)


def _launcher():
    for pkg, sub in (("distlib", ()), ("pip", ("_vendor", "distlib"))):
        s = importlib.util.find_spec(pkg)
        if s is not None and s.origin:
            p = os.path.join(os.path.dirname(s.origin), *sub, "t64.exe")
            if os.path.isfile(p):
                return p
    pytest.skip("no distlib t64.exe (distlib or pip) to read")


def test_a_pe_with_system_imports_passes(capsys):
    t64 = _launcher()
    assert pi.main([t64]) == 0
    out = capsys.readouterr().out
    assert f"{t64}: imports " in out and "KERNEL32.dll" in out and "not part of Windows" not in out, out


@pytest.mark.skipif(sys.platform != "win32", reason="python.exe, a PE that needs the Visual C++ runtime, on Windows")
def test_the_vc_runtime_fails(capsys):
    assert pi.main([sys.executable]) == 1
    out = capsys.readouterr().out
    assert f"not part of Windows: {sys.executable} needs VCRUNTIME140.dll" in out, out


def test_not_a_pe_fails(tmp_path, capsys):
    p = tmp_path / "clang.exe"
    p.write_bytes(b"#!/bin/sh\n")
    assert pi.main([str(p)]) == 1
    out = capsys.readouterr().out
    assert f"{p}: not read as a PE file" in out and f"not part of Windows: {p} (not read)" in out, out


@pytest.fixture
def bundle(tmp_path, monkeypatch):
    """A bundle whose files import what imported says, by file name."""
    imported = {"app.exe": ["KERNEL32.dll"], "Qt6Core.dll": ["VCRUNTIME140.dll", "d3d11.dll"],
                "QtCore.pyd": ["qt6core.DLL", "python312.dll"], "python312.dll": ["VCRUNTIME140.dll"],
                "vcruntime140.dll": ["KERNEL32.dll"]}
    places = {"app.exe": "", "Qt6Core.dll": "files/PySide6", "QtCore.pyd": "files/PySide6"}
    for n in imported:
        folder = tmp_path / "b" / places.get(n, "files")
        folder.mkdir(parents=True, exist_ok=True)
        (folder / n).write_bytes(b"")
    (tmp_path / "b" / "files" / "notes.txt").write_text("not read")
    monkeypatch.setattr(pi, "imports", lambda path: (imported[os.path.basename(path)], []))
    return tmp_path / "b"


def test_a_bundle_may_need_what_it_holds(bundle, capsys):
    assert pi.main(["--bundle", str(bundle)]) == 0
    out = capsys.readouterr().out
    assert out.count(": imports ") == 5 and "notes.txt" not in out, out


@pytest.mark.parametrize("name", ["vcruntime140.dll", "python312.dll", "Qt6Core.dll"])
def test_a_bundle_without_a_dll_fails(bundle, name, capsys):
    os.remove(next(p for p in bundle.rglob(name)))
    assert pi.main(["--bundle", str(bundle)]) == 1
    assert "not part of Windows, and not in the bundle: " in capsys.readouterr().out


def test_a_bundle_of_two_folders(bundle, tmp_path):
    """PyInstaller writes the builder's program into a folder of its own."""
    (tmp_path / "c").mkdir()
    shutil.move(bundle / "files" / "vcruntime140.dll", tmp_path / "c" / "vcruntime140.dll")
    assert pi.main(["--bundle", str(bundle)]) == 1
    assert pi.main(["--bundle", str(bundle), str(tmp_path / "c")]) == 0


def test_an_empty_bundle_fails(tmp_path, capsys):
    assert pi.main(["--bundle", str(tmp_path)]) == 1
    assert "holds no" in capsys.readouterr().out


def test_usage():
    assert pi.main([]) == 64
    assert pi.main(["--bundle"]) == 64
