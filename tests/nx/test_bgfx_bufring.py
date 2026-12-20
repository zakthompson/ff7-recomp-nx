"""patches/bgfx/nx-0007 (FF7_GL_BUFRING, Switch 1): bgfx's OpenGL renderer writes each dynamic buffer update through a
ring of 3 GL buffers (external/bgfx/src/renderer_gl.h NxBufRingGL, renderer_gl.cpp nxBufRingUpdate / nxBufRingDestroy).

The ring's code is taken from the bgfx tree as patched (between its own markers), compiled on the host against a fake
GL that keeps each buffer's bytes and the last frame each GL buffer was drawn from, and driven through random frames
(several buffers, FFNx-like whole-frame updates from one offset, resizes that move the range, far one-off writes,
frames without updates, several updates in one frame). After every frame's updates, the GL buffer each dynamic buffer
draws from must hold every byte ever written to it, as last written. No write (glBufferSubData, or glBufferData on a
GL buffer that exists) may land in a GL buffer drawn from by any of the 2 frames before: with a GPU at most 2 frames
behind, the write never waits. At the end, every GL buffer is deleted and every allocation freed.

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
#include <iterator>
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

struct FakeBuf { std::vector<uint8_t> bytes; int64_t lastDraw = -1000; bool made = false; };
static std::map<GLuint, FakeBuf> g_gl;
static std::map<GLenum, GLuint> g_bound;
static GLuint g_nextId = 1;
static int64_t g_frame;          // the render frame whose updates run now (drawn at its end)
static uint64_t g_bytesUploaded;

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
    EXPECT(data == NULL, "glBufferData with data");
    b.bytes.assign(size_t(size), 0xCD);   // new storage: no wait, whatever the GPU still reads
    b.made = true;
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
    g_bytesUploaded += uint64_t(size);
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
    inline void* realloc(AllocatorI*, void* p, size_t n) { if (!p) ++g_allocs; return std::realloc(p, n); }
    inline void free(AllocatorI*, void* p) { --g_allocs; std::free(p); }
}

namespace bgfx
{
    static bx::AllocatorI s_alloc;
    static bx::AllocatorI* g_allocator = &s_alloc;

    namespace gl
    {
@@STRUCT@@

@@CODE@@
    }
}

using namespace bgfx::gl;

static uint32_t rnd() { static uint64_t s = 0x9E3779B97F4A7C15ull; s ^= s << 13; s ^= s >> 7; s ^= s << 17; return uint32_t(s); }

struct Dyn
{
    uint32_t size; GLenum target; GLuint id; NxBufRingGL* ring;
    std::vector<uint8_t> truth; std::map<uint32_t, uint32_t> written;   // written: [start, end) spans, merged
    uint32_t ffOff, ffCap;   // the FFNx-like range: its offset, its capacity (grows: a resize moves it)
};

static void write(Dyn& d, uint32_t off, uint32_t n)
{
    std::vector<uint8_t> data(n);
    for (uint32_t i = 0; i < n; ++i) data[i] = uint8_t(rnd());
    d.id = nxBufRingUpdate(d.ring, d.id, d.target, d.size, off, n, data.data());
    if (off >= d.size) return;
    uint32_t lo = off, hi = std::min(off + n, d.size);
    std::memcpy(d.truth.data() + lo, data.data(), hi - lo);
    auto it = d.written.upper_bound(lo);
    if (it != d.written.begin() && std::prev(it)->second >= lo) --it;
    while (it != d.written.end() && it->first <= hi)
    {
        lo = std::min(lo, it->first); hi = std::max(hi, it->second);
        it = d.written.erase(it);
    }
    d.written[lo] = hi;
}

int main()
{
    std::vector<Dyn> bufs;
    const uint32_t sizes[] = { 3u << 20, 1u << 20, 6u << 20 };
    const GLenum targets[] = { GL_ARRAY_BUFFER, GL_ELEMENT_ARRAY_BUFFER, GL_ARRAY_BUFFER };
    for (int i = 0; i < 3; ++i)
    {
        Dyn d; d.size = sizes[i]; d.target = targets[i]; d.ring = NULL;
        glGenBuffers(1, &d.id); glBindBuffer(d.target, d.id); glBufferData(d.target, d.size, NULL, GL_DYNAMIC_DRAW);
        glBindBuffer(d.target, 0);
        d.truth.assign(d.size, 0); d.ffOff = uint32_t(i) * 4096; d.ffCap = 64 << 10;
        bufs.push_back(d);
    }
    const GLuint firstIds[3] = { bufs[0].id, bufs[1].id, bufs[2].id };

    uint64_t ffBytes = 0;
    for (g_frame = 10; g_frame < 1200; ++g_frame)
    {
        for (size_t bi = 0; bi < bufs.size(); ++bi)
        {
            Dyn& d = bufs[bi];
            const uint32_t r = rnd() % 100;
            if (bi == 2 && r < 70) continue;                 // a buffer updated now and then
            if (r < 5) continue;                               // a frame without this buffer's update
            uint32_t n = 4096 + rnd() % d.ffCap;               // the frame's whole data, from its offset
            if (n > d.ffCap) n = d.ffCap;
            if (rnd() % 200 == 0 && d.ffOff + 2 * d.ffCap + (512u << 10) < d.size)
            {
                d.ffOff += d.ffCap; d.ffCap += 128 << 10;      // a resize: the range moves on, past the old one
                n = d.ffCap;
            }
            write(d, d.ffOff, n);
            ffBytes += n;
            if (rnd() % 4 == 0) write(d, d.ffOff + n / 2, 1 + rnd() % 2048);   // a second update in the same frame
            if (rnd() % 300 == 0) write(d, d.size - 70000 - rnd() % 4096, 65536); // a far one-off (a mesh at load)
            if (rnd() % 500 == 0) write(d, d.size - 10, 100);                    // clamped at the buffer's end
            if (rnd() % 700 == 0) write(d, d.size + 5, 16);                      // past the end: nothing lands
        }
        ++s_nxBufFrame;   // submit: the frame's draws
        for (Dyn& d : bufs)
        {
            if (!d.ring) continue;   // FFNx's buffers are drawn from only once updated (the update runs first)
            FakeBuf& b = g_gl[d.id];
            b.lastDraw = g_frame;
            for (const auto& w : d.written)
            {
                const bool ok = w.second <= b.bytes.size()
                    && 0 == std::memcmp(b.bytes.data() + w.first, d.truth.data() + w.first, w.second - w.first);
                EXPECT(ok, "frame %lld: GL buffer %u lacks written bytes in [%u, %u)", (long long)g_frame, d.id,
                       w.first, w.second);
            }
            if (d.ring)
            {
                int made = 0;
                for (int s = 0; s < 3; ++s) if (d.ring->m_id[s]) { ++made; EXPECT(d.ring->m_size[s] <= d.size, "slot too big"); }
                EXPECT(made <= 3, "more than 3 GL buffers");
                EXPECT(d.ring->m_shadowSize <= d.size, "shadow too big");
            }
        }
    }

    // every GL buffer of a ring is used, and at most 3 per buffer
    EXPECT(g_gl.size() <= 9, "%zu GL buffers alive", g_gl.size());
    // upload cost: within 3x the bytes the frames wrote (the spans the other slots lack ride along)
    EXPECT(g_bytesUploaded < 3 * ffBytes, "uploaded %llu for %llu written", (unsigned long long)g_bytesUploaded,
           (unsigned long long)ffBytes);

    for (Dyn& d : bufs)
    {
        EXPECT(d.ring != NULL, "no ring made");
        bool own = false;
        for (int s = 0; s < 3; ++s) own = own || (d.ring && d.ring->m_id[s] == firstIds[&d - &bufs[0]]);
        EXPECT(own, "the buffer's own GL buffer is not slot 0");
        glBindBuffer(d.target, 0);
        nxBufRingDestroy(d.ring);
        EXPECT(d.ring == NULL, "ring not cleared");
    }
    EXPECT(g_gl.empty(), "%zu GL buffers left after destroy", g_gl.size());
    EXPECT(g_allocs == 0, "%d allocations left", g_allocs);
    std::printf("%s: uploaded %llu bytes for %llu written\n", g_fail ? "FAILED" : "ok",
                (unsigned long long)g_bytesUploaded, (unsigned long long)ffBytes);
    return g_fail ? 1 : 0;
}
"""


