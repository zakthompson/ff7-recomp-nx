"""tools/nx/make_runtime_block.py: the kit's runtime block (the `ld -r` of everything the game NRO links but the game),
its final link arguments, its linker script and module name object; and tools/nx/guest_undefs.py.

The argv transforms run on a recorded fixture, data/collect2_line.txt: the collect2 line `aarch64-none-elf-g++ -###`
printed for build/nx-kit's ff7-recomp-nx.elf link (v2.0.10-306-ga09cea9), with the machine's paths replaced by <dkp>
(devkitPro), <build> (build/nx-kit), <root> (the repo) and <tmp>. data/libounce_switch.ld is libounce's switch.ld;
data/nx_module_name.hex is the .nx-module-name section devkitPro ld's --nx-module-name wrote into a reference ELF
named ff7-recomp-nx.elf.
"""
import importlib.util
import os
import stat
import subprocess
import sys

import pytest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
DATA = os.path.join(os.path.dirname(os.path.abspath(__file__)), "data")


def _load(name):
    spec = importlib.util.spec_from_file_location(name, os.path.join(ROOT, "tools", "nx", name + ".py"))
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


mrb = _load("make_runtime_block")
gu = _load("guest_undefs")
from ff7nx.elf import read_elf  # noqa: E402  (make_runtime_block put <root>/builder on sys.path)

DKP = "/opt/devkitpro"
GROOT = "/home/dev/ff7-recomp-nx"
LD = DKP + "/devkitA64/bin/aarch64-none-elf-ld"
WRAPS = ["exit", "_exit", "abort", "threadCreate", "threadClose", "pthread_create"]
REQUIRES = ["main", "ff7l_text_input_root", "ff7_dsound_suspend", "ff7r_ffnx_audio_suspend", "ff7_current_mode"]
UNDEFS = ["_start", "memset", "memmove", "g_eax", "recomp_lookup", "ff7_run_callsite"]


def fixture_text():
    with open(os.path.join(DATA, "collect2_line.txt"), encoding="utf-8") as f:
        text = f.read()
    for k, v in (("<dkp>", DKP), ("<build>", GROOT + "/build/nx-kit"), ("<root>", GROOT), ("<tmp>", "/tmp")):
        text = text.replace(k, v)
    return text


@pytest.fixture
def ld_argv():
    return [LD] + mrb.collect2_argv(fixture_text())


@pytest.fixture
def rel(ld_argv):
    return mrb.relocatable_argv(ld_argv, UNDEFS, "/out/runtime.o", "/out/runtime.map")


def _inputs(argv):
    """The input files and libraries, in order (an option's separate value is skipped)."""
    out, skip = [], False
    for a in argv[1:]:
        if skip:
            skip = False
        elif a in ("-o", "-u", "-T", "-z", "-plugin"):
            skip = True
        elif a.startswith("-l") or not a.startswith("-"):
            out.append(a)
    return out


# ---- the -r step ----

def test_collect2_argv_reads_the_driver_line(ld_argv):
    assert ld_argv[1] == "-plugin"
    assert ld_argv[-1].endswith("/pic/crtn.o")
    assert "--wrap=exit" in ld_argv and "-Map=" + GROOT + "/build/nx-kit/ff7-recomp-nx.map" in ld_argv


def test_relocatable_keeps_wraps_and_requires(ld_argv, rel):
    assert rel[0] == LD
    assert "-r" in rel and "--unique=*" in rel and "--allow-multiple-definition" in rel
    assert [a for a in rel if a.startswith("--wrap=")] == ["--wrap=" + w for w in WRAPS]
    assert [a for a in rel if a.startswith("--require-defined=")] == ["--require-defined=" + r for r in REQUIRES]
    assert [a for a in rel if a.startswith(("--wrap=", "--require-defined="))] == \
        [a for a in ld_argv if a.startswith(("--wrap=", "--require-defined="))]


