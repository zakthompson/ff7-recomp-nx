"""patches/bgfx/nx-0008 (FF7_GL_TRANSIENT_RING, Switch 1): bgfx's OpenGL renderer writes each frame's transient vertex
and index buffer through a ring of 3 GL buffers sized to the bytes used, in place of deleting and making the full
6 MB + 2 MB buffers in every frame that uses one (external/bgfx/src/renderer_gl.h NxTransRingGL, renderer_gl.cpp
nxTransRingUpdate / nxTransRingDestroy).

The ring's code is taken from the bgfx tree as patched, compiled on the host against a fake GL that keeps each buffer's
bytes and the last frame each GL buffer was drawn from, and driven through random frames: two Frame-like pairs of a
vertex and an index buffer used in turn (the render frame and the submit frame), a third pair used every frame, frames
that use nothing, frames that use the whole buffer, frames that write the buffer twice. After each update the GL buffer
the update returns must hold the frame's bytes from 0 to the used size. No write (glBufferSubData, or glBufferData on
a GL buffer that exists) may land in a GL buffer drawn from by any of the 2 frames before: with a GPU at most 2 frames
behind, the write never waits. GL buffers made are counted (stock bgfx makes 2 per frame that uses a pair) and their
size follows the bytes used: the run starts with small frames only, after which a slot holds less than 1 MB of the 8 MB
its two buffers could have (and a ring changed to make full-size buffers fails there). At the end every GL buffer is deleted and every
allocation freed.

Also read from the patch: the knob is checked once per update and the knob-off path is bgfx's own call.

Skipped when the bgfx tree is not set up or there is no host C++ compiler.
"""
import re
import shutil
import subprocess
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
BGFX = ROOT / "external" / "bgfx" / "src"