def _extract():
    h = (BGFX / "renderer_gl.h").read_text()
    m = re.search(r"\n\tstruct NxBufRingGL\n\t\{.*?\n\t\};\n", h, flags=re.S)
    assert m, "renderer_gl.h: no struct NxBufRingGL (patches/bgfx/nx-0007)"
    struct = m.group(0)
    c = (BGFX / "renderer_gl.cpp").read_text()
    start = c.find("\tstatic uint32_t s_nxBufFrame;")
    assert start >= 0, "renderer_gl.cpp: no s_nxBufFrame (patches/bgfx/nx-0007)"
    d = c.find("\tvoid nxBufRingDestroy(NxBufRingGL*& _ring)\n\t{", start)
    assert d >= 0, "renderer_gl.cpp: no nxBufRingDestroy definition"
    end = c.find("\n\t}\n", d)
    assert end >= 0
    return struct, c[start:end + 4]


@pytest.mark.skipif(not (BGFX / "renderer_gl.cpp").exists(), reason="external/bgfx is not set up (tools/setup.sh)")
def test_bufring_ring_keeps_bytes_and_never_writes_a_busy_buffer(tmp_path):
    cxx = shutil.which("clang++") or shutil.which("c++") or shutil.which("g++")
    if not cxx:
        pytest.skip("no host C++ compiler")
    struct, code = _extract()
    src = tmp_path / "bufring.cpp"
    src.write_text(HARNESS.replace("@@STRUCT@@", struct).replace("@@CODE@@", code))
    exe = tmp_path / "bufring"
    r = subprocess.run([cxx, "-std=c++17", "-O1", "-g", "-Wall", "-Wno-unused-function", "-fsanitize=address,undefined",
                        str(src), "-o", str(exe)], capture_output=True, text=True)
    assert r.returncode == 0, r.stdout + r.stderr
    r = subprocess.run([str(exe)], capture_output=True, text=True, timeout=600)
    assert r.returncode == 0, r.stdout + r.stderr
    assert r.stdout.startswith("ok:"), r.stdout