def test_relocatable_drops_final_only(rel):
    for a in ("-pie", "--gc-sections", "-T", "-z", "--nx-module-name", "--no-dynamic-linker", "-plugin"):
        assert a not in rel, a
    for p in ("--build-id", "--spare-dynamic-tags", "-plugin-opt"):
        assert not [a for a in rel if a.startswith(p)], p


def test_relocatable_output_map_and_debug(rel):
    assert rel[rel.index("-o") + 1] == "/out/runtime.o"
    assert [a for a in rel if a.startswith("-Map=")] == ["-Map=/out/runtime.map"]
    assert "--strip-debug" in rel   # the kit has always shipped its runtime without debug info


def test_relocatable_adds_one_u_per_undef(rel):
    us = [rel[i + 1] for i, a in enumerate(rel) if a == "-u"]
    assert us == UNDEFS
    first_input = rel.index(_inputs(rel)[0])
    assert max(i for i, a in enumerate(rel) if a == "-u") < first_input


def test_relocatable_keeps_input_order(ld_argv, rel):
    assert _inputs(rel) == _inputs(ld_argv)
    ins = _inputs(rel)
    assert ins[0].endswith("/pic/crti.o") and ins[1].endswith("/pic/crtbegin.o")
    assert ins[-2].endswith("/pic/crtend.o") and ins[-1].endswith("/pic/crtn.o")
    assert ins.index("-lpthread") < ins.index("CMakeFiles/nx_game_main.dir/nx_main.o") < ins.index("libff7_core.a")
    assert ins.index("-lvulkan") < ins.index("-lstdc++") < ins.index("-lc")
    # the groups stay where they were
    assert [a for a in rel if a in ("--start-group", "--end-group")] == ["--start-group", "--end-group"] * 2


def test_relocatable_refuses_an_unknown_option(ld_argv):
    with pytest.raises(mrb.KitError, match="--frobnicate"):
        mrb.relocatable_argv(ld_argv[:5] + ["--frobnicate"] + ld_argv[5:], UNDEFS, "/o.o", "/o.map")


def test_wrapped_names(ld_argv):
    assert mrb.wrapped_names(ld_argv) == WRAPS


# ---- the final link ----

def test_final_args_has_no_wrap(ld_argv):
    assert not [a for a in mrb.final_args(ld_argv) if "wrap" in a]


def test_final_args_shape(ld_argv):
    fa = mrb.final_args(ld_argv)
    want = (["-T", "@KIT@/link/switch.ld", "-pie", "--no-dynamic-linker", "--gc-sections", "-z", "text", "-z", "now",
             "-z", "nodynamic-undefined-weak", "-z", "pack-relative-relocs", "--build-id=sha1"]
            + ["--undefined=" + r for r in REQUIRES]   # lld has no --require-defined
            + ["--allow-multiple-definition", "-Map=@OUT@.map", "-o", "@OUT@.elf", "@KIT@/link/module_name.o",
               "@KIT@/link/runtime.o", "@GUEST_RSP@"])
    pos = 0
    for w in want:   # each in order (the -z values right after their -z)
        pos = fa.index(w, pos) + 1
    assert fa[-3:] == ["@KIT@/link/module_name.o", "@KIT@/link/runtime.o", "@GUEST_RSP@"]
    for gone in ("--spare-dynamic-tags=0", "--nx-module-name", "-lc", "-plugin", "--start-group"):
        assert gone not in fa
    assert not [a for a in fa if a.startswith("--require-defined")]
    assert not [a for a in fa if a.startswith(("-L", "-u", "--sysroot", "-plugin-opt"))]


def test_final_args_no_absolute_paths(ld_argv):
    fa = mrb.final_args(ld_argv)
    assert not [a for a in fa if "/" in a and not a.startswith(("@KIT@/", "@OUT@", "-Map=@OUT@"))], fa
    assert {t for a in fa for t in ("@KIT@", "@OUT@", "@GUEST_RSP@", "@DEVKITPRO@", "@GEN@") if t in a} == \
        {"@KIT@", "@OUT@", "@GUEST_RSP@"}


