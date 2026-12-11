"""tools/nx/make_kit.py: the Switch 2 engine kit's packer (compile/link templates, LIFTVERSION, the dirty rule).

The harvest fixtures are Ninja command lines recorded from build/nx-game/build.ninja (the game build of
v2.0.10-161-gf35953b), with the machine's paths made generic (/home/dev/ff7-recomp-nx). The guest compile line is
recomp_0000.c's: the kit build's ff7_no_guest.c line has the same flags (cmake/ff7core.cmake's ff7_guest target).
The end-to-end pack runs on a fake tree with tiny objects compiled by devkitA64 (no game bytes anywhere).
"""
import gzip
import hashlib
import importlib.util
import os
import subprocess
import sys
import zipfile

import pytest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
TOOL = os.path.join(ROOT, "tools", "nx", "make_kit.py")
_spec = importlib.util.spec_from_file_location("make_kit", TOOL)
make_kit = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(make_kit)
from ff7nx import kitformat  # noqa: E402  (make_kit put <root>/builder on sys.path)

DKP = "/opt/devkitpro"
GROOT = "/home/dev/ff7-recomp-nx"
GBUILD = GROOT + "/build/nx-game"

COMPILE_LINE = (
    f"{DKP}/devkitA64/bin/aarch64-none-elf-gcc -DRECOMP_STRICT_ICALL -I{GROOT}/external/pcrecomp/runtime/recomp32 "
    f"-I{GROOT}/generated/recomp -isystem {DKP}/libounce/include -isystem {DKP}/portlibs/switch2/include "
    "-mcpu=cortex-a78c+crypto -mtp=soft -ftls-model=local-exec -ffunction-sections -fdata-sections -D__SWITCH__ "
    "-D__SWITCH2__ -g -O2 -DNDEBUG -fPIC -O1 -w -fno-strict-aliasing -ffp-contract=off "
    f"-include {GROOT}/src/host/portable_guest.h -MD "
    f"-MT CMakeFiles/ff7_guest.dir{GROOT}/generated/recomp/recomp_0000.o "
    f"-MF CMakeFiles/ff7_guest.dir{GROOT}/generated/recomp/recomp_0000.o.d "
    f"-o CMakeFiles/ff7_guest.dir{GROOT}/generated/recomp/recomp_0000.o -c {GROOT}/generated/recomp/recomp_0000.c")

_AV = " ".join(f"{GROOT}/build/ffmpeg-switch2/lib/lib{n}.a" for n in ("avformat", "avcodec", "swscale", "swresample", "avutil"))
LINK_LINE = (
    f": && {DKP}/devkitA64/bin/aarch64-none-elf-g++ -mcpu=cortex-a78c+crypto -mtp=soft -ftls-model=local-exec "
    "-ffunction-sections -fdata-sections -D__SWITCH__ -D__SWITCH2__ -g -O2 -DNDEBUG "
    f"-L{DKP}/portlibs/switch2/lib -L{DKP}/libounce/lib -L{DKP}/portlibs/switch/lib -fPIE "
    f"-specs={DKP}/libounce/switch.specs -Wl,--require-defined=ff7_dsound_suspend "
    "-Wl,--require-defined=ff7r_ffnx_audio_suspend -Wl,--require-defined=ff7_current_mode "
    f"-Wl,-Map={GBUILD}/ff7-recomp-nx.map -Wl,--wrap=exit -Wl,--wrap=_exit -Wl,--wrap=abort "
    "-Wl,--wrap=threadCreate -Wl,--wrap=threadClose -Wl,--wrap=pthread_create -Wl,--allow-multiple-definition "
    "CMakeFiles/nx_game_main.dir/nx_main.o CMakeFiles/nx_game_main.dir/nx_exit.o "
    "CMakeFiles/nx_game_main.dir/nx_stub_launcher.o CMakeFiles/nx_entry.dir/nx_initheap.o "
    "CMakeFiles/nx_thread_detach.dir/nx_thread_detach.o -o ff7-recomp-nx.elf -Wl,--start-group "
    f"libnx_game_platform.a libff7_core.a libffnx.a libnx_platform.a {_AV} -Wl,--end-group libbgfx.a -lm "
    f"libff7_core.a libffnx.a {_AV} libbgfx.a libbimg_decode.a libbimg.a libastcenc.a libbx.a libnx_vk.a -lvulkan "
    "libff7_rcheevos.a libffnx-resources.a libffnx_png.a libffnx_imgui.a libffnx_pugixml.a libffnx_xxhash.a "
    "libffnx_soloud.a libffnx_vgmstream.a libffnx_vorbis.a -lm libffnx_ogg.a libffnx_openpsf.a -lz libffnx_lz4.a "
    "libffnx_spirv.a -lnx -lm && :")


