"""tools/nx/kit_gate.py: the no-game-bytes gate (ruling M4a-R7) on fake kits.

The fixtures are tiny objects and archives compiled in tmp with devkitA64's gcc and ar from synthetic sources (the
gate reads them with devkitA64's nm and ar); the tests skip, with the reason, when devkitA64 is absent.
"""
import importlib.util
import os
import subprocess
import sys
import zipfile

import pytest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
TOOL = os.path.join(ROOT, "tools", "nx", "kit_gate.py")
_spec = importlib.util.spec_from_file_location("kit_gate", TOOL)
kit_gate = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(kit_gate)

BIN = os.path.join(os.environ.get("DEVKITPRO", "/opt/devkitpro"), "devkitA64", "bin")
NM, AR, GCC = (os.path.join(BIN, "aarch64-none-elf-" + t) for t in ("nm", "ar", "gcc"))
pytestmark = pytest.mark.skipif(not all(os.path.isfile(t) for t in (NM, AR, GCC)),
                                reason=f"devkitA64 not found in {BIN}: the gate's fixtures need its gcc, ar and nm")


def cc(path, text):
    path.parent.mkdir(parents=True, exist_ok=True)
    src = path.with_suffix(".c")
    src.write_text(text)
    subprocess.run([GCC, "-c", str(src), "-o", str(path)], check=True)
    src.unlink()
    return path


def ar(archive, *objs):
    archive.parent.mkdir(parents=True, exist_ok=True)
    subprocess.run([AR, "rcs", str(archive)] + [str(o) for o in objs], check=True)
    for o in objs:
        o.unlink()


def clean_kit(tmp_path):
    """An engine archive that calls a lifted function (undefined: the player's build supplies it), a loose object,
    and the lift/sd/include files of a kit."""
    kit = tmp_path / "kit"
    w = tmp_path / "work"
    ar(kit / "rt" / "libff7_core.a",
       cc(w / "engine.o", "extern void sub_00401000(void);\nvoid engine(void) { sub_00401000(); }\n"),
       cc(w / "boot.o", "int boot;\n"))
    cc(kit / "rt" / "nx_main.o", "int main(void) { return 0; }\n")
    for rel in ("lift/tools/run_lift.py", "lift/config/hooks.txt", "sd/FFNx.toml", "include/recomp_types.h"):
        (kit / rel).parent.mkdir(parents=True, exist_ok=True)
        (kit / rel).write_text("x\n")
    return kit


def test_gate_passes_clean_kit(tmp_path):
    kit = clean_kit(tmp_path)
    assert kit_gate.gate(str(kit), NM, AR) == []


def test_gate_refuses_recomp_member(tmp_path):
    kit = clean_kit(tmp_path)
    ar(kit / "rt" / "libguest.a", cc(tmp_path / "w2" / "recomp_0001.o", "int lifted_data;\n"))
    problems = kit_gate.gate(str(kit), NM, AR)
    assert len(problems) == 1, problems
    assert problems[0].startswith("REFUSED rt/libguest.a: ") and "recomp_0001.o" in problems[0]


def test_gate_refuses_sub_symbol(tmp_path):
    kit = clean_kit(tmp_path)
    cc(kit / "rt" / "lifted.o", "void sub_00401000(void) {}\n")
    ar(kit / "rt" / "libother.a", cc(tmp_path / "w2" / "f.o", "void sub_0040ABCD(void) {}\nvoid sub_x(void) {}\n"))
    problems = kit_gate.gate(str(kit), NM, AR)
    assert len(problems) == 2, problems
    assert any(p.startswith("REFUSED rt/lifted.o: ") and "sub_00401000" in p for p in problems)
    assert any(p.startswith("REFUSED rt/libother.a: ") and "sub_0040ABCD" in p for p in problems)


@pytest.mark.parametrize("rel", ["lift/ff7_en.exe", "lift/FF7_EN", "sd/x.lgp", "sd/data/FIELD.LGP"])
def test_gate_refuses_game_file_names(tmp_path, rel):
    kit = clean_kit(tmp_path)
    (kit / rel).parent.mkdir(parents=True, exist_ok=True)
    (kit / rel).write_bytes(b"\0")
    problems = kit_gate.gate(str(kit), NM, AR)
    assert problems == [f"REFUSED {rel}: a game file's name (ff7_en* or *.lgp)"], problems


def test_gate_cli_zip(tmp_path):
    kit = clean_kit(tmp_path)
    z = tmp_path / "kit.zip"
    with zipfile.ZipFile(z, "w") as zf:
        for dp, _dn, fn in os.walk(kit):
            for f in fn:
                full = os.path.join(dp, f)
                zf.write(full, os.path.relpath(full, kit))
    r = subprocess.run([sys.executable, "-I", TOOL, str(z), "--nm", NM, "--ar", AR], capture_output=True, text=True)
    assert r.returncode == 0, r.stdout + r.stderr
    assert r.stdout.strip() == "gate: PASS (1 archives, 0 recomp_ members, 0 sub_ symbols)"
    cc(kit / "rt" / "lifted.o", "void sub_00401000(void) {}\n")
    r = subprocess.run([sys.executable, "-I", TOOL, str(kit), "--nm", NM, "--ar", AR], capture_output=True, text=True)
    assert r.returncode == 1 and r.stdout.startswith("REFUSED rt/lifted.o: "), r.stdout + r.stderr
