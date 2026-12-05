"""builder/ff7nx/kit.py: opening a kit (zip or folder, the manifest checked on every open) and its templates."""
import os
import re
import zipfile

import pytest

from conftest import make_fake_kit
from ff7nx import kitformat
from ff7nx.kit import KitError, compile_cmd, link_cmd, open_kit, substitute
from ff7nx.toolchain import find_toolchain

TOKEN = re.compile(r"@(KIT|GEN|DEVKITPRO|GUEST_RSP|OUT)@")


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
    assert kit.toolchain["gcc"] == "16.1.0" and kit.nacp["name"] == "FF7 Recomp NX"
    assert not (tmp_path / "work").exists()   # a folder is used in place


def test_open_kit_verifies_manifest(kit_dir, tmp_path):
    open_kit(kit_dir, str(tmp_path / "work"))
    flip(os.path.join(kit_dir, "rt", "nx_main.o"))
    with pytest.raises(KitError) as e:
        open_kit(kit_dir, str(tmp_path / "work"))
    assert str(e.value) == ("kit file rt/nx_main.o does not match its manifest: the kit is damaged; "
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
    mapping = {kitformat.KIT: "/k", kitformat.GEN: "/g", kitformat.DEVKITPRO: "/d", kitformat.GUEST_RSP: "@/w/guest.rsp",
               kitformat.OUT: "/w/ff7"}
    got = substitute(["-I@KIT@/include", "-I@GEN@", "@DEVKITPRO@/lib", "@GUEST_RSP@", "-Wl,-Map=@OUT@.map", "-O1"],
                     mapping)
    assert got == ["-I/k/include", "-I/g", "/d/lib", "@/w/guest.rsp", "-Wl,-Map=/w/ff7.map", "-O1"]
    assert not any(TOKEN.search(a) for a in got)
    with pytest.raises(KitError, match="@GEN@"):
        substitute(["-I@GEN@"], {kitformat.KIT: "/k"})
    with pytest.raises(KitError, match="@NEWER@"):   # a token this builder does not know: a newer kit
        substitute(["@NEWER@/x"], mapping)


def test_compile_cmd_drops_g_by_default(kit_dir, dkp_dir, tmp_path):
    kit = open_kit(kit_dir, str(tmp_path / "work"))
    tc = find_toolchain({"DEVKITPRO": dkp_dir})
    src, obj = "/gen/recomp_0000.c", "/obj/recomp_0000.o.tmp"
    cmd = compile_cmd(kit, tc, "/gen", src, obj, False)
    assert cmd[0] == tc.gcc and cmd[-4:] == ["-c", src, "-o", obj]
    assert "-g" not in cmd
    assert f"-I{kit_dir}/include" in cmd and "-I/gen" in cmd and f"{dkp_dir}/libounce/include" in cmd
    assert not any(TOKEN.search(a) for a in cmd)
    assert "-g" in compile_cmd(kit, tc, "/gen", src, obj, True)


def test_link_cmd_has_rsp(kit_dir, dkp_dir, tmp_path):
    kit = open_kit(kit_dir, str(tmp_path / "work"))
    tc = find_toolchain({"DEVKITPRO": dkp_dir})
    work = str(tmp_path / "work")
    cmd = link_cmd(kit, tc, f"{work}/guest.rsp", f"{work}/ff7-recomp-nx")
    assert cmd[0] == tc.gxx
    assert f"@{work}/guest.rsp" in cmd
    assert cmd.index(f"@{work}/guest.rsp") < cmd.index("-Wl,--start-group")
    assert f"{work}/ff7-recomp-nx.elf" in cmd and f"{kit_dir}/rt/libff7_core.a" in cmd
    assert not any(TOKEN.search(a) for a in cmd)


def test_kit_missing_manifest_refused(tmp_path):
    kit = make_fake_kit(tmp_path)
    os.remove(os.path.join(kit, kitformat.MANIFEST))
    with pytest.raises(KitError, match="MANIFEST.sha256"):
        open_kit(kit, str(tmp_path / "work"))


def test_zip_unpacked_copy_changed_is_unpacked_again(kit_dir, tmp_path):
    z = zip_kit(kit_dir, str(tmp_path / "kit.zip"))
    work = tmp_path / "work"
    kit = open_kit(z, str(work))
    flip(os.path.join(kit.root, "rt", "nx_main.o"))
    logs = []
    assert open_kit(z, str(work), log=logs.append).root == kit.root
    assert any("no longer matches its manifest" in m and "unpacking" in m for m in logs), logs


def test_zip_of_another_kit_same_version_unpacked_again(kit_dir, tmp_path):
    work = tmp_path / "work"
    open_kit(zip_kit(kit_dir, str(tmp_path / "a.zip")), str(work))
    other = make_fake_kit(tmp_path, gcc="16.2.0", name="kit2")   # rebuilt under the same VERSION
    logs = []
    kit = open_kit(zip_kit(other, str(tmp_path / "b.zip")), str(work), log=logs.append)
    assert kit.toolchain["gcc"] == "16.2.0"
    assert any("holds another kit of version v0.0.0-test" in m for m in logs), logs


@pytest.mark.parametrize("flag", ["-g", "-g0", "-g3", "-ggdb", "-ggdb3", "-gdwarf", "-gdwarf-4", "-gdwarf-5", "-gz",
                                  "-gz=zlib", "-gsplit-dwarf", "-gline-tables-only", "-gcolumn-info",
                                  "-gno-column-info", "-gbtf", "-gctf2"])
def test_compile_cmd_drops_every_debug_form(kit_dir, dkp_dir, tmp_path, flag):
    kit = open_kit(kit_dir, str(tmp_path / "work"))
    kit.compile_args = kit.compile_args + [flag, "-gnu-not-a-debug-flag", "-O1"]
    tc = find_toolchain({"DEVKITPRO": dkp_dir})
    cmd = compile_cmd(kit, tc, "/gen", "/gen/a.c", "/obj/a.o", False)
    assert flag not in cmd and "-gnu-not-a-debug-flag" in cmd and "-O1" in cmd
    assert flag in compile_cmd(kit, tc, "/gen", "/gen/a.c", "/obj/a.o", True)


def test_unreadable_kit_file_names_strerror(tmp_path):
    kit = make_fake_kit(tmp_path)
    p = os.path.join(kit, "link.args")
    os.chmod(p, 0)
    try:
        with pytest.raises(KitError) as e:
            open_kit(kit, str(tmp_path / "work"))
    finally:
        os.chmod(p, 0o644)
    assert "kit file link.args could not be read: Permission denied" in str(e.value)
    assert "damaged" not in str(e.value)


def test_missing_kit_file_is_damage(tmp_path):
    kit = make_fake_kit(tmp_path)
    os.remove(os.path.join(kit, "link.args"))
    with pytest.raises(KitError, match="kit file link.args is missing: the kit is damaged; download it again"):
        open_kit(kit, str(tmp_path / "work"))


def test_romfs_manifest_checked(tmp_path):
    kit_dir = make_fake_kit(tmp_path, name="kit-romfs", extra={"romfs/xml/a.xml": b"<x/>\n"})
    open_kit(kit_dir, str(tmp_path / "work"))
    flip(os.path.join(kit_dir, "romfs", "xml", "a.xml"))
    with pytest.raises(KitError) as e:
        open_kit(kit_dir, str(tmp_path / "work"))
    assert str(e.value) == ("kit file romfs/xml/a.xml does not match its manifest: the kit is damaged; "
                            "download it again")


def test_romfs_file_not_in_manifest_refused(tmp_path):
    """The whole romfs/ goes to elf2nro: a file the manifest does not list is not the kit's."""
    kit_dir = make_fake_kit(tmp_path, name="kit-romfs", extra={"romfs/xml/a.xml": b"<x/>\n"})
    with open(os.path.join(kit_dir, "romfs", "extra.xml"), "wb") as f:
        f.write(b"<y/>")
    with pytest.raises(KitError, match=r"kit file romfs/extra\.xml is not in the manifest: the kit is damaged"):
        open_kit(kit_dir, str(tmp_path / "work"))

