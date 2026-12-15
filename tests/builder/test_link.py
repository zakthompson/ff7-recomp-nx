"""builder/ff7nx/link.py: ld.lld with the kit's final.args, the NRO written in Python (nro.py), the .text hash from
elf.py, and the guard against a game object that calls a name the runtime block wraps; on a fake kit and fakecc.py."""
import os
import shutil
import struct
import subprocess
import sys

import pytest

from conftest import NRO_DATA, fakecc_calls, make_fake_kit, make_fake_llvm, write
from fakecc import fake_object
from ff7nx import link as linkmod
from ff7nx.elf import text_sha256
from ff7nx.kit import link_cmd, open_kit
from ff7nx.link import LinkError, link_nro
from ff7nx.nro import write_nro
from ff7nx.toolchain import find_toolchain


def obj(path, payload=b"guest\n"):
    write(str(path), fake_object(payload))
    return str(path)


@pytest.fixture
def ran(monkeypatch):
    """Every command run from here on (subprocess.run is one module: clear it before the call watched)."""
    calls = []
    real = subprocess.run

    def run(cmd, *a, **k):
        calls.append(cmd)
        return real(cmd, *a, **k)

    monkeypatch.setattr(linkmod.subprocess, "run", run)
    return calls


@pytest.mark.parametrize("romfs", [True, False])
def test_link_uses_final_args_and_nro_writer(romfs, tmp_path, llvm_dir, ran):
    kit = open_kit(make_fake_kit(tmp_path, romfs=romfs), str(tmp_path / "work"))
    tc = find_toolchain({}, llvm_dir)
    ran.clear()
    lr = link_nro(kit, tc, [obj(tmp_path / "g.o")], str(tmp_path / "link"))
    assert [c[0] for c in ran] == [tc.ld]   # no nacptool, elf2nro or objcopy
    (cmd,) = [c[1:] for c in fakecc_calls(llvm_dir, "ld.lld")]
    assert cmd[0] == "--rsp-quoting=posix"
    # the kit's args are "@KIT@/link/...": on Windows the substituted path mixes \ and /, which clang and ld.lld take
    assert os.path.normpath(cmd[cmd.index("-T") + 1]) == os.path.join(kit.root, "link", "switch.ld")
    assert not [a for a in cmd if a.startswith(("--wrap", "-Wl,"))], cmd   # the final link never wraps
    assert cmd[-1] == "@" + os.path.join(str(tmp_path / "link"), "guest.rsp")
    ref = str(tmp_path / "ref.nro")
    write_nro(os.path.join(NRO_DATA, "tiny.elf"), ref, os.path.join(kit.root, "sd", "icon.jpg"),
              os.path.join(kit.root, "nro", "ff7-recomp-nx.nacp"),
              os.path.join(kit.root, "nro", "romfs.bin") if romfs else None)
    with open(lr.nro, "rb") as a, open(ref, "rb") as b:
        assert a.read() == b.read()
    assert lr.text_sha256 == text_sha256(os.path.join(NRO_DATA, "tiny.elf"))
    with open(lr.nro, "rb") as f:
        b = f.read()
    end, = struct.unpack_from("<I", b, 0x18)
    assert (struct.unpack_from("<Q", b, end + 0x30)[0] > 0) == romfs   # the ASET romfs size


def test_relink_same_bytes_keeps_the_nro(tmp_path, kit_dir, llvm_dir):
    kit = open_kit(kit_dir, str(tmp_path / "work"))
    tc = find_toolchain({}, llvm_dir)
    objs = [obj(tmp_path / "g.o")]
    first = link_nro(kit, tc, objs, str(tmp_path / "link"))
    stamp = os.stat(first.nro).st_mtime_ns
    second = link_nro(kit, tc, objs, str(tmp_path / "link"))
    assert first.changed and not second.changed and os.stat(second.nro).st_mtime_ns == stamp
    assert not os.path.exists(second.nro + ".tmp")


