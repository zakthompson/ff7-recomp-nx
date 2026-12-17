"""builder/ff7nx/kit.py: opening a kit (zip or folder, the manifest checked on every open) and its templates."""
import os
import re
import sys
import zipfile

import pytest

from conftest import make_fake_kit, tool, write
from ff7nx import kitformat
from ff7nx.kit import KitError, compile_cmd, link_cmd, open_kit, substitute
from ff7nx.toolchain import find_toolchain

TOKEN = re.compile(r"@(KIT|GEN|DEVKITPRO|GUEST_RSP|OUT)@")
OLD_KIT = ("this kit is for the devkitPro builder (kit format 1); use the builder that came with it, or a newer kit")


def zip_kit(kit, zpath):
    with zipfile.ZipFile(zpath, "w", zipfile.ZIP_DEFLATED) as z:
        for dp, _, fn in os.walk(kit):
            for n in sorted(fn):
                full = os.path.join(dp, n)
                z.write(full, os.path.relpath(full, kit).replace(os.sep, "/"))
    return zpath


def flip(path, at=0):
    with open(path, "r+b") as f:
        f.seek(at)
        b = f.read(1)
        f.seek(at)
        f.write(bytes([b[0] ^ 0xFF]))


def test_open_kit_reads_the_kit(kit_dir, tmp_path):
    kit = open_kit(kit_dir, str(tmp_path / "work"))
    assert kit.root == kit_dir and kit.version == "v0.0.0-test" and kit.nacp_version == "test"
    assert len(kit.liftversion) == 16 and len(kit.compileversion) == 16
    assert kit.toolchain["llvm"] == "23.1.5" and kit.nacp["name"] == "FF7 Recomp NX"
    assert kit.final_args[-1] == "@GUEST_RSP@" and kit.wrapped == frozenset(
        ("exit", "_exit", "abort", "threadCreate", "threadClose", "pthread_create"))
    assert not hasattr(kit, "link_args")
    assert not (tmp_path / "work").exists()   # a folder is used in place


def test_open_kit_verifies_manifest(kit_dir, tmp_path):
    open_kit(kit_dir, str(tmp_path / "work"))
    flip(os.path.join(kit_dir, "link", "runtime.o"))
    with pytest.raises(KitError) as e:
        open_kit(kit_dir, str(tmp_path / "work"))
    assert str(e.value) == ("kit file link/runtime.o does not match its manifest: the kit is damaged; "
                            "download it again")


def test_zip_unpacked_once(kit_dir, tmp_path):
    z = zip_kit(kit_dir, str(tmp_path / "kit.zip"))
    work = tmp_path / "work"
    kit = open_kit(z, str(work))
    assert kit.root == str(work / "kit" / "v0.0.0-test")
    stamp = os.stat(os.path.join(kit.root, kitformat.MANIFEST)).st_mtime_ns
    assert open_kit(z, str(work)).root == kit.root
    assert os.stat(os.path.join(kit.root, kitformat.MANIFEST)).st_mtime_ns == stamp   # not unpacked again


