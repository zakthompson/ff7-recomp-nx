import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
LINT = os.path.join(ROOT, "tools", "lint_guest_casts.py")
sys.path.insert(0, os.path.join(ROOT, "tools"))
import lint_guest_casts as L  # noqa: E402


def scan(src, name="x.c", rules=()):
    return L.scan_text(name, src, rules)


def test_flags_pointer_from_u32():
    assert len(scan("void f(){ p = (char *)(uintptr_t)va; }\n")) == 1


def test_flags_u32_from_pointer():
    assert len(scan("#define RETP(x) ((uint32_t)(uintptr_t)(x))\n")) == 1
    assert len(scan("r = (uint32_t)(uintptr_t)ptr;\n")) == 1


def test_flags_other_forms():
    for s in [
        "(void *)(uintptr_t)a;", "*(uint32_t *)(uintptr_t)(g_esp + 4u);",
        "(const char *)(uintptr_t)(base + d->Name)", "*(volatile uint16_t *)(uintptr_t)a",
        "(struct foo **)(uintptr_t)a", "((uint8_t *)(uintptr_t)(obj) + 8)",
        "reinterpret_cast<uint32_t *>(static_cast<uintptr_t>(x))",
        "reinterpret_cast<const uint8_t *>((uintptr_t)x)",
        "uint32_t a = (uint32_t)reinterpret_cast<uintptr_t>(p);",
        "uint32_t a = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(p));",
    ]:
        assert len(scan(s + "\n")) == 1, s


def test_allows_g2h():
    assert scan("p = G2HT(char, va);\nu = H2G(p);\n") == []


def test_not_casts():
    assert scan("a &= ~(uintptr_t)(pg - 1);\nuintptr_t a = (uintptr_t)p;\nx = (a * b)(c);\n") == []


def test_host_only_marker():
    assert scan("t = (uint32_t)(uintptr_t)pthread_self() /* host-only */;\n") == []


def test_comments_and_strings_ignored_but_lines_kept():
    src = '/* (char *)(uintptr_t)a\n   still comment */\nconst char *s = "(char *)(uintptr_t)a";\n// (char *)(uintptr_t)a\nq = (char *)(uintptr_t)v;\n'
    assert [ln for ln, _ in scan(src)] == [5]


def test_exempt_guest_mem_files_by_name():
    for n in ("guest_mem.h", "guest_mem.c", "guest_mem_posix.c"):
        assert scan("p = (char *)(uintptr_t)va;\n", name="a/b/" + n) == []
    assert len(scan("p = (char *)(uintptr_t)va;\n", name="guest_mem_selftest.c")) == 1


def test_allowlist(tmp_path):
    allow = tmp_path / "allow.txt"
    allow.write_text("# c\nsrc/a.c:pthread_self  # thread id\n")
    rules = L.load_allow(str(allow))
    line = "t = (uint32_t)(uintptr_t)pthread_self();\n"
    assert scan(line, "src/a.c", rules) == []
    assert len(scan(line, "src/b.c", rules)) == 1           # other file
    assert len(scan("t = (uint32_t)(uintptr_t)other;\n", "src/a.c", rules)) == 1  # other pattern


def run(*args):
    return subprocess.run([sys.executable, LINT, *args], capture_output=True, text=True)


def test_exit_codes(tmp_path):
    clean = tmp_path / "clean.c"; clean.write_text("p = G2HT(char, va);\n")
    dirty = tmp_path / "dirty.c"; dirty.write_text("\np = (char *)(uintptr_t)va;\n")
    assert run(str(clean)).returncode == 0
    r = run(str(dirty))
    assert r.returncode == 1
    assert f"{dirty}:2: raw guest cast: p = (char *)(uintptr_t)va;" in r.stdout