def test_compile_args_mapped():
    args = make_kit.harvest_compile_args(COMPILE_LINE, GROOT, DKP)
    assert not [a for a in args if a.startswith("/")], args
    assert "-I@GEN@" in args and "-I@KIT@/include" in args and "-D__SWITCH2__" in args
    i = args.index("-include")
    assert args[i + 1] == "@KIT@/include/portable_guest.h"
    assert "-isystem" in args and "@DEVKITPRO@/libounce/include" in args
    assert "-g" in args   # kept: the builder decides (M4a-R11)
    for gone in ("-MD", "-MT", "-MF", "-o", "-c"):
        assert gone not in args
    assert not [a for a in args if "recomp_0000" in a or "gcc" in a]


def test_link_args_guest_slot():
    args, rt = make_kit.harvest_link_args(LINK_LINE, GBUILD, DKP)
    assert args.index(kitformat.GUEST_RSP) == args.index("-Wl,--start-group") - 1
    archives = [a for a in args if a.endswith(".a")]
    assert archives and all(a.startswith("@KIT@/rt/") for a in archives), archives
    assert "-specs=@DEVKITPRO@/libounce/switch.specs" in args
    assert "-L@DEVKITPRO@/portlibs/switch/lib" in args
    i = args.index("-o")
    assert args[i + 1] == "@OUT@.elf"
    assert "-Wl,-Map=@OUT@.map" in args
    assert not [a for a in args if "/" in a and not a.startswith(("@KIT@/", "@DEVKITPRO@/", "-L@DEVKITPRO@/",
                                                                     "-specs=@DEVKITPRO@/"))], args
    names = sorted(rt)   # the rt/ name of each file -> where it was built
    for want in ("nx_main.o", "nx_exit.o", "nx_stub_launcher.o", "nx_initheap.o", "nx_thread_detach.o",
                 "libavformat.a", "libavutil.a", "libff7_core.a", "libffnx_spirv.a"):
        assert want in names
    assert rt["libavcodec.a"] == f"{GROOT}/build/ffmpeg-switch2/lib/libavcodec.a"
    assert rt["nx_initheap.o"] == f"{GBUILD}/CMakeFiles/nx_entry.dir/nx_initheap.o"
    assert rt["libff7_core.a"] == f"{GBUILD}/libff7_core.a"


def test_obj_suffix_becomes_o():
    args, rt = make_kit.harvest_link_args(LINK_LINE.replace("nx_main.o", "nx_main.c.obj"), GBUILD, DKP)
    assert "@KIT@/rt/nx_main.c.o" in args
    assert rt["nx_main.c.o"] == f"{GBUILD}/CMakeFiles/nx_game_main.dir/nx_main.c.obj"


def test_unmapped_path_refused():
    with pytest.raises(kitformat.KitError, match="/Users/x/foo.a"):
        make_kit.harvest_link_args(LINK_LINE.replace("libbgfx.a -lm", "libbgfx.a /Users/x/foo.a -lm", 1), GBUILD, DKP)
    with pytest.raises(kitformat.KitError, match="/Users/x/foo.a"):
        make_kit.map_path("/Users/x/foo.a", [(DKP, kitformat.DEVKITPRO)])
    for bad in ("-I/Users/x/inc", "-isystem/Users/x/inc", "-Wl,-rpath,/Users/x/lib"):
        with pytest.raises(kitformat.KitError, match="/Users/x/"):
            make_kit.harvest_compile_args(COMPILE_LINE.replace(" -g ", f" -g {bad} ", 1), GROOT, DKP)


# ---- LIFTVERSION, COMPILEVERSION and MANIFEST.sha256 on a hand-made kit tree ----

