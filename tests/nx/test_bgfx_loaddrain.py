"""patches/bgfx/nx-0009 (FF7_GL_LOAD_DRAIN, Switch 1): a frame sent with BGFX_FRAME_NX_DRAIN waits for the GPU once its
resource commands ran, and the textures made for the next frame are counted on the API thread (FFNx reads the count in
patches/ffnx/nx-0032 to say which frame that is; the rule is tests/nx/test_load_drain.c's).

The Mac build has no OpenGL ES, so this reads the bgfx tree as patched: the flag is a bit of its own and travels with the
Frame (one frame waits, no other), the wait is in the OpenGL renderer's submit alone, before anything of the frame is
drawn or written, and the count goes with the frame it was made for. The count itself runs in the Mac's headless runs.

Skipped when the bgfx tree is not set up.
"""
import re
from pathlib import Path

import pytest

BGFX = Path(__file__).resolve().parents[2] / "external" / "bgfx"


def read(name):
    p = BGFX / name
    if not p.is_file():
        pytest.skip("external/bgfx is not set up")
    text = p.read_text()
    if name == "src/bgfx.cpp":
        assert "bgfx_nx_gl_load_drain" in text, "nx-0009 is not applied"
    return text


def body(text, head):
    """the function that starts at head, up to its closing brace"""
    at = text.index(head)
    i = text.index("{", at)
    depth = 0
    for j in range(i, len(text)):
        depth += {"{": 1, "}": -1}.get(text[j], 0)
        if depth == 0:
            return text[i:j + 1]
    raise AssertionError(head)


def test_flag_is_its_own_bit():
    read("src/bgfx.cpp")
    flags = {m[0]: int(m[1], 16) for m in re.findall(r"#define (BGFX_FRAME_\w+)\s+UINT8_C\((0x[0-9a-fA-F]+)\)",
                                                     read("include/bgfx/defines.h"))}
    drain = flags.pop("BGFX_FRAME_NX_DRAIN")
    assert bin(drain).count("1") == 1 and not any(drain & v for v in flags.values()), flags


def test_flag_and_count_go_with_the_frame():
    frame = body(read("src/bgfx.cpp"), "uint32_t Context::frame(uint8_t _flags)")
    order = ["resourceApiScope(m_resourceApiLock)", "m_submit->m_nxDrain = 0 != (_flags & BGFX_FRAME_NX_DRAIN);",
             "frameNoRenderWait();", "bgfx_nx_tex_made       = 0;", "bgfx_nx_tex_made_bytes = 0;"]
    at = [frame.index(s) for s in order]
    assert at == sorted(at), "set before the frame is handed over, the count cleared after, both under the lock"
    p = read("src/bgfx_p.h")
    start = body(p, "void start(uint32_t frameNum)")
    assert "m_nxDrain = false;" in start, "a Frame that is used again does not wait again"
    make = body(p, "BGFX_API_FUNC(TextureHandle createTexture(const Memory* _mem")
    assert make.index("BGFX_MUTEX_SCOPE(m_resourceApiLock)") < make.index("getCommandBuffer(CommandBuffer::CreateTexture)") \
        < make.index("if (0 != imageContainer.m_size)") < make.index("bgfx_nx_tex_made++;")


def test_only_opengl_waits_and_first():
    read("src/bgfx.cpp")
    gl = read("src/renderer_gl.cpp")
    submit = body(gl, "void RendererContextGL::submit(Frame* _render")
    wait = body(submit, "if (_render->m_nxDrain)")
    assert wait.count("glFinish()") == 1 and wait.index("nxTransPerf(24") < wait.index("glFinish()") < wait.index("nxTransPerf(25")
    at = submit.index("if (_render->m_nxDrain)")
    assert "#if BX_PLATFORM_NX" in submit[:at] and "#endif" not in submit[:at], "Switch 1's build only"
    for later in ("++s_nxBufFrame;", "nxTransIbUpdate(", "nxTransVbUpdate(", "m_gpuTimer.begin(", "glBindFramebuffer("):
        assert at < submit.index(later), later
    assert "bgfx_nx_gl_load_drain" not in gl, "the frame says it, not the knob"
    others = [p.name for p in (BGFX / "src").glob("renderer_*.cpp") if p.name != "renderer_gl.cpp" and "m_nxDrain" in p.read_text()]
    assert others == []
