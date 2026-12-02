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


def test_flags_one_letter_template_type():
    # patch.h's patch_multiply_code<T>: `*(T *)(uintptr_t)offset` slipped through (two-letter minimum)
    assert len(scan("*(T *)(uintptr_t)offset = v;\n")) == 1
    assert len(scan("const T b = *(const T *)(uintptr_t)offset;\n")) == 1
    assert len(scan("T *p = (T*)(uintptr_t)va;\n")) == 1


def test_flags_typedef_pointer_type():
    # dsound.h Lock(): `*p1 = (LPVOID)(uintptr_t)c1[0]` turned a guest VA into a host pointer
    assert len(scan("*p1 = (LPVOID)(uintptr_t)c1[0];\n")) == 1
    assert len(scan("HWND h = (HWND)(uintptr_t)va;\n")) == 1


def test_flags_template_argument_type():
    assert len(scan("p = *(gptr<struct ff7_file> *)(uintptr_t)0xDE644Cu;\n")) == 1
    assert len(scan("q = (std::vector<char *> *)(uintptr_t)va;\n")) == 1


def test_typedef_and_template_false_positives():
    # integer typedefs and plain comparisons are not host-pointer casts
    assert scan("DWORD_PTR a = (DWORD_PTR)(uintptr_t)p;\nULONG_PTR b = (ULONG_PTR)(uintptr_t)p;\n") == []
    assert scan("bool c = (a < b) && (x > y); r = (a < b) * (uintptr_t)n;\n") == []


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


def test_flags_u32_of_pointer_expression():
    line = "g_esp = (uint32_t)((uintptr_t)g_stack_alloc + XWA_STACK_SIZE - 16);\n"
    assert len(scan(line)) == 1
    assert len(scan("x = (uint32_t)(reinterpret_cast<uintptr_t>(p) + 4);\n")) == 1


def test_u32_of_plain_value_not_flagged():
    assert scan("y = (uint32_t)(x + 1);\nz = (uint32_t)(a) + (uintptr_t)b;\n") == []
    assert scan("y = (uint32_t)(x + 1); q = (uintptr_t)p;\n") == []


def test_flags_u32_size_t_truncation():
    assert len(scan("a = (uint32_t)(size_t)p;\n")) == 1


def test_missing_path_exits_2(tmp_path):
    r = run(str(tmp_path / "nosuchdir"))
    assert r.returncode == 2 and "no such path" in r.stderr


def test_zero_files_exits_2(tmp_path):
    (tmp_path / "notes.txt").write_text("hi")
    assert run(str(tmp_path)).returncode == 2


def test_hex_literal_ptr_flagged():
    # a game address written as a host pointer: no compiler warning catches these (§3.3)
    for s in [
        "gamepad_status = (struct ff7_gamepad_status*)0x9ADE28;",
        "p = (uint8_t *)0xCC0D88;",
        "q = (const char*) 0x00DC0234;",
        "auto *m = (ff7::menu_object *)0x91EFC8;",
    ]:
        assert len(scan(s + "\n", "x.h")) == 1, s
    r = run_src("x = (uint32_t *)0x9ADE28;\n")
    assert r.returncode == 1 and "hex-literal-ptr" in r.stdout


def test_hex_literal_int_not_flagged():
    for s in [
        "uint32_t a = (uint32_t)0x9ADE28;",           # an address kept as a guest VA
        "p = (char *)0x1234;",                         # under 5 hex digits: not a game address
        "// p = (char *)0x9ADE28;",                    # comments are ignored
        "/* (uint8_t *)0xCC0D88 */ x = 1;",
        'const char *s = "(char *)0x9ADE28";',          # and strings
    ]:
        assert scan(s + "\n", "x.h") == [], s


def run_src(src):
    import tempfile
    with tempfile.NamedTemporaryFile("w", suffix=".h", delete=False) as f:
        f.write(src)
    try:
        return run(f.name)
    finally:
        os.unlink(f.name)


def test_hex_literal_multilevel_ptr_flagged():
    # ruling M2-R15: pointer-to-pointer casts of a game address too
    for s in [
        "p = (uint8_t **)0x9ADE28;",
        "q = (char**)0xDC0234;",
        "r = (struct ff7_obj * *) 0x91EFC8;",
        "t = (const char * const *)0x99DDA8;",
    ]:
        assert len(scan(s + "\n", "x.h")) == 1, s
    assert scan("x = (uint32_t)0x9ADE28 * 2;\n", "x.h") == []   # a product, not a pointer cast
