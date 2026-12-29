"""builder/ff7nx/toolchain.py: finding the bundled LLVM (--llvm, $FF7NX_LLVM, the app folder's llvm/), its version and
linker flavour, the kit's TOOLCHAIN compared (warnings only), and the message for a clang macOS will not run."""
import os
import subprocess

import pytest

from conftest import EXE, fake_ld, make_fake_llvm, tool, unrunnable, write
from ff7nx import toolchain
from ff7nx.compile import CompileError, CompilerBlocked, compile_guest
from ff7nx.kit import open_kit
from ff7nx.toolchain import ToolBlocked, ToolchainError, compare, find_toolchain


@pytest.fixture
def app(tmp_path, monkeypatch):
    """The builder's app folder (Task 12's frozen.app_dir), empty: no llvm/ in it unless a test puts one there."""
    d = tmp_path / "app"
    d.mkdir()
    monkeypatch.setattr(toolchain, "app_dir", lambda: str(d))
    return d


def test_find_toolchain_order(tmp_path, app):
    a = make_fake_llvm(tmp_path / "a", "23.1.5")
    b = make_fake_llvm(tmp_path / "b", "23.1.4")
    c = make_fake_llvm(app, "23.1.3")   # <app>/llvm
    tc = find_toolchain({"FF7NX_LLVM": b}, a)
    assert (tc.llvm_dir, tc.llvm_version, tc.ld_flavour) == (a, "23.1.5", "lld")
    assert tc.clang == tool(a, "clang") and tc.ld == tool(a, "ld.lld")
    tc = find_toolchain({"FF7NX_LLVM": b}, None)
    assert (tc.llvm_dir, tc.llvm_version) == (b, "23.1.4")
    tc = find_toolchain({}, None)
    assert (tc.llvm_dir, tc.llvm_version) == (c, "23.1.3")


def test_missing_llvm_message(app):
    with pytest.raises(ToolchainError) as e:
        find_toolchain({}, None)
    msg = str(e.value)
    assert "--llvm" in msg and "$FF7NX_LLVM" in msg and str(app / "llvm") in msg, msg


def test_named_llvm_without_clang_is_refused_not_skipped(tmp_path, app):
    """An LLVM named by --llvm or $FF7NX_LLVM is the one used: when it lacks clang the builder says so, and does not
    fall back to another."""
    make_fake_llvm(app)
    with pytest.raises(ToolchainError) as e:
        find_toolchain({}, str(tmp_path / "nope"))
    assert f"--llvm {tmp_path / 'nope'}" in str(e.value) and os.path.join("bin", "clang") in str(e.value)
    with pytest.raises(ToolchainError, match=r"\$FF7NX_LLVM"):
        find_toolchain({"FF7NX_LLVM": str(tmp_path / "nope")}, None)


def test_ld_flavour_gnu(tmp_path):
    llvm = make_fake_llvm(tmp_path, ld_flavour="gnu")
    assert find_toolchain({}, llvm).ld_flavour == "gnu"


def test_unknown_linker_refused(tmp_path):
    llvm = make_fake_llvm(tmp_path)
    fake_ld(os.path.join(llvm, "bin", "ld.lld"), version="mystery linker 1.0")
    with pytest.raises(ToolchainError, match="neither LLD nor GNU ld"):
        find_toolchain({}, llvm)


def test_clang_not_runnable_refused(tmp_path):
    llvm = make_fake_llvm(tmp_path)
    unrunnable(tool(llvm, "clang"))
    with pytest.raises(ToolchainError, match=r"clang(\.exe)? could not be run"):
        find_toolchain({}, llvm)


def test_builtin_headers_missing_refused(tmp_path):
    llvm = make_fake_llvm(tmp_path)
    os.remove(os.path.join(llvm, "lib", "clang", "23", "include", "stddef.h"))
    with pytest.raises(ToolchainError, match=r"lib/clang/23/include"):
        find_toolchain({}, llvm)


def test_compare_warns_never_raises(tmp_path):
    tc = find_toolchain({}, make_fake_llvm(tmp_path, "23.1.4"))
    assert compare(tc, {"llvm": "23.1.4", "target": "aarch64-none-elf"}) == []
    w = compare(tc, {"llvm": "23.1.5", "target": "aarch64-none-elf"})
    assert len(w) == 1 and "23.1.4" in w[0] and "23.1.5" in w[0], w


def test_compare_names_a_gnu_linker(tmp_path):
    tc = find_toolchain({}, make_fake_llvm(tmp_path, ld_flavour="gnu"))
    w = compare(tc, {"llvm": tc.llvm_version})
    assert len(w) == 1 and "GNU ld" in w[0], w


