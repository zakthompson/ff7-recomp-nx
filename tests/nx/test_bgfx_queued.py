"""patches/bgfx/nx-0011 (S1c Task 37, Switch 1): bgfx's OpenGL renderer tells the host right after each eglSwapBuffers (FF7_PERF's
refresh count, FF7_PACE), and FF7_PERF's swap event says whether the GPU was done with the frame before.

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
