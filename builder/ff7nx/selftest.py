"""ff7nx-builder --self-test: does this package work on this machine? Five checks, each printed PASS or FAIL (one
failing does not stop the others):

  1. import capstone, pefile (the lift's packages; bundled in the frozen app) and disassemble one instruction;
  2. the bundled clang compiles a sample C file with the kit's compile.args (kit/include force-included, as the game
     code is);
  3. ld.lld -r of that object;
  4. write_nro on the bundled tiny.elf gives elf2nro's bytes (tiny.nro);
  5. the kit opens and every file checks against its manifest.

The LLVM is found as a build finds it (--llvm, $FF7NX_LLVM, the package's llvm/), the kit is --kit or the package's.
Everything is written to a temporary folder, removed after. Nothing here needs the FF7 folder.
"""
import os
import subprocess
import tempfile

from . import frozen, toolchain
from .elf import ElfError, read_elf
from .kit import compile_cmd, open_kit
from .kitformat import KitError
from .nro import NroError, write_nro
from .util import tail

ET_REL = 1
SAMPLE_C = b"""/* ff7nx-builder --self-test: compiled as the game code is (the kit's portable_guest.h force-included) */
#include <stddef.h>
#include <stdint.h>
#include <string.h>

uint32_t ff7nx_selftest(const char *s, size_t n)
{
    return (uint32_t)strnlen(s, n) * 3u + 1u;
}
"""
NAMES = ("import capstone, pefile",
         "clang compiles kit/include and a sample C file with the kit's compile.args",
         "ld.lld -r of that object",
         "write_nro on the bundled tiny.elf",
         "the kit opens and its manifest checks")


class _Fail(Exception):
    pass


def _tool(cmd, what, folder):
    """Run a tool; _Fail with its last lines (or why it did not run) unless it exits 0."""
    try:
        r = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace")
    except OSError as e:
        raise _Fail(toolchain.blocked(cmd[0], None, e, folder)) from None
    if r.returncode < 0:
        raise _Fail(toolchain.blocked(cmd[0], r.returncode, None, folder))
    if r.returncode != 0:
        n, lines = tail(r.stdout)
        raise _Fail(f"{what} failed (exit {r.returncode}); its last {n} lines:\n{lines}")


def _relocatable(path, what):
    try:
        e = read_elf(path)
    except (ElfError, OSError) as err:
        raise _Fail(f"{what} is not an AArch64 ELF: {err}") from None
    if e.etype != ET_REL:
        raise _Fail(f"{what} is not a relocatable object (ELF type {e.etype})")
    return os.path.getsize(path)


def _deps():
    import capstone
    import pefile
    md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
    insn = [f"{i.mnemonic} {i.op_str}".strip() for i in md.disasm(b"\x8b\xc1", 0x401000)]
    if insn != ["mov eax, ecx"]:
        raise _Fail(f"capstone disassembled 8B C1 as {insn}, not mov eax, ecx")
    return f"capstone {capstone.__version__}, pefile {pefile.__version__}"


def _write_nro(tmp):
    d = frozen.selftest_data()
    out = os.path.join(tmp, "tiny.nro")
    try:
        write_nro(os.path.join(d, "tiny.elf"), out, os.path.join(d, "tiny.icon.jpg"), os.path.join(d, "tiny.nacp"),
                  None)
        with open(out, "rb") as a, open(os.path.join(d, "tiny.nro"), "rb") as b:
            same = a.read() == b.read()
    except (NroError, OSError) as e:
        raise _Fail(str(e)) from None
    if not same:
        raise _Fail("the NRO differs from elf2nro's (tiny.nro)")
    return f"{os.path.getsize(out)} bytes, elf2nro's"


def run(env, llvm=None, kit=None, log=print) -> int:
    """The checks, logged as `self-test: N/5 <what>: PASS (...)` or `...: FAIL: <why>`; returns how many failed."""
    results = [None] * len(NAMES)
    with tempfile.TemporaryDirectory(prefix="ff7nx-selftest-") as tmp:
        def attempt(i, fn):
            try:
                results[i] = ("PASS", fn())
            except _Fail as e:
                results[i] = ("FAIL", str(e))
            except (KitError, toolchain.ToolchainError, ImportError, OSError) as e:
                results[i] = ("FAIL", f"{type(e).__name__}: {e}" if isinstance(e, ImportError) else str(e))

        state = {}

        def open_the_kit():
            path = kit or frozen.default_kit(frozen.app_dir())
            if not path:
                raise _Fail(f"no kit: --kit was not given and {os.path.join(frozen.app_dir(), 'kit')} holds no "
                            f"{frozen.KIT_GLOB}")
            state["kit"] = open_kit(path, os.path.join(tmp, "work"))
            return f"version {state['kit'].version}, {path}"

        def compile_sample():
            if "kit" not in state:
                raise _Fail("needs the kit (check 5)")
            tc = state["tc"] = toolchain.find_toolchain(env, llvm)
            gen = os.path.join(tmp, "gen")
            os.makedirs(gen)
            src, obj = os.path.join(gen, "selftest.c"), os.path.join(tmp, "selftest.o")
            with open(src, "wb") as f:
                f.write(SAMPLE_C)
            _tool(compile_cmd(state["kit"], tc, gen, src, obj, False), "clang", toolchain.package_dir(tc))
            state["obj"] = obj
            return f"LLVM {tc.llvm_version} from {tc.llvm_dir}, {_relocatable(obj, 'the object')} bytes"

        def link_r():
            if "obj" not in state:
                raise _Fail("needs the object (check 2)")
            tc, out = state["tc"], os.path.join(tmp, "selftest-r.o")
            _tool([tc.ld, "-r", state["obj"], "-o", out], os.path.basename(tc.ld), toolchain.package_dir(tc))
            return f"{_relocatable(out, 'the -r output')} bytes"

        attempt(4, open_the_kit)
        attempt(0, _deps)
        attempt(1, compile_sample)
        attempt(2, link_r)
        attempt(3, lambda: _write_nro(tmp))
    for i, (name, (status, detail)) in enumerate(zip(NAMES, results), 1):
        log(f"self-test: {i}/{len(NAMES)} {name}: {status}" + (f" ({detail})" if status == "PASS" else f": {detail}"))
    failed = sum(status != "PASS" for status, _ in results)
    log(f"self-test: all {len(NAMES)} checks passed" if not failed
        else f"self-test: {failed} of {len(NAMES)} checks failed")
    return failed
