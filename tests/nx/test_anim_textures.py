"""patches/ffnx/nx-0041: with enable_animated_textures on, the picture a palette had before it began to change is freed.

FFNx's own functions (gl_replace_texture, load_normal_texture, load_animated_texture, common_unload_texture), cut out of the sources and
compiled against a renderer that only counts: random texture sets of a pack are loaded, their palettes written and loaded again, and
unloaded. Every texture made is freed by the set's unload; none is freed while a slot, or the set's lists, still name it.
"""
import os
import re
import shutil
import subprocess

import pytest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
FFNX = os.path.join(ROOT, "external", "FFNx", "src")

HEAD = r"""
#include <algorithm>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <vector>
#define _snprintf snprintf
#define VOBJ(t, a, b)
#define VPTR(a) a
#define VPTRCAST(t, a) ((t *)a)
#define VREF(a, m) (a->m)
#define VRASS(a, m, v) (a->m = v)
struct gl_texture_set {
    uint32_t textures, default_texture_id = 0, is_animated = 0;
    std::map<std::string, uint32_t> animated_textures;
    std::map<uint16_t, uint32_t> additional_textures;
};
struct texture_set { uint32_t *texturehandle; struct { gl_texture_set *gl_set; bool external; } ogl; };
typedef texture_set ff8_texture_set;
static char basedir[260] = "g";
static std::vector<std::string> mod_ext = { "dds", "png" };
static std::map<int, std::string> additional_textures;
static std::string mod_path = "mods";
static bool ff8 = false, trace_all = false, show_missing_textures = false, enable_lighting = false;
struct { int texture_count, external_textures; } stats;
struct { texture_set *texture_set; } current_state, scene_stack[1];
static uint32_t scene_stack_pointer = 0;
enum RendererTextureSlot { TEX_NML = 1, COUNT = 3 };
enum { FF7_LITE_MAP_NORMAL, FF7_LITE_MAP_PBR };
static void ffnx_trace(const char *, ...) {}
static void ffnx_info(const char *, ...) {}
static void ffnx_glitch(const char *, ...) {}
static void ffnx_ss_texture_set_destroyed(uint32_t) {}
static uint32_t ffnx_guest_va(void *) { return 0; }
static void external_free(void *) {}
static void gl_check_deferred(texture_set *) {}
static void ff8_unload_texture(ff8_texture_set *) {}
static bool fileExists(const char *) { return false; }
static uint64_t XXH3_64bits(const void *p, size_t) { return *(const uint32_t *)p; }

static std::set<uint32_t> g_alive;
static uint32_t g_next = 1;
struct Renderer {
    void deleteTexture(uint32_t t) { g_alive.erase(t); }
    bool ff7rLiteSkipsMap(int, const char *) { return false; }
} newRenderer;
static std::set<std::string> g_files;
static uint32_t ff7r_mod_texture(char *name, uint32_t *, uint32_t *, bool, bool) {
    if (!g_files.count(name)) return 0;
    g_alive.insert(g_next);
    return g_next++;
}
"""
TAIL = r"""
static uint32_t rnd(uint32_t n) { static uint64_t s = 1; s = s * 6364136223846793005ull + 1442695040888963407ull; return (uint32_t)((s >> 33) % n); }
static void fail(const char *what, int t, int step) { printf("FAIL %s (set %d, step %d)\n", what, t, step); exit(1); }
static void look(texture_set *s, int t, int step) {
    gl_texture_set *g = s->ogl.gl_set;
    for (uint32_t i = 0; i < g->textures; i++) if (s->texturehandle[i] && !g_alive.count(s->texturehandle[i])) fail("a slot names a freed texture", t, step);
    for (auto &it : g->animated_textures) if (it.second && !g_alive.count(it.second)) fail("a picture waiting for its turn was freed", t, step);
    if (g->default_texture_id && !g_alive.count(g->default_texture_id)) fail("the stand-in was freed", t, step);
}
int main() {
    int replaced = 0, standins = 0, own = 0, mixed = 0;
    for (int t = 0; t < 3000; t++) {
        const int palettes = 1 + rnd(5);
        std::vector<uint32_t> data(palettes, 0);
        g_files.clear();
        char f[300];
        if (t % 5) { snprintf(f, sizeof f, "g/mods/x_00.dds"); g_files.insert(f); }   // one set in five: a pack without palette 0
        for (int p = 1; p < palettes; p++) if (rnd(2)) { snprintf(f, sizeof f, "g/mods/x_%02i.%s", p, rnd(2) ? "dds" : "png"); g_files.insert(f); }
        for (int p = 0; p < palettes; p++) for (int k = 0; k < 4; k++) if (rnd(3) == 0) { snprintf(f, sizeof f, "g/mods/x_%02i_%x.dds", p, k); g_files.insert(f); }
        texture_set s = {};
        s.ogl.gl_set = new gl_texture_set();
        s.ogl.gl_set->textures = 2 * palettes;
        s.texturehandle = (uint32_t *)calloc(2 * palettes, 4);
        uint32_t *slots = s.texturehandle;
        for (int step = 0; step < 40; step++) {
            const int p = rnd(palettes);
            if (rnd(3) == 0 && slots[p]) {   // the game writes the palette (common_write_palette)
                data[p] = rnd(4);
                s.ogl.gl_set->is_animated = t % 4 != 0;
            }
            if (slots[p] && !s.ogl.gl_set->is_animated) continue;   // ff7r_common_load_texture
            uint32_t w, h;
            const uint32_t was = slots[p];
            uint32_t made = s.ogl.gl_set->is_animated ? load_animated_texture(&data[p], 4, "x", p, &w, &h, s.ogl.gl_set, mod_path)
                                                                          : load_normal_texture(&data[p], 4, "x", p, &w, &h, s.ogl.gl_set, mod_path);
            if (made) {   // load_external_texture
                replaced += was && was != made;
                standins += made == s.ogl.gl_set->default_texture_id;
                gl_replace_texture(&s, p, made);
                s.ogl.external = true;
            } else {      // the pack has none for it: the game's own picture (gl_upload_texture), made anew each time
                own++;
                mixed += s.ogl.external;
                g_alive.insert(made = g_next++);
                gl_replace_texture(&s, p, made);
            }
            look(&s, t, step);
        }
        common_unload_texture(&s);
        free(slots);
        if (!g_alive.empty()) fail("a texture nobody knows is left", t, (int)g_alive.size());
    }
    if (replaced < 1000 || standins < 1000 || own < 1000 || mixed < 1000) fail("the cases did not come up", own, mixed);
    printf("ok\n");
}
"""


