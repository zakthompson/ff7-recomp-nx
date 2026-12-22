"""patches/bgfx/nx-0010 (FF7_GL_BOCACHE, Switch 1): bgfx's OpenGL renderer sends its commands after every 32 uploads of
texture data or 2 MB of them, so that the driver's pool (tests/nx/test_gl_bocache.c) gets the buffers back during a load.

nxUploaded is taken from the bgfx tree as patched and compiled on the host against a glFlush that counts; the places that
call it are read (the Mac build has no OpenGL ES): each level a texture is made with, each update, nothing without data, and
nx-0009's glFinish starts the count again.

Skipped when the bgfx tree is not set up or there is no host C++ compiler.
"""
import shutil
import subprocess
from pathlib import Path

import pytest

GL = Path(__file__).resolve().parents[2] / "external" / "bgfx" / "src" / "renderer_gl.cpp"

HARNESS = r"""
#include <cstdint>
#include <cstdio>
#define GL_CHECK(_call) _call
static int g_flushes;
static void glFlush() { g_flushes++; }
extern "C" { int bgfx_nx_gl_upload_flush = 0; }
@CODE@
#define EXPECT(_c) do { if (!(_c)) { std::printf("FAIL line %d: %s (%d)\n", __LINE__, #_c, g_flushes); return 1; } } while (0)
int main()
{
    for (int i = 0; i < 1000; i++) nxUploaded(1 << 20);
    EXPECT(0 == g_flushes);                     // the knob at 0: never
    bgfx_nx_gl_upload_flush = 1;
    for (int i = 0; i < 31; i++) nxUploaded(16);
    EXPECT(0 == g_flushes);
    nxUploaded(16);
    EXPECT(1 == g_flushes);                     // 32
    nxUploaded( (2 << 20) - 1);
    EXPECT(1 == g_flushes);
    nxUploaded(1);
    EXPECT(2 == g_flushes);                     // 2 MB
    for (int i = 0; i < 31; i++) nxUploaded(16);
    EXPECT(2 == g_flushes);                     // both counts began again
    nxUploaded(0xffffffffu - 31 * 16);
    EXPECT(3 == g_flushes);
    std::printf("ok\n");
    return 0;
}
"""


def text():
    if not GL.is_file():
        pytest.skip("external/bgfx is not set up")
    t = GL.read_text()
    assert "nxUploaded" in t, "nx-0010 is not applied"
    return t


def block(t, head):
    """from head to the closing brace of what it starts"""
    at = t.index(head)
    depth = 0
    for j in range(t.index("{", at), len(t)):
        depth += {"{": 1, "}": -1}.get(t[j], 0)
        if depth == 0:
            return t[at:j + 1]
    raise AssertionError(head)


def test_every_32_uploads_or_2_mb(tmp_path):
    t = text()
    cxx = shutil.which("clang++") or shutil.which("c++")
    if not cxx:
        pytest.skip("no host C++ compiler")
    counts = "\n".join(line for line in t.splitlines() if line.startswith("\tstatic uint32_t s_nxUpload"))
    assert counts.count("\n") == 1
    src = tmp_path / "t.cpp"
    src.write_text(HARNESS.replace("@CODE@", counts + "\n" + block(t, "\tstatic void nxUploaded(uint32_t _size)")))
    subprocess.run([cxx, "-std=c++17", "-Wall", "-Werror", "-Wno-unused-variable", str(src), "-o", str(tmp_path / "t")], check=True)
    r = subprocess.run([str(tmp_path / "t")], capture_output=True, text=True)
    assert r.returncode == 0 and r.stdout == "ok\n", r.stdout


def test_where_it_is_called():
    t = text()
    create = block(t, "void TextureGL::create(const Memory* _mem, uint64_t _flags")
    given = block(create, "if (bimg::imageGetRawData(")
    assert given.count("nxUploaded(convert ? width*height*4 : mip.m_size);") == 1 and create.count("nxUploaded(") == 1
    assert given.index(", data\n") < given.index("nxUploaded("), "after the data was given"
    update = block(t, "void TextureGL::update(uint8_t _side")
    assert update.count("nxUploaded(_mem->size);") == 1 and update.index("texSubImage(target") < update.index("nxUploaded(")
    assert t.count("nxUploaded(") == 3
    for at in (create.index("nxUploaded("), len(create)):
        assert create[:at].count("#if BX_PLATFORM_NX") == 1
    drain = block(block(t, "void RendererContextGL::submit(Frame* _render"), "if (_render->m_nxDrain)")
    for name in ("s_nxUploads     = 0;", "s_nxUploadBytes = 0;"):
        assert drain.index("glFinish()") < drain.index(name)
