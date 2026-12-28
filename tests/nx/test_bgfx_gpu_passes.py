"""patches/bgfx/nx-0013 (FF7_GPU_PASSES, Switch 1): bgfx's per-view timer queries with a wait for the GPU before each stamp, and each result
handed to the host with its own frame's number.

The Mac build has no OpenGL ES, so this reads the bgfx tree as patched: the hook's pointer is the one switch, NULL unless FFNx sets it, and
with it NULL the queries go as before; one glMemoryBarrier a boundary, never a call through a missing entry point.

Skipped when the external trees are not set up.
"""
import re
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]


def read(tree, name):
    p = ROOT / "external" / tree / name
    if not p.is_file():
        pytest.skip(f"external/{tree} is not set up")
    return p.read_text()


def query():
    h = re.sub(r"//[^\n]*", "", read("bgfx", "src/renderer_gl.h"))
    return h[h.index("struct TimerQueryGL"):h.index("struct OcclusionQueryGL")]


def part(text, start, end):
    at = text.index(start)
    return text[at:text.index(end, at)]


def test_off_unless_ffnx_sets_it():
    assert "void (*bgfx_nx_gpu_view)(uint32_t _frame, uint32_t _view, uint64_t _begin, uint64_t _end) = NULL;" in \
        read("bgfx", "src/bgfx.cpp"), "nx-0013 is not applied"
    r = read("FFNx", "src/renderer.cpp")
    assert r.count("__atomic_store_n(&bgfx_nx_gpu_view, ") == 1
    setters = [p.relative_to(ROOT).as_posix() for p in (ROOT / "src").rglob("*") if p.suffix in (".c", ".cpp", ".h")
               and re.search(r"__atomic_store_n\(&bgfx_nx_gpu_view\b", p.read_text(errors="replace"))]
    assert setters == []
    # one test that covers the missing entry point too
    assert re.search(r"return NULL != glMemoryBarrier\s*\? __atomic_load_n\(&bgfx_nx_gpu_view, __ATOMIC_ACQUIRE\)\s*: NULL", query())


def test_one_wait_a_boundary():
    q = query()
    assert q.count("glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT)") == 2
    begin, end = part(q, "uint32_t begin(", "void end("), part(q, "void end(", "bool hasPending()")
    # the first view of a frame: what came before it is done; a later view begins where the one before it was waited for
    assert re.search(r"if \(BGFX_CONFIG_MAX_VIEWS != _resultIdx\s*&&  m_nxFrame != _frameNum\s*&&  NULL != nxGpuView\(\) \)\s*\{\s*"
                     r"m_nxFrame = _frameNum;\s*GL_CHECK\(glMemoryBarrier", begin), begin
    assert begin.index("glMemoryBarrier") < begin.index("glQueryCounter(query.m_begin")
    assert re.search(r"const bool nxView = BGFX_CONFIG_MAX_VIEWS != query\.m_resultIdx && NULL != nxGpuView\(\);\s*if \(nxView\)\s*\{\s*"
                     r"GL_CHECK\(glMemoryBarrier", end), end
    assert end.index("glMemoryBarrier") < end.index("glQueryCounter(query.m_end")
    # the results are asked for once a frame, by the whole frame's query: each question sends the commands made so far
    assert re.search(r"if \(nxView\)\s*\{\s*return;\s*\}\s*#endif\s*while \(update\(\) \)", end), end


def test_switch_1_only():
    q = query()
    for m in re.finditer(r"glMemoryBarrier|nxGpuView|m_nxFrame", q):
        before = q[:m.start()]
        assert before.count("#if BX_PLATFORM_NX") == before.count("#endif") + 1, q[m.start() - 80:m.end()]


def test_results_carry_their_frame():
    update = part(query(), "bool update()", "struct Result")
    assert re.search(r"nxView\(query\.m_frameNum, query\.m_resultIdx, result\.m_begin, result\.m_end\);", update), update
    assert update.index("&result.m_end") < update.index("nxView(query.m_frameNum")


def test_the_other_target_takes_over_at_the_games_clear_alone():
    """FF7_SCENE_FORMAT=alt (FFNx nx-0047): renderFrame clears the screen through setClearFlags too, also for the quick menu's held frame, which
    must show the target the last frame was drawn into"""
    r = re.sub(r"//[^\n]*", "", read("FFNx", "src/renderer.cpp"))
    assert r.count("ff7_scene_clear(") == 1 and r.count("std::swap(backendFrameBuffer, sceneOther)") == 1
    clear = r[r.index("void Renderer::ff7rSceneClear()"):r.index("void Renderer::ff7rSceneFrameEnd()")]
    assert clear.index("ff7_scene_clear(&scene, internalState.bHasDrawBeenDone, skipped)") < clear.index("std::swap(")
    assert "ff7rSceneClear" not in r.replace("void Renderer::ff7rSceneClear()", "")
    c = re.sub(r"//[^\n]*", "", read("FFNx", "src/common.cpp"))
    assert c.count("ff7rSceneClear()") == 1
    common = c[c.index("void common_clear(uint32_t"):c.index("void common_clear_all(")]
    assert common.index("gl_defer_clear_buffer") < common.index("ff7rSceneClear()") < common.index("newRenderer.setClearFlags(")


def test_captures_have_the_targets_format():
    r = read("FFNx", "src/renderer.cpp")
    for start, end in (("uint32_t Renderer::createBlitTexture(", "void Renderer::blitTexture("),
                       ("void Renderer::zoomBackendFrameBuffer(", "void Renderer::clearDepthBuffer(")):
        body = r[r.index(start):r.index(end)]
        assert "ff7rSceneColorFormat()" in body and "ff7r_color_format(" not in body


def test_the_scenes_format_without_the_setting():
    """RGB10A2 on Switch 1 (ff7_scene_format.h's FF7_SCENE_DEFAULT): made so at once, one target, and no tag in the windows' lines"""
    r = re.sub(r"//[^\n]*", "", read("FFNx", "src/renderer.cpp"))
    setup = r[r.index("void Renderer::ff7rSceneSetup()"):r.index("void Renderer::ff7rSceneClear()")]
    assert "ff7_scene_choose(e, FF7_SCENE_DEFAULT, &gpu, &why, &whyDefault)" in setup
    assert "rgb10a2 (unset" not in setup and "ff7_scene_name(FF7_SCENE_DEFAULT)" in setup, "the default's name comes from FF7_SCENE_DEFAULT"
    assert re.search(r"if \(!given && FF7_SCENE_DEFAULT == FF7_SCENE_ASIS\) return;", setup), "other builds say nothing"
    assert setup.count("ff7r_perf_scene(") == 1 and re.search(r"if \(given\) ff7r_perf_scene\(scene\.format\);", setup)
    init = r[r.index("void Renderer::init()"):]
    assert init.index("ff7rSceneSetup();") < init.index("prepareFramebuffer();")
    make = r[r.index("void Renderer::prepareFramebuffer()"):r.index("void Renderer::bindTextures()")]
    assert make.count("sceneOther = bgfx::createFrameBuffer(") == 1
    assert re.search(r"if \(scene\.knob == FF7_SCENE_ALT\)\s*\{[^}]*bgfx::createTexture2D\(", make)