def cut(name, head):
    text = open(os.path.join(FFNX, name), encoding="latin-1").read().replace("\r\n", "\n")
    m = re.search(r"^" + head + r".*?^}\n", text, re.S | re.M)
    assert m, head
    return m.group(0)


def test_nothing_is_left(tmp_path):
    if not os.path.isdir(FFNX):
        pytest.skip("external/FFNx is not set up")
    cc = os.environ.get("CXX") or shutil.which("clang++")
    if not cc:
        pytest.skip("no clang++")
    parts = [cut("gl/texture.cpp", r"static bool ff7r_known_elsewhere\("), cut("gl/texture.cpp", r"void gl_replace_texture\("),
             cut("saveload.cpp", r"uint32_t load_normal_texture\("), cut("saveload.cpp", r"uint32_t load_animated_texture\("),
             cut("common.cpp", r"void common_unload_texture\(")]
    src, exe = tmp_path / "t.cpp", tmp_path / "t"
    src.write_text(HEAD + "\n".join(parts) + TAIL)
    subprocess.run([cc, "-std=c++20", "-O1", "-g", "-w", "-fsanitize=address,undefined", str(src), "-o", str(exe)], check=True)
    r = subprocess.run([str(exe)], capture_output=True, text=True, env=dict(os.environ, ASAN_OPTIONS="detect_leaks=0"))
    assert r.returncode == 0, r.stdout + r.stderr
