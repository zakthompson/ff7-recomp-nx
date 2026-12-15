"""tools/nx/compare_links.py: the go/no-go comparison of today's GCC link with the block + ld.lld link (spec 6.4.1).

Only the pure parts run here, on small text and byte fixtures: the llvm-objdump normaliser, the branch scan, the two
map formats, the .eh_frame walker and the instruction decoders the TLS check uses. The real comparison runs from the
command line on two linked ELFs (docs/release/link-comparison.md).
"""
import importlib.util
import os
import struct

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))


def _load(name):
    spec = importlib.util.spec_from_file_location(name, os.path.join(ROOT, "tools", "nx", name + ".py"))
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


cl = _load("compare_links")


# ---- llvm-objdump -d --no-show-raw-insn excerpts ----

# The same function from two links: every address differs, the code does not.
REF_EXIT = """
00000000000e8b00 <exit>:
   e8b00:      \tstp\tx29, x30, [sp, #-0x20]!
   e8b04:      \tmov\tx1, #0x0                // =0
   e8b08:      \tmov\tx29, sp
   e8b14:      \tbl\t0x1461040 <__call_exitprocs>
   e8b24:      \tcbz\tx0, 0xe8b2c <exit+0x2c>
   e8b28:      \tblr\tx0
   e8b2c:      \tmov\tw0, w19
   e8b30:      \tbl\t0x104a40 <__wrap__exit>
\t\t...
"""

NEW_EXIT = """
00000000013671c0 <exit>:
 13671c0:      \tstp\tx29, x30, [sp, #-0x20]!
 13671c4:      \tmov\tx1, #0x0                // =0
 13671c8:      \tmov\tx29, sp
 13671d4:      \tbl\t0x7ee4ad0 <__call_exitprocs>
 13671e4:      \tcbz\tx0, 0x13671ec <exit+0x2c>
 13671e8:      \tblr\tx0
 13671ec:      \tmov\tw0, w19
 13671f0:      \tbl\t0x2104a40 <__wrap__exit>
"""


def _one(text, ctx=None):
    funcs = cl.parse_objdump(text)
    assert len(funcs) == 1
    return cl.normalise(funcs[0].insns, ctx)


def test_parse_objdump_reads_functions_and_instructions():
    (f,) = cl.parse_objdump(REF_EXIT)
    assert (f.name, f.addr, len(f.insns)) == ("exit", 0xe8b00, 8)
    assert f.insns[3] == (0xe8b14, "bl", "0x1461040 <__call_exitprocs>")
    assert f.insns[1] == (0xe8b04, "mov", "x1, #0x0")   # the // comment is objdump's, not the code's


def test_disasm_normalises_addresses():
    ref, _ = _one(REF_EXIT)
    new, _ = _one(NEW_EXIT)
    assert ref == new
    assert "bl <__wrap__exit>" in ref and "cbz x0, <exit+0x2c>" in ref
    assert not [x for x in ref if "0x1461040" in x or "0xe8b2c" in x]


def test_disasm_catches_changed_call_target():
    a, _ = _one("0000000000000010 <f>:\n      10:      \tbl\t0x104a40 <__wrap_exit>\n")
    b, _ = _one("0000000000000010 <f>:\n      10:      \tbl\t0x104a40 <exit>\n")
    assert a != b


def test_disasm_keeps_immediates_that_are_not_addresses():
    a, _ = _one("0000000000000010 <f>:\n      10:      \tadd\tx0, x0, #0x30\n")
    b, _ = _one("0000000000000010 <f>:\n      10:      \tadd\tx0, x0, #0x38\n")
    assert a != b


class FakeCtx:
    """A link's view for the normaliser: labels by address, its GOT slots and its veneers."""

    def __init__(self, labels, got=None, veneers=None):
        self.labels, self.got, self.veneers = labels, got or {}, veneers or {}

    def label(self, addr):
        return self.labels.get(addr, hex(addr))

    def got_slot(self, addr):
        return self.got.get(addr)

    def branch_target(self, addr):
        return self.veneers.get(addr, (addr, None))


def test_disasm_resolves_adrp_pairs_by_symbol():
    ref = FakeCtx({0x94df358: "g_flag+0x8"})
    new = FakeCtx({0xc05c9c8: "g_flag+0x8"})
    a, _ = _one("0000000000000010 <f>:\n      10:      \tadrp\tx1, 0x94df000 <x+0x1>\n"
                "      14:      \tldr\tw0, [x1, #0x358]\n", ref)
    b, _ = _one("0000000000000010 <f>:\n      10:      \tadrp\tx1, 0xc05c000 <y>\n"
                "      14:      \tldr\tw0, [x1, #0x9c8]\n", new)
    assert a == b == ["adrp x1, <page>", "ldr w0, [x1, <g_flag+0x8>]"]


