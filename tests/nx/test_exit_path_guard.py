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

It also checks the launcher's fix: before it returns to nx_main's exit, finish() converges (SDL_Quit and the 120 Hz
request on Switch 2 only, behind #ifdef __SWITCH2__: Switch 1's launcher has no SDL3; the focus handling mode, the
wireless priority), closes the services, logs and closes what the GPU driver left open (nx_gpu_teardown("launcher"):
deko3d's nv service on Switch 1, S1b P1), then waits for heap still lent; and
round 6's Play fail-safe: at Play the menu sounds and the sockets close and the watched leases are waited for before
borealis goes, and after the teardown a lease still held keeps the next load unset and the process in the applet loop
until the system's exit request, all before exit() and with no exit call of its own.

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


def test_launcher_exit_event_before_the_download_worker():
    """Final review M1: ui::start subscribes on_exit before anything can start the download worker (make_queue,
    restore), so a throw later in start() reaches run_borealis' catch, Application::exit's event, and on_exit's join;
    an unjoined worker would send nx_exit.c to svcExitProcess."""
    text = strip_comments((ROOT / "src/launcher/ui/app.cpp").read_text())
    start = " ".join(body_of(text, text.index("void start(const Paths &p, const std::string &kit_version) {")).split())
    ok, pos = in_order(start, "g_core = new Core(p, kit_version);",
                       "brls::Application::getExitEvent()->subscribe([]() { on_exit(); });", "make_queue();",
                       "g_core->queue->restore();")
    assert ok, f"ui::start: on_exit must be subscribed right after the core objects, before the queue: {pos}"
    assert start.count("getExitEvent()->subscribe(") == 1, "one exit subscription"
    on_exit = " ".join(body_of(text, text.index("void on_exit() {")).split())
    assert "if (g_core && g_core->queue) g_core->queue->shutdown();" in on_exit, "on_exit tolerates a missing queue"
    assert "if (g_installed_m && g_installed) record_installed();" in on_exit, \
        "on_exit tolerates a start() cut short before the install list was made"


def switch2_arm(text, at):
    """Which arm of an enclosing `#ifdef __SWITCH2__` the offset `at` is in: "switch2", "switch1" (its #else, or an
    #ifndef __SWITCH2__), or None when no __SWITCH2__ conditional encloses it."""
    stack = []
    for m in re.finditer(r"(?m)^[ \t]*#[ \t]*(ifdef|ifndef|if|else|elif|endif)\b(.*)$", text[:at]):
        d, rest = m.group(1), m.group(2)
        if d in ("ifdef", "ifndef", "if"):
            s2 = re.search(r"\b__SWITCH2__\b", rest) is not None and "!" not in rest
            stack.append(("switch2" if d != "ifndef" else "switch1") if s2 else None)
        elif d == "else" and stack and stack[-1]:
            stack[-1] = "switch1" if stack[-1] == "switch2" else "switch2"
        elif d == "endif" and stack:
            stack.pop()
    arms = [a for a in stack if a]
    return arms[-1] if arms else None


def test_switch2_arm_reads_the_conditionals():
    src = ("A1\n#ifdef __SWITCH2__\nB2\n#if X\nC2\n#endif\n#else\nD1\n#endif\nE0\n#ifndef __SWITCH2__\nF1\n#endif\n"
           "#if defined(__SWITCH__) && !defined(__SWITCH2__)\nG0\n#endif\n")
    got = [switch2_arm(src, src.index(x)) for x in ("A1", "B2", "C2", "D1", "E0", "F1", "G0")]
    assert got == [None, "switch2", "switch2", "switch1", None, "switch1", None]


def test_launcher_converges_before_exit():
    text = strip_comments((ROOT / "src/launcher/nx_launcher_brls.cpp").read_text())
    conv = " ".join(body_of(text, text.index("void converge_before_exit()")).split())
    for call in ("SDL_Quit();",
                 "appletSetFocusHandlingMode(AppletFocusHandlingMode_SuspendHomeSleep)",
                 "appletSetWirelessPriorityMode(AppletWirelessPriorityMode_Default)",
                 "nwindowSetSwapInterval(nwindowGetDefault(), 1)"):
        assert call in conv, f"converge_before_exit lacks {call}"
    # S1b Task 3 (D1, P18): no SDL3 on Switch 1. SDL_Quit and the SDL3 header only in an #ifdef __SWITCH2__ arm, and
    # the Switch 1 arm logs its own line (no SDL, no 120 Hz request)
    quits = [m.start() for m in re.finditer(r"\bSDL_Quit\(\);", text)]
    assert quits and all(switch2_arm(text, q) == "switch2" for q in quits), "SDL_Quit() only behind #ifdef __SWITCH2__"
    inc = text.index("#include <SDL3/SDL.h>")
    assert switch2_arm(text, inc) == "switch2", "the SDL3 header only behind #ifdef __SWITCH2__"
    assert len(re.findall(r"\bSDL_\w+\s*\(", text)) == len(quits), "SDL_Quit is the launcher host's only SDL call"
    joined = re.sub(r'"\s*"', "", conv)   # adjacent string literals, as the compiler joins them
    assert ('"nx: launcher exit: focus handling mode SuspendHomeSleep (rc 0x%x), wireless priority Default (rc 0x%x), '
            'swap interval 1 (rc 0x%x)"') in joined, "converge_before_exit's Switch 1 line is missing"
    s1_lines = [m.start() for m in re.finditer(r"nx: launcher exit: focus handling mode", text)]
    assert s1_lines and all(switch2_arm(text, p) == "switch1" for p in s1_lines), "the Switch 1 line is Switch 1's"
    w120 = [m.start() for m in re.finditer(r"the 120 Hz request withdrawn", text)]
    assert w120 and all(switch2_arm(text, p) == "switch2" for p in w120), "only Switch 2 withdraws a 120 Hz request"
    fin = " ".join(body_of(text, text.index("nx_next finish(const LauncherAB& ab, nx_next next)")).split())
    # P1: what the GPU driver left open (deko3d's nv on Switch 1) is logged and closed before the lease wait, so an open
    # nv's transfer memory never counts as a stuck lease and hbmenu never inherits it
    order = [fin.find(s) for s in ("converge_before_exit()", "nx_launcher_services_exit()",
                                   'nx_gpu_teardown("launcher");', "nx_launcher_heap_leases(", "return next;")]
    assert -1 not in order and order == sorted(order), f"finish() order wrong: {fin}"
    assert fin.count("nx_gpu_teardown(") == 1 and text.count("nx_gpu_teardown(") == 1, \
        "the launcher's GPU teardown runs once, in finish()"
    assert re.search(r"bool converge = true;", text), "the convergence must be the default"
    run = body_of(text, text.index("nx_next run_borealis(const LauncherAB& ab)\n{"))
    returns = re.findall(r"\breturn\b[^;]*;", run)
    assert returns and all(r.startswith("return finish(") for r in returns), \
        f"every way out of run_borealis must go through finish(): {returns}"


def in_order(text, *needles):
    """Each needle found after the one before it."""
    pos, at = [], 0
    for n in needles:
        i = text.find(n, at)
        pos.append(i)
        if i < 0:
            break
        at = i + len(n)
    return -1 not in pos, dict(zip(needles, pos))


def test_launcher_play_failsafe():
    text = strip_comments((ROOT / "src/launcher/nx_launcher_brls.cpp").read_text())
    assert re.search(r"bool failsafe = true;", text), "the fail-safe must be the default"
    assert 'env_is("FF7NX_L_FAILSAFE", "0")' in text, "FF7NX_L_FAILSAFE=0 must turn the fail-safe off"
    assert "FF7NX_L_FAILSAFE=%d" in text, "log_ab must log FF7NX_L_FAILSAFE"
    play = " ".join(body_of(text, text.index("bool play_is_safe()\n{")).split())
    assert play.startswith("if (!g_ab.failsafe) return true;"), f"FF7NX_L_FAILSAFE=0 must be round 5's Play: {play[:80]}"
    ok, pos = in_order(play, "g_audio->close()", "nx_launcher_services_close_sockets()",
                       "nx_launcher_play_leases(PLAY_LEASE_WAIT_MS", "nx_failsafe_action(NX_FS_AT_PLAY",
                       "g_play_refused = true;", "show_unsafe_dialog();", "return false;")
    assert ok, f"play_is_safe order wrong: {pos}"
    assert text.count("choose(NX_NEXT_PLAY)") == 1 and "if (play_is_safe()) choose(NX_NEXT_PLAY);" in text, \
        "Play must go through play_is_safe()"
    fin = " ".join(body_of(text, text.index("nx_next finish(const LauncherAB& ab, nx_next next)")).split())
    ok, pos = in_order(fin, "nx_launcher_heap_leases(", "g_exit_requested.load()", "nx_failsafe_action(NX_FS_AFTER_TEARDOWN",
                       "exit_requested ? 1 : 0)", "if (a == NX_FS_NO_NEXT_LOAD_EXIT) {", "unhook_exit_request();",
                       "return NX_NEXT_NONE;", "if (a == NX_FS_NO_NEXT_LOAD_WAIT) {", "stay_until_exit_request(still);",
                       "unhook_exit_request();", "return NX_NEXT_NONE;", "unhook_exit_request();", "return next;")
    assert ok, f"finish() fail-safe order wrong: {pos}"
    assert len(re.findall(r"\breturn\b", fin)) == 3, "finish() has three ways out, each after unhook_exit_request()"
    # round 6 fix: the exit request borealis' loop took is seen through a hook of the launcher's own (memory only)
    hook = " ".join(body_of(text, text.index("void on_exit_hook(AppletHookType hook, void*)")).split())
    assert hook == "if (hook == AppletHookType_OnExitRequest) g_exit_requested.store(true);", \
        f"the exit hook only records the request: {hook}"
    run = " ".join(body_of(text, text.index("nx_next run_borealis(const LauncherAB& ab)\n{")).split())
    ok, pos = in_order(run, "appletHook(&g_exit_hook, on_exit_hook, nullptr);", "g_exit_hooked = true;",
                       "brls::Application::init()")
    assert ok, f"the exit hook must be in place before borealis starts: {pos}"
    stay = " ".join(body_of(text, text.index("void stay_until_exit_request(unsigned still)")).split())
    assert "while (appletMainLoop())" in stay, "the wait must pump the applet loop (HOME -> Close reaches it there)"
    stay = re.sub(r'"(?:\\.|[^"\\])*"', '""', stay)   # its log text names exit(); the calls are what count
    for bad in ("exit(", "svcExitProcess", "envSetNextLoad", "appletUnlockExit", "nx_exit_request_next", "appletLockExit"):
        assert bad not in stay, f"the fail-safe's wait must end through nx_main's exit(), not {bad}"
    kb = " ".join(body_of(text, text.index("void text_input(const std::string& title, const std::string& initial, "
                                           "size_t max_len,")).split())
    ok, pos = in_order(kb, "{ SwkbdOpen kb_open;", 'NxLeaseWatch watch("swkbd");', "openForText(",
                       'title, "", (int)max_len, initial); }')
    assert ok, f"the keyboard must be watched, the watch a scope: {pos}"
    hdr = strip_comments((ROOT / "src/launcher/nx_services.h").read_text())
    guard = " ".join(hdr[hdr.index("class NxLeaseWatch"):].split())
    ok, pos = in_order(guard, "explicit NxLeaseWatch(const char *what) : what_(what) { nx_launcher_lease_watch_begin(); }",
                       "~NxLeaseWatch() { nx_launcher_lease_watch_end(what_); }")
    assert ok, f"NxLeaseWatch must begin when made and end when destroyed: {pos}"
    for f in ("src/launcher/nx_launcher_brls.cpp", "src/launcher/ui/nx_audio_player.cpp"):
        cpp = strip_comments((ROOT / f).read_text())
        assert "nx_launcher_lease_watch_begin" not in cpp and "nx_launcher_lease_watch_end" not in cpp, \
            f"{f}: C++ watches go through NxLeaseWatch (a throw must not leave the depth raised)"
    svc = strip_comments((ROOT / "src/launcher/nx_services.c").read_text())
    sock = " ".join(body_of(svc, svc.index("static Result open_sockets(void)")).split())
    ok, pos = in_order(sock, "nx_launcher_lease_watch_begin();", "socketInitialize(&cfg)",
                       'nx_launcher_lease_watch_end("socket");')
    assert ok, f"the sockets' open must be watched: {pos}"
    aud = strip_comments((ROOT / "src/launcher/ui/nx_audio_player.cpp").read_text())
    ens = " ".join(body_of(aud, aud.index("static bool ensure_open(NxAudioPlayer::Impl &im, const Sfx::Bank &bank)")).split())
    ok, pos = in_order(ens, '{ NxLeaseWatch watch("audren");', "im.open_driver()", "im.build(set); }",
                       "if (!opened) return false;")
    assert ok, f"audren's open must be watched, the watch a scope: {pos}"
    # round 6 fix: a stack is left out only when its mirror was seen; the watch keeps every new piece (or says so)
    stk = " ".join(body_of(svc, svc.index("static unsigned thread_stacks(nx_range *out, unsigned max, unsigned *guessed)")).split())
    ok, pos = in_order(stk, "MemType_MappedMemory", "(*guessed)++; continue; }", "out[k].addr = st[i].mem;")
    assert ok, f"a stack whose mirror was not seen must stay in the scan: {pos}"
    we = " ".join(body_of(svc, svc.index("void nx_launcher_lease_watch_end(const char *what)")).split())
    assert "g_before.r, g_before.n, part, PIECES_MAX, &bytes); if (parts > PIECES_MAX)" in we, \
        "the watch must keep up to PIECES_MAX new pieces of a block and log any beyond"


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


def _synthetic_elf(tmp_path, name, wraps):
    """A tiny AArch64 ELF linked by devkitA64 that defines __wrap_<w> for each w (and an entry point)."""
    import pytest
    gcc = Path(os.environ.get("DEVKITPRO", "/opt/devkitpro")) / "devkitA64/bin/aarch64-none-elf-gcc"
    if not gcc.is_file():
        pytest.skip(f"devkitA64 is not at {gcc} (set DEVKITPRO): the ELF form of the guard runs only with it")
    src = tmp_path / f"{name}.c"
    src.write_text("void _start(void) {}\n" + "".join(f"void __wrap_{w}(void) {{}}\n" for w in wraps))
    elf = tmp_path / f"{name}.elf"
    subprocess.run([str(gcc), "-nostdlib", "-ffreestanding", "-O0", str(src), "-o", str(elf)], check=True,
                   capture_output=True)
    return elf


def test_check_elf_fails_on_a_stray_wrap(tmp_path):
    """Task 13 Minor 1 (final review M4): the ELF form that build_switch2.sh and builder_e2e.sh run fails on a
    __wrap_ beyond nx_exit.c's six (Q-M4b-3 try 4 wrapped appletExit), and passes nx_exit.c's own; through check_elf
    and through the command line those scripts call."""
    bad = _synthetic_elf(tmp_path, "stray", ["exit", "appletExit"])
    good = _synthetic_elf(tmp_path, "clean", sorted(ALLOWED_WRAPS))
    none = _synthetic_elf(tmp_path, "none", [])
    assert check_elf(str(bad)) == 1
    assert check_elf(str(good)) == 0
    assert check_elf(str(none)) == 0
    for elf, rc, line in ((bad, 1, "FAILED: __wrap_ symbols beyond nx_exit.c's six: appletExit"),
                          (good, 0, "__wrap_ symbols " + ", ".join(sorted(ALLOWED_WRAPS))),
                          (none, 0, "__wrap_ symbols none")):
        r = subprocess.run([sys.executable, "-I", str(SELF), str(elf)], capture_output=True, text=True)
        assert r.returncode == rc and line in r.stdout, (elf.name, r.returncode, r.stdout, r.stderr)


if __name__ == "__main__":
    if len(sys.argv) != 2:
        print("usage: test_exit_path_guard.py <elf>", file=sys.stderr)
        sys.exit(2)
    sys.exit(check_elf(sys.argv[1]))