HARNESS = r"""
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <algorithm>
#include <map>
#include <vector>

typedef unsigned int GLuint;
typedef unsigned int GLenum;
typedef long GLsizeiptr;
typedef long GLintptr;
#define GL_ELEMENT_ARRAY_BUFFER 0x8893
#define GL_ARRAY_BUFFER 0x8892
#define GL_DYNAMIC_DRAW 0x88E8
#define GL_CHECK(_call) _call

static int g_fail;
#define EXPECT(_c, ...) do { if (!(_c)) { std::printf("FAIL %s:%d: ", __FILE__, __LINE__); std::printf(__VA_ARGS__); \
    std::printf("\n"); if (++g_fail > 20) std::exit(1); } } while (0)

struct FakeBuf { std::vector<uint8_t> bytes; int64_t lastDraw = -1000; };
static std::map<GLuint, FakeBuf> g_gl;
static std::map<GLenum, GLuint> g_bound;
static GLuint g_nextId = 1;
static int64_t g_frame;          // the render frame whose updates run now (drawn at its end)
static uint64_t g_creations;     // glBufferData calls (storage made)

static void busyCheck(GLuint id, const char* what)
{
    const FakeBuf& b = g_gl[id];
    EXPECT(b.lastDraw + 3 <= g_frame, "%s into GL buffer %u in frame %lld: drawn from in frame %lld", what, id,
           (long long)g_frame, (long long)b.lastDraw);
}

static void glGenBuffers(int n, GLuint* ids) { for (int i = 0; i < n; ++i) { ids[i] = g_nextId++; g_gl[ids[i]]; } }
static void glDeleteBuffers(int n, const GLuint* ids)
{
    for (int i = 0; i < n; ++i) { EXPECT(g_gl.count(ids[i]), "delete of unknown %u", ids[i]); g_gl.erase(ids[i]); }
}
static void glBindBuffer(GLenum target, GLuint id) { g_bound[target] = id; }
static void glBufferData(GLenum target, GLsizeiptr size, const void* data, GLenum)
{
    GLuint id = g_bound[target];
    EXPECT(id != 0 && g_gl.count(id), "glBufferData with nothing bound");
    FakeBuf& b = g_gl[id];
    busyCheck(id, "glBufferData");
    EXPECT(data == NULL, "glBufferData with data");
    b.bytes.assign(size_t(size), 0xCD);
    ++g_creations;
}
static void glBufferSubData(GLenum target, GLintptr offset, GLsizeiptr size, const void* data)
{
    GLuint id = g_bound[target];
    EXPECT(id != 0 && g_gl.count(id), "glBufferSubData with nothing bound");
    FakeBuf& b = g_gl[id];
    busyCheck(id, "glBufferSubData");
    EXPECT(offset >= 0 && size >= 0 && size_t(offset + size) <= b.bytes.size(), "glBufferSubData [%ld,+%ld) past %zu",
           (long)offset, (long)size, b.bytes.size());
    if (size_t(offset + size) <= b.bytes.size()) std::memcpy(b.bytes.data() + offset, data, size_t(size));
}

static int g_allocs;
namespace bx
{
    struct AllocatorI {};
    template<typename T> inline T min(T a, T b) { return a < b ? a : b; }
    template<typename T> inline T max(T a, T b) { return a > b ? a : b; }
    inline uint32_t alignUp(uint32_t a, int32_t align) { const uint32_t m = uint32_t(align) - 1; return (a + m) & ~m; }
    inline void memCopy(void* d, const void* s, size_t n) { std::memcpy(d, s, n); }
    inline void memSet(void* d, uint8_t v, size_t n) { std::memset(d, v, n); }
    inline void* alloc(AllocatorI*, size_t n) { ++g_allocs; return std::malloc(n); }
    inline void free(AllocatorI*, void* p) { --g_allocs; std::free(p); }
}

namespace bgfx
{
    static bx::AllocatorI s_alloc;
    static bx::AllocatorI* g_allocator = &s_alloc;

    namespace gl
    {
    static uint32_t s_nxBufFrame;   // renderer_gl.cpp's (nx-0007): the render frames begun

@@STRUCT@@

@@CODE@@
    }
}

using namespace bgfx::gl;

static uint32_t rnd() { static uint64_t s = 0x9E3779B97F4A7C15ull; s ^= s << 13; s ^= s >> 7; s ^= s << 17; return uint32_t(s); }

// one transient buffer as the renderer holds it: the handle's own GL buffer, made full size at creation
struct Tr { uint32_t size; GLenum target; GLuint id; NxTransRingGL* ring; };

static Tr make(uint32_t size, GLenum target)
{
    Tr t; t.size = size; t.target = target; t.ring = NULL;
    glGenBuffers(1, &t.id); glBindBuffer(target, t.id); g_bound[target] = t.id;
    g_gl[t.id].bytes.assign(size, 0xCD);   // create(): glBufferData(size, NULL), before any ring
    glBindBuffer(target, 0);
    return t;
}

static uint64_t g_made, g_madeBytes, g_updates, g_usedBytes;

// the renderer's update at the start of a render frame: _n bytes, its own data
static void update(Tr& t, uint32_t n)
{
    std::vector<uint8_t> data(n);
    for (uint32_t i = 0; i < n; ++i) data[i] = uint8_t(rnd());
    uint32_t made = 0, madeBytes = 0;
    t.id = nxTransRingUpdate(t.ring, t.id, t.target, t.size, n, data.data(), &made, &madeBytes);
    g_made += made; g_madeBytes += madeBytes; ++g_updates; g_usedBytes += n;
    const uint32_t want = std::min(n, t.size);
    const FakeBuf& b = g_gl[t.id];
    EXPECT(b.bytes.size() >= want, "GL buffer %u holds %zu bytes, %u used", t.id, b.bytes.size(), want);
    EXPECT(b.bytes.size() <= t.size, "GL buffer %u larger than the buffer (%zu > %u)", t.id, b.bytes.size(), t.size);
    if (b.bytes.size() >= want)
        EXPECT(0 == std::memcmp(b.bytes.data(), data.data(), want), "GL buffer %u lacks the frame's bytes", t.id);
}

int main()
{
    // three pairs: the two Frame objects' (used in turn) and one used in every frame
    std::vector<Tr> vb, ib;
    for (int i = 0; i < 3; ++i) { vb.push_back(make(6u << 20, GL_ARRAY_BUFFER)); ib.push_back(make(2u << 20, GL_ELEMENT_ARRAY_BUFFER)); }
    uint64_t maxAlive = 0;
    const int64_t smallUntil = 510;   // the first 500 frames are small ones: what the slots hold after them is the ring's choice
    uint32_t level = 20000;   // the usual frame's vertex bytes: a few tens of KB, changing a little

    for (g_frame = 10; g_frame < 3000; ++g_frame)
    {
        if (g_frame == smallUntil)
        {
            // 3 pairs of 3 slots, a vertex and an index buffer each. A slot never shrinks, so this is only measured here:
            // the biggest frames of the phase below bring slots to their full size
            uint64_t alive = 0;
            for (const auto& kv : g_gl) alive += kv.second.bytes.size();
            EXPECT(g_gl.size() == 3 * 3 * 2, "%zu GL buffers after the small frames: not every slot was used", g_gl.size());
            EXPECT(alive <= 3ull * 3 * (1u << 20), "%llu bytes of GL buffers after frames of a few tens of KB",
                   (unsigned long long)alive);
        }
        ++s_nxBufFrame;   // submit starts
        const int turn = int(g_frame & 1);
        std::vector<int> pairs; pairs.push_back(turn);
        if (g_frame % 5 != 0) pairs.push_back(2);   // pair 2: most frames
        std::vector<int> drawn;
        for (int p : pairs)
        {
            uint32_t r = rnd() % 1000;
            if (g_frame < smallUntil && ( (r >= 150 && r <= 160) || r >= 990) ) r = 500;   // no big frame yet
            if (r < 150) continue;                          // a frame that uses 0 bytes: no update, no draw
            uint32_t nv = level / 2 + rnd() % level, ni = nv / 3;
            if (r < 160) nv = 6u << 20;                     // a frame that uses the whole buffer
            if (r < 161) nv = (6u << 20) + 12345;           // and one that asks for more (clamped)
            if (r >= 990) level = 1000 + rnd() % 400000;    // the usual use changes
            if (r < 160) ni = 2u << 20;
            update(vb[p], nv);
            update(ib[p], ni);
            if (rnd() % 20 == 0) { update(vb[p], nv / 2 + 1); update(ib[p], ni / 2 + 1); }   // twice in a frame
            drawn.push_back(p);
        }
        for (int p : drawn) { g_gl[vb[p].id].lastDraw = g_frame; g_gl[ib[p].id].lastDraw = g_frame; }
        uint64_t alive = 0;
        for (const auto& kv : g_gl) alive += kv.second.bytes.size();
        maxAlive = std::max(maxAlive, alive);
    }

    // stock bgfx makes 2 GL buffers (6 MB + 2 MB) in each of these updates' frames; the ring makes a handful in all
    EXPECT(g_updates > 4000, "only %llu updates", (unsigned long long)g_updates);
    EXPECT(g_made * 20 < g_updates, "%llu GL buffers made for %llu updates", (unsigned long long)g_made,
           (unsigned long long)g_updates);
    EXPECT(g_gl.size() <= 3 * 3 * 2, "%zu GL buffers alive", g_gl.size());

    for (Tr* set : { vb.data(), ib.data() })
        for (int i = 0; i < 3; ++i)
        {
            Tr& t = set[i];
            EXPECT(t.ring != NULL, "no ring made");
            glBindBuffer(t.target, 0);
            nxTransRingDestroy(t.ring);
            EXPECT(t.ring == NULL, "ring not cleared");
        }
    EXPECT(g_gl.empty(), "%zu GL buffers left after destroy", g_gl.size());
    EXPECT(g_allocs == 0, "%d allocations left", g_allocs);

    // a buffer with a ring made and never updated again, and a ring made then destroyed straight away
    {
        Tr t = make(1u << 20, GL_ARRAY_BUFFER);
        update(t, 100);
        nxTransRingDestroy(t.ring);
        EXPECT(g_gl.empty() && g_allocs == 0, "leak after a ring used once");
    }
    // 0 bytes to a buffer with no ring: nothing is made, the GL buffer is the buffer's own
    {
        Tr t = make(1u << 20, GL_ARRAY_BUFFER);
        const GLuint own = t.id;
        uint32_t made = 7, mb = 7;
        const GLuint id = nxTransRingUpdate(t.ring, t.id, t.target, t.size, 0, NULL, &made, &mb);
        EXPECT(id == own && made == 0 && mb == 0, "0 bytes changed something");
        if (t.ring) nxTransRingDestroy(t.ring); else glDeleteBuffers(1, &own);
        EXPECT(g_gl.empty() && g_allocs == 0, "leak after 0 bytes");
    }
    std::printf("%s: %llu GL buffers made for %llu updates (%llu bytes used), most alive %llu bytes\n",
                g_fail ? "FAILED" : "ok", (unsigned long long)g_made, (unsigned long long)g_updates,
                (unsigned long long)g_usedBytes, (unsigned long long)maxAlive);
    return g_fail ? 1 : 0;
}
"""