def test_disasm_got_load_equals_relaxed_adrp_add():
    """GNU ld loads &sym from the GOT; ld.lld relaxes the same relocation pair to adrp+add. x0 gets the same value."""
    ref = FakeCtx({0x5000: "__atexit"}, got={0x94df358: 0x5000})
    new = FakeCtx({0x7000: "__atexit"})
    a, an = _one("0000000000000010 <f>:\n      10:      \tadrp\tx0, 0x94df000 <x>\n"
                 "      14:      \tldr\tx0, [x0, #0x358]\n", ref)
    b, bn = _one("0000000000000010 <f>:\n      10:      \tadrp\tx0, 0x7000 <x>\n"
                 "      14:      \tadd\tx0, x0, #0x0\n", new)
    assert a == b == ["adrp x0, <page>", "addr x0, <__atexit>"]
    assert an == ["GOT load of __atexit"] and bn == []


def test_disasm_a_store_through_a_page_is_not_an_address():
    ctx = FakeCtx({0x9358: "g_x"}, got={0x9358: 0x5000})
    a, _ = _one("0000000000000010 <f>:\n      10:      \tadrp\tx1, 0x9000 <x>\n"
                "      14:      \tstr\tx0, [x1, #0x358]\n", ctx)
    assert a == ["adrp x1, <page>", "str x0, [x1, <g_x>]"]


def test_disasm_follows_veneers():
    ref = FakeCtx({0x1461040: "__call_exitprocs"}, veneers={0x7ee4ad0: (0x1461040, "____call_exitprocs_veneer")})
    a, notes = _one("0000000000000010 <f>:\n      10:      \tbl\t0x7ee4ad0 <____call_exitprocs_veneer>\n", ref)
    b, _ = _one("0000000000000010 <f>:\n      10:      \tbl\t0x1461040 <__call_exitprocs>\n",
                FakeCtx({0x1461040: "__call_exitprocs"}))
    assert a == b == ["bl <__call_exitprocs>"]
    assert notes == ["via ____call_exitprocs_veneer"]


def test_disasm_zero_high_add_is_a_nop():
    """add xN, xN, #0, lsl #12 changes nothing: ld.lld writes a nop for a zero TPREL_HI12 there."""
    a, notes = _one("0000000000000010 <f>:\n      10:      \tadd\tx0, x0, #0x0, lsl #12   // =0x0\n")
    b, _ = _one("0000000000000010 <f>:\n      10:      \tnop\n")
    c, _ = _one("0000000000000010 <f>:\n      10:      \tadd\tx0, x21, #0x0, lsl #12  // =0x0\n")
    assert a == b == ["nop"] and notes == ["add #0 as nop"]
    assert c == ["add x0, x21, #0x0, lsl #12"]


def test_scan_branches_finds_calls_and_their_function():
    text = ("0000000000000100 <__wrap_exit>:\n     100:      \tbl\t0x200 <exit>\n"
            "     104:      \tb\t0x300 <__exit_veneer>\n"
            "0000000000000400 <other>:\n     400:      \tbl\t0x200 <exit>\n     404:      \tblr\tx3\n"
            "     408:      \tb.ne\t0x200 <exit>\n")
    got = list(cl.scan_branches(text.splitlines(True)))
    assert got == [("__wrap_exit", 0x100, "bl", 0x200), ("__wrap_exit", 0x104, "b", 0x300),
                   ("other", 0x400, "bl", 0x200)]


# ---- the two map formats ----

GNU_MAP = """Archive member included to satisfy reference by file (symbol)

Discarded input sections

 .text          0x0000000000000000       0x10 /k/rt/dead.o

Linker script and memory map

                0x0000000000000000                PROVIDE (__start__ = 0x0)

.text           0x0000000000000000      0x5c8
 *(.text.unlikely .text.*_unlikely .text.unlikely.*)
 .text.unlikely._ZN1aD2Ev
                0x0000000000000000       0x78 /k/rt/a.o
                0x0000000000000000                a::~a()
 *fill*         0x0000000000000078        0x8
 .text.f        0x0000000000000080      0x100 /o/recomp_0001.o
 .text.stub     0x0000000000000180       0x48 linker stubs
 .rodata.str1.1
                0x00000000000001c8      0x400 /k/rt/a.o
                                        0x3f0 (size before relaxing)
 .rodata.str1.1
                0x00000000000005c8        0x0 /k/rt/b.o

.tdata          0x0000000000001000       0x18
 *(.tdata .tdata.* .gnu.linkonce.td.*)
 .tdata         0x0000000000001000       0x18 /k/lib/libnx.a(t.o)
"""

