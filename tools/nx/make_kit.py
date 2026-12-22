#!/usr/bin/env python3
"""Pack a console's engine kit from a kit build (tools/nx/build_kit.sh runs this after building build/nx-kit, or
build/nx1-kit for Switch 1).

usage: make_kit.py <build_dir> <out_dir> [--console switch1|switch2] [--allow-dirty] [--release]

The kit holds no game code (ruling M4a-R7), and (format 2) nothing that needs devkitPro on the player's PC. There the
builder lifts the player's own ff7_en.exe with the kit's lifter, compiles the C with the bundled clang and the kit's
compile.args, links it with ld.lld, the kit's runtime block and final.args, and packs the NRO in Python with the kit's
prebuilt NACP and romfs image. The layout and the tokens are builder/ff7nx/kitformat.py's; this writes
<out_dir>/kit-<console>-<VERSION>.zip (--console, default switch2: S1b Task 6). What differs per console is KIT_CONSOLES'
row (the system library whose specs and link script the link uses, the pinned portlibs, the launcher's archives, the
licence texts), the CONSOLE file, sd/shaders' set (consoles.get(console).shader_tag) and FFmpeg's build/ffmpeg-<console>:
  CONSOLE        the console's key (switch1 | switch2)
  compile.args   harvested from the build's ff7_no_guest.c compile (the guest's flags; -g kept: the builder decides;
                 the kit build's -f*-prefix-map path strip dropped, logged), then made clang's (clang_compile_args)
  link/          the runtime block, made by tools/nx/make_runtime_block.py from the same link into
                 <build_dir>/runtime-block (its runtime.map, which names this machine's paths, stays there)
  nro/           the NACP (nacptool) and the launcher's romfs image (build_romfs; brls builds only, M4b-R29)
  include/newlib devkitA64's newlib C headers (no c++/)
  licenses/      the full licence text of every component the kit carries (KIT_CONSOLES[console].licences;
                 THIRD-PARTY-NOTICES.md names each: tools/release/)
  include/, lift/, sd/, FORMAT, VERSION, NACP_VERSION, nacp.json, TOOLCHAIN, LIFTVERSION, COMPILEVERSION, MANIFEST.sha256
The link line is still harvested and checked as before (the launcher's and FFmpeg's inputs present and built, the
portlibs the pinned files), since the block is made from it.
VERSION comes from the build's ff7nx_version.txt (src/nx/CMakeLists.txt, FF7NX_KIT): the git describe compiled into
the runtime. A -dirty VERSION is refused unless --allow-dirty is given (logged; ruling M4a-R8). The gate
(tools/nx/kit_gate.py) checks the kit before the zip is written, this machine's paths (the repo root, $HOME) included.
A missing licence text is a refusal. --release (build_kit.sh --release) has the gate refuse a licenses/TODO-Task14 too
(the unfinished list of kits made before Task 14).
Exit codes: 0 written; 1 the gate refused, or a harvest or packing error (one line; an unreadable file or a malformed
Ninja line too: the half-made <name>.tmp.d is removed); 2 a -dirty VERSION without --allow-dirty.
"""
import argparse
import hashlib
import importlib.util
import json
import os
import re
import shlex
import shutil
import subprocess
import sys
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, os.path.join(ROOT, "builder"))
from dataclasses import dataclass  # noqa: E402

from ff7nx import consoles  # noqa: E402
from ff7nx import kitformat as kf  # noqa: E402
from ff7nx.kitformat import KitError  # noqa: E402


def _import(name):
    spec = importlib.util.spec_from_file_location(name, os.path.join(HERE, name + ".py"))
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


kit_gate = _import("kit_gate")

ELF = "ff7-recomp-nx.elf"
NACP_NAME, NACP_AUTHOR = "FF7 Recomp NX", "ff7-recomp-nx"   # src/nx/CMakeLists.txt's nx_generate_nacp
# what the link names besides the libraries: a kit without one of these cannot make the game NRO
REQUIRED_RT = ("nx_main.o", "nx_exit.o", "nx_initheap.o", "nx_thread_detach.o", "libff7_core.a", "libff7_launcher_core.a",
               "libavformat.a", "libavcodec.a", "libswscale.a", "libswresample.a", "libavutil.a")
# the launcher's entry (M4b-R2, R30): the build's FF7NX_LAUNCHER, read from the link line. nx_stub_launcher.o is in both
# modes (the brls build's FF7NX_LAUNCHER_UI=stub control), so the brls entry object decides.
BRLS_ENTRY, STUB_ENTRY = "nx_launcher_brls.o", "nx_stub_launcher.o"
# libff7_launcher_ui.a: the launcher's pages (M4b Task 14), which nx_launcher_brls.o runs
REQUIRED_RT_BRLS = (BRLS_ENTRY, "nx_services.o", "libff7_launcher_ui.a", "libborealis.a", "libSDL3.a", "libfmt.a", "libyogacore.a",
                    "libtinyxml2.a")
# (tweeny is header-only: an INTERFACE target, no archive; the brief named a libtweeny.a that no build makes)
# the libraries the link resolves (by -l<name> through its -L order, or by path) to a pinned file (M4b-R30): what the
# runtime block takes from the portlibs. libcurl.a is PL1's switch-curl, the TLS route Q-M4a-2 chose (M4a-R4);
# switch-zlib owns libz.a and libminizip.a.
LINKED_PINS = {"vulkan": "portlibs/switch2/lib/libvulkan.a", "z": "portlibs/switch/lib/libz.a",
               "minizip": "portlibs/switch/lib/libminizip.a", "curl": "portlibs/switch/lib/libcurl.a"}
