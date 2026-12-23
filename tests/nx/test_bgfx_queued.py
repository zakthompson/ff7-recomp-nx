"""patches/bgfx/nx-0011 (S1c Task 37, Switch 1): bgfx's OpenGL renderer tells the host right after each eglSwapBuffers (FF7_PERF's
count of what is seen, FF7_PACE), and FF7_PERF's swap event says whether the GPU was done with the frame before. nx-0012 (Task 38): it
says which frame that is, and later when the GPU was done with it.

The Mac build has no OpenGL ES, so this reads the bgfx tree as patched: the call is in the flip alone, right after the
swap and before anything else that takes time, behind one test of the pointer, which is NULL unless the host sets it (only
src/nx/nx_refresh.c does). And no link --wrap does the same job (the exit path's rule, test_exit_path_guard.py).

Skipped when the bgfx tree is not set up.
"""
import re
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
BGFX = ROOT / "external" / "bgfx"


def read(name):
    p = BGFX / name
    if not p.is_file():
        pytest.skip("external/bgfx is not set up")
    return p.read_text()


def flip():
    gl = read("src/renderer_gl.cpp")
    at = gl.index("void flip() override")
    depth = 0
    for i in range(gl.index("{", at), len(gl)):
        depth += {"{": 1, "}": -1}.get(gl[i], 0)
        if depth == 0:
            return gl, gl[at:i + 1]
    raise AssertionError("flip")


def test_off_unless_the_host_sets_it():
    assert "void (*bgfx_nx_queued)(void) = NULL;" in read("src/bgfx.cpp"), "nx-0011 is not applied"
    setters = [p.relative_to(ROOT).as_posix() for p in (ROOT / "src").rglob("*") if p.suffix in (".c", ".cpp", ".h")
               and re.search(r"__atomic_store_n\(&bgfx_nx_queued\b", p.read_text(errors="replace"))]
    assert setters == ["src/nx/nx_refresh.c"]


def test_right_after_the_swap_in_the_flip():
    gl, f = flip()
    code = re.sub(r"//[^\n]*", "", f)
    assert re.search(r"m_glctx\.swap\(\);\s*void \(\*nxQueued\)\(void\) = __atomic_load_n\(&bgfx_nx_queued, __ATOMIC_ACQUIRE\);\s*"
                     r"if \(NULL != nxQueued\) \{ nxQueued\(\); \}\s*if \(NULL != nxPerf\) \{ nxPerf\(15,", code)
    at = code.index("nxQueued")
    nx = code.rindex("#if BX_PLATFORM_NX", 0, at)
    assert "#else" not in code[nx:at] and "#endif" not in code[nx:at], "Switch 1's build only"
    assert gl.count("nxQueued()") == 1, "one call"


def test_the_gpu_is_not_asked():
    _, f = flip()
    line = next(l for l in f.splitlines() if "nxPerf(15," in l)
    assert "m_gpuTimer.m_control.getNumUsed()" in line and "gl" not in line.replace("m_glctx", ""), line


def test_when_the_gpu_was_done():
    """nx-0012: the frame's number at the start of its submit; each result of the whole-frame query, read as bgfx reads it anyway"""
    assert "extern \"C\" { uint32_t bgfx_nx_gl_frame = 0; void (*bgfx_nx_gpu_done)(uint32_t _frame, uint64_t _begin, uint64_t _end) = NULL; }" in \
        read("src/bgfx.cpp"), "nx-0012 is not applied"
    setters = [p.relative_to(ROOT).as_posix() for p in (ROOT / "src").rglob("*") if p.suffix in (".c", ".cpp", ".h")
               and re.search(r"__atomic_store_n\(&bgfx_nx_gpu_done\b", p.read_text(errors="replace"))]
    assert setters == ["src/nx/nx_refresh.c"]
    gl = read("src/renderer_gl.cpp")
    submit = gl[gl.index("void RendererContextGL::submit("):]
    assert gl.count("bgfx_nx_gl_frame = ") == 1
    assert submit.index("bgfx_nx_gl_frame = _render->m_frameNum;") < submit.index("m_gpuTimer.begin(BGFX_CONFIG_MAX_VIEWS, _render->m_frameNum)")
    h = read("src/renderer_gl.h")
    query = h[h.index("struct TimerQueryGL"):]
    update = re.sub(r"//[^\n]*", "", query[query.index("bool update()"):query.index("struct Result")])
    assert re.search(r"&result\.m_end\s*\) \);\s*#if BX_PLATFORM_NX\s*void \(\*nxGpuDone\)\(uint32_t, uint64_t, uint64_t\) = "
                     r"__atomic_load_n\(&bgfx_nx_gpu_done, __ATOMIC_ACQUIRE\);\s*if \(NULL != nxGpuDone\s*&&  BGFX_CONFIG_MAX_VIEWS == query\.m_resultIdx\)\s*"
                     r"\{\s*nxGpuDone\(query\.m_frameNum, result\.m_begin, result\.m_end\);\s*\}\s*#endif", update), update
    assert h.count("nxGpuDone(query") == 1