def test_link_refuses_wrapped_guest_ref(tmp_path, kit_dir, llvm_dir):
    """The final link does not wrap (the block's references were wrapped at the -r step), so a game object calling
    exit directly would skip __wrap_exit: refused before the link runs."""
    kit = open_kit(kit_dir, str(tmp_path / "work"))
    tc = find_toolchain({}, llvm_dir)
    bad = str(tmp_path / "recomp_0007.o")
    shutil.copyfile(os.path.join(NRO_DATA, "tiny-undef-exit.o"), bad)
    with pytest.raises(LinkError) as e:
        link_nro(kit, tc, [obj(tmp_path / "g.o"), bad], str(tmp_path / "link"))
    msg = str(e.value)
    assert "recomp_0007.o" in msg and "exit" in msg and "link/WRAPPED" in msg, msg
    assert not fakecc_calls(llvm_dir, "ld.lld")


def test_link_refuses_an_object_that_is_not_elf(tmp_path, kit_dir, llvm_dir):
    kit = open_kit(kit_dir, str(tmp_path / "work"))
    tc = find_toolchain({}, llvm_dir)
    bad = tmp_path / "recomp_0001.o"
    write(str(bad), b"not an object")
    with pytest.raises(LinkError, match="recomp_0001.o"):
        link_nro(kit, tc, [str(bad)], str(tmp_path / "link"))


def test_link_rsp_round_trips_spaces_and_unicode(tmp_path, kit_dir, llvm_dir):
    """Review Focus 3: the response file reaches ld.lld whole on every host (--rsp-quoting=posix: Windows' lld would
    read Windows quoting otherwise, and lose the backslashes of a Windows path)."""
    kit = open_kit(kit_dir, str(tmp_path / "work"))
    tc = find_toolchain({}, llvm_dir)
    if sys.platform == "win32":   # the path's own backslashes (a name cannot hold " or \\ on Windows)
        dirs = [tmp_path / "Users" / "José" / "a b", tmp_path / "a & (q)", tmp_path / "it's"]
    else:
        dirs = [tmp_path / "C:\\Games\\José\\a b", tmp_path / 'a "q"', tmp_path / "it's"]
    objs = [obj(d / n) for d, n in zip(dirs, ("recomp_0000.o", "x.o", "y.o"))]
    link_nro(kit, tc, objs, str(tmp_path / "link"))
    (read,) = [c[1:] for c in fakecc_calls(llvm_dir, "ld.lld.rsp")]
    assert read == objs
    assert "--rsp-quoting=posix" in fakecc_calls(llvm_dir, "ld.lld")[0]


def test_rsp_quoting_only_for_lld(tmp_path, kit_dir):
    """A GNU ld fallback reads GNU quoting natively and does not know --rsp-quoting."""
    kit = open_kit(kit_dir, str(tmp_path / "work"))
    gnu = find_toolchain({}, make_fake_llvm(tmp_path, name="gnu", ld_flavour="gnu"))
    lld = find_toolchain({}, make_fake_llvm(tmp_path, name="lld"))
    assert "--rsp-quoting=posix" not in link_cmd(kit, gnu, "/w/guest.rsp", "/w/ff7")
    assert link_cmd(kit, lld, "/w/guest.rsp", "/w/ff7")[:2] == [lld.ld, "--rsp-quoting=posix"]


def test_link_failure_shows_the_linker_tail(tmp_path, kit_dir, llvm_dir, monkeypatch):
    kit = open_kit(kit_dir, str(tmp_path / "work"))
    tc = find_toolchain({}, llvm_dir)
    gone = obj(tmp_path / "gone.o")
    real = linkmod.write_rsp

    def rsp_then_remove(objs, path):   # the object vanishes after the guard read it: ld.lld cannot open it
        real(objs, path)
        os.remove(gone)

    monkeypatch.setattr(linkmod, "write_rsp", rsp_then_remove)
    with pytest.raises(LinkError) as e:
        link_nro(kit, tc, [gone], str(tmp_path / "link"))
    assert "the link failed (exit 1)" in str(e.value) and "cannot open" in str(e.value)
    assert not os.path.exists(os.path.join(str(tmp_path / "link"), "ff7-recomp-nx.elf"))