# TOOLCHAIN (format 2): the clang the release bundles (spec 6.3; 23.1.5 tested) and the guest's target
CLANG_TARGET = "aarch64-none-elf"
TOOLCHAIN_JSON = {"llvm": "23.1.5", "target": CLANG_TARGET}
# what the kit takes from devkitPro at kit time (devkitPro-relative)
NEWLIB_INCLUDE = "devkitA64/aarch64-none-elf/include"   # newlib's C headers (its c++/ is libstdc++'s: left out)
NACPTOOL, BUILD_ROMFS = "tools/bin/nacptool", "tools/bin/build_romfs"
BUILD_ROMFS_DIR = "romfs"   # the build folder's launcher romfs (build_romfs packs it into the kit's nro/romfs.bin)
# the harvested link line (an input to make_runtime_block, never shipped): its rt/ names and its tokens, devkitPro's
# folder (kf.DEVKITPRO) among them
HARVEST_RT = "rt"
HARVEST_TOKENS = kf.FORMAT2_TOKENS + (kf.DEVKITPRO,)
BLOCK_DIR = "runtime-block"   # in the build folder: the block as make_runtime_block writes it, runtime.map included
BLOCK_FILES = {"runtime.o": kf.RUNTIME_O, "module_name.o": kf.MODULE_NAME_O, "switch.ld": kf.LINKER_SCRIPT,
               "final.args": kf.FINAL_ARGS, "WRAPPED": kf.WRAPPED}   # runtime.map is not shipped (R8)
# licenses/: the full licence text of every component the kit carries (tools/release/THIRD-PARTY-NOTICES.md names
# each, with its version and source): (where under licenses/, where from). "dkp:" is devkitPro's own licence folders
# (a folder is copied whole: libounce's, OunceVK's) and files; the rest is the repo root's: the pinned sources' own
# texts (external/: tools/setup.sh and tools/fetch_deps.sh fetch them) and, for those neither ships,
# tools/release/licenses/kit/ (fetched from upstream or quoted from the sources' headers; the notices give the URLs).
# A missing text is a refusal: a kit is never packed with part of the list. Both consoles' kits carry the common list;
# each adds its own (THIRD-PARTY-NOTICES.md: "The Switch 2 kit only", "The Switch 1 kit only").
KIT_LICENSES_COMMON = (
    ("ff7-recomp-nx/LICENSE", "LICENSE"),   # GPL-3: this fork, and the Moonlight-Switch keyboard it adapts
    ("newlib/COPYING.NEWLIB", "tools/release/licenses/kit/newlib/COPYING.NEWLIB"),   # newlib, libsysbase
    ("gcc/COPYING3", "tools/release/licenses/kit/gcc/COPYING3"),   # libstdc++, libgcc
    ("gcc/COPYING.RUNTIME", "tools/release/licenses/kit/gcc/COPYING.RUNTIME"),
    ("zlib/LICENSE", "dkp:portlibs/switch/licenses/switch-zlib/LICENSE"),   # zlib and minizip (switch-zlib)
    ("curl/COPYING", "tools/release/licenses/kit/curl/COPYING"),   # switch-curl ships none
    ("ffmpeg/COPYING.LGPLv2.1", "external/deps/ffmpeg/COPYING.LGPLv2.1"),
    ("ffmpeg/LICENSE.md", "external/deps/ffmpeg/LICENSE.md"),
    ("borealis/LICENSE", "external/borealis/LICENSE"),
    ("borealis/NOTICE", "external/borealis/NOTICE"),
    ("material-icons/LICENSE.txt", "external/borealis/resources/material/LICENSE.txt"),
    ("yoga/LICENSE", "external/borealis/library/lib/extern/yoga/LICENSE"),
    ("fmt/LICENSE", "external/borealis/library/lib/extern/fmt/LICENSE"),
    ("tinyxml2/LICENSE.txt", "tools/release/licenses/kit/tinyxml2/LICENSE.txt"),
    ("nanovg/LICENSE", "external/borealis/library/lib/extern/nanovg/LICENSE"),
    ("libpulsar/LICENSE.md", "external/borealis/library/lib/extern/switch-libpulsar/LICENSE.md"),
    ("libretro-common/LICENSE.txt", "tools/release/licenses/kit/libretro-common/LICENSE.txt"),
    ("tweeny/LICENSE", "external/borealis/library/lib/extern/tweeny/LICENSE"),
    ("stb/LICENSE", "external/bimg/3rdparty/stb/LICENSE"),
    ("bgfx/LICENSE", "external/bgfx/LICENSE"),
    ("bx/LICENSE", "external/bx/LICENSE"),
    ("bimg/LICENSE", "external/bimg/LICENSE"),
    ("astc-encoder/LICENSE.txt", "external/bimg/3rdparty/astc-encoder/LICENSE.txt"),
    ("miniz/LICENSE", "external/bimg/3rdparty/tinyexr/deps/miniz/LICENSE"),
    ("tinyexr/LICENSE", "external/bimg/3rdparty/tinyexr/LICENSE"),
    ("lodepng/LICENSE", "external/bimg/3rdparty/lodepng/LICENSE"),
    ("simplewebp/LICENSE.md", "external/bimg/3rdparty/simplewebp/LICENSE.md"),
    ("nanosvg/LICENSE", "external/bimg/3rdparty/nanosvg/LICENSE"),
    ("spirv-cross/LICENSE", "external/bgfx/3rdparty/spirv-cross/LICENSE"),
    ("ffnx/COPYING.TXT", "external/FFNx/COPYING.TXT"),
    ("imgui/LICENSE.txt", "external/deps/imgui/LICENSE.txt"),
    ("libpng/LICENSE", "external/deps/libpng/LICENSE"),
    ("xxhash/LICENSE", "external/deps/xxhash/LICENSE"),
    ("pugixml/LICENSE.md", "external/deps/pugixml/LICENSE.md"),
    ("tomlplusplus/LICENSE", "external/deps/tomlplusplus/LICENSE"),
    ("cgltf/LICENSE", "external/deps/cgltf/LICENSE"),
    ("cmrc/LICENSE.txt", "external/deps/cmrc/LICENSE.txt"),
    ("soloud/LICENSE", "external/deps/soloud/LICENSE"),
    ("vgmstream/COPYING", "external/deps/vgmstream/COPYING"),
    ("ogg/COPYING", "external/deps/ogg/COPYING"),
    ("vorbis/COPYING", "external/deps/vorbis/COPYING"),
    ("openpsf/LICENSE", "external/deps/openpsf/LICENSE"),
    ("psflib/LICENSE", "external/deps/psflib/LICENSE"),
    ("highly_experimental/LICENSE.TXT", "external/deps/highly_experimental/LICENSE.TXT"),
    ("rcheevos/LICENSE", "external/deps/rcheevos/LICENSE"),
    ("lzma-sdk/LICENSE.txt", "tools/release/licenses/kit/lzma-sdk/LICENSE.txt"),
    ("pcrecomp/LICENSE", "external/pcrecomp/LICENSE"),
    ("7th-heaven/LICENSE.txt", "external/7th-Heaven/LICENSE.txt"),
)
KIT_LICENSES_SWITCH2 = (
    ("libounce", "dkp:libounce/licenses"),   # libounce, libnx, mimalloc
    ("ouncevk", "dkp:portlibs/switch2/share/licenses/ouncevk"),   # libvulkan (OunceVK: Mesa's NVK)
    ("sdl3/LICENSE.txt", "external/sdl3-brls/LICENSE.txt"),   # the launcher's window and input on Switch 2
    ("nanovg-vulkan/LICENSE.txt", "external/borealis/library/lib/extern/nanovg-vulkan/LICENSE.txt"),
)
# Switch 1: libnx, Mesa (switch-mesa: libEGL, libGLESv2, libglapi), libdrm_nouveau and deko3d ship no licence text in
# their packages; tools/release/licenses/kit/ holds upstream's at the packaged version (the notices give the URLs).
# borealis' deko3d renderer carries the deko3d sample framework, which has its own (S1b P12).
KIT_LICENSES_SWITCH1 = (
    ("libnx/LICENSE.md", "tools/release/licenses/kit/libnx/LICENSE.md"),
    ("mesa/license.html", "tools/release/licenses/kit/mesa/license.html"),
    ("libdrm/COPYING", "tools/release/licenses/kit/libdrm/COPYING"),   # libdrm_nouveau's source headers (ours too)
    ("deko3d/LICENSE", "tools/release/licenses/kit/deko3d/LICENSE"),
    ("nanovg-deko3d/LICENSE", "external/borealis/library/lib/extern/nanovg/deko3d/framework/LICENSE"),
)
KIT_LICENSES = KIT_LICENSES_COMMON + KIT_LICENSES_SWITCH2   # the Switch 2 kit's (0.1.0's only kit)