def test_truncated_zip_refused(kit_dir, tmp_path):
    z = zip_kit(kit_dir, str(tmp_path / "kit.zip"))
    with open(z, "r+b") as f:
        f.truncate(os.path.getsize(z) // 2)
    with pytest.raises(KitError, match="download it again"):
        open_kit(z, str(tmp_path / "work"))
    assert not (tmp_path / "work" / "kit" / "v0.0.0-test").exists()


def test_substitute_tokens():
    mapping = {kitformat.KIT: "/k", kitformat.GEN: "/g", kitformat.GUEST_RSP: "@/w/guest.rsp", kitformat.OUT: "/w/ff7"}
    got = substitute(["-I@KIT@/include", "-I@GEN@", "@GUEST_RSP@", "-Map=@OUT@.map", "-O1"], mapping)
    assert got == ["-I/k/include", "-I/g", "@/w/guest.rsp", "-Map=/w/ff7.map", "-O1"]
    assert not any(TOKEN.search(a) for a in got)
    with pytest.raises(KitError, match="@GEN@"):
        substitute(["-I@GEN@"], {kitformat.KIT: "/k"})
    with pytest.raises(KitError, match="@NEWER@"):   # a token this builder does not know: a newer kit
        substitute(["@NEWER@/x"], mapping)


def test_compile_cmd_is_clang(kit_dir, llvm_dir, tmp_path):
    kit = open_kit(kit_dir, str(tmp_path / "work"))
    tc = find_toolchain({}, llvm_dir)
    src, obj = "/gen/recomp_0000.c", "/obj/recomp_0000.o.tmp"
    cmd = compile_cmd(kit, tc, "/gen", src, obj, False)
    assert cmd[0] == tc.clang == tool(llvm_dir, "clang") and cmd[-4:] == ["-c", src, "-o", obj]
    assert cmd[1] == "--target=aarch64-none-elf" and "-nostdlibinc" in cmd
    assert "-g" not in cmd
    assert f"-I{kit_dir}/include" in cmd and "-I/gen" in cmd and f"{kit_dir}/include/newlib" in cmd
    assert not any(TOKEN.search(a) for a in cmd)
    assert "-g" in compile_cmd(kit, tc, "/gen", src, obj, True)


def test_link_cmd_is_ld_lld_with_final_args(kit_dir, llvm_dir, tmp_path):
    kit = open_kit(kit_dir, str(tmp_path / "work"))
    tc = find_toolchain({}, llvm_dir)
    work = str(tmp_path / "work")
    cmd = link_cmd(kit, tc, f"{work}/guest.rsp", f"{work}/ff7-recomp-nx")
    assert cmd[:2] == [tc.ld, "--rsp-quoting=posix"]
    assert cmd[2:] == ["-X", "-T", f"{kit_dir}/link/switch.ld", "-pie", "--gc-sections", "--undefined=main",
                       f"-Map={work}/ff7-recomp-nx.map", "-o", f"{work}/ff7-recomp-nx.elf",
                       f"{kit_dir}/link/module_name.o", f"{kit_dir}/link/runtime.o", f"@{work}/guest.rsp"]
    assert not any(TOKEN.search(a) for a in cmd)


def test_old_kit_refused(tmp_path):
    kit = make_fake_kit(tmp_path, name="kit-v1", format1=True)
    with pytest.raises(KitError) as e:
        open_kit(kit, str(tmp_path / "work"))
    assert str(e.value) == OLD_KIT


def test_unknown_format_refused(tmp_path):
    kit = make_fake_kit(tmp_path, name="kit-v3", extra={"FORMAT": b"3\n"})
    with pytest.raises(KitError, match="kit format 3, which this builder does not read"):
        open_kit(kit, str(tmp_path / "work"))


def test_devkitpro_token_refused(tmp_path):
    from conftest import FINAL_ARGS
    kit = make_fake_kit(tmp_path, name="kit-dkp", final_args=FINAL_ARGS + ["-L@DEVKITPRO@/lib"])
    with pytest.raises(KitError, match="uses the token @DEVKITPRO@, the devkitPro builder's"):
        open_kit(kit, str(tmp_path / "work"))


def test_kit_missing_manifest_refused(tmp_path):
    kit = make_fake_kit(tmp_path)
    os.remove(os.path.join(kit, kitformat.MANIFEST))
    with pytest.raises(KitError, match="MANIFEST.sha256"):
        open_kit(kit, str(tmp_path / "work"))


def test_zip_unpacked_copy_changed_is_unpacked_again(kit_dir, tmp_path):
    z = zip_kit(kit_dir, str(tmp_path / "kit.zip"))
    work = tmp_path / "work"
    kit = open_kit(z, str(work))
    flip(os.path.join(kit.root, "link", "runtime.o"))
    logs = []
    assert open_kit(z, str(work), log=logs.append).root == kit.root
    assert any("no longer matches its manifest" in m and "unpacking" in m for m in logs), logs


def test_zip_of_another_kit_same_version_unpacked_again(kit_dir, tmp_path):
    work = tmp_path / "work"
    open_kit(zip_kit(kit_dir, str(tmp_path / "a.zip")), str(work))
    other = make_fake_kit(tmp_path, llvm="23.1.6", name="kit2")   # rebuilt under the same VERSION
    logs = []
    kit = open_kit(zip_kit(other, str(tmp_path / "b.zip")), str(work), log=logs.append)
    assert kit.toolchain["llvm"] == "23.1.6"
    assert any("holds another kit of version v0.0.0-test" in m for m in logs), logs


@pytest.mark.parametrize("flag", ["-g", "-g0", "-g3", "-ggdb", "-ggdb3", "-gdwarf", "-gdwarf-4", "-gdwarf-5", "-gz",
                                  "-gz=zlib", "-gsplit-dwarf", "-gline-tables-only", "-gcolumn-info",
                                  "-gno-column-info", "-gbtf", "-gctf2"])
def test_compile_cmd_drops_every_debug_form(kit_dir, llvm_dir, tmp_path, flag):
    kit = open_kit(kit_dir, str(tmp_path / "work"))
    kit.compile_args = kit.compile_args + [flag, "-gnu-not-a-debug-flag", "-O1"]
    tc = find_toolchain({}, llvm_dir)
    cmd = compile_cmd(kit, tc, "/gen", "/gen/a.c", "/obj/a.o", False)
    assert flag not in cmd and "-gnu-not-a-debug-flag" in cmd and "-O1" in cmd
    assert flag in compile_cmd(kit, tc, "/gen", "/gen/a.c", "/obj/a.o", True)


@pytest.mark.skipif(sys.platform == "win32", reason="chmod(0) leaves a file readable on Windows")
def test_unreadable_kit_file_names_strerror(tmp_path):
    kit = make_fake_kit(tmp_path)
    p = os.path.join(kit, "link", "final.args")
    os.chmod(p, 0)
    try:
        with pytest.raises(KitError) as e:
            open_kit(kit, str(tmp_path / "work"))
    finally:
        os.chmod(p, 0o644)
    assert "kit file link/final.args could not be read: Permission denied" in str(e.value)
    assert "damaged" not in str(e.value)


def test_missing_kit_file_is_damage(tmp_path):
    kit = make_fake_kit(tmp_path)
    os.remove(os.path.join(kit, "link", "WRAPPED"))
    with pytest.raises(KitError, match="kit file link/WRAPPED is missing: the kit is damaged; download it again"):
        open_kit(kit, str(tmp_path / "work"))


def test_nro_files_manifest_checked(tmp_path, kit_dir):
    open_kit(kit_dir, str(tmp_path / "work"))
    flip(os.path.join(kit_dir, "nro", "romfs.bin"))
    with pytest.raises(KitError) as e:
        open_kit(kit_dir, str(tmp_path / "work"))
    assert str(e.value) == ("kit file nro/romfs.bin does not match its manifest: the kit is damaged; "
                            "download it again")


@pytest.mark.parametrize("rel", ["link/extra.o", "nro/romfs.bin"])
def test_link_or_nro_file_not_in_manifest_refused(tmp_path, rel):
    """link/ and nro/ go into the NRO: a file there the manifest does not list is not the kit's (a stub-launcher kit
    has no romfs.bin; one added later is refused)."""
    kit_dir = make_fake_kit(tmp_path, name="kit-x", romfs=False)
    write(os.path.join(kit_dir, *rel.split("/")), b"added")
    with pytest.raises(KitError, match=rf"kit file {re.escape(rel)} is not in the manifest: the kit is damaged"):
        open_kit(kit_dir, str(tmp_path / "work"))


# ---- S1b Task 7: the kit's console ----
def test_kit_console_from_its_console_file(tmp_path):
    for c in ("switch1", "switch2"):
        logs = []
        kit = open_kit(make_fake_kit(tmp_path, name=c, console=c), str(tmp_path / "work"), log=logs.append)
        assert kit.console == c and kit.console_note is None and logs == []


def test_kit_without_console_file_is_switch2(kit_dir, tmp_path):
    """P11: 0.1.0's kit has no CONSOLE: a Switch 2 kit, and the kit says why (the builder logs it)."""
    kit = open_kit(kit_dir, str(tmp_path / "work"))
    assert kit.console == "switch2"
    assert kit.console_note == "no CONSOLE file: a Switch 2 kit, 0.1.0's format"


@pytest.mark.parametrize("value", [b"switch3\n", b"\n", b"Switch1\n", b"switch1\nswitch2\n"])
def test_kit_unknown_console_refused(value, tmp_path):
    """P11: a CONSOLE that is not one console's key is refused (exit 3 in the builder), never read as Switch 2."""
    kit = make_fake_kit(tmp_path, extra={"CONSOLE": value})
    with pytest.raises(KitError, match=r"^kit file CONSOLE names the console .*, which this builder does not know "
                                       r"\(switch1, switch2\): use the builder that came with this kit$"):
        open_kit(kit, str(tmp_path / "work"))


def test_kits_of_both_consoles_one_version_one_work(tmp_path):
    """Both consoles' kits carry one VERSION and unpack to <work>/kit/<VERSION>/: going from one to the other in the
    same --work unpacks again (logged, their MANIFESTs differ), and the kit opened is the one asked for."""
    work = str(tmp_path / "work")
    z1 = zip_kit(make_fake_kit(tmp_path, name="k1", console="switch1"), str(tmp_path / "kit-switch1-v0.0.0-test.zip"))
    z2 = zip_kit(make_fake_kit(tmp_path, name="k2", console="switch2"), str(tmp_path / "kit-switch2-v0.0.0-test.zip"))
    assert open_kit(z1, work).console == "switch1"
    logs = []
    k = open_kit(z2, work, log=logs.append)
    assert k.console == "switch2" and os.listdir(os.path.join(k.root, "sd", "shaders")) == ["FFNx.flat.vk.frag"]
    assert any("holds another kit of version v0.0.0-test" in m for m in logs), logs
    logs = []
    assert open_kit(z1, work, log=logs.append).console == "switch1"
    assert any("holds another kit of version v0.0.0-test" in m for m in logs), logs


def test_no_kit_names_the_consoles_zip(tmp_path):
    with pytest.raises(KitError, match=r"kit-switch1-<VERSION>\.zip"):
        open_kit(str(tmp_path / "nowhere.zip"), str(tmp_path / "work"), console="switch1")
    with pytest.raises(KitError, match=r"kit-switch2-<VERSION>\.zip"):
        open_kit(str(tmp_path / "nowhere.zip"), str(tmp_path / "work"))
