"""Guard for the NRO's exit path (M4b Task 2, fix round 5).

Q-M4b-3 try 4 put code after the atexit handlers: --wrap on libounce's exit calls (__nx_gpu_exit, __nx_win_exit,
appletExit, _serviceGuardCloseAll, _threadReleaseExited), a raw fsp-srv session written through __appExit, and stages
from inside __appInit (__nx_win_init, userAppInit). Every Play then crashed and KaiHEN could not open hbmenu until a
reboot. The rule since: nothing may add code after the atexit handlers; a fix runs launcher-side before exit(), or
removes something. This test fails when any of it comes back:

  - a link --wrap of anything but nx_exit.c's six (exit, _exit, abort, threadCreate, threadClose, pthread_create),
    in any tracked build file, script or source;
  - a __wrap_<symbol> function in src/ for any other symbol;
  - a definition in src/ of libnx's start-up or exit hooks (userAppInit, __appInit, __appExit, __libnx_exit,
    __nx_win_init, __nx_win_exit, __nx_gpu_init, __nx_gpu_exit);
  - a userAppExit other than nx_services.c's, or one that does more than release the launcher's exit lock;
  - a static constructor in nx_boot_stage.c (its stages are written from main on).

It also checks the launcher's fix: before it returns to nx_main's exit, finish() converges (SDL_Quit, the focus
handling mode, the wireless priority, the 120 Hz request), closes the services, then waits for heap still lent.

Run by pytest (tools/nx_check.sh). With an ELF argument (tools/nx/build_switch2.sh), it checks the linked game NRO's
__wrap_ symbols instead: python3 -I tests/nx/test_exit_path_guard.py <elf>.
"""
import os
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SELF = Path(__file__).resolve()

ALLOWED_WRAPS = {"exit", "_exit", "abort", "threadCreate", "threadClose", "pthread_create"}
FORBIDDEN_HOOKS = ("userAppInit", "__appInit", "__appExit", "__libnx_exit", "__nx_win_init", "__nx_win_exit",
                   "__nx_gpu_init", "__nx_gpu_exit")
USERAPPEXIT_FILE = "src/launcher/nx_services.c"
USERAPPEXIT_BODY = "if (atomic_exchange(&g_exit_locked, 0)) appletUnlockExit();"

SCAN_SUFFIXES = {".txt", ".cmake", ".sh", ".py", ".c", ".cc", ".cpp", ".h", ".hpp", ".mk", ".ld", ".specs"}
SCAN_TOPS = ("src", "cmake", "tools", "tests", "patches", "CMakeLists.txt")

WRAP_FLAG = re.compile(r"--wrap[=,]([A-Za-z_][A-Za-z0-9_]*)")
WRAP_FUNC = re.compile(r"\b__wrap_([A-Za-z_][A-Za-z0-9_]*)\s*\(")


def tracked(tops=SCAN_TOPS):
    out = subprocess.run(["git", "-C", str(ROOT), "ls-files", "--", *tops], capture_output=True, text=True,
                         check=True).stdout.split()
    for rel in out:
        p = ROOT / rel
        if p.resolve() == SELF or not p.is_file():
            continue
        if p.suffix in SCAN_SUFFIXES or p.name in ("CMakeLists.txt", "Makefile"):
            yield rel, p


def strip_comments(text):
    text = re.sub(r"/\*.*?\*/", " ", text, flags=re.S)
    return re.sub(r"//[^\n]*", " ", text)


def body_of(text, start):
    """The brace-balanced body that opens at or after start, without its braces."""
    i = text.index("{", start)
    depth = 0
    for j in range(i, len(text)):
        if text[j] == "{":
            depth += 1
        elif text[j] == "}":
            depth -= 1
            if depth == 0:
                return text[i + 1:j]
    raise AssertionError("unbalanced braces")


def test_no_wrap_flag_beyond_nx_exit():
    bad = []
    for rel, p in tracked():
        text = p.read_text(errors="replace")
        for m in WRAP_FLAG.finditer(text):
            if m.group(1) not in ALLOWED_WRAPS:
                bad.append(f"{rel}: --wrap={m.group(1)}")
    assert not bad, "a link --wrap beyond nx_exit.c's six (fix round 5: nothing after the atexit handlers):\n" + \
        "\n".join(bad)