@dataclass(frozen=True)
class KitConsole:
    """What a console's kit takes from its build: the system library (devkitPro's folder holding the switch.specs and
    switch.ld the link uses: the pinned ones), the libraries the link resolves to pinned portlib files, the brls
    launcher's link inputs, and the licence texts."""
    syslib: str
    pins: dict
    required_brls: tuple
    licences: tuple
    required: tuple = ()   # the console's own objects, whatever the launcher


_SWITCH1_PINS = {"z": LINKED_PINS["z"], "minizip": LINKED_PINS["minizip"], "curl": LINKED_PINS["curl"],
                 "deko3d": "libnx/lib/libdeko3d.a",   # borealis' renderer (deko3d's package installs it in libnx)
                 **{n: f"portlibs/switch/lib/lib{n}.a" for n in ("EGL", "GLESv2", "glapi", "drm_nouveau")}}   # bgfx GLES
KIT_CONSOLES = {
    "switch2": KitConsole("libounce", LINKED_PINS, REQUIRED_RT_BRLS, KIT_LICENSES),
    # the Switch 1 launcher draws through deko3d, without SDL3 (S1b D1)
    "switch1": KitConsole("libnx", _SWITCH1_PINS, tuple(n for n in REQUIRED_RT_BRLS if n != "libSDL3.a"),
                          KIT_LICENSES_COMMON + KIT_LICENSES_SWITCH1,
                          # our copy of the OpenGL driver's buffer code (src/nx/CMakeLists.txt nx_drm_nouveau): without it
                          # the link would take the archive's, which has no pool and knows no FF7_GL_BOCACHE
                          ("nouveau.o", "nx_gl_bocache.o")),
}
assert set(KIT_CONSOLES) == set(consoles.KEYS)
DKP_PREFIX = "dkp:"
LIFT_SCRIPTS = ("run_lift.py", "gen_retn_table.py", "gen_extents.py")
STORED = (".gz", ".jpg")   # already compressed
# the kit build's path strip (tools/env.sh FF7_PREFIX_MAP through FF7NX_PREFIX_MAP): harvest_compile_args drops these
PREFIX_MAPS = ("-ffile-prefix-map=", "-fmacro-prefix-map=", "-fdebug-prefix-map=")


def log(msg):
    print("make_kit: " + msg, flush=True)


def map_path(path, prefixes):
    """path with the first matching (prefix, token) applied; KitError for an absolute path no prefix covers."""
    for prefix, token in prefixes:
        if path == prefix or path.startswith(prefix.rstrip("/") + "/"):
            return token + path[len(prefix.rstrip("/")):]
    if os.path.isabs(path):
        raise KitError(f"unmapped path {path}: an absolute path of this machine would reach the kit")
    return path


_PATH_OPT = re.compile(r"^(-L|-I|-T|-[\w-]+=)(/.*)$")


def _map_arg(x, prefixes):
    if x.startswith("/"):
        return map_path(x, prefixes)
    m = _PATH_OPT.match(x)
    if m:
        return m.group(1) + map_path(m.group(2), prefixes)
    if re.search(r"[=,:]/", x):
        raise KitError(f"unmapped path in the argument {x}: an absolute path of this machine would reach the kit")
    return x


def _no_raw_paths(args, tokens=HARVEST_TOKENS):
    """Fail closed: an argument holding a "/" must hold a token too (a path form the mapping above did not know)."""
    for x in args:
        if "/" in x and not any(t in x for t in tokens):
            raise KitError(f"unmapped path in the argument {x}: an absolute path of this machine would reach the kit")
    return args


def _command(line):
    """The one real command of a Ninja line (CMake wraps links as `: && <cmd> && :`), as arguments."""
    segs, cur = [], []
    for t in shlex.split(line):
        if t == "&&":
            segs.append(cur)
            cur = []
        else:
            cur.append(t)
    segs.append(cur)
    real = [s for s in segs if s and s != [":"]]
    if len(real) != 1:
        raise KitError(f"expected one command in the Ninja line, found {len(real)}: {line[:200]}")
    return real[0]