def _extract():
    h = (BGFX / "renderer_gl.h").read_text()
    m = re.search(r"\n\tstruct NxTransRingGL\n\t\{.*?\n\t\};\n", h, flags=re.S)
    assert m, "renderer_gl.h: no struct NxTransRingGL (patches/bgfx/nx-0008)"
    struct = m.group(0)
    c = (BGFX / "renderer_gl.cpp").read_text()
    start = c.find("\tstatic uint32_t nxTransRingSlot(")
    assert start >= 0, "renderer_gl.cpp: no nxTransRingSlot (patches/bgfx/nx-0008)"
    d = c.find("\tvoid nxTransRingDestroy(NxTransRingGL*& _ring)\n\t{", start)
    assert d >= 0, "renderer_gl.cpp: no nxTransRingDestroy definition"
    end = c.find("\n\t}\n", d)
    assert end >= 0
    return struct, c[start:end + 4]


def _run_ring(tmp_path, struct, code):
    """The harness over this ring code: (exit code, what it printed)."""
    cxx = shutil.which("clang++") or shutil.which("c++") or shutil.which("g++")
    if not cxx:
        pytest.skip("no host C++ compiler")
    src = tmp_path / "transring.cpp"
    src.write_text(HARNESS.replace("@@STRUCT@@", struct).replace("@@CODE@@", code))
    exe = tmp_path / "transring"
    r = subprocess.run([cxx, "-std=c++17", "-O1", "-g", "-Wall", "-Wno-unused-function", "-fsanitize=address,undefined",
                        str(src), "-o", str(exe)], capture_output=True, text=True)
    assert r.returncode == 0, r.stdout + r.stderr
    r = subprocess.run([str(exe)], capture_output=True, text=True, timeout=600)
    return r.returncode, r.stdout + r.stderr