def test_no_wrap_function_beyond_nx_exit():
    bad = []
    for rel, p in tracked(("src",)):
        if p.suffix not in (".c", ".cc", ".cpp", ".h", ".hpp"):
            continue
        for m in WRAP_FUNC.finditer(strip_comments(p.read_text(errors="replace"))):
            if m.group(1) not in ALLOWED_WRAPS:
                bad.append(f"{rel}: __wrap_{m.group(1)}")
    assert not bad, "a __wrap_ function beyond nx_exit.c's six:\n" + "\n".join(bad)


def test_no_libnx_start_or_exit_hook():
    hook = re.compile(r"\b(" + "|".join(re.escape(h) for h in FORBIDDEN_HOOKS) + r")\s*\([^;{()]*\)\s*\{")
    bad = []
    for rel, p in tracked(("src",)):
        if p.suffix not in (".c", ".cc", ".cpp"):
            continue
        for m in hook.finditer(strip_comments(p.read_text(errors="replace"))):
            bad.append(f"{rel}: {m.group(1)}")
    assert not bad, "a definition of a libnx start-up or exit hook:\n" + "\n".join(bad)


def test_userappexit_only_releases_the_exit_lock():
    defn = re.compile(r"\buserAppExit\s*\(\s*void\s*\)\s*\{")
    found = []
    for rel, p in tracked(("src",)):
        if p.suffix not in (".c", ".cc", ".cpp"):
            continue
        text = strip_comments(p.read_text(errors="replace"))
        for m in defn.finditer(text):
            found.append((rel, " ".join(body_of(text, m.start()).split())))
    assert [r for r, _ in found] == [USERAPPEXIT_FILE], f"userAppExit must be defined once, in {USERAPPEXIT_FILE}: {found}"
    assert found[0][1] == USERAPPEXIT_BODY, f"userAppExit does more than release the exit lock: {found[0][1]!r}"


def test_boot_stage_has_no_static_constructor():
    text = strip_comments((ROOT / "src/nx/nx_boot_stage.c").read_text())
    assert "constructor" not in text, "nx_boot_stage.c writes stages from main on, never from a static constructor"


def test_launcher_converges_before_exit():
    text = strip_comments((ROOT / "src/launcher/nx_launcher_brls.cpp").read_text())
    conv = " ".join(body_of(text, text.index("void converge_before_exit()")).split())
    for call in ("SDL_Quit();",
                 "appletSetFocusHandlingMode(AppletFocusHandlingMode_SuspendHomeSleep)",
                 "appletSetWirelessPriorityMode(AppletWirelessPriorityMode_Default)",
                 "nwindowSetSwapInterval(nwindowGetDefault(), 1)"):
        assert call in conv, f"converge_before_exit lacks {call}"
    fin = " ".join(body_of(text, text.index("nx_next finish(const LauncherAB& ab, nx_next next)")).split())
    order = [fin.find(s) for s in ("converge_before_exit()", "nx_launcher_services_exit()",
                                   "nx_launcher_heap_leases(", "return next;")]
    assert -1 not in order and order == sorted(order), f"finish() order wrong: {fin}"
    assert re.search(r"bool converge = true;", text), "the convergence must be the default"
    run = body_of(text, text.index("nx_next run_borealis(const LauncherAB& ab)\n{"))
    returns = re.findall(r"\breturn\b[^;]*;", run)
    assert returns and all(r.startswith("return finish(") for r in returns), \
        f"every way out of run_borealis must go through finish(): {returns}"


def check_elf(elf):
    nm = Path(os.environ.get("DEVKITPRO", "/opt/devkitpro")) / "devkitA64/bin/aarch64-none-elf-nm"
    out = subprocess.run([str(nm), "--defined-only", elf], capture_output=True, text=True, check=True).stdout
    wraps = sorted({line.split()[-1][len("__wrap_"):] for line in out.splitlines()
                    if line.split() and line.split()[-1].startswith("__wrap_")})
    bad = [w for w in wraps if w not in ALLOWED_WRAPS]
    if bad:
        print("exit-path guard: FAILED: __wrap_ symbols beyond nx_exit.c's six: " + ", ".join(bad))
        return 1
    print("exit-path guard: __wrap_ symbols " + (", ".join(wraps) or "none") + " (nx_exit.c's only)")
    return 0


if __name__ == "__main__":
    if len(sys.argv) != 2:
        print("usage: test_exit_path_guard.py <elf>", file=sys.stderr)
        sys.exit(2)
    sys.exit(check_elf(sys.argv[1]))
