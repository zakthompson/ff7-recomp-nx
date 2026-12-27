"""FFNx's post shaders (external/FFNx/misc/FFNx.post.frag, FFNx.post.ntscj.frag, as tools/ffnx_edit_android.py makes
them): the last pass of every frame, with the CRT filters, Sharpen and the scaling. 0.2.2 took the styled CRT filters'
wasted texture reads out; the picture must be the one from before, which tests/nx/data/post_before keeps as source.

Both are compiled with bgfx's shaderc for Metal and drawn on this Mac's GPU by tests/nx/post_shader_draw.m, on a picture
it makes, for every combination of style, curvature, vignette, Sharpen and HDR, handheld and docked:
 - CRT off and the classic filter: the same to the bit;
 - the styled filters: within 1 of 255 of the old shader read without anisotropic filtering; with it (as the game draws)
   only pixels in a 2 x 2 block with a cell edge in it may differ, and by how much is printed;
 - texture reads a pixel, counted by the shader itself: six for a styled filter, never more than before.
Wrong shaders must fail: the same run with one thing changed.

The consoles' shaders (SPIR-V, OpenGL ES 3.1) come from the same source: each must compile, and the OpenGL ES ones, which are text,
must read the styled filters' six cells at level 0.
To see the pictures: FF7_POST_PICTURES=<folder> pytest -s tests/nx/test_post_shader.py. A change of the look on purpose
goes into tests/nx/data/post_before too.

Skipped without macOS, clang, a Metal device, shaderc (tools/build_shaderc.sh) or the FFNx tree (tools/setup.sh).
"""
import re
import shutil
import subprocess
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
MISC = ROOT / "external" / "FFNx" / "misc"
BGFX = ROOT / "external" / "bgfx"
SHADERC = BGFX / ".build" / "osx-arm64" / "bin" / "shadercRelease"
BEFORE = Path(__file__).parent / "data" / "post_before"
SHADERS = {"post": "FFNx.post.frag", "ntscj": "FFNx.post.ntscj.frag"}

pytestmark = [
    pytest.mark.skipif(sys.platform != "darwin", reason="draws with Metal: macOS only"),
    pytest.mark.skipif(not shutil.which("clang"), reason="no clang"),
    pytest.mark.skipif(not SHADERC.is_file(), reason="no shaderc (bash tools/build_shaderc.sh)"),
    pytest.mark.skipif(not (MISC / "FFNx.post.frag").is_file(), reason="no FFNx tree (bash tools/setup.sh)"),
]

INCLUDE = "#include <bgfx/bgfx_shader.sh>\n"
# every read goes through a function that counts it; the count takes the place of red
COUNTING = INCLUDE + """
static float ff7rReads = 0.0;
vec4 ff7rRead(BgfxSampler2D s, vec2 c) { ff7rReads += 1.0; return bgfxTexture2D(s, c); }
vec4 ff7rReadLod(BgfxSampler2D s, vec2 c, float l) { ff7rReads += 1.0; return bgfxTexture2DLod(s, c, l); }
vec4 ff7rFetch(BgfxSampler2D s, ivec2 c, int l) { ff7rReads += 1.0; return bgfxTexelFetch(s, c, l); }
#undef texture2D
#undef texture2DLod
#undef texelFetch
#define texture2D(_s, _c) ff7rRead(_s, _c)
#define texture2DLod(_s, _c, _l) ff7rReadLod(_s, _c, _l)
#define texelFetch(_s, _c, _l) ff7rFetch(_s, _c, _l)
"""


def once(text, old, new):
    assert text.count(old) == 1, f"{old!r}: {text.count(old)} times in the shader"
    return text.replace(old, new)


def counting(text):
    text, n = re.subn(r"gl_FragColor = (.*);", r"{ vec4 ff7rOut = \1; gl_FragColor = vec4(ff7rReads, ff7rOut.xyz); }", text)
    assert n
    return once(text, INCLUDE, COUNTING)


def cells(text):
    """The old filter, giving the cell and the side it reads from in place of the colour."""
    return once(text, "\tvec3 col = ff7rCrtLine(cell, res, w)", "\treturn vec3(cell, side);\n\tvec3 col = ff7rCrtLine(cell, res, w)")