LLD_MAP = """             VMA              LMA     Size Align Out     In      Symbol
               0                0        0     1 PROVIDE_HIDDEN( __start__ = 0x0 )
               0                0      5c8    64 .text
               0                0       78     4         /b/runtime.o:(.text.unlikely._ZN1aD2Ev)
               0                0        0     1                 $x
              80               80      100     4         /o/recomp_0001.o:(.text.f)
             180              180       20     4         <internal>:(.text.thunk)
             1c8              1c8      400     1         <internal>:(.rodata.str1.1)
             5c8              5c8        4     1         . = ALIGN(8)
            1000             1000       18     8 .tdata
            1000             1000       18     8         /b/runtime.o:(.tdata)
"""


def test_parse_gnu_map():
    m = cl.parse_map(GNU_MAP)
    assert m.kind == "gnu"
    assert [(e.name, e.addr, e.size, e.file) for e in m.inputs[".text"]] == [
        (".text.unlikely._ZN1aD2Ev", 0, 0x78, "/k/rt/a.o"), (".text.f", 0x80, 0x100, "/o/recomp_0001.o"),
        (".text.stub", 0x180, 0x48, "linker stubs"), (".rodata.str1.1", 0x1c8, 0x400, "/k/rt/a.o"),
        (".rodata.str1.1", 0x5c8, 0, "/k/rt/b.o")]
    assert m.outputs[".text"] == (0, 0x5c8) and m.outputs[".tdata"] == (0x1000, 0x18)
    assert [e.file for e in m.inputs[".tdata"]] == ["/k/lib/libnx.a(t.o)"]
    assert ".text" in m.outputs and "dead.o" not in repr(m.inputs)   # the discarded list is not the layout


def test_parse_lld_map():
    m = cl.parse_map(LLD_MAP)
    assert m.kind == "lld"
    assert [(e.name, e.addr, e.size, e.file) for e in m.inputs[".text"]] == [
        (".text.unlikely._ZN1aD2Ev", 0, 0x78, "/b/runtime.o"), (".text.f", 0x80, 0x100, "/o/recomp_0001.o"),
        (".text.thunk", 0x180, 0x20, "<internal>"), (".rodata.str1.1", 0x1c8, 0x400, "<internal>")]
    assert m.outputs[".text"] == (0, 0x5c8) and m.outputs[".tdata"] == (0x1000, 0x18)


def test_linker_made_inputs():
    assert cl.linker_made(cl.MapEntry(".text.stub", 0, 8, "linker stubs"))
    assert cl.linker_made(cl.MapEntry(".text.thunk", 0, 8, "<internal>"))
    assert not cl.linker_made(cl.MapEntry(".text.f", 0, 8, "/o/recomp_0001.o"))
    assert cl.is_pool(".rodata.str1.1") and cl.is_pool(".rodata.x.str4.8") and cl.is_pool(".rodata.cst16")
    assert not cl.is_pool(".rodata.strtab") and not cl.is_pool(".rodata")


def test_pool_items_split_strings_and_constants():
    assert cl.pool_items(b"ab\0\0cd\0", ".rodata.str1.1") == {b"ab", b"", b"cd"}
    assert cl.pool_items(b"a\0\0\0" + b"\0" * 8, ".rodata.x.str4.4") == {b"a\0\0\0", b""}
    assert cl.pool_items(bytes(range(16)), ".rodata.cst8") == {bytes(range(8)), bytes(range(8, 16))}


# ---- .eh_frame ----

def _cie(aug=b"zR\0", fde_enc=0x1b):
    body = struct.pack("<I", 0) + b"\x01" + aug + b"\x04\x78\x1e" + b"\x01" + bytes([fde_enc]) + b"\x0c\x1f\x00"
    body += b"\0" * (-(len(body) + 4) % 4)
    return struct.pack("<I", len(body)) + body


def _fde(at, cie_at, pc, size, insns=b"\x44\x0e\x10", pad=0):
    body = struct.pack("<I", at + 4 - cie_at)
    body += struct.pack("<iI", pc - (at + 8), size) + b"\x00" + insns
    body += b"\0" * (-(len(body) + 4) % 4 + pad)
    return struct.pack("<I", len(body)) + body


def test_eh_frame_walk():
    cie = _cie()
    fde1 = _fde(len(cie), 0, 0x1000, 0x40)
    fde2 = _fde(len(cie) + len(fde1), 0, 0x2000, 0x10, pad=4)
    data = cie + fde1 + fde2 + b"\0\0\0\0"
    eh = cl.walk_eh_frame(data, 0)
    assert len(eh.cies) == 1 and eh.terminators == [len(data) - 4]
    assert [(f.pc, f.range) for f in eh.fdes] == [(0x1000, 0x40), (0x2000, 0x10)]
    assert eh.fdes[0].insns == eh.fdes[1].insns == b"\x44\x0e\x10"   # trailing DW_CFA_nop padding stripped
    assert eh.fdes[1].length == eh.fdes[0].length + 4