def harvest_compile_args(line, root, devkitpro):
    """The guest compile's arguments without the compiler, its source, output and dependency files."""
    a = _command(line)[1:]
    recomp32 = os.path.join(root, "external", "pcrecomp", "runtime", "recomp32")
    gen = os.path.join(root, "generated", "recomp")
    pguest = os.path.join(root, "src", "host", "portable_guest.h")
    dk = [(devkitpro, kf.DEVKITPRO)]
    out, i = [], 0
    while i < len(a):
        x = a[i]
        if x == "-MD":
            i += 1
        elif x in ("-MT", "-MF", "-o", "-c"):
            i += 2
        elif x.startswith(PREFIX_MAPS):   # the kit build's own path strip (FF7NX_PREFIX_MAP): not the player's
            log(f"compile.args: dropped {x.split('=', 1)[0]} (the kit build's path strip; the guest is the player's)")
            i += 1
        elif x == "-include":
            if os.path.normpath(a[i + 1]) != pguest:
                raise KitError(f"unexpected forced include {a[i + 1]} (the guest's is {pguest})")
            out += ["-include", kf.KIT + "/include/portable_guest.h"]
            i += 2
        elif x == "-isystem":
            out += [x, map_path(a[i + 1], dk)]
            i += 2
        elif x.startswith("-I"):
            p = os.path.normpath(x[2:])
            out.append("-I" + kf.KIT + "/include" if p == recomp32 else "-I" + kf.GEN if p == gen else "-I" + map_path(p, dk))
            i += 1
        else:
            out.append(_map_arg(x, dk))
            i += 1
    return _no_raw_paths(out)


def clang_compile_args(args):
    """Format 2: harvest_compile_args' GCC arguments made the bundled clang's. -mtp=soft (devkitA64-only; the guest has
    no TLS, Q-REL-1) and every devkitPro include (-isystem or -I) go; --target, -nostdlibinc (only clang's own
    built-in headers besides) and newlib's C headers from the kit take their place. Any other @DEVKITPRO@ argument is
    refused: the player has no devkitPro."""
    newlib = ["-isystem", kf.KIT + "/" + kf.INCLUDE + "/newlib"]
    out, i, placed = ["--target=" + CLANG_TARGET, "-nostdlibinc"], 0, False
    while i < len(args):
        x = args[i]
        if x == "-isystem" and i + 1 < len(args) and args[i + 1].startswith(kf.DEVKITPRO + "/"):
            if not placed:
                out += newlib
                placed = True
            i += 2
            continue
        if x.startswith("-I" + kf.DEVKITPRO + "/") or x == "-mtp=soft":
            i += 1
            continue
        if kf.DEVKITPRO in x:
            raise KitError(f"compile argument {x} needs devkitPro (format 2: the player has none)")
        out.append(x)
        i += 1
    if not placed:
        out += newlib
    return only_tokens(kf.COMPILE_ARGS, _no_raw_paths(out, kf.FORMAT2_TOKENS), (kf.KIT, kf.GEN))


def only_tokens(name, args, allowed):
    """args, unless one holds an @TOKEN@ outside allowed (KitError)."""
    bad = sorted({t for a in args for t in re.findall(r"@[A-Z_]+@", a) if t not in allowed})
    if bad:
        raise KitError(f"{name} holds {', '.join(bad)}: only {' '.join(allowed)} belong there")
    return args


def check_required_rt(rt, console=consoles.DEFAULT):
    """KitError unless the link's rt/ names (a dict or any container) can make the console's game NRO: REQUIRED_RT, the
    console's own objects, and the launcher's own entry (brls: KIT_CONSOLES[console].required_brls; stub: nx_stub_launcher.o)."""
    need = list(REQUIRED_RT) + list(KIT_CONSOLES[console].required)
    if BRLS_ENTRY in rt:
        need += KIT_CONSOLES[console].required_brls
    elif STUB_ENTRY in rt:
        need.append(STUB_ENTRY)
    else:
        raise KitError(f"the link names neither {BRLS_ENTRY} nor {STUB_ENTRY}: no launcher (FF7NX_LAUNCHER=brls|stub)")
    missing = [n for n in need if n not in rt]
    if missing:
        raise KitError(f"the link names no {', '.join(missing)}: the kit could not link the game NRO (FFmpeg's "
                       f"libraries: bash tools/build_ffmpeg_nx.sh --{console}, then build_kit.sh --console {console} "
                       "again)")


def _under(p, d):
    d = os.path.normpath(d)
    return p == d or p.startswith(d + os.sep)


def harvest_link_args(line, build_dir, devkitpro, ffmpeg_dir=None, root=None):
    """(the link's arguments without the linker, {rt/ name: the file it is made from}). Inputs under build_dir or
    ffmpeg_dir (default: build_dir's sibling ffmpeg-switch2) become @KIT@/rt/<name>; devkitPro's paths @DEVKITPRO@. A
    library folder (-L) under build_dir, ffmpeg_dir or root's external/ becomes @KIT@/rt (once): what the link finds
    there by -l<name> is in rt/ only when the line also names it as a file, as CMake does for its targets."""
    build_dir = os.path.normpath(build_dir)
    ffmpeg_dir = os.path.normpath(ffmpeg_dir or os.path.join(os.path.dirname(build_dir), "ffmpeg-switch2"))
    a = _command(line)[1:]
    dk = [(devkitpro, kf.DEVKITPRO)]
    local = [build_dir, ffmpeg_dir] + ([os.path.join(os.path.normpath(root), "external")] if root else [])
    is_local = lambda p: any(_under(p, d) for d in local)   # noqa: E731
    out, rt, i = [], {}, 0
    while i < len(a):
        x = a[i]
        i += 1
        if x == "-o":
            out += ["-o", kf.OUT + ".elf"]
            i += 1
        elif x.startswith("-Wl,-Map="):
            out.append("-Wl,-Map=" + kf.OUT + ".map")
        elif x.startswith("-L") and len(x) > 2 and is_local(os.path.normpath(x[2:])):
            if f"-L{kf.KIT}/{HARVEST_RT}" not in out:
                out.append(f"-L{kf.KIT}/{HARVEST_RT}")
        elif x.startswith("-"):
            if x == "-Wl,--start-group" and kf.GUEST_RSP not in out:
                out.append(kf.GUEST_RSP)
            out.append(_map_arg(x, dk))
        else:
            src = os.path.normpath(x if os.path.isabs(x) else os.path.join(build_dir, x))
            if not (_under(src, build_dir) or _under(src, ffmpeg_dir)):
                out.append(map_path(src, dk))
                continue
            if not src.endswith((".a", ".o", ".obj")):
                raise KitError(f"unexpected link input {x}: not an archive or object")
            name = os.path.basename(src)
            if name.endswith(".obj"):
                name = name[:-4] + ".o"
            if rt.setdefault(name, src) != src:
                raise KitError(f"two link inputs would both be rt/{name}: {rt[name]} and {src}")
            out.append(f"{kf.KIT}/{HARVEST_RT}/{name}")
    if kf.GUEST_RSP not in out:
        raise KitError("no -Wl,--start-group in the link: nowhere to put the guest objects (@GUEST_RSP@)")
    if "-o" not in out:
        raise KitError("no -o in the link")
    return _no_raw_paths(out), rt