def _kit_tree(tmp_path):
    kit = tmp_path / "kit"
    files = {
        "VERSION": "v1\n", "NACP_VERSION": "v1\n", "compile.args": "-O1\n", "link.args": "-lm\n",
        "TOOLCHAIN": '{"gcc": "16.1.0", "sha256": {}, "packages": []}\n',
        "rt/libff7_core.a": "!<arch>\n", "include/recomp_types.h": "/* h */\n",
        "lift/tools/run_lift.py": "print(1)\n", "lift/config/hooks.txt": "\n", "sd/FFNx.toml": "a = 1\n",
    }
    for rel, text in files.items():
        p = kit / rel
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(text)
    return kit


def _sealed(kit):
    make_kit.seal(str(kit))
    return {n: (kit / n).read_text() for n in (kitformat.LIFTVERSION, kitformat.COMPILEVERSION, kitformat.MANIFEST)}


def test_liftversion_ignores_rt(tmp_path):
    kit = _kit_tree(tmp_path)
    a = _sealed(kit)
    (kit / "rt/libff7_core.a").write_text("!<arch>\nchanged\n")
    b = _sealed(kit)
    assert a[kitformat.LIFTVERSION] == b[kitformat.LIFTVERSION]
    assert a[kitformat.COMPILEVERSION] == b[kitformat.COMPILEVERSION]
    assert a[kitformat.MANIFEST] != b[kitformat.MANIFEST]
    assert len(a[kitformat.LIFTVERSION].strip()) == 16


def test_liftversion_ignores_version_and_sd(tmp_path):
    kit = _kit_tree(tmp_path)
    a = _sealed(kit)
    (kit / "VERSION").write_text("v2\n")
    (kit / "sd/FFNx.toml").write_text("a = 2\n")
    b = _sealed(kit)
    assert a[kitformat.LIFTVERSION] == b[kitformat.LIFTVERSION]
    (kit / "lift/config/hooks.txt").write_text("0x401000\n")
    c = _sealed(kit)
    assert c[kitformat.LIFTVERSION] != b[kitformat.LIFTVERSION]


def test_compileversion_follows_include_args_and_gcc(tmp_path):
    kit = _kit_tree(tmp_path)
    a = _sealed(kit)[kitformat.COMPILEVERSION]
    (kit / "TOOLCHAIN").write_text('{"gcc": "16.2.0", "sha256": {}, "packages": []}\n')
    b = _sealed(kit)[kitformat.COMPILEVERSION]
    (kit / "compile.args").write_text("-O2\n")
    c = _sealed(kit)[kitformat.COMPILEVERSION]
    assert len({a, b, c}) == 3


def test_manifest_lists_every_file(tmp_path):
    kit = _kit_tree(tmp_path)
    m = _sealed(kit)[kitformat.MANIFEST].splitlines()
    paths = [line.split("  ", 1)[1] for line in m]
    assert paths == sorted(paths)
    assert "rt/libff7_core.a" in paths and kitformat.LIFTVERSION in paths and kitformat.MANIFEST not in paths


# ---- the CLI's dirty rule, and an end-to-end pack of a fake tree ----

def _version_only_build(tmp_path, version):
    build = tmp_path / "build" / "nx-kit"
    build.mkdir(parents=True)
    (build / "ff7nx_version.txt").write_text(f"version={version}\nnacp={version[-15:]}\n")
    return build


def test_dirty_refused(tmp_path):
    build = _version_only_build(tmp_path, "v2.0.10-170-gabcdef1-dirty")
    out = tmp_path / "kitout"
    r = subprocess.run([sys.executable, "-I", TOOL, str(build), str(out)], capture_output=True, text=True)
    assert r.returncode == 2, r.stdout + r.stderr
    assert "-dirty" in r.stderr and "--allow-dirty" in r.stderr
    assert not out.exists() or not list(out.iterdir())


A64 = os.path.join(os.environ.get("DEVKITPRO", DKP), "devkitA64")
needs_a64 = pytest.mark.skipif(not os.path.isfile(os.path.join(A64, "bin", "aarch64-none-elf-gcc")),
                               reason=f"devkitA64 not found at {A64}: the fake tree's objects need its gcc, ar and strip")


