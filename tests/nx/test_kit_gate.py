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
    assert r.stdout.strip().splitlines()[-1] == "gate: PASS (1 archives, 1 objects, 0 recomp_ members, 0 sub_ symbols)"
    cc(kit / "rt" / "lifted.o", "void sub_00401000(void) {}\n")
    r = subprocess.run([sys.executable, "-I", TOOL, str(kit), "--nm", NM, "--ar", AR], capture_output=True, text=True)
    assert r.returncode == 1 and r.stdout.splitlines()[1].startswith("REFUSED rt/lifted.o: "), r.stdout + r.stderr


# ---- this machine's paths (privacy: a published kit must not name the packer's folders) ----

FILE_SRC = '#include "inline/assert.inl"\nconst char *where(void) { return __FILE__; }\n'
INL = "static const char *inl_where(void) { return __FILE__; }\nconst char *(*inl_p)(void) = inl_where;\n"


def path_kit(tmp_path, *flags):
    """A clean kit plus rt/libbx.a, compiled from a fake repo root under tmp_path with __FILE__ in a .c and in an
    included .inl (as bx's asserts), with the given extra compile flags. Returns (kit, the fake root)."""
    kit = clean_kit(tmp_path)
    root = tmp_path / "home" / "dev" / "repo"
    (root / "src" / "inline").mkdir(parents=True)
    (root / "src" / "inline" / "assert.inl").write_text(INL)
    src = root / "src" / "bx.c"
    src.write_text(FILE_SRC)
    obj = tmp_path / "w3" / "bx.o"
    obj.parent.mkdir(parents=True)
    subprocess.run([GCC, *flags, "-c", str(src), "-o", str(obj)], check=True)
    ar(kit / "rt" / "libbx.a", obj)
    return kit, root


def test_gate_refuses_machine_path_in_object(tmp_path):
    kit, root = path_kit(tmp_path)
    problems = kit_gate.gate(str(kit), NM, AR, [str(root)])
    assert len(problems) == 1, problems
    assert problems[0].startswith(f"REFUSED rt/libbx.a: holds this machine's path {root} "), problems


def test_gate_passes_prefix_mapped_object(tmp_path):
    """-ffile-prefix-map (and -fmacro-prefix-map) of the root, as tools/env.sh FF7_PREFIX_MAP: __FILE__ in the .c and
    in the included .inl both lose the root, and the gate passes."""
    kit, root = path_kit(tmp_path, f"-ffile-prefix-map={tmp_path / 'home' / 'dev' / 'repo'}=ff7recomp",
                         f"-fmacro-prefix-map={tmp_path / 'home' / 'dev' / 'repo'}=ff7recomp")
    assert kit_gate.gate(str(kit), NM, AR, [str(root), str(tmp_path / "home" / "dev")]) == []
    strings = subprocess.run(["strings", "-a", str(kit / "rt" / "libbx.a")], capture_output=True, text=True).stdout
    assert "ff7recomp/src/bx.c" in strings and "ff7recomp/src/inline/assert.inl" in strings, strings


def test_gate_refuses_home_in_any_file(tmp_path):
    kit = clean_kit(tmp_path)
    home = tmp_path / "home" / "dev"
    (kit / "lift" / "config" / "paths.txt").write_text(f"base = {home}/ff7\n")
    paths = kit_gate.machine_paths(str(tmp_path / "elsewhere" / "repo"), str(home))
    assert str(home) in paths
    problems = kit_gate.gate(str(kit), NM, AR, paths)
    assert problems == [f"REFUSED lift/config/paths.txt: holds this machine's path {home} (build with the repo root "
                        "mapped: tools/nx/build_kit.sh passes FF7_PREFIX_MAP)"], problems


def test_machine_paths_resolved_and_no_root_slash(tmp_path):
    real = tmp_path / "real"
    real.mkdir()
    link = tmp_path / "link"
    os.symlink(real, link)
    paths = kit_gate.machine_paths(str(link), "/")
    assert paths == [str(link), os.path.realpath(real)], paths
    assert kit_gate.machine_paths(str(link), "") == paths
    # the default: this repo's root and $HOME
    assert kit_gate.machine_paths()[0] == os.path.normpath(ROOT)


