"""FFNx's Renderer::bindTextures: a copy of the screen is clamped at its edges for the battle swirl only (upstream 2.0.53, #144).

Neo Bahamut's rising ground repeats its copy of the floor. The function is cut out of external/FFNx (with every edit and patch of ours
in it) and run against a bgfx that notes the sampler flags. The swirl's copies, kept from battle to battle (nx-0023), carry no
sampler flags of their own: what is asked for here is what they get.
"""
import os
import re
import shutil
import subprocess

import pytest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
FFNX = os.path.join(ROOT, "external", "FFNx", "src")

HEAD = r"""
#include <cstdint>
#include <cstdio>
#include <vector>
enum { MODE_FIELD, MODE_BATTLE, MODE_WORLDMAP, MODE_SWIRL };
#define BGFX_SAMPLER_U_CLAMP 1u
#define BGFX_SAMPLER_V_CLAMP 2u
#define BGFX_SAMPLER_W_CLAMP 4u
#define BGFX_SAMPLER_U_MIRROR 8u
#define BGFX_SAMPLER_V_MIRROR 16u
#define BGFX_SAMPLER_MIN_ANISOTROPIC 32u
#define BGFX_SAMPLER_MAG_ANISOTROPIC 64u
#define BGFX_SAMPLER_MIN_POINT 128u
#define BGFX_SAMPLER_MAG_POINT 256u
#define BGFX_SAMPLER_MIP_POINT 512u
#define BGFX_SAMPLER_POINT 896u
namespace bgfx {
struct TextureHandle { uint16_t idx; };
struct UniformHandle { uint16_t idx; };
static bool isValid(TextureHandle h) { return h.idx != 0xFFFF; }
static uint32_t g_flags;
static void setTexture(uint32_t idx, UniformHandle, TextureHandle, uint32_t flags) { if (idx == 0) g_flags = flags; }
}
#define BGFX_INVALID_HANDLE bgfx::TextureHandle{0xFFFF}
enum RendererTextureSlot : uint32_t { TEX_Y, TEX_U, TEX_V, TEX_S, TEX_D, TEX_NML, TEX_PBR, TEX_G_LUT, COUNT };
enum class RendererProgram { FLAT, POSTPROCESSING, POSTPROCESSING_NTSCJ };
struct game_mode { uint32_t driver_mode; } g_mode;
static game_mode *getmode() { return &g_mode; }
static bool ff8 = false;
struct Renderer {
    struct { std::vector<bgfx::TextureHandle> texHandlers; bool bTexturesBound, bIsTexture = true, bIsMovie, bIsFBTexture, bDoTextureFiltering, bDoMirrorTextureWrap; } internalState;
    bgfx::TextureHandle fallbackTexture{1};
    std::vector<bgfx::UniformHandle> bgfxTexUniformHandles;
    RendererProgram backendProgram = RendererProgram::FLAT;
    void bindTextures();
};
"""
TAIL = r"""
int main() {
    Renderer r;
    r.internalState.texHandlers.assign(RendererTextureSlot::COUNT, bgfx::TextureHandle{7});
    r.bgfxTexUniformHandles.resize(RendererTextureSlot::COUNT);
    int bad = 0;
    for (int copy = 0; copy < 2; copy++) for (int movie = 0; movie < 2; movie++) for (int filter = 0; filter < 2; filter++)
        for (uint32_t mode = MODE_FIELD; mode <= MODE_SWIRL; mode++) {
            g_mode.driver_mode = mode;
            r.internalState.bTexturesBound = false;
            r.internalState.bIsFBTexture = copy; r.internalState.bIsMovie = movie; r.internalState.bDoTextureFiltering = filter;
            r.bindTextures();
            const uint32_t f = bgfx::g_flags == UINT32_MAX ? 0 : bgfx::g_flags;   // UINT32_MAX: the texture's own, which are none
            const bool clamped = (f & 7) == 7, want = movie || (copy && mode == MODE_SWIRL);
            if (clamped != want || (f & 7) % 7) { printf("FAIL copy %d, movie %d, filter %d, mode %u: flags 0x%X, clamped %d\n", copy, movie, filter, mode, f, clamped); bad++; }
        }
    if (!bad) printf("ok\n");
    return bad != 0;
}
"""


def cut(name, head):
    text = open(os.path.join(FFNX, name), encoding="latin-1").read().replace("\r\n", "\n")
    m = re.search(r"^" + head + r".*?^}\n", text, re.S | re.M)
    assert m, head
    return m.group(0)


def test_only_the_swirl_clamps(tmp_path):
    if not os.path.isdir(FFNX):
        pytest.skip("external/FFNx is not set up")
    cc = os.environ.get("CXX") or shutil.which("clang++")
    if not cc:
        pytest.skip("no clang++")
    src, exe = tmp_path / "t.cpp", tmp_path / "t"
    src.write_text(HEAD + cut("renderer.cpp", r"void Renderer::bindTextures\(") + TAIL)
    subprocess.run([cc, "-std=c++20", "-O1", "-g", "-w", str(src), "-o", str(exe)], check=True)
    r = subprocess.run([str(exe)], capture_output=True, text=True)
    assert r.returncode == 0, r.stdout + r.stderr


def test_the_copies_have_no_flags_of_their_own():
    if not os.path.isdir(FFNX):
        pytest.skip("external/FFNx is not set up")
    made = re.findall(r"createTexture2D\((.*?)\);", cut("renderer.cpp", r"uint32_t Renderer::createBlitTexture\("), re.S)
    assert len(made) == 2   # the kept one (nx-0023) and the stock one
    assert all("BGFX_TEXTURE_BLIT_DST" in m and "SAMPLER" not in m for m in made), made