def _a64(tool):
    return os.path.join(A64, "bin", "aarch64-none-elf-" + tool)


def _cc(src_text, obj):
    obj.parent.mkdir(parents=True, exist_ok=True)
    src = obj.with_suffix(".c")
    src.write_text(src_text)
    subprocess.run([_a64("gcc"), "-g", "-c", str(src), "-o", str(obj)], check=True)
    src.unlink()


def _ar(archive, *objs):
    archive.parent.mkdir(parents=True, exist_ok=True)
    subprocess.run([_a64("ar"), "rcs", str(archive)] + [str(o) for o in objs], check=True)


def _fake_tree(tmp_path, version):
    """A fake repo root (lift scripts, headers, FFNx misc, shaders), a fake devkitPro (the pinned files, devkitA64
    linked in) and a fake kit build dir: tiny objects and archives on a recorded-shape link line, run by ninja."""
    root, dkp = tmp_path / "root", tmp_path / "dkp"
    texts = {
        "external/pcrecomp/runtime/recomp32/recomp_types.h": "#pragma once\n",
        "src/host/portable_guest.h": "#pragma once\n",
        "tools/run_lift.py": "# lift\n", "tools/gen_retn_table.py": "# retn\n", "tools/gen_extents.py": "# extents\n",
        "external/pcrecomp/tools/pe/__init__.py": "", "external/pcrecomp/tools/disasm/__init__.py": "",
        "external/pcrecomp/tools/lift/lift32.py": "# lifter\n", "external/pcrecomp/tools/lift/notes.asm": "; skipped\n",
        "config/hooks.txt": "\n", "config/ffnx_manifests/ffnx_manifest_l1.json": "{}\n",
        "external/FFNx/misc/FFNx.toml": "renderer_backend = 0\n", "external/FFNx/misc/FFNx.lighting.toml": "x = 1\n",
        "external/FFNx/misc/FFNx.vert": "// not a table\n",
        "external/7th-Heaven/AppUI/Resources/7thHeaven.var": "var\n",
        "build/shaders/FFNx.flat.vk.frag": "spv", "build/shaders/FFNx.flat.gles.frag": "gles",
    }
    for rel, text in texts.items():
        p = root / rel
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(text)
    (root / "config" / "catalog.json.gz").write_bytes(gzip.compress(b"{}"))
    for rel in ("libounce/lib/libounce.a", "libounce/switch.specs", "portlibs/switch2/lib/libvulkan.a",
                "portlibs/switch/lib/libz.a", "portlibs/switch/lib/libcurl.a", "portlibs/switch/lib/libminizip.a"):
        p = dkp / rel
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(rel)
    os.symlink(A64, dkp / "devkitA64")

    build = root / "build" / "nx-kit"
    build.mkdir(parents=True)
    (build / "ff7nx_version.txt").write_text(f"version={version}\nnacp={version[-15:]}\n")
    (build / "icon.jpg").write_bytes(b"\xff\xd8\xff\xd9")
    objs = {"nx_game_main.dir/nx_main.o": "int main(void) { return 0; }\n",
            "nx_game_main.dir/nx_exit.o": "void nx_exit_x(void) {}\n",
            "nx_game_main.dir/nx_stub_launcher.o": "void nx_stub(void) {}\n",
            "nx_entry.dir/nx_initheap.o": "void __libnx_initheap(void) {}\n",
            "nx_thread_detach.dir/nx_thread_detach.o": "void td(void) {}\n"}
    for rel, text in objs.items():
        _cc(text, build / "CMakeFiles" / rel)
    _cc("extern void sub_00401000(void);\nvoid engine(void) { sub_00401000(); }\n", build / "o" / "engine.o")
    _ar(build / "libff7_core.a", build / "o" / "engine.o")
    _cc("void launcher_core(void) {}\n", build / "o" / "core.o")
    _ar(build / "launcher" / "libff7_launcher_core.a", build / "o" / "core.o")
    av = root / "build" / "ffmpeg-switch2" / "lib"
    for n in ("avformat", "avcodec", "swscale", "swresample", "avutil"):
        _cc(f"void av_{n}(void) {{}}\n", build / "o" / f"{n}.o")
        _ar(av / f"lib{n}.a", build / "o" / f"{n}.o")
    avs = " ".join(str(av / f"lib{n}.a") for n in ("avformat", "avcodec", "swscale", "swresample", "avutil"))
    compile_line = (f"{dkp}/devkitA64/bin/aarch64-none-elf-gcc -DRECOMP_STRICT_ICALL "
                    f"-I{root}/external/pcrecomp/runtime/recomp32 -I{root}/generated/recomp "
                    f"-isystem {dkp}/libounce/include -D__SWITCH__ -D__SWITCH2__ -g -O1 "
                    f"-include {root}/src/host/portable_guest.h -MD -MT g/ff7_no_guest.o -MF g/ff7_no_guest.o.d "
                    f"-o g/ff7_no_guest.o -c {root}/src/host/ff7_no_guest.c")
    link_line = (f": && {dkp}/devkitA64/bin/aarch64-none-elf-g++ -g -L{dkp}/portlibs/switch2/lib "
                 f"-L{dkp}/libounce/lib -L{dkp}/portlibs/switch/lib -fPIE -specs={dkp}/libounce/switch.specs "
                 f"-Wl,-Map={build}/ff7-recomp-nx.map " + " ".join(f"CMakeFiles/{r}" for r in objs)
                 + f" -o ff7-recomp-nx.elf -Wl,--start-group libff7_core.a {avs} -Wl,--end-group launcher/libff7_launcher_core.a "
                 f"{dkp}/portlibs/switch/lib/libcurl.a {dkp}/portlibs/switch/lib/libminizip.a -lvulkan -lz -lnx -lm && :")
    (build / "build.ninja").write_text(
        f"rule cc\n  command = {compile_line}\n"
        f"rule link\n  command = {link_line}\n"
        f"build g/ff7_no_guest.o: cc {root}/src/host/ff7_no_guest.c\n"
        "build ff7-recomp-nx.elf: link g/ff7_no_guest.o\n")
    return root, dkp, build