def test_gate_cli_path_option(tmp_path):
    kit, root = path_kit(tmp_path)
    r = subprocess.run([sys.executable, "-I", TOOL, str(kit), "--nm", NM, "--ar", AR, "--path", str(root)],
                       capture_output=True, text=True)
    assert r.returncode == 1, r.stdout + r.stderr
    assert r.stdout.splitlines()[0] == f"gate: no file may hold {root}"
    assert r.stdout.splitlines()[1].startswith("REFUSED rt/libbx.a: holds this machine's path "), r.stdout


def test_gate_reads_inside_gz(tmp_path):
    import gzip
    kit = clean_kit(tmp_path)
    home = tmp_path / "home" / "dev"
    (kit / "lift" / "config" / "catalog.json.gz").write_bytes(gzip.compress(f'{{"src": "{home}/x.c"}}'.encode()))
    (kit / "lift" / "config" / "bad.gz").write_bytes(b"not gzip")
    problems = kit_gate.gate(str(kit), NM, AR, [str(home)])
    assert problems[0] == (f"REFUSED lift/config/bad.gz: cannot read it: Not a gzipped file (b'no')"), problems
    assert problems[1].startswith(f"REFUSED lift/config/catalog.json.gz: holds this machine's path {home} "), problems
    assert len(problems) == 2


# ---- Task 13: the kit's romfs (M4b-R29) ----

def test_romfs_lgp_refused(tmp_path):
    kit = clean_kit(tmp_path)
    (kit / "romfs" / "xml").mkdir(parents=True)
    (kit / "romfs" / "xml" / "ok.xml").write_text("<x/>\n")
    (kit / "romfs" / "x.lgp").write_bytes(b"\0")
    (kit / "romfs" / "ff7_en.png").write_bytes(b"\0")
    problems = kit_gate.gate(str(kit), NM, AR)
    assert problems == ["REFUSED romfs/ff7_en.png: a game file's name (ff7_en* or *.lgp)",
                        "REFUSED romfs/x.lgp: a game file's name (ff7_en* or *.lgp)"], problems


def test_romfs_machine_path_refused(tmp_path):
    kit = clean_kit(tmp_path)
    (kit / "romfs" / "xml").mkdir(parents=True)
    (kit / "romfs" / "xml" / "a.xml").write_text("<!-- /Users/someone/ff7/a.xml -->\n")
    problems = kit_gate.gate(str(kit), NM, AR, ["/Users/someone"])
    assert len(problems) == 1 and problems[0].startswith("REFUSED romfs/xml/a.xml: holds this machine's path "), problems


def test_corrupt_gz_message(tmp_path):
    """A .gz that is not deflate data (a good header, a bad stream) is one REFUSED line, not a zlib traceback."""
    import gzip
    kit = clean_kit(tmp_path)
    good = gzip.compress(b"x" * 1000)
    (kit / "lift" / "config").mkdir(parents=True, exist_ok=True)
    (kit / "lift" / "config" / "bad.gz").write_bytes(good[:10] + b"\xff" * 20 + good[30:])
    problems = kit_gate.gate(str(kit), NM, AR, ["/nowhere"])
    assert len(problems) == 1 and problems[0].startswith("REFUSED lift/config/bad.gz: cannot read it: "), problems
    r = subprocess.run([sys.executable, "-I", TOOL, str(kit), "--nm", NM, "--ar", AR, "--path", "/nowhere"],
                       capture_output=True, text=True)
    assert r.returncode == 1 and "Traceback" not in r.stdout + r.stderr, r.stdout + r.stderr


# ---- Task 4: kit format 2 (the runtime block, newlib's headers, the licences) ----

def block_kit(tmp_path):
    """A clean format-2 kit: link/runtime.o (an engine object calling a lifted function), final.args, newlib headers."""
    kit = clean_kit(tmp_path)
    cc(kit / "link" / "runtime.o", "extern void sub_00401000(void);\nvoid engine2(void) { sub_00401000(); }\n")
    (kit / "link" / "final.args").write_text("-T\n@KIT@/link/switch.ld\n@KIT@/link/runtime.o\n@GUEST_RSP@\n")
    for rel in ("include/newlib/stdio.h", "include/newlib/sys/types.h"):
        (kit / rel).parent.mkdir(parents=True, exist_ok=True)
        (kit / rel).write_text("/* newlib */\n")
    return kit