def shaderc(source, out, include, *flags):
    r = subprocess.run([SHADERC, "-i", include, "-i", MISC, "-f", source, "-o", out, "--type", "f",
                        "--varyingdef", MISC / "FFNx.varying.smooth.def.sc", *flags], capture_output=True, text=True)
    assert r.returncode == 0 and out.is_file(), f"{source.name}: {r.stdout}{r.stderr}"
    return out.read_bytes()


@pytest.fixture(scope="module")
def include(tmp_path_factory):
    d = tmp_path_factory.mktemp("include")
    (d / "bgfx").mkdir()
    for f in (BGFX / "src").glob("bgfx_*.sh"):
        shutil.copy(f, d / "bgfx")
    return d


@pytest.fixture(scope="module")
def drawer(tmp_path_factory):
    exe = tmp_path_factory.mktemp("draw") / "post_shader_draw"
    subprocess.run(["clang", "-O2", "-Wall", "-Werror", "-fobjc-arc", "-framework", "Foundation", "-framework", "Metal",
                    Path(__file__).with_name("post_shader_draw.m"), "-o", exe], check=True)
    return exe


def draw(drawer, include, tmp, change=lambda text: text, *args):
    """Draws the old shaders and today's, with a change made to today's first; (exit code, what it printed)."""
    for prog, name in SHADERS.items():
        old, new = (BEFORE / name).read_text(), change((MISC / name).read_text())
        for kind, text in {"before": old, "after": new, "cells": cells(old), "before_reads": counting(old), "after_reads": counting(new)}.items():
            source = tmp / f"{prog}.{kind}.frag"
            source.write_text(text)
            blob = shaderc(source, tmp / f"{prog}.{kind}.bin", include, "--platform", "osx", "--profile", "metal")
            msl = blob[blob.index(b"#include <metal_stdlib>"):]
            (tmp / f"{prog}.{kind}.msl").write_bytes(msl[:msl.index(b"\0")])
    r = subprocess.run([drawer, tmp, *args], capture_output=True, text=True)
    if r.returncode == 77:
        pytest.skip("no Metal device")
    assert r.returncode in (0, 1), r.stdout + r.stderr
    return r.returncode, r.stdout


def test_same_picture(drawer, include, tmp_path):
    code, said = draw(drawer, include, tmp_path)
    print(said)
    assert code == 0, said


@pytest.mark.parametrize("old, new, says", [
    ("(cell + vec2_splat(0.5)) / res", "(cell + vec2_splat(0.45)) / res", "away from the old shader's bilinear picture"),   # a tap beside the cell's centre
    ("(1.0 - pos.y), 0.0, 1.0), 0.18)", "(1.0 - pos.y), 0.0, 1.0), 0.21)", "away from the old shader's bilinear picture"),   # a darker vignette
    ("color.rgb * mask * 1.3 *", "color.rgb * mask * 1.32 *", "are not the old shader's"),   # the classic filter, brighter
    ("return c * c;", "return c * texture2D(tex_0, (cell + vec2_splat(0.5)) / res).rgb;", "the filter has six cells"),   # a cell read twice
], ids=["cell", "vignette", "classic", "reads"])
def test_a_wrong_shader_fails(drawer, include, tmp_path, old, new, says):
    code, said = draw(drawer, include, tmp_path, lambda text: once(text, old, new), "first")
    assert code == 1 and says in said, said


@pytest.mark.parametrize("api", [("android", "spirv"), ("android", "310_es")], ids=["vulkan", "gles"])
def test_the_consoles_shaders_compile(include, tmp_path, api):
    for name in SHADERS.values():
        blob = shaderc(MISC / name, tmp_path / "out", include, "--platform", api[0], "--profile", api[1])
        assert blob[:3] == b"FSH"
        if api[1] == "310_es":   # GLSL as text: the styled filters' six reads, and they alone, name their level (0: no anisotropic filtering)
            assert len(re.findall(rb"\btextureLod\s*\(", blob)) == 6, name
