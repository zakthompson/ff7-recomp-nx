"""builder/ff7nx/link.py: the elf2nro line (the kit's romfs, M4b-R29) on a fake kit and fakecc.py."""
import os

from conftest import fakecc_calls, make_fake_kit, write
from ff7nx.kit import open_kit
from ff7nx.link import link_nro
from ff7nx.toolchain import find_toolchain


def _link(kit_dir, dkp_dir, tmp_path):
    kit = open_kit(kit_dir, str(tmp_path / "work"))
    tc = find_toolchain({"DEVKITPRO": dkp_dir})
    obj = tmp_path / "g.o"
    write(str(obj), b"guest\n")
    link_nro(kit, tc, [str(obj)], str(tmp_path / "link"))
    return kit, fakecc_calls(dkp_dir, "elf2nro")


def test_elf2nro_romfsdir(tmp_path, dkp_dir):
    kit_dir = make_fake_kit(tmp_path, name="kit-romfs", extra={"romfs/xml/a.xml": b"<x/>\n", "romfs/i18n/en.json": b"{}"})
    kit, calls = _link(kit_dir, dkp_dir, tmp_path)
    assert len(calls) == 1
    assert calls[0][-1] == f"--romfsdir={os.path.join(kit.root, 'romfs')}", calls[0]


def test_elf2nro_without_a_romfs(tmp_path, dkp_dir, kit_dir):
    _kit, calls = _link(kit_dir, dkp_dir, tmp_path)
    assert len(calls) == 1
    assert not [a for a in calls[0] if a.startswith("--romfsdir")], calls[0]
