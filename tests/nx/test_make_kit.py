"""tools/nx/make_kit.py: the Switch 2 engine kit's packer (kit format 2: compile args, the block, NRO parts, the
versions, the dirty and release rules).

The harvest fixtures are Ninja command lines recorded from build/nx-game/build.ninja (the game build of
v2.0.10-161-gf35953b), with the machine's paths made generic (/home/dev/ff7-recomp-nx). The guest compile line is
recomp_0000.c's: the kit build's ff7_no_guest.c line has the same flags (cmake/ff7core.cmake's ff7_guest target).
The end-to-end pack runs on a fake tree with tiny objects compiled by devkitA64 (no game bytes anywhere), with a
stand-in for the runtime block (_fake_block; the real make_block is tests/nx/test_runtime_block.py's and Task 3's) and
devkitPro's real nacptool, build_romfs and newlib headers.
"""
import gzip
import importlib.util
import json
import os
import pathlib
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


def test_clang_compile_args():
    """Format 2: the player's bundled clang compiles the guest with newlib's C headers from the kit, no devkitPro."""
    gcc = make_kit.harvest_compile_args(COMPILE_LINE, GROOT, DKP)
    args = make_kit.clang_compile_args(gcc)
    assert "-mtp=soft" not in args   # devkitA64-only
    assert not [a for a in args if "@DEVKITPRO@" in a], args
    assert "--target=aarch64-none-elf" in args and "-nostdlibinc" in args
    i = args.index("@KIT@/include/newlib")
    assert args[i - 1] == "-isystem"
    for keep in ("-mcpu=cortex-a78c+crypto", "-O1", "-w", "-fno-strict-aliasing", "-ffp-contract=off",
                 "-ffunction-sections", "-fdata-sections", "-fPIC", "-I@KIT@/include", "-I@GEN@", "-D__SWITCH2__"):
        assert keep in args, keep
    assert args[args.index("-include") + 1] == "@KIT@/include/portable_guest.h"
    assert args.index("-O2") < args.index("-O1")   # the last -O wins: the guest's -O1, as today
    assert {t for a in args for t in ("@KIT@", "@GEN@", "@OUT@", "@GUEST_RSP@") if t in a} == {"@KIT@", "@GEN@"}
    # any other devkitPro path (not an include) is refused rather than dropped
    with pytest.raises(kitformat.KitError, match="@DEVKITPRO@"):
        make_kit.clang_compile_args(gcc + ["-specs=@DEVKITPRO@/libounce/switch.specs"])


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
        "VERSION": "v1\n", "NACP_VERSION": "v1\n", "compile.args": "-O1\n", "link/final.args": "-pie\n",
        "TOOLCHAIN": '{"llvm": "23.1.5", "target": "aarch64-none-elf"}\n',
        "link/runtime.o": "runtime\n", "include/recomp_types.h": "/* h */\n",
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


def test_liftversion_ignores_the_runtime_block(tmp_path):
    kit = _kit_tree(tmp_path)
    a = _sealed(kit)
    (kit / "link/runtime.o").write_text("runtime\nchanged\n")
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


def test_compileversion_changes_with_llvm(tmp_path):
    kit = _kit_tree(tmp_path)
    (kit / "TOOLCHAIN").write_text('{"llvm": "23.1.5", "target": "aarch64-none-elf"}\n')
    a = _sealed(kit)[kitformat.COMPILEVERSION]
    (kit / "TOOLCHAIN").write_text('{"llvm": "23.1.6", "target": "aarch64-none-elf"}\n')
    b = _sealed(kit)[kitformat.COMPILEVERSION]
    (kit / "include" / "newlib").mkdir()
    (kit / "include" / "newlib" / "stdio.h").write_text("/* stdio */\n")
    c = _sealed(kit)[kitformat.COMPILEVERSION]
    assert len({a, b, c}) == 3


def test_compileversion_follows_include_and_args(tmp_path):
    kit = _kit_tree(tmp_path)
    a = _sealed(kit)[kitformat.COMPILEVERSION]
    (kit / "include" / "recomp_types.h").write_text("/* h2 */\n")
    b = _sealed(kit)[kitformat.COMPILEVERSION]
    (kit / "compile.args").write_text("-O2\n")
    c = _sealed(kit)[kitformat.COMPILEVERSION]
    assert len({a, b, c}) == 3


def test_manifest_lists_every_file(tmp_path):
    kit = _kit_tree(tmp_path)
    m = _sealed(kit)[kitformat.MANIFEST].splitlines()
    paths = [line.split("  ", 1)[1] for line in m]
    assert paths == sorted(paths)
    assert "link/runtime.o" in paths and kitformat.LIFTVERSION in paths and kitformat.MANIFEST not in paths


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
DKP_TOOLS = os.path.join(os.environ.get("DEVKITPRO", DKP), "tools")   # nacptool, build_romfs
needs_a64 = pytest.mark.skipif(
    not (os.path.isfile(os.path.join(A64, "bin", "aarch64-none-elf-gcc"))
         and all(os.path.isfile(os.path.join(DKP_TOOLS, "bin", t)) for t in ("nacptool", "build_romfs"))),
    reason=f"devkitA64 or switch-tools not found at {A64}, {DKP_TOOLS}: the fake tree needs gcc, ar, ld, nacptool and "
           "build_romfs")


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


