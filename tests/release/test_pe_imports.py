"""tools/release/pe_imports.py: the Windows package's LLVM imports only Windows' own DLLs (release.yml runs it on
llvm/bin). Real PE files: distlib's console-script launcher (t64.exe) everywhere, and this Python on Windows."""
import importlib.util
import os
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


def test_usage():
    assert pi.main([]) == 64