def test_gate_passes_clean_block_kit(tmp_path):
    assert kit_gate.gate(str(block_kit(tmp_path)), NM, AR, ["/nowhere"]) == []


@pytest.mark.parametrize("text,needle", [("-specs=@DEVKITPRO@/libounce/switch.specs", "@DEVKITPRO@"),
                                         ("-L/Volumes/Store/x/lib", "/Volumes/")])   # public-scan: allow
def test_gate_refuses_devkitpro_token(tmp_path, text, needle):
    """The @DEVKITPRO@ token (a format-2 kit needs no devkitPro) and /Volumes/ (a macOS disk) in any file."""
    kit = block_kit(tmp_path)
    with open(kit / "link" / "final.args", "a") as f:
        f.write(text + "\n")
    problems = kit_gate.gate(str(kit), NM, AR, ["/nowhere"])
    assert len(problems) == 1 and problems[0].startswith("REFUSED link/final.args: holds "), problems
    assert f"holds {needle} " in problems[0], problems


def test_gate_refuses_home_path_in_runtime_o(tmp_path):
    """The binary block is scanned like every other file: a runtime.o holding $HOME's bytes is refused."""
    kit = block_kit(tmp_path)
    home = os.environ["HOME"]
    cc(kit / "link" / "runtime.o", f'const char *where(void) {{ return "{home}/src/x.c"; }}\n')
    problems = kit_gate.gate(str(kit), NM, AR)   # the default paths: the repo root and $HOME
    assert any(p.startswith(f"REFUSED link/runtime.o: holds this machine's path {home}") for p in problems), problems


@pytest.mark.parametrize("rel", ["include/newlib/c++/16.1.0/vector", "include/newlib/c++/16.1.0/bits/c++config.h",
                                 "include/newlib/cstdio"])
def test_gate_refuses_cxx_headers_in_newlib(tmp_path, rel):
    kit = block_kit(tmp_path)
    (kit / rel).parent.mkdir(parents=True, exist_ok=True)
    (kit / rel).write_text("// libstdc++\n")
    problems = kit_gate.gate(str(kit), NM, AR, ["/nowhere"])
    assert problems == [f"REFUSED {rel}: not one of newlib's C headers (include/newlib holds C headers only: no c++/)"], \
        problems


def test_gate_licence_todo_refused_only_in_a_release(tmp_path):
    kit = block_kit(tmp_path)
    (kit / "licenses").mkdir()
    (kit / "licenses" / "TODO-Task14").write_text("the licence list is not final\n")
    assert kit_gate.gate(str(kit), NM, AR, ["/nowhere"]) == []
    problems = kit_gate.gate(str(kit), NM, AR, ["/nowhere"], release=True)
    assert len(problems) == 1 and problems[0].startswith("REFUSED licenses/TODO-Task14: "), problems
    r = subprocess.run([sys.executable, "-I", TOOL, str(kit), "--nm", NM, "--ar", AR, "--path", "/nowhere",
                        "--release"], capture_output=True, text=True)
    assert r.returncode == 1 and "REFUSED licenses/TODO-Task14: " in r.stdout, r.stdout + r.stderr


def test_gate_pass_line_counts_objects(tmp_path):
    kit = block_kit(tmp_path)
    assert kit_gate.pass_line(str(kit)) == "gate: PASS (1 archives, 2 objects, 0 recomp_ members, 0 sub_ symbols)"


# ---- Task 14 fix round 1: borealis' assets that are not the project's (R30) ----

BUILD_ROMFS = os.path.join(os.environ.get("DEVKITPRO", "/opt/devkitpro"), "tools", "bin", "build_romfs")
R30_REFUSED = ["font/switch_font.ttf", "font/switch_icons.ttf", "img/pokemon/001.png", "img/pokemon/thumbnails/001.png"]
R30_KEPT = ["material/MaterialIcons-Regular.ttf", "material/LICENSE.txt", "img/sys/cursor.png", "i18n/en-US/hints.json",
            "xml/launcher/main.xml", "catalogs.txt"]


