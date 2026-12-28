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
    clear = r[r.index("bool Renderer::ff7rSceneClear()"):r.index("void Renderer::ff7rSceneFrameEnd()")]
    assert clear.index("ff7_scene_clear(&scene, internalState.bHasDrawBeenDone, skipped)") < clear.index("std::swap(backendFrameBuffer, sceneOther)")
    assert "ff7rSceneClear" not in r.replace("bool Renderer::ff7rSceneClear()", "")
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
    setup = r[r.index("void Renderer::ff7rSceneSetup()"):r.index("bool Renderer::ff7rSceneClear()")]
    assert "ff7_scene_choose(e, FF7_SCENE_DEFAULT, &gpu, &why, &whyDefault)" in setup
    assert "rgb10a2 (unset" not in setup and "ff7_scene_name(FF7_SCENE_DEFAULT)" in setup, "the default's name comes from FF7_SCENE_DEFAULT"
    assert re.search(r"if \(!given && FF7_SCENE_DEFAULT == FF7_SCENE_ASIS\) return;", setup), "other builds say nothing"
    assert setup.count("ff7r_perf_scene(scene.format)") == 1
    assert re.search(r"if \(given && battle\.knob != FF7_BATTLE_ALT\) ff7r_perf_scene\(scene\.format\);", setup), "FF7_BATTLE_RES=alt has the tag"
    init = r[r.index("void Renderer::init()"):]
    assert init.index("ff7rSceneSetup();") < init.index("prepareFramebuffer();")
    make = r[r.index("void Renderer::prepareFramebuffer()"):r.index("void Renderer::bindTextures()")]
    assert make.count("sceneOther = bgfx::createFrameBuffer(") == 1
    assert re.search(r"if \(scene\.knob == FF7_SCENE_ALT\)\s*\{[^}]*bgfx::createTexture2D\(", make)


def test_the_battles_size():
    """FF7_BATTLE_RES (FFNx nx-0048, src/host/ff7_battle_res.h): made where the targets are made and nowhere else, never through reset(); it takes over at
    the game's clear alone, with its own sizes, and by the mode the game is in, not the one kept from the frame before"""
    r = re.sub(r"//[^\n]*", "", read("FFNx", "src/renderer.cpp"))
    assert r.count("ff7_battle_clear(") == 1 and r.count("std::swap(backendFrameBuffer, sizeOther)") == 1, "nx-0048 is not applied"
    clear = r[r.index("bool Renderer::ff7rSceneClear()"):r.index("void Renderer::ff7rSceneFrameEnd()")]
    assert "getmode()->driver_mode == MODE_BATTLE" in clear and "reset()" not in clear and "create" not in clear
    for pair in ("framebufferWidth, sizeOtherWidth", "framebufferHeight, sizeOtherHeight", "sceneOther, sizeOtherFormat", "sizeOther, sizeOtherFormat"):
        assert clear.count(f"std::swap({pair})") == 1, pair
    make = r[r.index("void Renderer::prepareFramebuffer()"):r.index("void Renderer::bindTextures()")]
    assert make.count("ff7rBattleTargets(fbFlags);") == 1 and r.count("ff7rBattleTargets(") == 2
    assert r.count("sizeOther = ") == r.count("sizeOther = BGFX_INVALID_HANDLE") + 1
    gone = r[r.index("void Renderer::destroyAll()"):r.index("void Renderer::resetState()")]
    assert "ff7rBattleTargetsGone();" in gone and "ff7rBattleTargetsGone();" in make
    init = r[r.index("void Renderer::init()"):]
    assert init.index("ff7rBattleSetup();") < init.index("ff7rSceneSetup();") < init.index("prepareFramebuffer();")