# the console's part of a fake kit build: its system library's pinned files, its compile flags (the real ones:
# libounce's switch2_cpu.mk, devkitPro's NX_ARCH_SETTINGS) and the -l libraries its link resolves through -L
FAKE_CONSOLE = {
    "switch2": {"dkp": ("libounce/lib/libounce.a", "libounce/switch.specs", "portlibs/switch2/lib/libvulkan.a"),
                "cpu": "-mcpu=cortex-a78c+crypto -D__SWITCH2__", "inc": "libounce/include",
                "lpath": ("portlibs/switch2/lib", "libounce/lib", "portlibs/switch/lib"), "specs": "libounce/switch.specs",
                "libs": "-lvulkan"},
    "switch1": {"dkp": ("libnx/lib/libnx.a", "libnx/switch.specs", "libnx/lib/libdeko3d.a",
                        *(f"portlibs/switch/lib/lib{n}.a" for n in ("EGL", "GLESv2", "glapi", "drm_nouveau"))),
                "cpu": "-march=armv8-a+crc+crypto -mtune=cortex-a57", "inc": "libnx/include",
                "lpath": ("libnx/lib", "portlibs/switch/lib"), "specs": "libnx/switch.specs",
                "libs": "-lEGL -lGLESv2 -lglapi -ldrm_nouveau -ldeko3d"},
}


def _fake_tree(tmp_path, version, console="switch2"):
    """A fake repo root (lift scripts, headers, FFNx misc, shaders), a fake devkitPro (the pinned files, devkitA64
    linked in) and a fake kit build dir of the console: tiny objects and archives on a recorded-shape link line, run
    by ninja."""
    fc = FAKE_CONSOLE[console]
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
    for rel in fc["dkp"] + ("portlibs/switch/lib/libz.a", "portlibs/switch/lib/libcurl.a",
                            "portlibs/switch/lib/libminizip.a"):
        p = dkp / rel
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(rel)
    os.symlink(A64, dkp / "devkitA64")   # newlib's headers come from here, as in a real kit
    os.symlink(DKP_TOOLS, dkp / "tools")
    for n in ("libnx-ISC.txt", "libounce-ISC.txt", "mimalloc-MIT.txt"):
        (dkp / "libounce" / "licenses").mkdir(parents=True, exist_ok=True)
        (dkp / "libounce" / "licenses" / n).write_text(f"{n} text\n")
    for _, src in make_kit.KIT_CONSOLES[console].licences:   # every licence text the kit carries (a folder: one text)
        p = pathlib.Path(make_kit.license_source(src, str(dkp), str(root)))
        if p.exists():
            continue
        if src.startswith(make_kit.DKP_PREFIX) and "." not in p.name:
            p = p / "LICENSE.txt"
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(f"{src} licence text\n")

    build = root / "build" / "nx-kit"
    build.mkdir(parents=True)
    (build / "ff7nx_version.txt").write_text(f"version={version}\nnacp={version[-15:]}\n")
    (build / "icon.jpg").write_bytes(b"\xff\xd8\xff\xd9")
    objs = {"nx_game_main.dir/nx_main.o": "int main(void) { return 0; }\n",
            "nx_game_main.dir/nx_exit.o": "void nx_exit_x(void) {}\n",
            "nx_game_main.dir/nx_stub_launcher.o": "void nx_stub(void) {}\n",
            "nx_entry.dir/nx_initheap.o": "void __libnx_initheap(void) {}\n",
            "nx_thread_detach.dir/nx_thread_detach.o": "void td(void) {}\n"}
    if console == "switch1":   # the OpenGL driver's buffer code, ours
        objs["nx_drm_nouveau.dir/libdrm_nouveau/source/nouveau.o"] = "void nouveau_bo_x(void) {}\n"
        objs["nx_drm_nouveau.dir/nx_gl_bocache.o"] = "void nx_boc_x(void) {}\n"
    for rel, text in objs.items():
        _cc(text, build / "CMakeFiles" / rel)
    _cc("extern void sub_00401000(void);\nvoid engine(void) { sub_00401000(); }\n", build / "o" / "engine.o")
    _ar(build / "libff7_core.a", build / "o" / "engine.o")
    _cc("void launcher_core(void) {}\n", build / "o" / "core.o")
    _ar(build / "launcher" / "libff7_launcher_core.a", build / "o" / "core.o")
    av = root / "build" / f"ffmpeg-{console}" / "lib"
    for n in ("avformat", "avcodec", "swscale", "swresample", "avutil"):
        _cc(f"void av_{n}(void) {{}}\n", build / "o" / f"{n}.o")
        _ar(av / f"lib{n}.a", build / "o" / f"{n}.o")
    avs = " ".join(str(av / f"lib{n}.a") for n in ("avformat", "avcodec", "swscale", "swresample", "avutil"))
    compile_line = (f"{dkp}/devkitA64/bin/aarch64-none-elf-gcc -DRECOMP_STRICT_ICALL "
                    f"-I{root}/external/pcrecomp/runtime/recomp32 -I{root}/generated/recomp "
                    f"-isystem {dkp}/{fc['inc']} {fc['cpu']} -D__SWITCH__ -g -O1 "
                    f"-include {root}/src/host/portable_guest.h -MD -MT g/ff7_no_guest.o -MF g/ff7_no_guest.o.d "
                    f"-o g/ff7_no_guest.o -c {root}/src/host/ff7_no_guest.c")
    lpath = " ".join(f"-L{dkp}/{d}" for d in fc["lpath"])
    link_line = (f": && {dkp}/devkitA64/bin/aarch64-none-elf-g++ -g {lpath} -fPIE -specs={dkp}/{fc['specs']} "
                 f"-Wl,-Map={build}/ff7-recomp-nx.map " + " ".join(f"CMakeFiles/{r}" for r in objs)
                 + f" -o ff7-recomp-nx.elf -Wl,--start-group libff7_core.a {avs} -Wl,--end-group launcher/libff7_launcher_core.a "
                 f"{dkp}/portlibs/switch/lib/libcurl.a {dkp}/portlibs/switch/lib/libminizip.a {fc['libs']} -lz -lnx -lm && :")
    (build / "build.ninja").write_text(
        f"rule cc\n  command = {compile_line}\n"
        f"rule link\n  command = {link_line}\n"
        f"build g/ff7_no_guest.o: cc {root}/src/host/ff7_no_guest.c\n"
        "build ff7-recomp-nx.elf: link g/ff7_no_guest.o\n")
    return root, dkp, build