@needs_a64
def test_allow_dirty_logged(tmp_path, capsys):
    version = "v2.0.10-170-gabcdef1-dirty"
    root, dkp, build = _fake_tree(tmp_path, version)
    out = tmp_path / "kitout"
    rc = make_kit.make_kit(str(build), str(out), allow_dirty=True, root=str(root), devkitpro=str(dkp))
    log = capsys.readouterr().out
    assert rc == 0, log
    assert f"make_kit: packing a dirty tree (--allow-dirty): VERSION {version}" in log
    assert "gate: PASS (7 archives, 0 recomp_ members, 0 sub_ symbols)" in log
    zpath = out / f"kit-switch2-{version}.zip"
    assert f"kit: {zpath} (" in log and f"version {version}, 12 rt files" in log
    with zipfile.ZipFile(zpath) as z:
        names = set(z.namelist())
        assert z.read("VERSION").decode().strip() == version
        assert z.read("link.args").decode().splitlines().count(kitformat.GUEST_RSP) == 1
        assert "-I@GEN@" in z.read("compile.args").decode().splitlines()
        man = z.read(kitformat.MANIFEST).decode()
    for want in ("rt/nx_main.o", "rt/libavutil.a", "rt/libff7_core.a", "include/recomp_types.h",
                 "include/portable_guest.h", "lift/tools/run_lift.py", "lift/pcrecomp/tools/lift/lift32.py",
                 "lift/config/hooks.txt", "lift/config/catalog.json.gz", "lift/config/ffnx_manifests/ffnx_manifest_l1.json",
                 "sd/shaders/FFNx.flat.vk.frag", "sd/FFNx.toml", "sd/FFNx.lighting.toml", "sd/7thHeaven.var",
                 "sd/icon.jpg", "TOOLCHAIN", "nacp.json", "NACP_VERSION", "LIFTVERSION", "COMPILEVERSION"):
        assert want in names, want
    for not_wanted in ("sd/shaders/FFNx.flat.gles.frag", "sd/FFNx.vert", "lift/pcrecomp/tools/lift/notes.asm"):
        assert not_wanted not in names
    assert len(man.splitlines()) == len(names) - 1
    # debug info stripped from what the kit ships
    with zipfile.ZipFile(zpath) as z:
        z.extract("rt/nx_main.o", tmp_path / "x")
    sec = subprocess.run([_a64("objdump"), "-h", str(tmp_path / "x" / "rt" / "nx_main.o")],
                         capture_output=True, text=True, check=True).stdout
    assert ".debug_info" not in sec
    assert not list(out.glob("*.tmp")) and not [p for p in out.iterdir() if p.is_dir()]