def fake_popen(code=0, error=None):
    """compile.py's subprocess.Popen for a compiler that ends with code (-9: SIGKILL) at once, or can't start (error
    raised)."""
    class Popen:
        def __init__(self, cmd, **kw):
            if error:
                raise error
            self.returncode = None

        def communicate(self):
            self.returncode = code
            return "", None

        def kill(self):
            pass

    return Popen


@pytest.mark.parametrize("how", ["killed", "denied"])
def test_quarantined_clang_message(how, tmp_path, kit_dir, llvm_dir, monkeypatch):
    """macOS kills (SIGKILL) or refuses (EPERM) a quarantined binary from an unsigned download: the error says how to
    clear the quarantine on the package folder."""
    kit = open_kit(kit_dir, str(tmp_path / "work"))
    tc = find_toolchain({}, llvm_dir)
    gen = tmp_path / "gen"
    write(str(gen / "recomp_0000.c"), b"int f;\n")

    monkeypatch.setattr("ff7nx.compile.subprocess.Popen",
                        fake_popen(-9, PermissionError(1, "Operation not permitted") if how == "denied" else None))
    monkeypatch.setattr("sys.platform", "darwin")
    with pytest.raises(CompileError) as e:
        compile_guest(kit, tc, str(gen), str(tmp_path / "obj"), 1, False)
    msg = str(e.value)
    assert "recomp_0000.c" in msg and f'xattr -dr com.apple.quarantine "{toolchain.package_dir(tc)}"' in msg, msg
    if how == "killed":   # mid-compile, memory pressure is the likelier cause: said first, on its own line
        assert "\n  | macOS may have blocked it, or the system ran short of memory" in msg, msg


def test_quarantined_clang_found_at_toolchain_time(tmp_path, monkeypatch):
    llvm = make_fake_llvm(tmp_path)
    monkeypatch.setattr("ff7nx.toolchain.subprocess.run",
                        lambda cmd, **kw: subprocess.CompletedProcess(cmd, -9, stdout="", stderr=""))
    monkeypatch.setattr(toolchain, "_exe", lambda name: name + EXE)   # this host's names: only the message is macOS's
    monkeypatch.setattr("sys.platform", "darwin")
    with pytest.raises(ToolchainError, match="xattr -dr com.apple.quarantine"):
        find_toolchain({}, llvm)


def test_killed_clang_elsewhere_has_no_xattr_hint(tmp_path, kit_dir, llvm_dir, monkeypatch):
    kit = open_kit(kit_dir, str(tmp_path / "work"))
    tc = find_toolchain({}, llvm_dir)
    gen = tmp_path / "gen"
    write(str(gen / "recomp_0000.c"), b"int f;\n")
    monkeypatch.setattr("ff7nx.compile.subprocess.Popen", fake_popen(-9))
    monkeypatch.setattr("sys.platform", "linux")
    with pytest.raises(CompileError) as e:
        compile_guest(kit, tc, str(gen), str(tmp_path / "obj"), 1, False)
    assert "signal 9" in str(e.value) and "xattr" not in str(e.value)


@pytest.mark.parametrize("error,code,kind", [
    (PermissionError(13, "Permission denied"), None, ToolBlocked), (OSError(22, "a virus"), None, ToolBlocked),
    (None, -9, ToolBlocked),
    (OSError(8, "Exec format error"), None, ToolchainError),   # not a program: a damaged package
    (None, -6, ToolchainError), (None, 1, ToolchainError),     # a library it needs is missing
])
def test_a_refused_llvm_is_told_from_an_incomplete_one(error, code, kind, tmp_path, monkeypatch):
    llvm = make_fake_llvm(tmp_path)

    def run(cmd, **kw):
        if error:
            raise error
        return subprocess.CompletedProcess(cmd, code, stdout="", stderr="")

    monkeypatch.setattr("ff7nx.toolchain.subprocess.run", run)
    with pytest.raises(ToolchainError) as e:
        find_toolchain({}, llvm)
    assert type(e.value) is kind


@pytest.mark.parametrize("error,code,kind", [
    (PermissionError(13, "Permission denied"), None, CompilerBlocked), (None, -9, CompilerBlocked),
    (None, -11, CompileError), (None, 1, CompileError)])   # a crash of clang's own, an error in the code
def test_a_blocked_compiler_is_told_from_a_failed_one(error, code, kind, tmp_path, kit_dir, llvm_dir, monkeypatch):
    kit, tc = open_kit(kit_dir, str(tmp_path / "work")), find_toolchain({}, llvm_dir)
    write(str(tmp_path / "gen" / "recomp_0000.c"), b"int f;\n")
    monkeypatch.setattr("ff7nx.compile.subprocess.Popen", fake_popen(code, error))
    with pytest.raises(CompileError) as e:
        compile_guest(kit, tc, str(tmp_path / "gen"), str(tmp_path / "obj"), 1, False)
    assert type(e.value) is kind