def _fake_block(dkp):
    """make_runtime_block.make_block's stand-in (the real one needs the whole engine and devkitPro's libraries; Task 3
    compared it): runtime.o is `ld -r --whole-archive` of the link's own inputs (so a path in one reaches it, as in
    the real block), final.args and WRAPPED have the real shape, and runtime.map names the build folder (R8: it stays
    there, never in the kit)."""
    def block(build_dir, out_dir, console="switch2", **_kw):
        line = next(c for c in make_kit._ninja_commands(build_dir) if f" -o {make_kit.ELF} " in c)
        ffmpeg = os.path.join(os.path.dirname(build_dir), f"ffmpeg-{console}")
        _args, rt = make_kit.harvest_link_args(line, build_dir, str(dkp), ffmpeg)
        os.makedirs(out_dir, exist_ok=True)
        j = lambda n: os.path.join(out_dir, n)   # noqa: E731
        subprocess.run([_a64("ld"), "-r", "--strip-debug", "-o", j("runtime.o"), "--whole-archive"]
                       + sorted(rt.values()), check=True)
        subprocess.run([_a64("as"), "-o", j("module_name.o"), "/dev/null"], check=True)
        for name, text in (("switch.ld", "SECTIONS { }\n"), ("WRAPPED", "exit\n_exit\nabort\n"),
                           ("final.args", "-T\n@KIT@/link/switch.ld\n-pie\n-Map=@OUT@.map\n-o\n@OUT@.elf\n"
                                          "@KIT@/link/module_name.o\n@KIT@/link/runtime.o\n@GUEST_RSP@\n"),
                           ("runtime.map", f"{build_dir}/CMakeFiles/nx_game_main.dir/nx_main.o\n")):
            with open(j(name), "w") as f:
                f.write(text)
    return block


def _pack(build, out, allow_dirty=False, *, root, devkitpro, **kw):
    return make_kit.make_kit(build, out, allow_dirty, root=root, devkitpro=devkitpro, block=_fake_block(devkitpro), **kw)


FORMAT2_FILES = ("FORMAT", "CONSOLE", "VERSION", "NACP_VERSION", "LIFTVERSION", "COMPILEVERSION", "TOOLCHAIN", "nacp.json",
                 "compile.args", "link/final.args", "link/runtime.o", "link/module_name.o", "link/switch.ld",
                 "link/WRAPPED", "nro/ff7-recomp-nx.nacp", "nro/romfs.bin", "include/recomp_types.h",
                 "include/portable_guest.h", "include/newlib/stdio.h", "include/newlib/sys/types.h",
                 "include/newlib/machine/endian.h", "licenses/libounce/libnx-ISC.txt",
                 "licenses/libounce/libounce-ISC.txt", "licenses/libounce/mimalloc-MIT.txt",
                 "licenses/ouncevk/LICENSE.txt", "licenses/newlib/COPYING.NEWLIB", "licenses/gcc/COPYING.RUNTIME",
                 "licenses/ffmpeg/COPYING.LGPLv2.1", "licenses/ffnx/COPYING.TXT", "licenses/ff7-recomp-nx/LICENSE",
                 "lift/tools/run_lift.py", "lift/config/catalog.json.gz", "sd/FFNx.toml", "sd/icon.jpg", "MANIFEST.sha256")