# ---- the linker script ----

def test_linker_script_lld_compatible(tmp_path):
    src = os.path.join(DATA, "libounce_switch.ld")
    dst = str(tmp_path / "switch.ld")
    mrb.derive_linker_script(src, dst)
    with open(src, encoding="utf-8") as f:
        orig = f.read()
    with open(dst, encoding="utf-8") as f:
        got = f.read()
    expect = orig
    for old, new, why in mrb.SCRIPT_CHANGES:
        assert expect.count(old) == 1, old
        expect = expect.replace(old, new)
        assert why and why in got   # each change is explained in the derived file
    assert got.endswith(expect)
    head = got[:len(got) - len(expect)]
    assert head.startswith("/*") and head.rstrip().endswith("*/")   # the rest is one leading comment


def test_linker_script_has_the_lld_edits(tmp_path):
    """The three edits ld.lld needs, by their text (R18 d): .main.tls NOLOAD, a PT_TLS header, .relr.dyn alone."""
    dst = tmp_path / "switch.ld"
    mrb.derive_linker_script(os.path.join(DATA, "libounce_switch.ld"), str(dst))
    body = dst.read_text().split("*/", 1)[1]   # the script after its leading comment
    assert "\t.main.tls ALIGN(MAX(ALIGNOF(.tdata),ALIGNOF(.tbss))) (NOLOAD) :\n" in body
    assert "\ttls    PT_TLS;\n" in body and body.count(":data :tls\n") == 2
    assert ".relr.dyn : { *(.relr.dyn) }" in body and "*(.relr.*)" not in body


def test_linker_script_refuses_a_changed_source(tmp_path):
    src = tmp_path / "switch.ld"
    src.write_text("SECTIONS { }\n")
    if not mrb.SCRIPT_CHANGES:
        pytest.skip("no change to look for")
    with pytest.raises(mrb.KitError, match="libounce"):
        mrb.derive_linker_script(str(src), str(tmp_path / "out.ld"))


def test_script_path_per_console(tmp_path):
    """S1b Task 6: the link's script is the console's system library's (libnx's on Switch 1, libounce's on Switch 2),
    and SCRIPT_CHANGES apply to both (the two switch.ld files are identical today)."""
    assert mrb.expected_script(DKP, "switch1") == DKP + "/libnx/switch.ld"
    assert mrb.expected_script(DKP, "switch2") == DKP + "/libounce/switch.ld"
    mrb.check_script(DKP + "/libnx/switch.ld", DKP, "switch1")
    mrb.check_script(DKP + "/libounce/switch.ld", DKP, "switch2")
    mrb.check_script(DKP + "/libounce/switch.ld", DKP)   # switch2 when not given (today's kit)
    with pytest.raises(mrb.KitError, match=r"not libnx's switch\.ld"):
        mrb.check_script(DKP + "/libounce/switch.ld", DKP, "switch1")
    with pytest.raises(mrb.KitError, match=r"not libounce's switch\.ld"):
        mrb.check_script(DKP + "/libnx/switch.ld", DKP, "switch2")
    real = os.path.join(os.environ.get("DEVKITPRO", DKP), "libnx", "switch.ld")
    if os.path.isfile(real):   # devkitPro's own libnx script takes the same changes
        dst = tmp_path / "switch.ld"
        mrb.derive_linker_script(real, str(dst), "libnx")
        text = dst.read_text()
        assert text.startswith("/* Derived from libnx's switch.ld ") and "\ttls    PT_TLS;\n" in text
    src = tmp_path / "changed.ld"
    src.write_text("SECTIONS { }\n")
    with pytest.raises(mrb.KitError, match="libnx's switch.ld changed"):
        mrb.derive_linker_script(str(src), str(tmp_path / "out.ld"), "libnx")