@pytest.mark.skipif(not (BGFX / "renderer_gl.cpp").exists(), reason="external/bgfx is not set up (tools/setup.sh)")
def test_transring_keeps_bytes_and_never_writes_a_busy_buffer(tmp_path):
    rc, out = _run_ring(tmp_path, *_extract())
    assert rc == 0, out
    assert out.startswith("ok:"), out


@pytest.mark.skipif(not (BGFX / "renderer_gl.cpp").exists(), reason="external/bgfx is not set up (tools/setup.sh)")
def test_a_ring_of_full_size_buffers_is_caught(tmp_path):
    """What the ring is there to avoid: every slot made at the buffer's full size, however little a frame uses."""
    struct, code = _extract()
    sized = "bx::min<uint32_t>(_bufSize, bx::alignUp(_need, 1<<18) )"
    assert code.count(sized) == 1
    rc, out = _run_ring(tmp_path, struct, code.replace(sized, "_bufSize"))
    assert rc != 0 and "after frames of a few tens of KB" in out, out


@pytest.mark.skipif(not (BGFX / "renderer_gl.cpp").exists(), reason="external/bgfx is not set up (tools/setup.sh)")
def test_transring_knob_off_is_bgfxs_own_update():
    c = (BGFX / "renderer_gl.cpp").read_text()
    # the two helpers the submit calls: the ring when the buffer has one or the knob is on, else bgfx's own update
    for kind, call in (("Ib", "_ib.update(0, _size, _data, true)"), ("Vb", "_vb.update(0, _size, _data, true)")):
        m = re.search(r"static void nxTrans%sUpdate\(.*?\n\t\}\n" % kind, c, flags=re.S)
        assert m, "renderer_gl.cpp: no nxTrans%sUpdate" % kind
        body = m.group(0)
        assert body.count("bgfx_nx_gl_tring") == 1, "the knob is read once per update"
        assert call in body, "the knob-off path is bgfx's own %s" % call
    # the submit goes through them on Switch 1's build, and keeps bgfx's own call on every other
    assert re.search(r"#if BX_PLATFORM_NX\n\s*nxTransIbUpdate\(m_indexBuffers\[ib->handle\.idx\], _render->m_iboffset, ib->data\);"
                     r".*?\n#else\n\s*m_indexBuffers\[ib->handle\.idx\]\.update\(0, _render->m_iboffset, ib->data, true\);\n#endif", c, re.S)
    assert re.search(r"#if BX_PLATFORM_NX\n\s*nxTransVbUpdate\(m_vertexBuffers\[vb->handle\.idx\], _render->m_vboffset, vb->data\);"
                     r".*?\n#else\n\s*m_vertexBuffers\[vb->handle\.idx\]\.update\(0, _render->m_vboffset, vb->data, true\);\n#endif", c, re.S)