@needs_a64
def test_kit_has_format_2_layout(tmp_path, capsys):
    root, dkp, build = _romfs_tree(tmp_path, "brls")
    (build / "romfs" / "xml").mkdir(parents=True)
    (build / "romfs" / "xml" / "a.xml").write_text("<x/>\n")
    out = tmp_path / "kitout"
    rc = _pack(str(build), str(out), True, root=str(root), devkitpro=str(dkp))
    log = capsys.readouterr()
    assert rc == 0, log.out + log.err
    with zipfile.ZipFile(next(out.glob("*.zip"))) as z:
        names = set(z.namelist())
        read = lambda n: z.read(n).decode()   # noqa: E731
        assert read("FORMAT").strip() == kitformat.KIT_FORMAT == "2"
        assert read(kitformat.CONSOLE) == "switch2\n"
        assert json.loads(read("TOOLCHAIN")) == {"llvm": "23.1.5", "target": "aarch64-none-elf"}
        assert json.loads(read("nacp.json")) == {"name": "FF7 Recomp NX", "author": "ff7-recomp-nx",
                                                 "version": read("NACP_VERSION").strip()}
        nacp = z.read(kitformat.NRO_NACP)
        romfs = z.read(kitformat.NRO_ROMFS)
        compile_a = read("compile.args").splitlines()
        final_a = read(kitformat.FINAL_ARGS).splitlines()
    for want in FORMAT2_FILES:
        assert want in names, want
    for name in ("FINAL_ARGS", "RUNTIME_O", "MODULE_NAME_O", "LINKER_SCRIPT", "WRAPPED", "NRO_NACP", "NRO_ROMFS"):
        assert getattr(kitformat, name) in names, name
    assert not [n for n in names if n.startswith(("rt/", "romfs/", "include/newlib/c++/")) or n == "link.args"]
    assert "link/runtime.map" not in names   # R8: machine paths; it stays in the build folder
    assert (build / "runtime-block" / "runtime.map").is_file()
    assert len(nacp) == 0x4000 and nacp[:13] == b"FF7 Recomp NX"   # nacptool's control.nacp
    assert len(romfs) > 0x50 and b"a.xml" in romfs.replace(b"\0", b"")   # build_romfs' image (UTF-16 names)
    assert "--target=aarch64-none-elf" in compile_a and "@KIT@/include/newlib" in compile_a
    assert {t for a in compile_a for t in kitformat.FORMAT2_TOKENS if t in a} <= {kitformat.KIT, kitformat.GEN}
    assert {t for a in final_a for t in kitformat.FORMAT2_TOKENS if t in a} == \
        {kitformat.KIT, kitformat.OUT, kitformat.GUEST_RSP}
    assert next(out.glob("*.zip")).name == kitformat.zip_name("switch2", "v2.0.10-170-gabcdef1-dirty")
    lic = sorted(n[len("licenses/"):] for n in names if n.startswith("licenses/"))
    assert len(lic) == len(make_kit.KIT_LICENSES) + 2   # libounce's folder holds three texts
    assert "TODO-Task14" not in " ".join(names) and "TODO-Task14" not in log.out
    assert f"licenses/: {len(lic)} licence texts" in log.out


@needs_a64
def test_release_kit_carries_every_licence(tmp_path, capsys):
    """--release: the gate passes with the real list (no TODO-Task14), and every KIT_LICENSES text is in the kit."""
    root, dkp, build = _fake_tree(tmp_path, "v2.0.10-170-gabcdef1")
    out = tmp_path / "kitout"
    rc = _pack(str(build), str(out), root=str(root), devkitpro=str(dkp), release=True)
    log = capsys.readouterr()
    assert rc == 0, log.out + log.err
    with zipfile.ZipFile(next(out.glob("*.zip"))) as z:
        names = set(z.namelist())
        assert z.read("licenses/ffnx/COPYING.TXT") == b"external/FFNx/COPYING.TXT licence text\n"
    for rel, src in make_kit.KIT_LICENSES:
        assert any(n == f"licenses/{rel}" or n.startswith(f"licenses/{rel}/") for n in names), rel


@needs_a64
def test_missing_licence_refused(tmp_path, capsys):
    root, dkp, build = _fake_tree(tmp_path, "v2.0.10-170-gabcdef1")
    (root / "external" / "deps" / "rcheevos" / "LICENSE").unlink()
    out = tmp_path / "kitout"
    rc = _pack(str(build), str(out), root=str(root), devkitpro=str(dkp), release=True)
    log = capsys.readouterr()
    assert rc != 0
    assert "licence texts missing: " in log.out + log.err and "rcheevos" in log.out + log.err
    assert not list(out.glob("*.zip"))