def test_the_battles_target_is_said_only_when_it_is_there():
    """an allocation that fails in the driver reaches nobody: the free memory is asked first, a target bgfx did not make counts as none, and the
    line is written after both; its sizes are the rule's, which goes by the picture's place on the screen"""
    r = re.sub(r"//[^\n]*", "", read("FFNx", "src/renderer.cpp"))
    t = r[r.index("void Renderer::ff7rBattleTargets("):r.index("void Renderer::ff7rBattleTargetsGone()")]
    asked = t[:t.index("ff7_battle_rule(")]
    assert re.search(r"ff7r_measured_here\(\) \? ff7_platform_mem_free\(INT64_MAX\) : -1", asked), "nobody asks on Switch 2"
    assert "ff7_battle_pixel(" in asked and "viewWidth" in asked
    made = t.index("sizeOther = bgfx::createFrameBuffer(")
    assert t.index("bgfx::isValid(colour) && bgfx::isValid(depth)") < made, "bgfx reads beside its table for a texture that is none"
    none = re.search(r"if \(!bgfx::isValid\(sizeOther\)\) why = FF7_BATTLE_NOT_MADE;", t)
    assert none and made < none.start() < t.index("const std::string what")
    for why in ("FF7_BATTLE_NO_MEMORY", "FF7_BATTLE_NOT_MADE"):
        assert t.count(why) >= 1, why
    assert t.count("why == FF7_BATTLE_SMALL\n") == 1 and "the screen's own size" not in t


def test_the_crt_cells_keep_the_games_shape():
    """stretched, a battle's target is 1280x720 for a 4:3 picture: the styled CRT looks counted their columns from the target's shape, and would have
    427 in a battle and 320 outside it. The renderer says so in FSHDRFlags.w, above the bits the Sharpen setting takes (at most 3 + 4 * 10)"""
    r = re.sub(r"//[^\n]*", "", read("FFNx", "src/renderer.cpp"))
    assert r.count("crt_filter && crt_style > 0 && battle.small && !widescreen_enabled ? 64.0f : 0.0f") == 1
    for name in ("FFNx.post.frag", "FFNx.post.ntscj.frag"):
        shader = read("FFNx", f"misc/{name}")
        assert shader.count("FSHDRFlags.w > 63.5 ? 320.0 : floor(240.0 * ts.x / ts.y + 0.5)") == 1, name


def test_a_change_of_size_clears_the_depth_too():
    """the other size has a depth buffer of its own, last used by the last battle or before it"""
    c = re.sub(r"//[^\n]*", "", read("FFNx", "src/common.cpp"))
    common = c[c.index("void common_clear(uint32_t"):c.index("void common_clear_all(")]
    assert re.search(r"newRenderer\.ff7rSceneClear\(\)\) clear_depth = true;", common), common


def test_a_scissor_becomes_pixels_at_the_draw():
    """the battle sets its viewport before it clears, so a scissor worked out then would be the other size's"""
    r = re.sub(r"//[^\n]*", "", read("FFNx", "src/renderer.cpp"))
    set_ = r[r.index("void Renderer::setScissor("):r.index("void Renderer::setClearFlags(")]
    assert "framebufferWidth" not in set_ and set_.count("const auto getInternalCoordX = ") == 1 and set_.count("const auto getInternalCoordY = ") == 1
    assert r.count("bgfx::setScissor(") == 1
    draw = r[r.index("void Renderer::draw("):r.index("void Renderer::setScissor(")]
    assert draw.count("ff7_battle_scissor(") == 2


def test_elsewhere_one_line_says_so():
    """on Switch 2 the setting is refused where it is read, once; the targets, made again at each dock, say nothing more"""
    r = re.sub(r"//[^\n]*", "", read("FFNx", "src/renderer.cpp"))
    setup = r[r.index("void Renderer::ff7rBattleSetup()"):r.index("void Renderer::ff7rBattleSayLabel()")]
    assert re.search(r"else if \(e && \*e && !ff7r_measured_here\(\)\)\s*ff7r_lite_say\([^;]*only for Switch 1's renderer", setup), setup
    assert re.search(r"if \(!ff7r_measured_here\(\)\) ff7_battle_start\(&battle, FF7_BATTLE_FULL\);", setup), setup
    targets = r[r.index("void Renderer::ff7rBattleTargets("):r.index("void Renderer::ff7rBattleTargetsGone()")]
    assert re.search(r"if \(!ff7r_measured_here\(\)[^)]*\) return;", targets) and "only for" not in targets, targets