# ---- LIFTVERSION, COMPILEVERSION, MANIFEST.sha256 ----

def _tree(kit_dir):
    rels = []
    for dp, dn, fn in os.walk(kit_dir):
        dn.sort()
        rels += [os.path.relpath(os.path.join(dp, f), kit_dir).replace(os.sep, "/") for f in fn]
    return sorted(rels)


def _sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for b in iter(lambda: f.read(1 << 20), b""):
            h.update(b)
    return h.hexdigest()


def _sha1_16(kit_dir, rels, extra=b""):
    h = hashlib.sha1()
    for rel in rels:
        h.update(rel.encode() + b"\0" + _sha256_file(os.path.join(kit_dir, rel)).encode() + b"\n")
    h.update(extra)
    return h.hexdigest()[:16]


def seal(kit_dir):
    """Write LIFTVERSION (the files under lift/), COMPILEVERSION (include/, compile.args, TOOLCHAIN's llvm), then
    MANIFEST.sha256 (every other file)."""
    sealed = (kf.LIFTVERSION, kf.COMPILEVERSION, kf.MANIFEST)
    rels = [r for r in _tree(kit_dir) if r not in sealed]
    lift = [r for r in rels if r.startswith(kf.LIFT + "/")]
    if not lift:
        raise KitError(f"nothing under {kf.LIFT}/ in {kit_dir}")
    with open(os.path.join(kit_dir, kf.TOOLCHAIN), encoding="utf-8") as f:
        tc = json.load(f)
    comp = [r for r in rels if r.startswith(kf.INCLUDE + "/") or r == kf.COMPILE_ARGS]
    for name, value in ((kf.LIFTVERSION, _sha1_16(kit_dir, lift)),
                        (kf.COMPILEVERSION, _sha1_16(kit_dir, comp, b"llvm\0" + tc["llvm"].encode()))):
        with open(os.path.join(kit_dir, name), "w", encoding="utf-8") as f:
            f.write(value + "\n")
    lines = [f"{_sha256_file(os.path.join(kit_dir, r))}  {r}\n" for r in _tree(kit_dir) if r != kf.MANIFEST]
    with open(os.path.join(kit_dir, kf.MANIFEST), "w", encoding="utf-8") as f:
        f.writelines(lines)


# ---- the pack ----

NACP_MAX = 15   # the NACP's version field


def version_names(describe):
    """The fork's version from cmake/ff7nx_version.cmake's git describe (`git describe --tags --match "nx-v*" --dirty`,
    a release tag on the commit itself preferred to its candidate's; with no nx-v tag yet, `git describe --always
    --dirty --abbrev=7`): (VERSION, NACP_VERSION). nx-v0.1.0 -> 0.1.0; nx-v0.1.0-3-gabc1234 -> 0.1.0-3-gabc1234;
    a bare abbreviated hash -> 0.0.0-g<hash>. The NACP field holds 15 characters: a longer VERSION gives it the
    abbreviated hash alone (g<hash>[-dirty])."""
    d = describe.strip()
    if d.startswith("nx-v"):
        version = d[len("nx-v"):]
    else:
        m = re.fullmatch(r"([0-9a-f]{7,40})(-dirty)?", d)
        if not m:
            raise KitError(f"cannot read a version from git describe output {describe!r} (expected nx-v<version>[-N-g<hash>]"
                           "[-dirty], or an abbreviated commit hash when no nx-v tag exists)")
        version = f"0.0.0-g{m.group(1)}{m.group(2) or ''}"
    if not re.fullmatch(r"\d+\.\d+\.\d+[0-9A-Za-z.+-]*", version):
        raise KitError(f"cannot read a version from git describe output {describe!r}")
    nacp = _nacp(version)
    assert len(nacp) <= NACP_MAX
    return version, nacp


def _nacp(version):
    """The NACP form of version, at most NACP_MAX characters (VERSION itself is never changed): the version if it fits;
    else the abbreviated hash g<hash>[-dirty]; still too long, without -dirty; still too long, g + at most 14 hex."""
    if len(version) <= NACP_MAX:
        return version
    m = re.search(r"-(g[0-9a-f]+)(-dirty)?$", version)
    if not m:   # no hash: a dirty prerelease; drop -dirty
        nacp = version.removesuffix("-dirty")
        if len(nacp) > NACP_MAX:
            raise KitError(f"version {version} is over {NACP_MAX} characters and has no abbreviated hash for the NACP")
        return nacp
    h, dirty = m.group(1), m.group(2) or ""
    if len(h + dirty) <= NACP_MAX:
        return h + dirty
    return h[:NACP_MAX]


def read_version(build_dir):
    path = os.path.join(build_dir, "ff7nx_version.txt")
    try:
        with open(path, encoding="utf-8") as f:
            kv = dict(line.rstrip("\n").split("=", 1) for line in f if "=" in line)
    except FileNotFoundError:
        raise KitError(f"{path} not found: configure {build_dir} with -DFF7NX_KIT=ON (tools/nx/build_kit.sh)") from None
    if not kv.get("version") or not kv.get("nacp"):
        raise KitError(f"{path} lacks version= or nacp=")
    return kv["version"], kv["nacp"]