@needs_a64
def test_allow_dirty_logged(tmp_path, capsys):
    version = "v2.0.10-170-gabcdef1-dirty"
    root, dkp, build = _fake_tree(tmp_path, version)
    out = tmp_path / "kitout"
    rc = _pack(str(build), str(out), allow_dirty=True, root=str(root), devkitpro=str(dkp))
    log = capsys.readouterr().out
    assert rc == 0, log
    assert f"make_kit: packing a dirty tree (--allow-dirty): VERSION {version}" in log
    assert "gate: PASS (console switch2; 0 archives, 2 objects, 0 recomp_ members, 0 sub_ symbols)" in log
    zpath = out / f"kit-switch2-{version}.zip"
    assert f"kit: {zpath} (" in log and f"version {version}, format 2, runtime.o " in log
    with zipfile.ZipFile(zpath) as z:
        names = set(z.namelist())
        assert z.read("VERSION").decode().strip() == version
        assert z.read(kitformat.FINAL_ARGS).decode().splitlines().count(kitformat.GUEST_RSP) == 1
        assert "-I@GEN@" in z.read("compile.args").decode().splitlines()
        man = z.read(kitformat.MANIFEST).decode()
    for want in ("link/runtime.o", "include/recomp_types.h",
                 "include/portable_guest.h", "lift/tools/run_lift.py", "lift/pcrecomp/tools/lift/lift32.py",
                 "lift/config/hooks.txt", "lift/config/catalog.json.gz", "lift/config/ffnx_manifests/ffnx_manifest_l1.json",
                 "sd/shaders/FFNx.flat.vk.frag", "sd/FFNx.toml", "sd/FFNx.lighting.toml", "sd/7thHeaven.var",
                 "sd/icon.jpg", "TOOLCHAIN", "nacp.json", "NACP_VERSION", "LIFTVERSION", "COMPILEVERSION"):
        assert want in names, want
    for not_wanted in ("sd/shaders/FFNx.flat.gles.frag", "sd/FFNx.vert", "lift/pcrecomp/tools/lift/notes.asm"):
        assert not_wanted not in names
    assert len(man.splitlines()) == len(names) - 1
    assert "nro/romfs.bin" not in names   # a stub-launcher kit has no romfs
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
def test_machine_path_in_block_refused(tmp_path, capsys):
    version = "v2.0.10-170-gabcdef1-dirty"
    root, dkp, build = _fake_tree(tmp_path, version)
    src = root / "external" / "bx" / "src" / "bx.c"
    src.parent.mkdir(parents=True)
    src.write_text("const char *where(void) { return __FILE__; }\n")
    obj = build / "CMakeFiles" / "nx_thread_detach.dir" / "nx_thread_detach.o"
    subprocess.run([_a64("gcc"), "-c", str(src), "-o", str(obj)], check=True)
    out = tmp_path / "kitout"
    rc = _pack(str(build), str(out), allow_dirty=True, root=str(root), devkitpro=str(dkp))
    log = capsys.readouterr()
    assert rc == 1, log.out + log.err
    assert f"gate: no file may hold {root}" in log.out
    assert f"REFUSED link/runtime.o: holds this machine's path {root}" in log.out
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
        rc = _pack(str(build), str(out), allow_dirty=True, root=str(root), devkitpro=str(dkp))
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
    rc = _pack(str(build), str(out), allow_dirty=True, root=str(root), devkitpro=str(dkp))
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


def test_minizip_pinned():
    """The libraries the block takes from the portlibs are the pinned files (switch-zlib owns libminizip.a)."""
    assert make_kit.LINKED_PINS["minizip"] == "portlibs/switch/lib/libminizip.a"
    assert set(make_kit.LINKED_PINS) == {"vulkan", "z", "minizip", "curl"}


@needs_a64
@pytest.mark.parametrize("lib", ["libcurl.a", "libminizip.a"])
def test_link_without_curl_or_minizip_refused(lib, tmp_path, capsys):
    root, dkp, build = _fake_tree(tmp_path, "v2.0.10-170-gabcdef1-dirty")
    ninja = build / "build.ninja"
    ninja.write_text(ninja.read_text().replace(f"{dkp}/portlibs/switch/lib/{lib}", ""))
    rc = _pack(str(build), str(tmp_path / "kitout"), allow_dirty=True, root=str(root), devkitpro=str(dkp))
    assert rc == 1
    assert lib in capsys.readouterr().err


def _romfs_tree(tmp_path, launcher, console="switch2"):
    root, dkp, build = _fake_tree(tmp_path, "v2.0.10-170-gabcdef1-dirty", console)
    if launcher == "brls":
        ninja = build / "build.ninja"
        ninja.write_text(ninja.read_text().replace("CMakeFiles/nx_game_main.dir/nx_stub_launcher.o",
                                                   "CMakeFiles/nx_game_main.dir/nx_stub_launcher.o "
                                                   "CMakeFiles/nx_game_main.dir/nx_launcher_brls.o "
                                                   "CMakeFiles/nx_game_main.dir/nx_services.o"))
        for n in ("nx_launcher_brls", "nx_services"):
            _cc(f"void {n}_x(void) {{}}\n", build / "CMakeFiles" / "nx_game_main.dir" / f"{n}.o")
        archives = [n for n in BREL_ARCHIVES if console == "switch2" or n != "libSDL3.a"]   # switch1: deko3d, no SDL3
        for n in archives:
            _cc(f"void {n[3:-2]}_x(void) {{}}\n", build / "o" / f"{n}.o")
            _ar(build / "brls" / n, build / "o" / f"{n}.o")
        first = FAKE_CONSOLE[console]["libs"].split()[0]
        ninja.write_text(ninja.read_text().replace(f" {first}", " " + " ".join(f"brls/{n}" for n in archives)
                                                   + f" {first}", 1))
    return root, dkp, build


@needs_a64
def test_romfs_packed(tmp_path, capsys):
    root, dkp, build = _romfs_tree(tmp_path, "brls")
    (build / "romfs" / "xml").mkdir(parents=True)
    (build / "romfs" / "xml" / "a.xml").write_text("<x/>\n")
    (build / "romfs" / "i18n").mkdir()
    (build / "romfs" / "i18n" / "en-US.json").write_text("{}\n")
    out = tmp_path / "kitout"
    rc = _pack(str(build), str(out), allow_dirty=True, root=str(root), devkitpro=str(dkp))
    log = capsys.readouterr().out
    assert rc == 0, log
    with zipfile.ZipFile(next(out.glob("*.zip"))) as z:
        names = set(z.namelist())
        man = z.read(kitformat.MANIFEST).decode()
        romfs = z.read(kitformat.NRO_ROMFS).replace(b"\0", b"")
    assert not [n for n in names if n.startswith("romfs/")]   # format 2: the image, built at kit time
    assert b"a.xml" in romfs and b"en-US.json" in romfs and b"<x/>" in romfs
    assert f"  {kitformat.NRO_ROMFS}" in man