# ---- the module name ----

def _ref_section():
    with open(os.path.join(DATA, "nx_module_name.hex"), encoding="ascii") as f:
        return bytes.fromhex(f.read().strip())


def test_module_name_bytes():
    assert mrb.module_name_bytes("ff7-recomp-nx") == _ref_section()


AS = os.path.join(os.environ.get("DEVKITPRO", DKP), "devkitA64", "bin", "aarch64-none-elf-as")


@pytest.mark.skipif(not os.path.isfile(AS), reason="devkitA64's as is not installed")
def test_module_name_object_matches_reference(tmp_path):
    out = str(tmp_path / "module_name.o")
    mrb.module_name_object("ff7-recomp-nx", out, AS)
    elf = read_elf(out)
    sec = elf.section(".nx-module-name")
    assert sec is not None and elf.data(sec) == _ref_section()
    assert sec.align == 16 and sec.flags & 2   # SHF_ALLOC, aligned as ld's own section
    assert not [s for s in elf.symbols() if s.shndx == 0 and s.name]   # it references nothing


REF_ELF = os.environ.get("FF7NX_REF_ELF", "")   # a game ELF linked by today's GCC link (<store>/spike/out-clang/...)


@pytest.mark.skipif(not os.path.isfile(REF_ELF), reason="needs FF7NX_REF_ELF (a game ELF from today's GCC link)")
def test_module_name_fixture_matches_live_reference():
    elf = read_elf(REF_ELF)
    assert elf.data(elf.section(".nx-module-name")) == _ref_section()


# ---- the block's symbols (R18 c) ----

NM = os.path.join(os.environ.get("DEVKITPRO", DKP), "devkitA64", "bin", "aarch64-none-elf-nm")
GCC = os.path.join(os.environ.get("DEVKITPRO", DKP), "devkitA64", "bin", "aarch64-none-elf-gcc")


def _block_obj(tmp_path, extra=""):
    """An object defining each wrapped name and its __wrap_ (as runtime.o does), plus extra."""
    src = tmp_path / "block.c"
    src.write_text("".join(f"void {w}(void) {{}}\nvoid __wrap_{w}(void) {{}}\n" for w in WRAPS) + extra)
    obj = tmp_path / "block.o"
    subprocess.run([GCC, "-c", str(src), "-o", str(obj)], check=True)
    return str(obj)


@pytest.mark.skipif(not os.path.isfile(GCC), reason="devkitA64 is not installed")
def test_block_symbols_refuse_an_unresolved_real(tmp_path):
    """A __real_<w> left undefined in runtime.o means the wrap did not take effect at the -r step."""
    mrb.check_block_symbols(NM, _block_obj(tmp_path))
    obj = _block_obj(tmp_path, "extern void __real_exit(void);\nvoid call_real(void) { __real_exit(); }\n")
    with pytest.raises(mrb.KitError, match="__real_exit"):
        mrb.check_block_symbols(NM, obj)
    with pytest.raises(mrb.KitError, match="__wrap_abort"):   # the check make_block already had
        mrb.check_block_symbols(NM, _partial_block(tmp_path))


def _partial_block(tmp_path):
    src = tmp_path / "partial.c"
    src.write_text("".join(f"void {w}(void) {{}}\n" for w in WRAPS)
                   + "".join(f"void __wrap_{w}(void) {{}}\n" for w in WRAPS if w != "abort"))
    obj = tmp_path / "partial.o"
    subprocess.run([GCC, "-c", str(src), "-o", str(obj)], check=True)
    return str(obj)


# ---- the driver ----