def _ninja_commands(build_dir):
    r = subprocess.run(["ninja", "-C", build_dir, "-t", "commands", ELF], capture_output=True, text=True)
    if r.returncode != 0:
        raise KitError(f"ninja -t commands {ELF} failed in {build_dir}: {r.stderr.strip() or r.stdout.strip()}")
    return r.stdout.splitlines()


def _check_pins(link_args, devkitpro, console=consoles.DEFAULT):
    """Each library of the console's pins (KIT_CONSOLES[console].pins) the link names resolves to its pinned file: by
    -l<name> through the link's -L order, or as the file itself (CMake links PL1's curl, minizip and z by path); the
    link names each; -specs is the console's system library's (libnx's or libounce's switch.specs)."""
    kc = KIT_CONSOLES[console]
    lpath = [os.path.join(devkitpro, a[len("-L" + kf.DEVKITPRO + "/"):]) for a in link_args
             if a.startswith("-L" + kf.DEVKITPRO + "/")]
    for lib, pin in kc.pins.items():
        by_path = [a for a in link_args if os.path.basename(a) == f"lib{lib}.a"]
        wrong = [a for a in by_path if a != f"{kf.DEVKITPRO}/{pin}"]
        if wrong:
            raise KitError(f"the link names lib{lib}.a as {wrong[0]}, not the pinned {kf.DEVKITPRO}/{pin}")
        if "-l" + lib in link_args:
            hit = next((d for d in lpath if os.path.isfile(os.path.join(d, f"lib{lib}.a"))), None)
            got = os.path.relpath(os.path.join(hit, f"lib{lib}.a"), devkitpro) if hit else None
            if got != pin:
                raise KitError(f"the link's -l{lib} resolves to {got or 'nothing'}, not the pinned {pin}")
        elif not by_path:
            raise KitError(f"the link names no lib{lib}.a (-l{lib}): TOOLCHAIN's pin {pin} would mean nothing")
    if "-specs=" + kf.DEVKITPRO + f"/{kc.syslib}/switch.specs" not in link_args:
        raise KitError(f"the link does not use {kc.syslib}'s switch.specs, the pinned one for {console}")


def _copy(src, dst):
    if not os.path.isfile(src):
        raise KitError(f"missing {src}")
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    shutil.copyfile(src, dst)


def _copy_py_tree(src, dst):
    if not os.path.isdir(src):
        raise KitError(f"missing {src}")
    for dp, dn, fn in os.walk(src):
        dn[:] = sorted(d for d in dn if d != "__pycache__")
        for f in sorted(fn):
            if f.endswith(".py"):
                full = os.path.join(dp, f)
                _copy(full, os.path.join(dst, os.path.relpath(full, src)))


def _run_tool(cmd, what):
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode != 0:
        raise KitError(f"{what} failed (exit {r.returncode}): {(r.stderr.strip() or r.stdout.strip())[-500:]}")


def _copy_newlib(devkitpro, dst):
    """newlib's C headers (*.h) from devkitA64, without libstdc++'s c++/; the number copied."""
    src = os.path.join(devkitpro, NEWLIB_INCLUDE)
    if not os.path.isdir(src):
        raise KitError(f"no {src}: newlib's headers (install devkitA64; set DEVKITPRO)")
    n = 0
    for dp, dn, fn in os.walk(src):
        dn[:] = sorted(d for d in dn if d != "c++")
        for f in sorted(fn):
            if f.endswith(".h"):
                full = os.path.join(dp, f)
                _copy(full, os.path.join(dst, os.path.relpath(full, src)))
                n += 1
    if not n:
        raise KitError(f"no C headers in {src}")
    return n


def license_source(src, devkitpro, root):
    """A KIT_LICENSES source as a path on this machine."""
    if src.startswith(DKP_PREFIX):
        return os.path.join(devkitpro, *src[len(DKP_PREFIX):].split("/"))
    return os.path.join(root, *src.split("/"))


def _copy_licenses(devkitpro, dst, root=ROOT, licences=KIT_LICENSES):
    """The licence list's texts (default KIT_LICENSES, the Switch 2 kit's) into dst (the kit's licenses/); the texts
    copied, relative to dst. KitError naming each one missing: a kit carries the whole list or is not made."""
    copied, missing = [], []
    for rel, src in licences:
        path = license_source(src, devkitpro, root)
        if os.path.isdir(path):
            texts = sorted(f for f in os.listdir(path) if os.path.isfile(os.path.join(path, f)))
            if not texts:
                missing.append(f"{path} (no licence texts in it)")
            for f in texts:
                _copy(os.path.join(path, f), os.path.join(dst, *rel.split("/"), f))
                copied.append(f"{rel}/{f}")
        elif os.path.isfile(path):
            _copy(path, os.path.join(dst, *rel.split("/")))
            copied.append(rel)
        else:
            missing.append(path)
    if missing:
        raise KitError(f"licence texts missing: {', '.join(missing)} (each component the kit carries ships its "
                       "licence: tools/setup.sh and tools/fetch_deps.sh fetch the sources, dkp-pacman the portlibs)")
    return copied


def _default_block():
    return _import("make_runtime_block").make_block


def _write(path, text):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)


def _zip(kit_dir, zpath):
    """kit_dir's files in path order, fixed times and modes (the same tree gives the same zip)."""
    with zipfile.ZipFile(zpath, "w", zipfile.ZIP_DEFLATED, allowZip64=True) as z:
        for rel in _tree(kit_dir):
            info = zipfile.ZipInfo(rel, date_time=(1980, 1, 1, 0, 0, 0))
            info.external_attr = 0o644 << 16
            info.compress_type = zipfile.ZIP_STORED if rel.endswith(STORED) else zipfile.ZIP_DEFLATED
            with open(os.path.join(kit_dir, rel), "rb") as f, z.open(info, "w", force_zip64=True) as w:
                shutil.copyfileobj(f, w, 1 << 20)


def _du(kit_dir):
    return sum(os.path.getsize(os.path.join(kit_dir, r)) for r in _tree(kit_dir))