def romfs_image(tmp_path, files):
    """nro/romfs.bin as the kit build makes it: devkitPro's build_romfs on a folder holding files."""
    src = tmp_path / "romfs-src"
    for rel in files:
        (src / rel).parent.mkdir(parents=True, exist_ok=True)
        (src / rel).write_bytes(b"x")
    out = tmp_path / "romfs.bin"
    subprocess.run([BUILD_ROMFS, str(src), str(out)], check=True, capture_output=True)
    return out.read_bytes()


@pytest.mark.skipif(not os.path.isfile(BUILD_ROMFS), reason="devkitPro's build_romfs (switch-tools) is not installed")
def test_romfs_image_refuses_borealis_fonts_and_pokemon(tmp_path):
    data = romfs_image(tmp_path, R30_REFUSED + R30_KEPT)
    assert sorted(kit_gate.romfs_paths(data)) == sorted(R30_REFUSED + R30_KEPT)
    kit = clean_kit(tmp_path)
    (kit / "nro").mkdir()
    (kit / "nro" / "romfs.bin").write_bytes(data)
    problems = kit_gate.gate(str(kit), NM, AR, ["/nowhere"])
    want = [f"REFUSED nro/romfs.bin ({p}): {kit_gate.not_ours(p)} (R30: cmake/borealis.cmake's allow-list)"
            for p in R30_REFUSED]
    assert sorted(problems) == sorted(want), problems
    (kit / "nro" / "romfs.bin").write_bytes(romfs_image(tmp_path / "ok", R30_KEPT))
    assert kit_gate.gate(str(kit), NM, AR, ["/nowhere"]) == []
    (kit / "nro" / "romfs.bin").write_bytes(b"not a romfs image")
    (problem,) = kit_gate.gate(str(kit), NM, AR, ["/nowhere"])
    assert problem.startswith("REFUSED nro/romfs.bin: cannot list its files: "), problem


def test_romfs_folder_refuses_borealis_fonts_and_pokemon(tmp_path):
    kit = clean_kit(tmp_path)
    for rel in R30_REFUSED + R30_KEPT:
        (kit / "romfs" / rel).parent.mkdir(parents=True, exist_ok=True)
        (kit / "romfs" / rel).write_bytes(b"x")
    problems = kit_gate.gate(str(kit), NM, AR, ["/nowhere"])
    assert sorted(problems) == sorted(f"REFUSED romfs/{p}: {kit_gate.not_ours(p)} (R30)" for p in R30_REFUSED), problems


def test_the_launcher_romfs_allow_list_keeps_none_of_them():
    """cmake/borealis.cmake's FF7NX_BOREALIS_ROMFS (what the NRO takes from borealis' resources) matches none of the
    refused paths, and every borealis resource it keeps is one the gate passes."""
    import re
    text = open(os.path.join(ROOT, "cmake", "borealis.cmake"), encoding="utf-8").read()
    (line,) = [ln for ln in text.splitlines() if ln.startswith("set(FF7NX_BOREALIS_ROMFS ")]
    regexes = [r.replace("\\\\", "\\") for r in re.findall(r'"([^"]+)"', line)]
    assert regexes
    for p in R30_REFUSED + ["font/x.ttf", "img/demo_icon.jpg", "img/tiles.png", "img/borealis_96.png",
                            "icon/icon.png", "xml/views/pokemon.xml", "i18n/en-US/demo.json", "i18n/en-US/scroll.json"]:
        assert not any(re.search(r, p) for r in regexes), p
    for p in ("material/MaterialIcons-Regular.ttf", "material/LICENSE.txt", "img/sys/cursor.png",
              "img/sys/wifi_0_dark.png", "i18n/en-US/hints.json", "i18n/fr/brls.json"):
        assert any(re.search(r, p) for r in regexes), p
    res = os.path.join(ROOT, "external", "borealis", "resources")
    if os.path.isdir(res):
        kept = [os.path.relpath(os.path.join(dp, f), res).replace(os.sep, "/")
                for dp, _, fs in os.walk(res) for f in fs]
        kept = [p for p in kept if any(re.search(r, p) for r in regexes)]
        assert kept and not [p for p in kept if kit_gate.not_ours(p)], kept