@needs_a64
def test_brls_kit_without_romfs_refused(tmp_path, capsys):
    root, dkp, build = _romfs_tree(tmp_path, "brls")
    rc = _pack(str(build), str(tmp_path / "kitout"), allow_dirty=True, root=str(root), devkitpro=str(dkp))
    assert rc == 1
    assert "romfs" in capsys.readouterr().err


@needs_a64
def test_stub_kit_needs_no_romfs(tmp_path, capsys):
    root, dkp, build = _romfs_tree(tmp_path, "stub")
    rc = _pack(str(build), str(tmp_path / "kitout"), allow_dirty=True, root=str(root), devkitpro=str(dkp))
    assert rc == 0, capsys.readouterr()


def test_cli_release_flag(monkeypatch):
    """--release (build_kit.sh --release) reaches make_kit; --allow-dirty keeps its own meaning."""
    seen = {}
    monkeypatch.setattr(make_kit, "make_kit", lambda b, o, allow_dirty=False, **kw: seen.update(allow=allow_dirty, **kw) or 0)
    assert make_kit.main(["b", "o", "--release"]) == 0
    assert seen == {"allow": False, "release": True, "console": "switch2"}
    assert make_kit.main(["b", "o", "--allow-dirty"]) == 0
    assert seen == {"allow": True, "release": False, "console": "switch2"}
    # --console (build_kit.sh --console): the kit's console; switch2 when not given (0.1.0's only one)
    assert make_kit.main(["b", "o", "--console", "switch1"]) == 0 and seen["console"] == "switch1"
    with pytest.raises(SystemExit):
        make_kit.main(["b", "o", "--console", "switch3"])


@pytest.mark.parametrize("describe, names", [
    ("nx-v0.1.0", ("0.1.0", "0.1.0")),
    ("nx-v0.1.0-3-gabc1234", ("0.1.0-3-gabc1234", "gabc1234")),
    ("nx-v0.1.0-3-gabc1234-dirty", ("0.1.0-3-gabc1234-dirty", "gabc1234-dirty")),
    ("nx-v0.1.0-dirty", ("0.1.0-dirty", "0.1.0-dirty")),
    ("nx-v0.12.345", ("0.12.345", "0.12.345")),
    ("nx-v0.1.0-rc1", ("0.1.0-rc1", "0.1.0-rc1")),
    ("abc1234", ("0.0.0-gabc1234", "0.0.0-gabc1234")),
    ("abc1234-dirty", ("0.0.0-gabc1234-dirty", "gabc1234-dirty")),
    ("nx-v0.1.0-3-gabc123456-dirty", ("0.1.0-3-gabc123456-dirty", "gabc123456")),
    ("nx-v0.1.0-3-gabc1234567890123456-dirty", ("0.1.0-3-gabc1234567890123456-dirty", "gabc12345678901")),
    ("nx-v0.10.0-rc1-dirty", ("0.10.0-rc1-dirty", "0.10.0-rc1")),
])
def test_version_from_describe(describe, names):
    assert make_kit.version_names(describe) == names
    assert len(names[1]) <= 15


def test_version_names_no_hash_too_long_raises():
    with pytest.raises(make_kit.KitError):
        make_kit.version_names("nx-v10.10.10-rc1.long-dirty")


def test_version_names_cli():
    r = subprocess.run([sys.executable, TOOL, "--version-names", "nx-v0.1.0-3-gabc1234"], capture_output=True, text=True)
    assert r.returncode == 0 and r.stdout.strip() == "0.1.0-3-gabc1234;gabc1234"
    r = subprocess.run([sys.executable, TOOL, "--version-names", ""], capture_output=True, text=True)
    assert r.returncode != 0


# ---- S1b Task 6: the Switch 1 kit (kit-switch1-<V>.zip: libnx, the A57's flags, OpenGL ES shaders, deko3d) ----

DEKO3D_SHADERS = ("fill_vsh.dksh", "fill_fsh.dksh", "fill_aa_fsh.dksh")   # dk_renderer.cpp's romfs:/shaders/
SWITCH1_OBJECTS = ("nouveau.o", "nx_gl_bocache.o")   # our copy of the OpenGL driver's buffer code (S1c Task 32)
SWITCH1_ONLY = ("libnx/LICENSE.md", "mesa/license.html", "libdrm/COPYING", "deko3d/LICENSE", "nanovg-deko3d/LICENSE")
SWITCH2_ONLY = ("libounce", "ouncevk", "sdl3/LICENSE.txt", "nanovg-vulkan/LICENSE.txt")


def test_zip_name_names_the_console():
    assert kitformat.CONSOLE == "CONSOLE"
    assert kitformat.zip_name("switch1", "0.2.0") == "kit-switch1-0.2.0.zip"
    assert kitformat.zip_name("switch2", "0.2.0") == "kit-switch2-0.2.0.zip"
    with pytest.raises(kitformat.KitError, match="switch3"):
        kitformat.zip_name("switch3", "0.2.0")