# ---- the path strip (tools/env.sh FF7_PREFIX_MAP through FF7NX_PREFIX_MAP) ----

def test_compile_args_drop_prefix_maps(capsys):
    pm = f"-ffile-prefix-map={GROOT}=ff7recomp -fmacro-prefix-map={GROOT}=ff7recomp -fdebug-prefix-map={GROOT}=x"
    args = make_kit.harvest_compile_args(COMPILE_LINE.replace(" -g ", f" -g {pm} ", 1), GROOT, DKP)
    assert args == make_kit.harvest_compile_args(COMPILE_LINE, GROOT, DKP)
    log = capsys.readouterr().out
    for opt in ("-ffile-prefix-map", "-fmacro-prefix-map", "-fdebug-prefix-map"):
        assert f"make_kit: compile.args: dropped {opt} (the kit build's path strip" in log, log


@needs_a64
def test_machine_path_in_rt_refused(tmp_path, capsys):
    version = "v2.0.10-170-gabcdef1-dirty"
    root, dkp, build = _fake_tree(tmp_path, version)
    src = root / "external" / "bx" / "src" / "bx.c"
    src.parent.mkdir(parents=True)
    src.write_text("const char *where(void) { return __FILE__; }\n")
    obj = build / "CMakeFiles" / "nx_thread_detach.dir" / "nx_thread_detach.o"
    subprocess.run([_a64("gcc"), "-c", str(src), "-o", str(obj)], check=True)
    out = tmp_path / "kitout"
    rc = make_kit.make_kit(str(build), str(out), allow_dirty=True, root=str(root), devkitpro=str(dkp))
    log = capsys.readouterr()
    assert rc == 1, log.out + log.err
    assert f"gate: no file may hold {root}" in log.out
    assert f"REFUSED rt/nx_thread_detach.o: holds this machine's path {root}" in log.out
    assert "the gate refused the kit: no zip written" in log.err
    assert not list(out.glob("*.zip"))


# ---- errors besides KitError: one line, exit 1, no half-made stage left ----

@needs_a64
def test_unreadable_source_refused_and_stage_removed(tmp_path, capsys):
    version = "v2.0.10-170-gabcdef1-dirty"
    root, dkp, build = _fake_tree(tmp_path, version)
    hooks = root / "config" / "hooks.txt"
    hooks.chmod(0)
    try:
        out = tmp_path / "kitout"
        rc = make_kit.make_kit(str(build), str(out), allow_dirty=True, root=str(root), devkitpro=str(dkp))
    finally:
        hooks.chmod(0o644)
    err = capsys.readouterr().err
    assert rc == 1, err
    assert f"make_kit: {hooks}: Permission denied" in err, err
    assert "Traceback" not in err
    assert not list(out.iterdir()), list(out.iterdir())   # no .tmp.d, no zip


@needs_a64
def test_malformed_compile_line_refused(tmp_path, capsys):
    version = "v2.0.10-170-gabcdef1-dirty"
    root, dkp, build = _fake_tree(tmp_path, version)
    ninja = build / "build.ninja"
    ninja.write_text(ninja.read_text().replace("src/host/ff7_no_guest.c\nrule link",
                                               "src/host/ff7_no_guest.c -include\nrule link", 1))
    out = tmp_path / "kitout"
    rc = make_kit.make_kit(str(build), str(out), allow_dirty=True, root=str(root), devkitpro=str(dkp))
    err = capsys.readouterr().err
    assert rc == 1, err
    assert err.startswith("make_kit: IndexError: ") and "(an unexpected harvest or packing error)" in err, err
    assert not out.exists() or not list(out.iterdir())


# ---- Task 13: the launcher in the kit (M4b-R2, R29, R30) ----

BREL_ARCHIVES = ("libff7_launcher_ui.a", "libborealis.a", "libSDL3.a", "libfmt.a", "libyogacore.a",
                 "libtinyxml2.a")   # tweeny: header-only


