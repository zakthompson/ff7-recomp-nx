"""ff7nx-builder --self-test: does this package work on this machine? Six checks, each printed PASS or FAIL (one
failing does not stop the others):

  1. import capstone, pefile (the lift's packages; bundled in the frozen app) and disassemble one instruction;
  2. the bundled clang compiles a sample C file with the kit's compile.args (kit/include force-included, as the game
     code is);
  3. ld.lld -r of that object;
  4. write_nro on the bundled tiny.elf gives elf2nro's bytes (tiny.nro);
  5. the kit opens and every file checks against its manifest;
  6. the lift's Python (frozen.lift_python_cmd: the app's own --run-script in a package) runs a script that imports
     capstone and pefile and prints a non-ASCII line and its own path, from a folder with a non-ASCII name: exit 0
     and that output on stdout, read back as UTF-8 (the app's UTF-8 mode; a child printing a path outside Windows'
     ANSI code page would fail without it). Its stderr (a warning at import) is shown only when the check fails.

The LLVM is found as a build finds it (--llvm, $FF7NX_LLVM, the package's llvm/), and the kit by the build's rule (D2):
--kit, else the package's kit for --console (switch2 by default: kit/kit-<console>-*.zip). Check 5 names the kit's
console, and a --console the kit is not for fails it with the build's refusal. Everything is written to a temporary
folder, removed after. Nothing here needs the FF7 folder.
"""
import os
import subprocess
import tempfile

from . import consoles, frozen, toolchain
from .elf import ElfError, read_elf
from .kit import compile_cmd, console_mismatch, open_kit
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
         "the kit opens and its manifest checks",
         "the lift's Python runs a script (capstone, pefile, a non-ASCII path)")
# check 6: the script's folder and the line it prints (outside every ANSI code page but UTF-8's)
LIFT_DIR = "lift-\u00d6\u00df-\u65e5\u672c"
LIFT_TEXT = "ff7nx self-test \u00e9\u00df \u65e5\u672c \u2713"
LIFT_SCRIPT = b"""# ff7nx-builder --self-test: run as the kit's lift scripts are (frozen: the app's --run-script)
import sys

import capstone
import pefile

print(sys.argv[1])
print("path " + __file__)
print("capstone " + capstone.__version__ + ", pefile " + pefile.__version__)
"""
LIFT_TIMEOUT = 300


class _Fail(Exception):
    pass


def _tool(cmd, what, folder):
    """Run a tool; _Fail with its last lines (or why it did not run) unless it exits 0."""
    try:
        r = subprocess.run(cmd, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                           errors="replace")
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


def _lift_python(tmp):
    """Check 6: lift_python_cmd() + [script, LIFT_TEXT], with the lift's environment (lift.py: bytecode off), less
    PYTHONUTF8 and PYTHONIOENCODING: the frozen app's child is in UTF-8 mode by the EXE's own option (which is what is
    checked), and a source run's child is put in it (PYTHONUTF8=1) to match the app."""
    folder = os.path.join(tmp, LIFT_DIR)
    os.makedirs(folder)
    script = os.path.join(folder, "selftest_lift.py")
    with open(script, "wb") as f:
        f.write(LIFT_SCRIPT)
    env = dict(os.environ, PYTHONDONTWRITEBYTECODE="1")
    env.pop("PYTHONUTF8", None)
    env.pop("PYTHONIOENCODING", None)
    if not frozen.is_frozen():
        env["PYTHONUTF8"] = "1"
    cmd = [*frozen.lift_python_cmd(), script, LIFT_TEXT]
    try:   # stdout alone holds the lines checked: a warning on stderr (a DeprecationWarning at import) is no FAIL
        r = subprocess.run(cmd, env=env, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                           timeout=LIFT_TIMEOUT)
    except OSError as e:
        raise _Fail(f"{cmd[0]} could not be run: {e.strerror}") from None
    except subprocess.TimeoutExpired:
        raise _Fail(f"{os.path.basename(cmd[0])} did not finish in {LIFT_TIMEOUT} s") from None
    out, err = (s.decode("utf-8", errors="replace").replace("\r\n", "\n").rstrip("\n") if s else ""
                for s in (r.stdout, r.stderr))
    how = " ".join([os.path.basename(cmd[0]), *cmd[1:-2]])   # python, or ff7nx-builder --run-script
    if r.returncode != 0:   # its output, then its stderr (a traceback)
        n, lines = tail("\n".join(s for s in (out, err) if s))
        raise _Fail(f"{how} on the script failed (exit {r.returncode}); its last {n} lines:\n{lines}")
    got = out.splitlines()
    want = [LIFT_TEXT, "path " + script]
    if got[:2] != want:
        n, lines = tail(err)
        raise _Fail(f"the script printed {got[:2]!r}, not {want!r} (not UTF-8?)"
                    + (f"; its last {n} lines on stderr:\n{lines}" if err.strip() else ""))
    return f"{how}: {got[2]}" if len(got) > 2 else how


def _attempt(fn):
    """("PASS", fn's detail) or ("FAIL", why): any error a check meets is its FAIL, never the self-test's end."""
    try:
        return "PASS", fn()
    except (_Fail, KitError, toolchain.ToolchainError, OSError) as e:
        return "FAIL", str(e)
    except Exception as e:   # noqa: BLE001  e.g. capstone's CsError: the check failed, the others still run
        return "FAIL", f"{type(e).__name__}: {e}"


def run(env, llvm=None, kit=None, log=print, console=None) -> int:
    """The checks, each logged as soon as it is done (`self-test: N/6 <what>: PASS (...)` or `...: FAIL: <why>`);
    returns how many failed. The kit is opened first (checks 2 and 3 use it) and reported fifth. The temporary
    folder's removal never fails the self-test (Windows: an antivirus may hold a file there): a leftover is named."""
    failed = 0

    def report(i, result):
        nonlocal failed
        status, detail = result
        failed += status != "PASS"
        log(f"self-test: {i}/{len(NAMES)} {NAMES[i - 1]}: {status}"
            + (f" ({detail})" if status == "PASS" else f": {detail}"))

    with tempfile.TemporaryDirectory(prefix="ff7nx-selftest-", ignore_cleanup_errors=True) as tmp:
        state = {}

        def open_the_kit():
            want = console or (None if kit else consoles.DEFAULT)   # a --kit alone: its own console
            path = kit or frozen.default_kit(frozen.app_dir(), want)
            if not path:
                raise _Fail(f"no kit: --kit was not given, and {frozen.no_kit_message(frozen.app_dir(), want)}")
            k = open_kit(path, os.path.join(tmp, "work"), console=want)
            refused = console_mismatch(k, want) if want else None
            if refused:
                raise _Fail(refused)
            state["kit"] = k
            note = f" ({k.console_note})" if k.console_note else ""
            return f"version {k.version}, the {consoles.get(k.console).title} kit{note}, {path}"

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

        report(1, _attempt(_deps))
        kit_result = _attempt(open_the_kit)
        report(2, _attempt(compile_sample))
        report(3, _attempt(link_r))
        report(4, _attempt(lambda: _write_nro(tmp)))
        report(5, kit_result)
        report(6, _attempt(lambda: _lift_python(tmp)))
    if os.path.lexists(tmp):
        log(f"self-test: the temporary folder {tmp} could not be removed (a file in it still in use?): delete it "
            "by hand")
    log(f"self-test: all {len(NAMES)} checks passed" if not failed
        else f"self-test: {failed} of {len(NAMES)} checks failed")
    return failed
