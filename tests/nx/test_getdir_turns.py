"""The facing a field script reads on the ice floes (upstream 2.0.68, #154): ff7_opcode_GETDIR_set_bank_value, cut out of
external/FFNx. The script compares it with exactly 0, 64 and 128: there, and in games_1, the nearest quarter turn is stored."""
import os
import re
import shutil
import subprocess

import pytest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
FFNX = os.path.join(ROOT, "external", "FFNx", "src")

HEAD = r"""
#include <cstdio>
#include <cstring>
#include <initializer_list>
static const char *g_field;
static const char *get_current_field_name() { return g_field; }
static int g_bank, g_address, g_value;
struct { char (*set_bank_value)(short, short, short); } ff7_externals = { [](short b, short a, short v) -> char { g_bank = b; g_address = a; g_value = v; return 9; } };
"""
TAIL = r"""
int main() {
    int bad = 0;
    for (const char *f : {"hyou5_2", "games_1", "hyou5_1", "hyou5_2x", "md1stin", (const char *)nullptr}) {
        g_field = f;
        const bool turns = f && (!strcmp(f, "hyou5_2") || !strcmp(f, "games_1"));
        for (int d = 0; d < 256; d++) {
            const int want = !turns ? d : d < 32 || d >= 224 ? 0 : d < 96 ? 64 : d < 160 ? 128 : 192;
            const char r = ff7_opcode_GETDIR_set_bank_value(2, 3, (short)d);
            // the game pushes a whole register whose high bytes are another value's: what is stored is the low byte
            ff7_opcode_GETDIR_set_bank_value(2, 3, (short)(0x7F00 | d));
            const int high = g_value & 0xFF;
            ff7_opcode_GETDIR_set_bank_value(2, 3, (short)d);
            if ((g_value & 0xFF) != want || high != want || r != 9 || g_bank != 2 || g_address != 3) {
                if (bad++ < 5) printf("FAIL %s, facing %d: %d and %d, not %d\n", f ? f : "(none)", d, g_value, high, want);
            }
        }
    }
    if (!bad) printf("ok\n");
    return bad != 0;
}
"""


def text(name):
    return open(os.path.join(FFNX, name), encoding="latin-1").read().replace("\r\n", "\n")


def test_quarter_turns(tmp_path):
    if not os.path.isdir(FFNX):
        pytest.skip("external/FFNx is not set up")
    cc = os.environ.get("CXX") or shutil.which("clang++")
    if not cc:
        pytest.skip("no clang++")
    m = re.search(r"^    char ff7_opcode_GETDIR_set_bank_value\(.*?^    }\n", text("ff7/field/opcode.cpp"), re.S | re.M)
    assert m, "ff7_opcode_GETDIR_set_bank_value is not in ff7/field/opcode.cpp"
    assert text("ff7/field/field.cpp").count("replace_call_function(common_externals.execute_opcode_table[GETDIR] + 0x60, ff7_opcode_GETDIR_set_bank_value);") == 1
    src, exe = tmp_path / "t.cpp", tmp_path / "t"
    src.write_text(HEAD + m.group(0) + TAIL)
    subprocess.run([cc, "-std=c++20", "-O1", "-g", "-w", str(src), "-o", str(exe)], check=True)
    r = subprocess.run([str(exe)], capture_output=True, text=True)
    assert r.returncode == 0, r.stdout + r.stderr