def test_driver_ld_argv_runs_the_driver_without_the_guest_rsp(tmp_path):
    seen = tmp_path / "argv.txt"
    fake = tmp_path / "aarch64-none-elf-g++"
    with open(os.path.join(DATA, "collect2_line.txt"), encoding="utf-8") as f:
        line = f.read()
    fake.write_text(f"#!{sys.executable}\nimport sys\nopen({str(seen)!r}, 'w').write('\\n'.join(sys.argv[1:]))\n"
                    f"sys.stderr.write('Using built-in specs.\\n ' + {line!r})\n")
    fake.chmod(fake.stat().st_mode | stat.S_IXUSR)
    argv = mrb.driver_ld_argv([str(fake), "-fPIE", "@/w/guest.rsp", "@GUEST_RSP@", "-o", "x.elf"], dict(os.environ))
    assert argv[0] == str(tmp_path / "aarch64-none-elf-ld")
    assert argv[1:] == mrb.collect2_argv(line)
    assert seen.read_text().split("\n") == ["-fPIE", "-o", "x.elf", "-###"]
    with pytest.raises(mrb.KitError, match="other.rsp"):
        mrb.driver_ld_argv([str(fake), "@other.rsp", "-o", "x.elf"], dict(os.environ))


# ---- guest_undefs ----

def test_guest_undefs_parse_nm():
    text = "a.o:\nmemset U\ng_eax U\nweakfn w\nsub_00401000 T 0 10\n\nb.o:\ng_eax D 0 4\ng_flag_a V 0 1\n"
    assert gu.parse_nm(text) == ({"memset", "g_eax"}, {"sub_00401000", "g_eax", "g_flag_a"}, {"weakfn"})


def test_guest_undefs_local_definition_hides_nothing():
    """R18 a: a local (static) helper named like a libc function is not a definition the other objects can use."""
    undef, defined, _weak = gu.parse_nm("a.o:\nmemcpy U\nb.o:\nmemcpy t 0 10\nhelper_tab d 0 8\n")
    assert undef == {"memcpy"} and defined == set()


def _fake_nm(tmp_path, text):
    """An nm that prints text (and records its arguments), and an obj_dir with one object."""
    nm = tmp_path / "fake-nm"
    nm.write_text(f"#!{sys.executable}\nimport sys\nopen({str(tmp_path / 'nm-args')!r}, 'w').write(' '.join(sys.argv[1:]))"
                  f"\nsys.stdout.write({text!r})\n")
    nm.chmod(nm.stat().st_mode | stat.S_IXUSR)
    objs = tmp_path / "objs"
    objs.mkdir()
    (objs / "a.o").write_bytes(b"")
    return str(nm), str(objs)


def test_guest_undefs_extern_only(tmp_path):
    nm, objs = _fake_nm(tmp_path, "a.o:\nmemcpy U\nmemcpy t 0 10\n")
    assert gu.guest_undefs(objs, nm) == ["memcpy"]
    assert (tmp_path / "nm-args").read_text().split()[:2] == ["-P", "--extern-only"]


@pytest.mark.parametrize("kind", ["U", "w", "v"])
def test_guest_undefs_refuses_a_wrapped_reference(tmp_path, kind):
    """R18 b: a weak undefined reference to a wrapped name is refused like a strong one (the final link has no
    wraps, so it would bind to the unwrapped function)."""
    nm, objs = _fake_nm(tmp_path, f"a.o:\nmemcpy U\nabort {kind}\n")
    with pytest.raises(gu.UndefsError, match="abort"):
        gu.guest_undefs(objs, nm)


def test_guest_undefs_list_is_names_only_and_unwrapped():
    with open(os.path.join(ROOT, "tools", "nx", "guest_undefs.txt"), encoding="ascii") as f:
        names = f.read().split("\n")
    assert names[-1] == ""
    names = names[:-1]
    assert names == sorted(set(names)) and len(names) == 44
    assert not set(names) & set(WRAPS)
    assert all(n.replace("_", "").isalnum() for n in names)
    assert {"memset", "memmove", "sin", "g_eax", "recomp_lookup", "ff7_run_callsite"} <= set(names)