# ---- instruction decoding (TLS offsets as the code encodes them) ----

def test_decode_tls_immediates():
    assert cl.decode(0x91400000 | (0 << 10) | (0 << 5) | 0) == ("add", 0)            # add x0, x0, #0, lsl #12
    assert cl.decode(0x91000000 | (0x30 << 10) | (0 << 5) | 0) == ("add", 0x30)      # add x0, x0, #0x30
    assert cl.decode(0xd503201f) == ("nop", 0)
    assert cl.decode(0xd2a00004) == ("movz", 0)                                     # movz x4, #0, lsl #16
    assert cl.decode(0xf2802e04) == ("movk", 0x170)                                 # movk x4, #0x170
    assert cl.decode(0xf9400000 | (0x6b << 10)) == ("ldst", 0x6b * 8)               # ldr x0, [x0, #0x358]
    assert cl.decode(0x94000000)[0] == "other"


def test_disasm_nop_adr_equals_adrp_add():
    """ld.lld relaxes `adrp x3, sym; add x3, x3, :lo12:sym` to `nop; adr x3, sym` when sym is in reach."""
    ref = FakeCtx({0x5100: "join_left"})
    new = FakeCtx({0x9100: "join_left"})
    a, _ = _one("0000000000000010 <f>:\n      10:      \tadrp\tx3, 0x5000 <x>\n"
                "      14:      \tadd\tx3, x3, #0x100\n", ref)
    b, notes = _one("0000000000000010 <f>:\n      10:      \tnop\n      14:      \tadr\tx3, 0x9100 <join_left>\n", new)
    assert a == b == ["adrp x3, <page>", "addr x3, <join_left>"]
    assert notes == ["adrp+add as nop+adr"]


# ---- fix round 1: padding bounded gap by gap, the loader's tags, the script's boundary symbols ----

def test_padding_gap_below_the_next_alignment_passes():
    es = [cl.MapEntry(".text.a", 0x0, 0x14, "a.o", 4), cl.MapEntry(".text.b", 0x40, 0x10, "a.o", 64)]
    pad, bad = cl.padding(es, 0x0, 0x50, 64)
    assert (pad, bad) == (0x2c, [])


def test_padding_gap_at_least_the_next_alignment_fails():
    """A gap the next input's alignment cannot explain is unaccounted bytes, not padding."""
    lld = [cl.MapEntry(".text.a", 0x0, 0x10, "a.o", 4), cl.MapEntry(".text.b", 0x40, 0x10, "a.o", 16)]
    _, bad = cl.padding(lld, 0x0, 0x50, 64)
    assert bad and "0x30" in bad[0]
    gnu = [cl.MapEntry(".text.a", 0x0, 0x10, "a.o"), cl.MapEntry(".text.b", 0x48, 0x10, "a.o")]   # no Align column
    _, bad = cl.padding(gnu, 0x0, 0x58, 64)
    assert bad                                       # 0x38 >= 8, the alignment 0x48 can have
    _, bad = cl.padding(lld[:1], 0x0, 0x30, 16)       # a tail past the script's ALIGN(8) and the section's alignment
    assert bad


def test_loader_tags_must_be_exactly_the_four():
    assert cl.loader_read_problem({7, 8, 35, 36}) is None
    assert cl.loader_read_problem(set())                         # nothing found proves nothing
    assert cl.loader_read_problem({7, 8, 35})
    assert cl.loader_read_problem({7, 8, 35, 36, 24})


SECS = [(".got", 0x1000, 0x100), (".got.plt", 0x1100, 0x0), (".data", 0x2000, 0x80), (".bss", 0x2080, 0x40)]
SECS_REF = [(".got", 0x5000, 0x108), (".got.plt", 0x5108, 0x18), (".data", 0x6000, 0x80), (".bss", 0x6080, 0x40)]


def test_boundary_symbols_compare_by_the_boundary_they_mark():
    same = cl.same_place
    f = cl.boundary_facts
    assert same(f(0x2080 + 0x40, SECS), f(0x6080 + 0x40, SECS_REF))            # end of .bss
    assert same(f(0x2000, SECS), f(0x6000, SECS_REF))                          # start of .data
    # __got_end__: the end of .got.plt in both (empty in one link, GNU's three header words in the other)
    assert same(f(0x1100, SECS), f(0x5120, SECS_REF))


def test_a_moved_boundary_symbol_fails():
    f = cl.boundary_facts
    assert not cl.same_place(f(0x2080 + 0x38, SECS), f(0x6080 + 0x40, SECS_REF))   # 8 bytes short of .bss's end
    assert not cl.same_place(f(0x2080, SECS), f(0x6000, SECS_REF))                  # .bss's start for .data's