def test_kit_consoles_table():
    """One row per console; switch2's is today's kit (LINKED_PINS, REQUIRED_RT_BRLS, KIT_LICENSES)."""
    from ff7nx import consoles
    assert set(make_kit.KIT_CONSOLES) == set(consoles.KEYS)
    s1, s2 = make_kit.KIT_CONSOLES["switch1"], make_kit.KIT_CONSOLES["switch2"]
    assert (s2.syslib, s2.pins, s2.required_brls, s2.licences) == \
        ("libounce", make_kit.LINKED_PINS, make_kit.REQUIRED_RT_BRLS, make_kit.KIT_LICENSES)
    assert s1.syslib == "libnx"
    assert s1.pins == {"z": "portlibs/switch/lib/libz.a", "minizip": "portlibs/switch/lib/libminizip.a",
                       "curl": "portlibs/switch/lib/libcurl.a", "deko3d": "libnx/lib/libdeko3d.a",
                       "EGL": "portlibs/switch/lib/libEGL.a", "GLESv2": "portlibs/switch/lib/libGLESv2.a",
                       "glapi": "portlibs/switch/lib/libglapi.a", "drm_nouveau": "portlibs/switch/lib/libdrm_nouveau.a"}
    assert s1.required_brls == tuple(n for n in make_kit.REQUIRED_RT_BRLS if n != "libSDL3.a")
    assert s1.required == SWITCH1_OBJECTS and s2.required == ()
    rels1, rels2 = {r for r, _ in s1.licences}, {r for r, _ in s2.licences}
    assert set(SWITCH1_ONLY) <= rels1 and not rels1 & set(SWITCH2_ONLY)
    assert set(SWITCH2_ONLY) <= rels2 and not rels2 & set(SWITCH1_ONLY)
    assert rels1 - set(SWITCH1_ONLY) == rels2 - set(SWITCH2_ONLY)   # the rest is common
    # P12: the deko3d sample framework borealis builds into libborealis.a on Switch 1, from the repo (no fetch)
    assert dict(s1.licences)["nanovg-deko3d/LICENSE"] == \
        "external/borealis/library/lib/extern/nanovg/deko3d/framework/LICENSE"


def _pin_dkp(tmp_path):
    dkp = tmp_path / "dkp"
    for rel in ("libnx/lib/libnx.a", "libnx/lib/libdeko3d.a",
                *(f"portlibs/switch/lib/lib{n}.a" for n in ("EGL", "GLESv2", "glapi", "drm_nouveau", "z", "curl",
                                                            "minizip"))):
        (dkp / rel).parent.mkdir(parents=True, exist_ok=True)
        (dkp / rel).write_text(rel)
    return dkp


SWITCH1_LINK = ["-L@DEVKITPRO@/libnx/lib", "-L@DEVKITPRO@/portlibs/switch/lib", "-fPIE",
                "-specs=@DEVKITPRO@/libnx/switch.specs", "@DEVKITPRO@/portlibs/switch/lib/libcurl.a",
                "@DEVKITPRO@/portlibs/switch/lib/libminizip.a", "-lEGL", "-lGLESv2", "-lglapi", "-ldrm_nouveau",
                "-ldeko3d", "-lz", "-lnx", "-lm"]


def test_switch1_pins(tmp_path):
    """The Switch 1 link's libraries resolve to the pinned files (Mesa's, libdrm_nouveau's, deko3d's from libnx) with
    libnx's specs; -lEGL resolving elsewhere, a pin the link does not name, or libounce's specs is refused."""
    dkp = str(_pin_dkp(tmp_path))
    make_kit._check_pins(SWITCH1_LINK, dkp, "switch1")
    other = tmp_path / "dkp" / "portlibs" / "switch2" / "lib" / "libEGL.a"
    other.parent.mkdir(parents=True)
    other.write_text("another EGL")
    with pytest.raises(kitformat.KitError, match=r"-lEGL resolves to portlibs/switch2/lib/libEGL\.a, not the pinned "
                                                 r"portlibs/switch/lib/libEGL\.a"):
        make_kit._check_pins(["-L@DEVKITPRO@/portlibs/switch2/lib"] + SWITCH1_LINK, dkp, "switch1")
    with pytest.raises(kitformat.KitError, match=r"libdeko3d\.a"):
        make_kit._check_pins([a for a in SWITCH1_LINK if a != "-ldeko3d"], dkp, "switch1")
    with pytest.raises(kitformat.KitError, match="libnx's switch.specs"):
        make_kit._check_pins([a.replace("libnx/switch.specs", "libounce/switch.specs") for a in SWITCH1_LINK], dkp,
                             "switch1")
    with pytest.raises(kitformat.KitError, match=r"libvulkan\.a"):   # the Switch 2 table wants its own pins
        make_kit._check_pins(SWITCH1_LINK, dkp)


