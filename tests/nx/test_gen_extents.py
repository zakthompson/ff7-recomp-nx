"""tools/gen_extents.py: the guest ranges each lifted function covers. A switch's jump table belongs to the functions that
jump through it (upstream 2.0.47, f3f203e, #140), so that a mod's patch in one of its entries switches those to the
interpreter, not the nearest function below the table.

On a made-up lift in the lifter's own form, and on the lift in the tree when there is one (skipped without it)."""
import os
import re
import sys

import pytest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import gen_extents  # noqa: E402

ROW = re.compile(r"\{ 0x([0-9A-F]{8})u, 0x([0-9A-F]{8})u, 0x([0-9A-F]{8})u \}")


def rows_of(path):
    with open(path, encoding="utf-8") as fh:
        return [tuple(int(x, 16) for x in m.groups()) for m in ROW.finditer(fh.read())]


def covering(rows, va, n=4):
    """As src/host/ff7_hext.cpp ff7_functions_covering, without its fallback (the nearest entry below)."""
    return sorted({f for f, lo, hi in rows if lo < va + n and hi > va})


def fn(va, *lines):
    return "\n".join([f"void sub_{va:08X}(void) {{", *lines, "}", ""])


def insn(va):
    return f"    g_eax = 1; /* 0x{va:08X}: mov eax, 1 */"


def switch(va, table, cases):
    return [f"    {{ uint32_t _jt = MEM32(edx * 4 + 0x{table:X}); /* 0x{va:08X}: jmp dword ptr [edx*4 + 0x{table:x}] */",
            "    switch (_jt) {", *[f"    case 0x{c:08X}u: goto L_{c:08X};" for c in cases],
            "    default: RECOMP_ITAIL(_jt); RECOMP_RETURN();", "    } }"]


def generate(tmp_path, *funcs):
    (tmp_path / "recomp_0000.c").write_text("\n".join(funcs))
    gen_extents.main(str(tmp_path))
    return rows_of(tmp_path / "recomp_extents.c")


def test_table_belongs_to_the_function_that_jumps_through_it(tmp_path):
    rows = generate(tmp_path,
                    fn(0x61E78C, insn(0x61E78C), *switch(0x61E7CB, 0x61EC5F, [0x61E7D2, 0x61E839]), insn(0x61E7D2),
                       insn(0x61E839)),
                    fn(0x61EC5B, insn(0x61EC5B)),       # a stray entry between the code and its table
                    fn(0x61ED60, insn(0x61ED60)))
    assert covering(rows, 0x61EC7F) == [0x61E78C]        # the table's entry 8
    assert covering(rows, 0x61ED5C) == [0x61E78C]        # its last bytes, up to the next instruction
    assert covering(rows, 0x61ED60) == [0x61ED60]


def test_table_shared_by_two_functions_is_in_both(tmp_path):
    rows = generate(tmp_path,
                    fn(0x401000, *switch(0x401000, 0x402000, [0x401010]), insn(0x401010)),
                    fn(0x401100, *switch(0x401100, 0x402000, [0x401110]), insn(0x401110)))
    assert covering(rows, 0x402000) == [0x401000, 0x401100]


def test_table_ends_at_the_next_table_and_holds_its_targets(tmp_path):
    five = [0x401010, 0x401020, 0x401030, 0x401040, 0x401050]
    rows = generate(tmp_path,
                    fn(0x401000, *switch(0x401000, 0x402000, [0x401010]), insn(0x401010)),
                    fn(0x401100, *switch(0x401100, 0x402010, five), insn(0x401110)),
                    fn(0x402018, insn(0x402018)))        # a stray "function" inside the second table
    assert covering(rows, 0x40200C) == [0x401000]
    assert covering(rows, 0x402010) == [0x401100]
    assert covering(rows, 0x402020) == [0x401100, 0x402018]   # entry 4 of 5: past the stray instruction


def test_table_is_never_longer_than_a_table_can_be(tmp_path):
    rows = generate(tmp_path,
                    fn(0x401000, *switch(0x401000, 0x402000, [0x401010]), insn(0x401010)),
                    fn(0x409000, insn(0x409000)))        # far behind it: 256 entries and a byte index table at most
    assert covering(rows, 0x402000 + 256 * 4 + 252) == [0x401000]
    assert covering(rows, 0x402000 + 256 * 4 + 256) == []


def test_the_lift_in_the_tree():
    path = os.path.join(ROOT, "generated", "recomp", "recomp_extents.c")
    if not os.path.isfile(path):
        pytest.skip("generated/recomp: no in-tree lift (bash tools/lift_local.sh <install>)")
    rows = rows_of(path)
    owners = covering(rows, 0x61EC7F)
    assert owners == [0x61E78C], "a lift from before upstream 2.0.47: \"$PY\" tools/gen_extents.py generated/recomp"
    assert [r[1] for r in rows] == sorted(r[1] for r in rows)   # ff7_functions_covering searches by start