def _rt_names(launcher, core=True, drop=()):
    """The rt/ names of a link line of the given launcher mode (the stub line is the recorded M4a one)."""
    names = {"nx_main.o", "nx_exit.o", "nx_initheap.o", "nx_thread_detach.o", "libff7_core.a", "libavformat.a",
             "libavcodec.a", "libswscale.a", "libswresample.a", "libavutil.a"}
    if core:
        names.add("libff7_launcher_core.a")
    if launcher == "brls":
        names |= {"nx_stub_launcher.o", "nx_launcher_brls.o", "nx_services.o", *BREL_ARCHIVES}
    elif launcher == "stub":
        names.add("nx_stub_launcher.o")
    return {n: "/x/" + n for n in names - set(drop)}


def test_required_rt_launcher():
    make_kit.check_required_rt(_rt_names("brls"))
    make_kit.check_required_rt(_rt_names("stub"))
    with pytest.raises(kitformat.KitError, match="libborealis.a"):
        make_kit.check_required_rt(_rt_names("brls", drop=("libborealis.a",)))
    for n in ("nx_services.o", "libff7_launcher_ui.a", "libSDL3.a", "libfmt.a", "libyogacore.a", "libtinyxml2.a"):
        with pytest.raises(kitformat.KitError, match=n.replace(".", r"\.")):
            make_kit.check_required_rt(_rt_names("brls", drop=(n,)))
    for mode in ("brls", "stub"):
        with pytest.raises(kitformat.KitError, match="libff7_launcher_core.a"):
            make_kit.check_required_rt(_rt_names(mode, core=False))
    with pytest.raises(kitformat.KitError, match="nx_launcher_brls.o nor nx_stub_launcher.o"):
        make_kit.check_required_rt(_rt_names("none"))


def test_required_rt_from_the_link_line():
    """The recorded stub line, plus the core: accepted; a brls entry object without borealis: refused."""
    line = LINK_LINE.replace("libbgfx.a -lm", "libbgfx.a libff7_launcher_core.a -lm", 1)
    _args, rt = make_kit.harvest_link_args(line, GBUILD, DKP)
    make_kit.check_required_rt(rt)
    brls = line.replace("nx_stub_launcher.o", "nx_stub_launcher.o CMakeFiles/nx_game_main.dir/nx_launcher_brls.o")
    _args, rt = make_kit.harvest_link_args(brls, GBUILD, DKP)
    with pytest.raises(kitformat.KitError, match="libborealis.a"):
        make_kit.check_required_rt(rt)


def test_borealis_archives_arrive_as_rt():
    """Borealis' and SDL3's archives (built under the build dir, in a subfolder) are rt/ inputs like the rest, and an
    -L under the build dir or external/ maps to the kit's rt/ (a path of this machine never reaches link.args)."""
    line = LINK_LINE.replace("libbgfx.a -lm", f"{GBUILD}/borealis/lib/libborealis.a {GBUILD}/sdl3-brls/libSDL3.a "
                             f"{GBUILD}/borealis/lib/extern/libfmt.a libbgfx.a -lm", 1)
    args, rt = make_kit.harvest_link_args(line, GBUILD, DKP)
    for n in ("libborealis.a", "libSDL3.a", "libfmt.a"):
        assert f"@KIT@/rt/{n}" in args and n in rt
    line = line.replace("-fPIE", f"-fPIE -L{GBUILD}/sdl3-brls -L{GROOT}/external/borealis/lib", 1)
    args, _rt = make_kit.harvest_link_args(line, GBUILD, DKP, root=GROOT)
    assert "-L@KIT@/rt" in args and args.count("-L@KIT@/rt") == 1
    assert not [a for a in args if GROOT in a], args
    with pytest.raises(kitformat.KitError, match="/Users/x/lib"):
        make_kit.harvest_link_args(line.replace("-fPIE", "-fPIE -L/Users/x/lib", 1), GBUILD, DKP, root=GROOT)