# what a harvest or the pack can raise besides KitError (an unreadable or vanished file, a malformed Ninja line or
# TOOLCHAIN): each is a refusal with one line, and the half-made stage is removed
PACK_ERRORS = (KitError, OSError, IndexError, ValueError, KeyError)


def _why(e):
    if isinstance(e, KitError):
        return str(e)
    if isinstance(e, OSError) and e.strerror:
        return f"{e.filename + ': ' if e.filename else ''}{e.strerror}"
    return f"{type(e).__name__}: {e} (an unexpected harvest or packing error)"


def make_kit(build_dir, out_dir, allow_dirty=False, *, root=ROOT, devkitpro=None, release=False, block=None,
             console=consoles.DEFAULT):
    """Pack <out_dir>/kit-<console>-<VERSION>.zip from the console's kit build build_dir. Returns the exit code.
    release: the gate refuses a licenses/TODO-Task14 too. block: make_runtime_block.make_block (the tests give a
    stand-in)."""
    devkitpro = devkitpro or os.environ.get("DEVKITPRO", "/opt/devkitpro")
    if console not in KIT_CONSOLES:
        print(f"make_kit: unknown console {console!r} (known: {', '.join(consoles.KEYS)})", file=sys.stderr)
        return 1
    kc, con = KIT_CONSOLES[console], consoles.get(console)
    try:
        version, nacp = read_version(build_dir)
    except PACK_ERRORS as e:
        print(f"make_kit: {_why(e)}", file=sys.stderr)
        return 1
    if version.endswith("-dirty"):
        if not allow_dirty:
            print(f"make_kit: VERSION {version} is a tree with uncommitted changes: commit first (a kit's version "
                  "names the commit its runtime was built from), or pass --allow-dirty", file=sys.stderr)
            return 2
        log(f"packing a dirty tree (--allow-dirty): VERSION {version}")
    # every choice that follows from the console, in one line (no silent per-console choice)
    log(f"console {console} ({con.title}): {kc.syslib}, {con.shader_set}, build/ffmpeg-{console}, "
        f"{len(kc.licences)} licence entries")
    zname = kf.zip_name(console, version)
    stage = os.path.join(out_dir, zname + ".tmp.d")
    try:
        a64 = os.path.join(devkitpro, "devkitA64", "bin", "aarch64-none-elf-")
        nm, ar, objdump = a64 + "nm", a64 + "ar", a64 + "objdump"
        nacptool, build_romfs = os.path.join(devkitpro, NACPTOOL), os.path.join(devkitpro, BUILD_ROMFS)
        for t in (nm, ar, objdump, nacptool, build_romfs):
            if not os.path.isfile(t):
                raise KitError(f"{t} not found (install devkitA64 and switch-tools; set DEVKITPRO)")
        cmds = _ninja_commands(build_dir)
        compile_line = next((c for c in cmds if "ff7_no_guest.c" in c and " -c " in c), None)
        if compile_line is None:
            raise KitError(f"no ff7_no_guest.c compile in {build_dir}: not a kit build (configure with -DFF7NX_KIT=ON)")
        link_line = next((c for c in cmds if f" -o {ELF} " in c), None)
        if link_line is None:
            raise KitError(f"no link of {ELF} in {build_dir}")
        compile_a = clang_compile_args(harvest_compile_args(compile_line, root, devkitpro))
        link_a, rt = harvest_link_args(link_line, build_dir, devkitpro,
                                       os.path.join(root, "build", f"ffmpeg-{console}"), root)
        check_required_rt(rt, console)
        brls = BRLS_ENTRY in rt
        romfs = os.path.join(build_dir, BUILD_ROMFS_DIR)
        if brls and not os.path.isdir(romfs):
            raise KitError(f"no {romfs}: a brls kit carries the launcher's romfs (M4b-R29; build_kit.sh builds it)")
        unbuilt = [src for src in rt.values() if not os.path.isfile(src)]
        if unbuilt:
            raise KitError(f"not built: {', '.join(unbuilt)} (tools/nx/build_kit.sh builds the link's inputs)")
        _check_pins(link_a, devkitpro, console)
        log(f"VERSION {version} (NACP {nacp}), format {kf.KIT_FORMAT}, clang {TOOLCHAIN_JSON['llvm']}; compile.args "
            f"{len(compile_a)} arguments; the block from {len(rt)} link inputs")
        block_dir = os.path.join(build_dir, BLOCK_DIR)
        (block or _default_block())(build_dir, block_dir, devkitpro=devkitpro, console=console)
        with open(os.path.join(block_dir, "final.args"), encoding="utf-8") as f:
            only_tokens(kf.FINAL_ARGS, f.read().splitlines(), (kf.KIT, kf.OUT, kf.GUEST_RSP))

        if os.path.isdir(stage):
            shutil.rmtree(stage)
        os.makedirs(stage)   # (and out_dir)
        j = lambda *p: os.path.join(stage, *p)   # noqa: E731
        _write(j(kf.FORMAT), kf.KIT_FORMAT + "\n")
        _write(j(kf.CONSOLE), console + "\n")
        _write(j(kf.VERSION), version + "\n")
        _write(j(kf.NACP_VERSION), nacp + "\n")
        _write(j(kf.TOOLCHAIN), json.dumps(TOOLCHAIN_JSON, indent=2, sort_keys=True) + "\n")
        _write(j(kf.NACP_JSON), json.dumps({"name": NACP_NAME, "author": NACP_AUTHOR, "version": nacp}, indent=2) + "\n")
        _write(j(kf.COMPILE_ARGS), "\n".join(compile_a) + "\n")
        for name, rel in sorted(BLOCK_FILES.items()):
            _copy(os.path.join(block_dir, name), j(rel))
        os.makedirs(os.path.dirname(j(kf.NRO_NACP)))
        _run_tool([nacptool, "--create", NACP_NAME, NACP_AUTHOR, nacp, j(kf.NRO_NACP)], "nacptool")
        if os.path.isdir(romfs):   # borealis' resources and src/launcher/res, as ff7nx_launcher_romfs copied them
            _run_tool([build_romfs, romfs, j(kf.NRO_ROMFS)], "build_romfs")
        n_newlib = _copy_newlib(devkitpro, j(kf.INCLUDE, "newlib"))
        licenses = _copy_licenses(devkitpro, j(kf.LICENSES), root, kc.licences)
        log(f"include/newlib: {n_newlib} C headers; {kf.LICENSES}/: {len(licenses)} licence texts")
        r32 = os.path.join(root, "external", "pcrecomp", "runtime", "recomp32")
        for f in sorted(os.listdir(r32)):
            if f.endswith(".h"):
                _copy(os.path.join(r32, f), j(kf.INCLUDE, f))
        _copy(os.path.join(root, "src", "host", "portable_guest.h"), j(kf.INCLUDE, "portable_guest.h"))
        # lift/ mirrors the repo (tools/ beside config/): run_lift.py reads its config from ../config
        for f in LIFT_SCRIPTS:
            _copy(os.path.join(root, "tools", f), j(kf.LIFT, "tools", f))
        for sub in ("pe", "disasm", "lift"):
            _copy_py_tree(os.path.join(root, "external", "pcrecomp", "tools", sub), j(kf.LIFT, "pcrecomp", "tools", sub))
        cfg = os.path.join(root, "config")
        for f in sorted(os.listdir(cfg)):
            if f.endswith(".txt") or f == "catalog.json.gz":
                _copy(os.path.join(cfg, f), j(kf.LIFT, "config", f))
        if not os.path.isfile(j(kf.LIFT, "config", "catalog.json.gz")):
            raise KitError(f"missing {os.path.join(cfg, 'catalog.json.gz')}")
        for f in sorted(os.listdir(os.path.join(cfg, "ffnx_manifests"))):
            if f.endswith(".json"):
                _copy(os.path.join(cfg, "ffnx_manifests", f), j(kf.LIFT, "config", "ffnx_manifests", f))
        # sd/: what the builder stages beside the NRO: the console's shader set only (Switch 1's OpenGL ES, Switch 2's
        # Vulkan: consoles.py)
        shaders = os.path.join(root, "build", "shaders")
        mine = sorted(f for f in os.listdir(shaders) if con.shader_tag in f) if os.path.isdir(shaders) else []
        if not mine:
            raise KitError(f"no {con.shader_set} in {shaders}: bash tools/compile_shaders.sh")
        for f in mine:
            _copy(os.path.join(shaders, f), j(kf.SD, "shaders", f))
        misc = os.path.join(root, "external", "FFNx", "misc")
        _copy(os.path.join(misc, "FFNx.toml"), j(kf.SD, "FFNx.toml"))
        for f in sorted(os.listdir(misc)):
            if f.startswith("FFNx.") and f.endswith(".toml"):
                _copy(os.path.join(misc, f), j(kf.SD, f))
        _copy(os.path.join(root, "external", "7th-Heaven", "AppUI", "Resources", "7thHeaven.var"),
              j(kf.SD, "7thHeaven.var"))
        _copy(os.path.join(build_dir, "icon.jpg"), j(kf.SD, "icon.jpg"))
        seal(stage)
    except PACK_ERRORS as e:
        print(f"make_kit: {_why(e)}", file=sys.stderr)
        shutil.rmtree(stage, ignore_errors=True)
        return 1

    paths = kit_gate.machine_paths(root)
    print(kit_gate.paths_line(paths), flush=True)
    problems = kit_gate.gate(stage, nm, ar, paths, release, objdump=objdump)
    if problems:
        print("\n".join(problems))
        print(f"make_kit: the gate refused the kit: no zip written (the refused tree is kept in {stage})",
              file=sys.stderr)
        return 1
    print(kit_gate.pass_line(stage), flush=True)
    zpath = os.path.join(out_dir, zname)
    try:
        _zip(stage, zpath + ".tmp")
        os.replace(zpath + ".tmp", zpath)
        unpacked = _du(stage)
    except OSError as e:
        print(f"make_kit: writing {zpath} failed: {_why(e)}", file=sys.stderr)
        if os.path.exists(zpath + ".tmp"):
            os.remove(zpath + ".tmp")
        shutil.rmtree(stage, ignore_errors=True)
        return 1
    runtime_o = os.path.getsize(os.path.join(stage, kf.RUNTIME_O))
    shutil.rmtree(stage)
    packed = os.path.getsize(zpath)
    log(f"unpacked {unpacked / 1048576:.1f} MB ({unpacked} bytes), packed {packed} bytes")
    print(f"kit: {zpath} ({packed / 1048576:.1f} MB), console {console}, version {version}, format {kf.KIT_FORMAT}, "
          f"runtime.o {runtime_o / 1048576:.1f} MB", flush=True)
    return 0


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("build_dir", help="the kit build (build/nx-kit or build/nx1-kit: src/nx configured with "
                                      "-DFF7NX_KIT=ON for the console, built)")
    ap.add_argument("out_dir", help="where kit-<console>-<VERSION>.zip goes (build/kit)")
    ap.add_argument("--console", choices=consoles.KEYS, default=consoles.DEFAULT,
                    help=f"the console build_dir was built for (default {consoles.DEFAULT})")
    ap.add_argument("--allow-dirty", action="store_true", help="pack a tree with uncommitted changes (logged)")
    ap.add_argument("--release", action="store_true",
                    help=f"a release kit: the gate refuses a {kit_gate.LICENSES_TODO} too (an unfinished licence list)")
    ap.add_argument("--version-names", metavar="DESCRIBE",
                    help="print 'VERSION;NACP_VERSION' for a git describe output and exit (src/nx/CMakeLists.txt calls this)")
    if argv is None:
        argv = sys.argv[1:]
    if "--version-names" in argv:   # the positionals are not needed for it
        i = argv.index("--version-names")
        try:
            print(";".join(version_names(argv[i + 1] if i + 1 < len(argv) else "")))
        except KitError as e:
            print(f"make_kit: {e}", file=sys.stderr)
            return 1
        return 0
    a = ap.parse_args(argv)
    return make_kit(os.path.abspath(a.build_dir), os.path.abspath(a.out_dir), a.allow_dirty, release=a.release,
                    console=a.console)


if __name__ == "__main__":
    sys.exit(main())