def test_switch1_without_sdl3():
    """The Switch 1 launcher draws through deko3d: its link has no libSDL3.a; Switch 2's still needs it."""
    rt = _rt_names("brls", drop=("libSDL3.a",)) | {n: "/x/" + n for n in SWITCH1_OBJECTS}
    make_kit.check_required_rt(rt, "switch1")
    for n in SWITCH1_OBJECTS:   # without it the players' link would take the archive's nouveau.o
        with pytest.raises(kitformat.KitError, match=n.replace(".", r"\.")):
            make_kit.check_required_rt({k: v for k, v in rt.items() if k != n}, "switch1")
    with pytest.raises(kitformat.KitError, match=r"libSDL3\.a"):
        make_kit.check_required_rt(rt)
    with pytest.raises(kitformat.KitError, match=r"libborealis\.a"):
        make_kit.check_required_rt(_rt_names("brls", drop=("libSDL3.a", "libborealis.a")), "switch1")
    with pytest.raises(kitformat.KitError, match=r"build_ffmpeg_nx\.sh --switch1"):   # the console's FFmpeg
        make_kit.check_required_rt(_rt_names("brls", drop=("libSDL3.a", "libavcodec.a")), "switch1")


def _launcher_romfs(build, deko3d):
    (build / "romfs" / "xml").mkdir(parents=True)
    (build / "romfs" / "xml" / "a.xml").write_text("<x/>\n")
    if deko3d:   # cmake/borealis.cmake's ff7nx_deko3d_shaders (uam) on a Switch 1 configure
        (build / "romfs" / "shaders").mkdir()
        for n in DEKO3D_SHADERS:
            (build / "romfs" / "shaders" / n).write_bytes(b"dksh")


@needs_a64
def test_switch1_kit_layout(tmp_path, capsys):
    root, dkp, build = _romfs_tree(tmp_path, "brls", "switch1")
    _launcher_romfs(build, deko3d=True)
    out = tmp_path / "kitout"
    rc = _pack(str(build), str(out), True, root=str(root), devkitpro=str(dkp), console="switch1")
    log = capsys.readouterr()
    assert rc == 0, log.out + log.err
    version = "v2.0.10-170-gabcdef1-dirty"
    zpath = out / f"kit-switch1-{version}.zip"
    assert [p.name for p in out.iterdir()] == [zpath.name]
    with zipfile.ZipFile(zpath) as z:
        names = set(z.namelist())
        assert z.read(kitformat.CONSOLE) == b"switch1\n"
        compile_a = z.read(kitformat.COMPILE_ARGS).decode().splitlines()
        romfs = z.read(kitformat.NRO_ROMFS).replace(b"\0", b"")
    shaders = sorted(n for n in names if n.startswith("sd/shaders/"))
    assert shaders == ["sd/shaders/FFNx.flat.gles.frag"], shaders   # *.gles.* only
    for want in FORMAT2_FILES:   # format 2's layout, but Switch 2's own licence texts
        if not want.startswith(("licenses/libounce/", "licenses/ouncevk/")):
            assert want in names, want
    for rel in SWITCH1_ONLY:
        assert f"licenses/{rel}" in names, rel
    assert not [n for n in names if n.startswith(tuple(f"licenses/{r}" for r in SWITCH2_ONLY))]
    assert "-march=armv8-a+crc+crypto" in compile_a and "-mtune=cortex-a57" in compile_a
    assert not [a for a in compile_a if "a78c" in a or "SWITCH2" in a], compile_a
    assert all(n.encode() in romfs for n in DEKO3D_SHADERS)
    assert "make_kit: console switch1 (Switch 1): libnx, OpenGL ES shaders (*.gles.*)" in log.out
    assert f"kit: {zpath} (" in log.out


@needs_a64
def test_switch1_kit_refused_without_deko3d_shaders(tmp_path, capsys):
    """P13: a Switch 1 kit whose romfs lacks deko3d's shaders is refused by the gate (every launcher would fail)."""
    root, dkp, build = _romfs_tree(tmp_path, "brls", "switch1")
    _launcher_romfs(build, deko3d=False)
    out = tmp_path / "kitout"
    rc = _pack(str(build), str(out), True, root=str(root), devkitpro=str(dkp), console="switch1")
    log = capsys.readouterr()
    assert rc == 1, log.out + log.err
    assert "REFUSED nro/romfs.bin: " in log.out and "fill_aa_fsh.dksh" in log.out, log.out
    assert not list(out.glob("*.zip"))


@needs_a64
def test_switch2_kit_from_the_default(tmp_path, capsys):
    """console defaults to switch2: today's kit, named and marked so, with the Vulkan shaders only."""
    root, dkp, build = _fake_tree(tmp_path, "v2.0.10-170-gabcdef1-dirty")
    out = tmp_path / "kitout"
    rc = _pack(str(build), str(out), True, root=str(root), devkitpro=str(dkp))
    log = capsys.readouterr().out
    assert rc == 0, log
    with zipfile.ZipFile(out / "kit-switch2-v2.0.10-170-gabcdef1-dirty.zip") as z:
        assert z.read(kitformat.CONSOLE) == b"switch2\n"
        assert sorted(n for n in z.namelist() if n.startswith("sd/shaders/")) == ["sd/shaders/FFNx.flat.vk.frag"]
    assert "make_kit: console switch2 (Switch 2): libounce, Vulkan shaders (*.vk.*)" in log


def test_unknown_console_refused(tmp_path, capsys):
    build = _version_only_build(tmp_path, "v2.0.10-170-gabcdef1")
    assert make_kit.make_kit(str(build), str(tmp_path / "out"), console="switch3") == 1
    assert "make_kit: unknown console 'switch3'" in capsys.readouterr().err