def test_minizip_pinned(tmp_path):
    assert "portlibs/switch/lib/libminizip.a" in make_kit.PINS
    assert {"minizip", "curl"} <= set(make_kit.LINKED_PINS)
    root, dkp, build = _fake_tree(tmp_path, "v2.0.10-170-gabcdef1-dirty")
    tc = make_kit._toolchain(str(dkp), os.path.join(A64, "bin", "aarch64-none-elf-gcc"))
    want = hashlib.sha256(b"portlibs/switch/lib/libminizip.a").hexdigest()   # the fake tree writes its path as content
    assert tc["sha256"]["portlibs/switch/lib/libminizip.a"] == want
    assert "switch-zlib" in make_kit.PACKAGES   # `pacman -Qo libminizip.a`: switch-zlib owns it


@needs_a64
@pytest.mark.parametrize("lib", ["libcurl.a", "libminizip.a"])
def test_link_without_curl_or_minizip_refused(lib, tmp_path, capsys):
    root, dkp, build = _fake_tree(tmp_path, "v2.0.10-170-gabcdef1-dirty")
    ninja = build / "build.ninja"
    ninja.write_text(ninja.read_text().replace(f"{dkp}/portlibs/switch/lib/{lib}", ""))
    rc = make_kit.make_kit(str(build), str(tmp_path / "kitout"), allow_dirty=True, root=str(root), devkitpro=str(dkp))
    assert rc == 1
    assert lib in capsys.readouterr().err


def _romfs_tree(tmp_path, launcher):
    root, dkp, build = _fake_tree(tmp_path, "v2.0.10-170-gabcdef1-dirty")
    if launcher == "brls":
        ninja = build / "build.ninja"
        ninja.write_text(ninja.read_text().replace("CMakeFiles/nx_game_main.dir/nx_stub_launcher.o",
                                                   "CMakeFiles/nx_game_main.dir/nx_stub_launcher.o "
                                                   "CMakeFiles/nx_game_main.dir/nx_launcher_brls.o "
                                                   "CMakeFiles/nx_game_main.dir/nx_services.o"))
        for n in ("nx_launcher_brls", "nx_services"):
            _cc(f"void {n}_x(void) {{}}\n", build / "CMakeFiles" / "nx_game_main.dir" / f"{n}.o")
        for n in BREL_ARCHIVES:
            _cc(f"void {n[3:-2]}_x(void) {{}}\n", build / "o" / f"{n}.o")
            _ar(build / "brls" / n, build / "o" / f"{n}.o")
        ninja.write_text(ninja.read_text().replace(" -lvulkan", " " + " ".join(f"brls/{n}" for n in BREL_ARCHIVES)
                                                   + " -lvulkan", 1))
    return root, dkp, build


@needs_a64
def test_romfs_packed(tmp_path, capsys):
    root, dkp, build = _romfs_tree(tmp_path, "brls")
    (build / "romfs" / "xml").mkdir(parents=True)
    (build / "romfs" / "xml" / "a.xml").write_text("<x/>\n")
    (build / "romfs" / "i18n").mkdir()
    (build / "romfs" / "i18n" / "en-US.json").write_text("{}\n")
    out = tmp_path / "kitout"
    rc = make_kit.make_kit(str(build), str(out), allow_dirty=True, root=str(root), devkitpro=str(dkp))
    log = capsys.readouterr().out
    assert rc == 0, log
    with zipfile.ZipFile(next(out.glob("*.zip"))) as z:
        names = set(z.namelist())
        man = z.read(kitformat.MANIFEST).decode()
    assert {"romfs/xml/a.xml", "romfs/i18n/en-US.json"} <= names
    assert "  romfs/xml/a.xml" in man


@needs_a64
def test_brls_kit_without_romfs_refused(tmp_path, capsys):
    root, dkp, build = _romfs_tree(tmp_path, "brls")
    rc = make_kit.make_kit(str(build), str(tmp_path / "kitout"), allow_dirty=True, root=str(root), devkitpro=str(dkp))
    assert rc == 1
    assert "romfs" in capsys.readouterr().err


@needs_a64
def test_stub_kit_needs_no_romfs(tmp_path, capsys):
    root, dkp, build = _romfs_tree(tmp_path, "stub")
    rc = make_kit.make_kit(str(build), str(tmp_path / "kitout"), allow_dirty=True, root=str(root), devkitpro=str(dkp))
    assert rc == 0, capsys.readouterr()
