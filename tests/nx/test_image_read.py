"""patches/ffnx/nx-0038: a mod's DDS file (FFNx's loadImageContainer, src/image/image.cpp) is read into host memory, not the game's.

The function's own text, compiled against stand-ins for bimg, malloc and the file: the buffer is freed once on every way out, a file
that is empty, short or has no memory is said and not parsed, and the game's allocator is never asked.
"""
import os
import re
import shutil
import subprocess

import pytest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SRC = os.path.join(ROOT, "external", "FFNx", "src", "image", "image.cpp")

HEAD = r"""
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
namespace bx { struct AllocatorI {}; }
namespace bimg {
struct ImageContainer { int parsed; };
struct TextureFormat { enum Enum { Count }; };
static int g_parsed; static size_t g_parsed_size;
static ImageContainer g_img;
static ImageContainer *imageParse(bx::AllocatorI *, const void *p, uint32_t n, TextureFormat::Enum) {
    g_parsed++; g_parsed_size = n;
    for (uint32_t i = 0; i < n; i++) g_img.parsed += ((const char *)p)[i];   // every byte is set (the address sanitizer looks)
    return n > 4 && !memcmp(p, "DDS ", 4) ? &g_img : nullptr;
}
}
struct Renderer { static bool doesItFitInMemory(size_t) { return true; } };
static int g_errors, g_live, g_no_memory, g_short, g_no_size;
static void ffnx_error(const char *f, ...) { va_list a; va_start(a, f); vfprintf(stdout, f, a); va_end(a); g_errors++; }
static void *t_malloc(size_t n) { if (g_no_memory) return nullptr; g_live++; return malloc(n); }
static void t_free(void *p) { if (p) g_live--; free(p); }
static size_t t_fread(void *p, size_t n, size_t c, FILE *f) { return g_short ? fread(p, n / 2, c, f), 0 : fread(p, n, c, f); }
static long t_ftell(FILE *f) { return g_no_size ? -1L : ftell(f); }
#define malloc t_malloc
#define free t_free
#define fread t_fread
#define ftell t_ftell
"""
TAIL = r"""
#undef malloc
#undef free
static int g_fails;
static void run(const char *what, const char *file, bool image, int errors, bool parsed) {
    bx::AllocatorI a;
    g_errors = 0; bimg::g_parsed = 0;
    const bool got = loadImageContainer(&a, file, bimg::TextureFormat::Count) != nullptr;
    if (got != image || g_errors != errors || (bimg::g_parsed != 0) != parsed || g_live) {
        printf("FAIL %s: image %d, errors %d, parsed %d, buffers left %d\n", what, got, g_errors, bimg::g_parsed, g_live);
        g_fails++;
    }
}
int main(int, char **v) {
    char good[1024], bad[1024], empty[1024], none[1024];
    snprintf(good, sizeof good, "%s/good.dds", v[1]); snprintf(bad, sizeof bad, "%s/bad.dds", v[1]);
    snprintf(empty, sizeof empty, "%s/empty.dds", v[1]); snprintf(none, sizeof none, "%s/none.dds", v[1]);
    run("a DDS file", good, true, 0, true);
    if (bimg::g_parsed_size != 100001) { printf("FAIL: %zu bytes parsed\n", bimg::g_parsed_size); g_fails++; }
    run("an unknown format", bad, false, 0, true);
    run("no file", none, false, 0, false);
    run("an empty file", empty, false, 1, false);
    g_short = 1; run("a short read", good, false, 1, false); g_short = 0;
    g_no_size = 1; run("no size", good, false, 1, false); g_no_size = 0;
    g_no_memory = 1; run("no memory", good, false, 1, false); g_no_memory = 0;
    printf("%s\n", g_fails ? "FAILED" : "ok");
    return g_fails != 0;
}
"""


def function_text():
    if not os.path.isfile(SRC):
        pytest.skip("external/FFNx is not set up")
    text = open(SRC, encoding="utf-8").read()
    m = re.search(r"^bimg::ImageContainer \*loadImageContainer\(.*?^}\n", text, re.S | re.M)
    assert m, "loadImageContainer not found"
    return m.group(0)


def test_every_way_out(tmp_path):
    cc = os.environ.get("CXX") or shutil.which("clang++")
    if not cc:
        pytest.skip("no clang++")
    text = function_text()
    assert "driver_malloc(" not in text and "guest_" not in text
    (tmp_path / "good.dds").write_bytes(b"DDS " + b"x" * 99996)
    (tmp_path / "bad.dds").write_bytes(b"nothing known")
    (tmp_path / "empty.dds").write_bytes(b"")
    src, exe = tmp_path / "t.cpp", tmp_path / "t"
    src.write_text(HEAD + text + TAIL)
    subprocess.run([cc, "-std=c++17", "-O1", "-g", "-Wall", "-Werror", "-fsanitize=address,undefined", str(src), "-o", str(exe)], check=True)
    r = subprocess.run([str(exe), str(tmp_path)], capture_output=True, text=True)
    assert r.returncode == 0, r.stdout + r.stderr
